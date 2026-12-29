// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/SpreadsheetReader.h"
#include <msopc.h>
#include <xmllite.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <set>

#pragma comment(lib, "xmllite.lib")

namespace
{

// Protects against a small file that expands to an enormous one.
constexpr size_t MAX_SHARED_STRING_CHARACTERS = 100'000'000;

struct Workbook
{
	std::vector<std::wstring> sharedStrings;

	// For each cell style, whether it shows a number as a date.
	std::vector<bool> dateStyles;
	bool uses1904Dates = false;
};

struct Sheet
{
	std::wstring name;
	std::wstring relationshipId;
};

std::wstring GetAttribute(IXmlReader *reader, const wchar_t *localName)
{
	std::wstring value;

	for (HRESULT hr = reader->MoveToFirstAttribute(); hr == S_OK; hr = reader->MoveToNextAttribute())
	{
		const wchar_t *name = nullptr;
		const wchar_t *attributeValue = nullptr;

		if (SUCCEEDED(reader->GetLocalName(&name, nullptr)) && wcscmp(name, localName) == 0
			&& SUCCEEDED(reader->GetValue(&attributeValue, nullptr)))
		{
			value = attributeValue;
			break;
		}
	}

	reader->MoveToElement();
	return value;
}

// Calls onStart(name), onEnd(name) and onText(text) while reading an XML part. Reading stops if
// onEnd returns false.
template <typename OnStart, typename OnEnd, typename OnText>
HRESULT ReadXml(IOpcPart *part, OnStart onStart, OnEnd onEnd, OnText onText)
{
	wil::com_ptr_nothrow<IStream> stream;
	RETURN_IF_FAILED(part->GetContentStream(&stream));

	wil::com_ptr_nothrow<IXmlReader> reader;
	RETURN_IF_FAILED(CreateXmlReader(IID_PPV_ARGS(&reader), nullptr));
	RETURN_IF_FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit));
	RETURN_IF_FAILED(reader->SetInput(stream.get()));

	XmlNodeType type;
	HRESULT hr;

	while ((hr = reader->Read(&type)) == S_OK)
	{
		const wchar_t *value = nullptr;

		switch (type)
		{
		case XmlNodeType_Element:
		{
			RETURN_IF_FAILED(reader->GetLocalName(&value, nullptr));
			std::wstring name = value;
			bool isEmpty = reader->IsEmptyElement();
			onStart(reader.get(), name);

			if (isEmpty && !onEnd(name))
			{
				return S_OK;
			}
		}
		break;

		case XmlNodeType_EndElement:
			RETURN_IF_FAILED(reader->GetLocalName(&value, nullptr));

			if (!onEnd(std::wstring(value)))
			{
				return S_OK;
			}
			break;

		case XmlNodeType_Text:
		case XmlNodeType_CDATA:
		case XmlNodeType_Whitespace:
			RETURN_IF_FAILED(reader->GetValue(&value, nullptr));
			onText(value);
			break;

		default:
			break;
		}
	}

	return FAILED(hr) ? hr : S_OK;
}

// Returns the part a relationship of the source part points to.
HRESULT GetRelatedPart(IOpcPartSet *parts, IOpcPart *source, IOpcRelationship *relationship,
	IOpcPart **part)
{
	wil::com_ptr_nothrow<IUri> target;
	RETURN_IF_FAILED(relationship->GetTargetUri(&target));

	wil::com_ptr_nothrow<IOpcPartUri> sourceUri;
	RETURN_IF_FAILED(source->GetName(&sourceUri));

	wil::com_ptr_nothrow<IOpcPartUri> targetUri;
	RETURN_IF_FAILED(sourceUri->CombinePartUri(target.get(), &targetUri));
	return parts->GetPart(targetUri.get(), part);
}

// Returns the first part with a relationship type that ends with the specified text. The start of the
// type differs between the two variants of the format.
wil::com_ptr_nothrow<IOpcPart> FindRelatedPart(IOpcPartSet *parts, IOpcPart *source,
	IOpcRelationshipSet *relationships, std::wstring_view typeSuffix)
{
	wil::com_ptr_nothrow<IOpcRelationshipEnumerator> enumerator;

	if (FAILED(relationships->GetEnumerator(&enumerator)))
	{
		return nullptr;
	}

	BOOL hasNext = FALSE;

	while (SUCCEEDED(enumerator->MoveNext(&hasNext)) && hasNext)
	{
		wil::com_ptr_nothrow<IOpcRelationship> relationship;
		wil::unique_cotaskmem_string type;
		wil::com_ptr_nothrow<IOpcPart> part;

		if (SUCCEEDED(enumerator->GetCurrent(&relationship))
			&& SUCCEEDED(relationship->GetRelationshipType(&type))
			&& std::wstring_view(type.get()).ends_with(typeSuffix)
			&& SUCCEEDED(GetRelatedPart(parts, source, relationship.get(), &part)))
		{
			return part;
		}
	}

	return nullptr;
}

HRESULT ReadSheetList(IOpcPart *part, std::vector<Sheet> &sheets, bool &uses1904Dates)
{
	return ReadXml(
		part,
		[&](IXmlReader *reader, const std::wstring &name)
		{
			if (name == L"sheet")
			{
				sheets.push_back({ GetAttribute(reader, L"name"), GetAttribute(reader, L"id") });
			}
			else if (name == L"workbookPr")
			{
				auto value = GetAttribute(reader, L"date1904");
				uses1904Dates = value == L"1" || value == L"true";
			}
		},
		[](const std::wstring &) { return true; }, [](const wchar_t *) {});
}

HRESULT ReadSharedStrings(IOpcPart *part, std::vector<std::wstring> &strings)
{
	bool inText = false;
	bool inPhonetic = false;
	size_t characters = 0;

	return ReadXml(
		part,
		[&](IXmlReader *, const std::wstring &name)
		{
			if (name == L"si")
			{
				strings.emplace_back();
			}

			inPhonetic |= name == L"rPh";
			inText = name == L"t";
		},
		[&](const std::wstring &name)
		{
			inPhonetic &= name != L"rPh";
			inText = false;
			return characters < MAX_SHARED_STRING_CHARACTERS;
		},
		[&](const wchar_t *value)
		{
			if (inText && !inPhonetic && !strings.empty())
			{
				strings.back() += value;
				characters += wcslen(value);
			}
		});
}

// Returns true if a number format, such as "dd/mm/yyyy", shows a date.
bool IsDateFormat(const std::wstring &format)
{
	bool inQuotes = false;
	bool inBrackets = false;

	for (size_t i = 0; i < format.size(); i++)
	{
		wchar_t c = format[i];

		if (c == L'\\' || c == L'_')
		{
			// The next character is shown as it is.
			i++;
		}
		else if (c == L'"')
		{
			inQuotes = !inQuotes;
		}
		else if (c == L'[' || c == L']')
		{
			inBrackets = c == L'[';
		}
		else if (!inQuotes && !inBrackets && (c == L'y' || c == L'Y' || c == L'd' || c == L'D'))
		{
			return true;
		}
	}

	return false;
}

HRESULT ReadStyles(IOpcPart *part, std::vector<bool> &dateStyles)
{
	// The built-in formats that show a date.
	std::set<std::wstring> dateFormats = { L"14", L"15", L"16", L"17", L"22" };
	bool inCellFormats = false;

	return ReadXml(
		part,
		[&](IXmlReader *reader, const std::wstring &name)
		{
			if (name == L"numFmt" && IsDateFormat(GetAttribute(reader, L"formatCode")))
			{
				dateFormats.insert(GetAttribute(reader, L"numFmtId"));
			}
			else if (name == L"cellXfs")
			{
				inCellFormats = true;
			}
			else if (name == L"xf" && inCellFormats)
			{
				dateStyles.push_back(dateFormats.contains(GetAttribute(reader, L"numFmtId")));
			}
		},
		[&](const std::wstring &name)
		{
			inCellFormats &= name != L"cellXfs";
			return true;
		},
		[](const wchar_t *) {});
}

// Converts the day number Excel uses for a date.
std::wstring FormatDate(double days, bool uses1904Dates)
{
	double wholeDays = std::floor(days);
	int minutes = static_cast<int>(std::round((days - wholeDays) * 24 * 60));

	std::chrono::sys_days epoch = uses1904Dates
		? std::chrono::sys_days(std::chrono::year(1904) / 1 / 1)
		: std::chrono::sys_days(std::chrono::year(1899) / 12 / 30);
	std::chrono::year_month_day date = epoch + std::chrono::days(static_cast<int>(wholeDays));

	auto result = std::format(L"{:04}-{:02}-{:02}", static_cast<int>(date.year()),
		static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));

	if (minutes > 0)
	{
		result += std::format(L" {:02}:{:02}", minutes / 60, minutes % 60);
	}

	return result;
}

std::wstring FormatCell(const Workbook &workbook, const std::wstring &type,
	const std::wstring &style, const std::wstring &value)
{
	if (type == L"s")
	{
		auto index = wcstoul(value.c_str(), nullptr, 10);
		return index < workbook.sharedStrings.size() ? workbook.sharedStrings[index] : L"";
	}

	if (type == L"b")
	{
		return value == L"1" ? L"TRUE" : L"FALSE";
	}

	if (!type.empty() && type != L"n")
	{
		return value;
	}

	wchar_t *end = nullptr;
	double number = wcstod(value.c_str(), &end);

	if (value.empty() || *end != L'\0')
	{
		return value;
	}

	auto styleIndex = wcstoul(style.c_str(), nullptr, 10);
	bool isDate = styleIndex < workbook.dateStyles.size() && workbook.dateStyles[styleIndex];

	// The largest value is the last day of the year 9999.
	if (isDate && number >= 1 && number < 2958466)
	{
		return FormatDate(number, workbook.uses1904Dates);
	}

	// The file can contain values such as 14.500000000000002, which Excel shows as 14.5.
	return std::format(L"{:.15g}", number);
}

// Converts the letters at the start of a cell reference (e.g. "AB12") to a zero-based column.
size_t GetColumn(const std::wstring &reference)
{
	size_t column = 0;

	for (wchar_t c : reference)
	{
		if (c < L'A' || c > L'Z')
		{
			break;
		}

		column = column * 26 + (c - L'A' + 1);
	}

	return column > 0 ? column - 1 : 0;
}

HRESULT ReadSheet(IOpcPart *part, const Workbook &workbook, size_t maxCharacters,
	std::wstring &text)
{
	// Excel has no more columns than this.
	static constexpr size_t MAX_COLUMNS = 16384;

	std::wstring row;
	size_t rowColumn = 0;
	std::wstring reference;
	std::wstring type;
	std::wstring style;
	std::wstring value;
	bool inValue = false;

	return ReadXml(
		part,
		[&](IXmlReader *reader, const std::wstring &name)
		{
			if (name == L"row")
			{
				row.clear();
				rowColumn = 0;
			}
			else if (name == L"c")
			{
				reference = GetAttribute(reader, L"r");
				type = GetAttribute(reader, L"t");
				style = GetAttribute(reader, L"s");
				value.clear();
			}

			// A cell also contains its formula, which isn't of interest here.
			inValue = name == L"v" || name == L"t";
		},
		[&](const std::wstring &name)
		{
			inValue = false;

			if (name == L"c")
			{
				auto cell = FormatCell(workbook, type, style, value);
				std::ranges::replace_if(
					cell, [](wchar_t c) { return c == L'\n' || c == L'\r' || c == L'\t'; }, L' ');

				if (!cell.empty())
				{
					// Empty cells aren't always stored. The reference is optional.
					auto column = reference.empty() ? (row.empty() ? 0 : rowColumn + 1)
													: (std::min)(GetColumn(reference), MAX_COLUMNS);

					if (column > rowColumn)
					{
						row.append(column - rowColumn, L'\t');
						rowColumn = column;
					}

					row += cell;
				}
			}
			else if (name == L"row" && !row.empty())
			{
				text += row;
				text += L'\n';
			}

			return text.size() <= maxCharacters;
		},
		[&](const wchar_t *part)
		{
			if (inValue)
			{
				value += part;
			}
		});
}

}

HRESULT Plugins::ReadWorkbook(const std::wstring &path, size_t maxCharacters, std::wstring &text,
	bool &truncated)
{
	wil::com_ptr_nothrow<IOpcFactory> factory;
	RETURN_IF_FAILED(CoCreateInstance(__uuidof(OpcFactory), nullptr, CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&factory)));

	wil::com_ptr_nothrow<IStream> stream;
	RETURN_IF_FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE,
		nullptr, &stream));

	wil::com_ptr_nothrow<IOpcPackage> package;
	RETURN_IF_FAILED(factory->ReadPackageFromStream(stream.get(), OPC_CACHE_ON_ACCESS, &package));

	wil::com_ptr_nothrow<IOpcPartSet> parts;
	RETURN_IF_FAILED(package->GetPartSet(&parts));

	wil::com_ptr_nothrow<IOpcPartUri> workbookUri;
	RETURN_IF_FAILED(factory->CreatePartUri(L"/xl/workbook.xml", &workbookUri));

	wil::com_ptr_nothrow<IOpcPart> workbookPart;
	RETURN_IF_FAILED(parts->GetPart(workbookUri.get(), &workbookPart));

	wil::com_ptr_nothrow<IOpcRelationshipSet> relationships;
	RETURN_IF_FAILED(workbookPart->GetRelationshipSet(&relationships));

	Workbook workbook;
	std::vector<Sheet> sheets;
	RETURN_IF_FAILED(ReadSheetList(workbookPart.get(), sheets, workbook.uses1904Dates));

	if (auto part = FindRelatedPart(parts.get(), workbookPart.get(), relationships.get(),
		    L"/sharedStrings"))
	{
		RETURN_IF_FAILED(ReadSharedStrings(part.get(), workbook.sharedStrings));
	}

	if (auto part = FindRelatedPart(parts.get(), workbookPart.get(), relationships.get(),
		    L"/styles"))
	{
		RETURN_IF_FAILED(ReadStyles(part.get(), workbook.dateStyles));
	}

	for (const auto &sheet : sheets)
	{
		wil::com_ptr_nothrow<IOpcRelationship> relationship;
		wil::com_ptr_nothrow<IOpcPart> part;

		if (FAILED(relationships->GetRelationship(sheet.relationshipId.c_str(), &relationship))
			|| FAILED(GetRelatedPart(parts.get(), workbookPart.get(), relationship.get(), &part)))
		{
			continue;
		}

		std::wstring sheetText;
		RETURN_IF_FAILED(ReadSheet(part.get(), workbook, maxCharacters - text.size(), sheetText));

		// The name of an empty sheet isn't useful.
		if (sheetText.empty())
		{
			continue;
		}

		if (!text.empty())
		{
			text += L'\n';
		}

		text += L"Sheet: " + sheet.name + L"\n" + sheetText;

		if (text.size() > maxCharacters)
		{
			truncated = true;
			break;
		}
	}

	return S_OK;
}
