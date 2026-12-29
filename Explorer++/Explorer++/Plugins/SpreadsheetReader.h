// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <windows.h>
#include <cstddef>
#include <string>

namespace Plugins
{

// Reads the values in an Excel workbook (.xlsx or .xlsm). Each row is a line with its cells separated
// by tabs, and each sheet starts with a line that contains its name.
//
// The filter that comes with Office isn't used for this, as it returns numbers separately from text,
// so that it's not clear which number belongs to which label.
//
// Reading stops once text is longer than maxCharacters, in which case truncated is set.
HRESULT ReadWorkbook(const std::wstring &path, size_t maxCharacters, std::wstring &text,
	bool &truncated);

}
