// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

namespace LayoutDefaults
{

inline constexpr UINT DEFAULT_TREEVIEW_WIDTH = 208;
inline constexpr UINT DEFAULT_DISPLAY_WINDOW_WIDTH = 300;
inline constexpr UINT DEFAULT_DISPLAY_WINDOW_HEIGHT = 90;

// This is replaced with a height that's suitable for the display when the terminal is first shown.
inline constexpr UINT DEFAULT_TERMINAL_HEIGHT = 0;

// This is replaced in the same way.
inline constexpr UINT DEFAULT_GIT_PANEL_WIDTH = 0;

RECT GetDefaultMainWindowBounds();

}
