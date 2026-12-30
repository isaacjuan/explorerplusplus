// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <windows.h>
#include <string>

struct MarkdownStyle
{
	std::wstring fontName;
	std::wstring codeFontName = L"Consolas";

	// In twips (1/20 of a point).
	int fontSize = 180;

	COLORREF textColor = 0;
	COLORREF linkColor = 0;

	// The width that's available, in twips. This is used for tables.
	int width = 6000;
};

// Converts Markdown (as used on GitHub) to RTF, so that it can be shown in a rich edit control. Images
// aren't loaded: their description is shown instead. HTML tags are left out.
std::string RenderMarkdownAsRtf(const std::string &markdown, const MarkdownStyle &style);
