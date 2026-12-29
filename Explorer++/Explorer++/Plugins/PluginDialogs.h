// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <windows.h>
#include <optional>
#include <string>
#include <vector>

namespace Plugins
{

// Shows a modal dialog with a single text field. Returns std::nullopt if the dialog was cancelled.
std::optional<std::wstring> ShowPromptDialog(HWND owner, const std::wstring &title,
	const std::wstring &label, const std::wstring &initialText);

// Shows a modal dialog with a list of items. Returns the zero-based index of the chosen item, or
// std::nullopt if the dialog was cancelled.
std::optional<int> ShowSelectDialog(HWND owner, const std::wstring &title,
	const std::wstring &label, const std::vector<std::wstring> &items);

// Shows a modal dialog with a list of items, each of which can be turned on or off. Returns the
// zero-based indexes of the items that are on, or std::nullopt if the dialog was cancelled.
std::optional<std::vector<int>> ShowMultiSelectDialog(HWND owner, const std::wstring &title,
	const std::wstring &label, const std::vector<std::wstring> &items, bool initiallySelected);

// Shows a modal dialog with read-only text that can be scrolled, selected and copied.
void ShowTextDialog(HWND owner, const std::wstring &title, const std::wstring &text);

}
