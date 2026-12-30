// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "Git/GitRepository.h"
#include <windows.h>
#include <string>
#include <vector>

namespace Git
{

struct ChangesStyle
{
	// All characters of this font should have the same width.
	std::wstring fontName = L"Consolas";

	// In twips (1/20 of a point).
	int fontSize = 180;
	int characterWidth = 99;

	COLORREF textColor = 0;
	COLORREF addedColor = 0;
	COLORREF deletedColor = 0;
	COLORREF sectionColor = 0;
	COLORREF lineNumberColor = 0;
};

// Shows changes the way Git does, with a fixed-width font. The number of a line in the old version of
// the file and its number in the new version are shown in front of it. The result is RTF, for use in a
// rich edit control.
std::string RenderChangesAsRtf(const std::vector<ChangedLine> &lines, const ChangesStyle &style);

// The same, but without line numbers, so that the text can be used elsewhere.
std::wstring GetChangesAsText(const std::vector<ChangedLine> &lines);

}
