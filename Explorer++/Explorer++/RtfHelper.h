// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <windows.h>
#include <string>

// Returns text that can be used within an RTF document.
std::string EscapeForRtf(const std::wstring &text);

// Returns an entry of the color table of an RTF document.
std::string GetRtfColor(COLORREF color);
