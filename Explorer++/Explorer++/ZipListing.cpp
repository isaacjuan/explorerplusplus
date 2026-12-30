// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "ZipListing.h"
#include "../Helper/StringHelper.h"
#include <algorithm>
#include <format>

namespace
{

constexpr size_t END_SIZE = 22;
constexpr size_t MAX_COMMENT_SIZE = 0xffff;
constexpr size_t ZIP64_LOCATOR_SIZE = 20;
constexpr size_t ZIP64_END_SIZE = 56;
constexpr size_t ENTRY_SIZE = 46;
constexpr size_t MAX_TABLE_SIZE = 4 * 1024 * 1024;
constexpr size_t MAX_SHOWN = 500;

// Numbers are stored with the lowest byte first.
uint64_t GetNumber(std::string_view data, size_t offset, size_t size)
{
	uint64_t value = 0;

	for (size_t i = size; i > 0; i--)
	{
		value = (value << 8) | static_cast<unsigned char>(data[offset + i - 1]);
	}

	return value;
}

// Names come from the archive, so anything that would change how they're shown is replaced.
std::wstring DecodeName(std::string_view name, bool isUtf8)
{
	UINT codePage = isUtf8 ? CP_UTF8 : 437;
	int length = MultiByteToWideChar(codePage, 0, name.data(), static_cast<int>(name.size()),
		nullptr, 0);
	std::wstring result(length, L'\0');
	MultiByteToWideChar(codePage, 0, name.data(), static_cast<int>(name.size()), result.data(),
		length);
	std::ranges::replace_if(
		result,
		[](wchar_t c)
		{
			return c < 0x20 || (c >= 0x7f && c < 0xa0) || (c >= 0x200b && c <= 0x200f)
				|| (c >= 0x2028 && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069);
		},
		L'?');
	return result;
}

struct Table
{
	uint64_t offset = 0;
	uint64_t size = 0;
	uint64_t count = 0;
};

std::optional<Table> FindTable(uint64_t fileSize, const ReadAt &readAt)
{
	if (fileSize < END_SIZE)
	{
		return std::nullopt;
	}

	auto tailSize = static_cast<size_t>(
		(std::min)(fileSize, uint64_t{ END_SIZE + MAX_COMMENT_SIZE + ZIP64_LOCATOR_SIZE }));
	auto tail = readAt(fileSize - tailSize, tailSize);

	if (!tail || tail->size() != tailSize)
	{
		return std::nullopt;
	}

	// The record at the end may be followed by a comment, whose length it has.
	size_t end = tail->rfind("PK\x05\x06", tailSize - END_SIZE);

	while (end != std::string::npos && end + END_SIZE + GetNumber(*tail, end + 20, 2) != tailSize)
	{
		end = end == 0 ? std::string::npos : tail->rfind("PK\x05\x06", end - 1);
	}

	if (end == std::string::npos)
	{
		return std::nullopt;
	}

	uint64_t endOffset = fileSize - tailSize + end;
	Table table;
	table.count = GetNumber(*tail, end + 10, 2);
	table.size = GetNumber(*tail, end + 12, 4);

	// Large archives have these values in another record.
	if (end >= ZIP64_LOCATOR_SIZE
		&& tail->compare(end - ZIP64_LOCATOR_SIZE, 4, "PK\x06\x07") == 0
		&& endOffset >= ZIP64_LOCATOR_SIZE + ZIP64_END_SIZE)
	{
		endOffset -= ZIP64_LOCATOR_SIZE + ZIP64_END_SIZE;
		auto record = readAt(endOffset, ZIP64_END_SIZE);

		if (!record || record->size() != ZIP64_END_SIZE || !record->starts_with("PK\x06\x06"))
		{
			return std::nullopt;
		}

		table.count = GetNumber(*record, 32, 8);
		table.size = GetNumber(*record, 40, 8);
	}

	if (table.size > endOffset)
	{
		return std::nullopt;
	}

	// The table ends where the record starts. Its stated position would be wrong for an archive that
	// follows a program.
	table.offset = endOffset - table.size;
	return table;
}

}

bool IsZipName(const std::wstring &name)
{
	auto dot = name.find_last_of(L'.');

	if (dot == std::wstring::npos)
	{
		return false;
	}

	auto extension = name.substr(dot + 1);
	return std::ranges::any_of(
		std::initializer_list<const wchar_t *>{ L"zip", L"jar", L"war", L"ear", L"apk", L"nupkg",
			L"vsix", L"whl" },
		[&](const wchar_t *zip) { return _wcsicmp(extension.c_str(), zip) == 0; });
}

std::optional<std::wstring> ReadZipListing(uint64_t fileSize, const ReadAt &readAt)
{
	auto table = FindTable(fileSize, readAt);

	if (!table)
	{
		return std::nullopt;
	}

	auto readSize = static_cast<size_t>((std::min)(table->size, uint64_t{ MAX_TABLE_SIZE }));
	std::optional<std::string> data = std::string();

	if (readSize > 0)
	{
		data = readAt(table->offset, readSize);
	}

	if (!data || data->size() != readSize)
	{
		return std::nullopt;
	}

	std::wstring lines;
	uint64_t entries = 0;
	uint64_t files = 0;
	uint64_t shown = 0;
	uint64_t unpackedSize = 0;
	bool isProtected = false;

	for (size_t offset = 0; offset + ENTRY_SIZE <= data->size();)
	{
		if (data->compare(offset, 4, "PK\x01\x02") != 0)
		{
			return std::nullopt;
		}

		auto flags = GetNumber(*data, offset + 8, 2);
		uint64_t size = GetNumber(*data, offset + 24, 4);
		auto nameSize = static_cast<size_t>(GetNumber(*data, offset + 28, 2));
		auto extraSize = static_cast<size_t>(GetNumber(*data, offset + 30, 2));
		auto commentSize = static_cast<size_t>(GetNumber(*data, offset + 32, 2));

		if (offset + ENTRY_SIZE + nameSize + extraSize > data->size())
		{
			break;
		}

		auto name = std::string_view(*data).substr(offset + ENTRY_SIZE, nameSize);
		auto extra = std::string_view(*data).substr(offset + ENTRY_SIZE + nameSize, extraSize);

		// A size that doesn't fit is in an extra field.
		for (size_t field = 0; size == 0xffffffff && field + 4 <= extra.size();)
		{
			auto fieldSize = static_cast<size_t>(GetNumber(extra, field + 2, 2));

			if (GetNumber(extra, field, 2) == 1 && fieldSize >= 8 && field + 12 <= extra.size())
			{
				size = GetNumber(extra, field + 4, 8);
				break;
			}

			field += 4 + fieldSize;
		}

		offset += ENTRY_SIZE + nameSize + extraSize + commentSize;
		entries++;

		if (name.ends_with('/'))
		{
			continue;
		}

		files++;
		unpackedSize += size;
		isProtected = isProtected || (flags & 1);

		if (shown < MAX_SHOWN)
		{
			shown++;
			lines += std::format(L"{:>9}  {}\n", FormatSizeString(size),
				DecodeName(name, flags & 0x800));
		}
	}

	bool complete = entries >= table->count;
	std::wstring result = std::format(L"{}{} {}, {}{} unpacked, {} zipped\n",
		complete ? L"" : L"At least ", files, files == 1 ? L"file" : L"files",
		complete ? L"" : L"at least ", FormatSizeString(unpackedSize), FormatSizeString(fileSize));

	if (isProtected)
	{
		result += L"Password protected\n";
	}

	result += L'\n' + lines;

	if (!complete || shown < files)
	{
		result += L"\u2026\n";
	}

	return result;
}
