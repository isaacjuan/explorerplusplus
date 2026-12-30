// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <wil/resource.h>
#include <string>

struct Config;

// This will be used to detect whether or not the display window font (Config::displayWindowFont)
// selected by the user is different from the current font.
bool operator==(const LOGFONT &first, const LOGFONT &second);

wil::unique_hfont CreateFontFromNameAndSize(const std::wstring &name, int size, HWND hwnd);

// Returns the main font that's selected in the options or, if there isn't one, the font Windows uses for
// messages.
wil::unique_hfont CreateMainFont(const Config *config, HWND hwnd);

// Returns the name of the font for text that has to be aligned (e.g. source code). That's the main font,
// if all of its characters have the same width.
std::wstring GetMonospaceFontName(const Config *config, const std::wstring &defaultName);

bool IsMonospaceFont(const std::wstring &name);

int GetFontHeight(HFONT font);
