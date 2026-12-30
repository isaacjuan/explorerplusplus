// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "../ViewBase.h"
#include "TerminalControl.h"
#include "TerminalShell.h"
#include <boost/signals2.hpp>
#include <wil/resource.h>
#include <memory>
#include <string>
#include <vector>

struct Config;
class ThemeManager;

class TerminalPanelViewDelegate
{
public:
	virtual ~TerminalPanelViewDelegate() = default;

	virtual void OnShellSelected(TerminalShell shell) = 0;
	virtual void OnCloseClicked() = 0;
	virtual void OnTerminalAreaChanged() = 0;
	virtual void OnOutputAvailable(TerminalShell shell) = 0;
	virtual void OnScrollBarMoved(int request) = 0;
};

// The panel at the bottom of the window: a list to choose the shell, a button to close the panel and,
// below that, the terminal.
class TerminalPanelView : public ViewBase
{
public:
	TerminalPanelView(HWND parent, const Config *config, const ThemeManager *themeManager);

	void SetDelegate(TerminalPanelViewDelegate *delegate);
	void SetResizeRequestedCallback(std::function<void(int height)> callback);

	void SelectShell(TerminalShell shell);

	// Adds the shell on a server to the list, or renames it.
	void SetRemoteShell(const std::wstring &name);

	// Shown when there's no terminal.
	void SetMessage(const std::wstring &message);

	RECT GetTerminalBounds() const;
	HWND GetScrollBar() const;

	// Results in a call to OnOutputAvailable. This can be called from any thread, even when the
	// window has already been closed.
	static void NotifyOutputAvailable(HWND panel, TerminalShell shell);
	void NotifyOutputAvailableLater(TerminalShell shell);

private:
	static constexpr wchar_t CLASS_NAME[] = L"Explorer++TerminalPanelClass";
	static constexpr UINT WM_APP_OUTPUT_AVAILABLE = WM_APP + 1;
	static constexpr UINT_PTR OUTPUT_TIMER_ID = 1;
	static constexpr int RESIZE_EDGE_SIZE = 5;
	static constexpr int HEADER_HEIGHT = 32;
	static constexpr WORD SHELL_LIST_ID = 1;
	static constexpr WORD CLOSE_BUTTON_ID = 2;

	static HWND CreatePanel(HWND parent);

	LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	void OnPaint();
	void OnMouseMove(int y);
	bool IsOnResizeEdge(int y) const;
	int Scale(int value) const;
	int GetHeaderHeight() const;
	void UpdateFont();
	void OnMainFontChanged();
	void UpdateLayout();

	const Config *const m_config;
	const ThemeManager *const m_themeManager;
	TerminalPanelViewDelegate *m_delegate = nullptr;
	std::function<void(int height)> m_resizeRequestedCallback;
	wil::unique_hfont m_font;
	std::wstring m_message;
	bool m_hasRemoteShell = false;
	HWND m_shellList;
	HWND m_closeButton;
	std::vector<boost::signals2::scoped_connection> m_connections;
	HWND m_scrollBar;
};
