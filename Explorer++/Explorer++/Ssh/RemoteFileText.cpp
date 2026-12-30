// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "RemoteFileText.h"
#include "../Helper/StringHelper.h"
#include <algorithm>
#include <array>

namespace Ssh
{

namespace
{

bool IsEqualIgnoringCase(std::wstring_view first, std::wstring_view second)
{
	return CompareStringOrdinal(first.data(), static_cast<int>(first.size()), second.data(),
			   static_cast<int>(second.size()), TRUE)
		== CSTR_EQUAL;
}

// Windows treats these as devices, with or without an extension.
bool IsDeviceName(std::wstring_view name)
{
	auto stem = name.substr(0, name.find('.'));

	while (stem.ends_with(' '))
	{
		stem.remove_suffix(1);
	}

	for (std::wstring_view device : { L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$" })
	{
		if (IsEqualIgnoringCase(stem, device))
		{
			return true;
		}
	}

	return stem.size() == 4
		&& (IsEqualIgnoringCase(stem.substr(0, 3), L"COM")
			|| IsEqualIgnoringCase(stem.substr(0, 3), L"LPT"))
		&& ((stem[3] >= '0' && stem[3] <= '9') || stem[3] == 0x00B9 || stem[3] == 0x00B2
			|| stem[3] == 0x00B3);
}

}

std::wstring MakeSafeLocalName(const std::wstring &name)
{
	constexpr std::wstring_view invalid = L"<>:\"/\\|?*";
	std::wstring result;

	for (wchar_t character : name.substr(0, 200))
	{
		// This also covers characters that change the direction of text, which can be used to
		// disguise an extension.
		bool hidden = character < 0x20 || (character >= 0x7F && character <= 0x9F)
			|| (character >= 0x200B && character <= 0x200F)
			|| (character >= 0x202A && character <= 0x202E)
			|| (character >= 0x2066 && character <= 0x2069);
		result += hidden || invalid.find(character) != std::wstring_view::npos ? L'_' : character;
	}

	// Windows removes these from the end of a name, which would change its extension.
	while (result.ends_with('.') || result.ends_with(' '))
	{
		result.pop_back();
	}

	if (result.empty())
	{
		return L"file";
	}

	if (IsDeviceName(result))
	{
		result.insert(0, L"_");
	}

	return result;
}

bool IsSafeToOpen(const std::wstring &name)
{
	static constexpr std::array extensions = { L"txt", L"log", L"md", L"json", L"xml", L"yaml",
		L"yml", L"toml", L"ini", L"cfg", L"conf", L"csv", L"pdf", L"png", L"jpg", L"jpeg", L"gif",
		L"bmp", L"webp", L"c", L"cpp", L"h", L"hpp", L"cs", L"java", L"rs", L"go" };

	auto dot = name.rfind('.');

	if (dot == std::wstring::npos)
	{
		return false;
	}

	auto extension = std::wstring_view(name).substr(dot + 1);
	return std::ranges::any_of(extensions,
		[extension](const wchar_t *safe) { return IsEqualIgnoringCase(extension, safe); });
}

PreviewKind GetPreviewKind(const std::wstring &name)
{
	auto dot = name.rfind('.');

	if (dot == std::wstring::npos)
	{
		return PreviewKind::Text;
	}

	auto extension = std::wstring_view(name).substr(dot + 1);

	for (std::wstring_view image : { L"png", L"jpg", L"jpeg", L"gif", L"bmp", L"webp" })
	{
		if (IsEqualIgnoringCase(extension, image))
		{
			return PreviewKind::Image;
		}
	}

	return IsEqualIgnoringCase(extension, L"md") || IsEqualIgnoringCase(extension, L"markdown")
		? PreviewKind::Markdown
		: PreviewKind::Text;
}

std::wstring GetPreviewFileName(const std::wstring &name)
{
	switch (GetPreviewKind(name))
	{
	case PreviewKind::Markdown:
		return L"preview.md";

	case PreviewKind::Image:
		// The extension is one of the known ones.
		return L"preview" + name.substr(name.rfind('.'));

	case PreviewKind::Text:
	default:
		return L"preview.txt";
	}
}

std::wstring FormatPermissions(const RemoteFile &file)
{
	std::wstring result(1, file.isLink ? L'l' : (file.isDirectory ? L'd' : L'-'));
	constexpr std::wstring_view letters = L"rwxrwxrwx";

	for (int i = 0; i < 9; i++)
	{
		result += (file.permissions & (0400 >> i)) ? letters[i] : L'-';
	}

	return result;
}

void SortRemoteFiles(std::vector<RemoteFile> &files, FileColumn column, bool ascending)
{
	auto compareNames = [](const RemoteFile &first, const RemoteFile &second)
	{
		return StrCmpLogicalW(Utf8ToWide(first.name).c_str(), Utf8ToWide(second.name).c_str());
	};

	std::ranges::stable_sort(files,
		[&](const RemoteFile &first, const RemoteFile &second)
		{
			if (first.isDirectory != second.isDirectory)
			{
				return first.isDirectory;
			}

			const auto &a = ascending ? first : second;
			const auto &b = ascending ? second : first;

			switch (column)
			{
			case FileColumn::Size:
				if (a.size != b.size)
				{
					return a.size < b.size;
				}
				break;

			case FileColumn::Modified:
				if (a.modified != b.modified)
				{
					return a.modified < b.modified;
				}
				break;

			case FileColumn::Permissions:
				if (a.permissions != b.permissions)
				{
					return a.permissions < b.permissions;
				}
				break;

			case FileColumn::Name:
				break;
			}

			return compareNames(a, b) < 0;
		});
}

}
