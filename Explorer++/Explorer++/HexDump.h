// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <string>
#include <string_view>

// Whether the data is something that can't be read as text.
bool IsBinaryData(std::string_view data);

// One line for each group of bytes, with the offset, the bytes in hex and the characters that can be
// read.
std::wstring FormatHexDump(std::string_view data, int bytesPerLine);

// The largest group, out of 16, 8 and 4, whose lines fit in the given number of characters.
int GetHexBytesPerLine(int charactersPerLine);
