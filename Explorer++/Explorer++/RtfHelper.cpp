// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "RtfHelper.h"
#include <format>

std::string EscapeForRtf(const std::wstring &text)
{
	std::string escaped;

	for (wchar_t c : text)
	{
		if (c == L'\\' || c == L'{' || c == L'}')
		{
			escaped += '\\';
			escaped += static_cast<char>(c);
		}
		else if (c == L'\t')
		{
			escaped += "\\tab ";
		}
		else if (c == L'\n')
		{
			escaped += "\\line ";
		}
		else if (c >= 0x20 && c < 0x80)
		{
			escaped += static_cast<char>(c);
		}
		else if (c >= 0x80)
		{
			escaped += std::format("\\u{}?", static_cast<short>(c));
		}
	}

	return escaped;
}

std::string GetRtfColor(COLORREF color)
{
	return std::format("\\red{}\\green{}\\blue{};", GetRValue(color), GetGValue(color),
		GetBValue(color));
}
