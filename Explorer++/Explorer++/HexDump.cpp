// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "HexDump.h"
#include <algorithm>
#include <format>

bool IsBinaryData(std::string_view data)
{
	// UTF-16 text has null bytes, but starts with a byte order mark.
	if (data.starts_with("\xff\xfe") || data.starts_with("\xfe\xff"))
	{
		return false;
	}

	// Besides the usual white space, a log may contain escape sequences that set colors.
	return std::ranges::any_of(data,
		[](char c)
		{
			auto byte = static_cast<unsigned char>(c);
			return byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r' && byte != '\f'
				&& byte != 0x1b;
		});
}

std::wstring FormatHexDump(std::string_view data, int bytesPerLine)
{
	std::wstring result;
	auto count = static_cast<size_t>((std::max)(bytesPerLine, 1));

	for (size_t offset = 0; offset < data.size(); offset += count)
	{
		auto line = data.substr(offset, count);
		result += std::format(L"{:04x}  ", offset);
		std::wstring characters;

		for (size_t i = 0; i < count; i++)
		{
			if (i >= line.size())
			{
				result += L"   ";
				continue;
			}

			auto byte = static_cast<unsigned char>(line[i]);
			result += std::format(L"{:02x} ", byte);
			characters += byte >= 0x20 && byte < 0x7f ? static_cast<wchar_t>(byte) : L'.';
		}

		result += L' ' + characters + L'\n';
	}

	return result;
}

int GetHexBytesPerLine(int charactersPerLine)
{
	// A line has 6 characters for the offset, 3 for each byte, 1 space and 1 for each character.
	for (int count : { 16, 8 })
	{
		if (charactersPerLine >= 7 + 4 * count)
		{
			return count;
		}
	}

	return 4;
}
