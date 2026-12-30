// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "TerminalSession.h"
#include "../../Helper/WindowSubclass.h"
#include <boost/core/noncopyable.hpp>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

// Shows a terminal, using the control of Windows Terminal (Microsoft.Terminal.Control.dll). That's
// loaded when it's needed, so the application also works without it. This class can only be used from
// the UI thread.
class TerminalControl : private boost::noncopyable
{
public:
	struct Callbacks
	{
		// Text that should be sent to the shell. That's not only text that's typed: programs can ask
		// the terminal for information.
		std::function<void(std::wstring_view text)> onInput;

		// The user pressed a key or pasted text. If this returns false, the input is ignored.
		std::function<bool(WPARAM key)> onUserInput;
		std::function<void(TerminalSize size)> onResized;
	};

	struct ScrollState
	{
		int top = 0;
		int height = 0;
		int total = 0;
	};

	// Returns null if the control isn't available.
	static std::unique_ptr<TerminalControl> MaybeCreate(HWND parent, HWND scrollBar,
		const Callbacks &callbacks);
	~TerminalControl();

	// The window that contains the terminal.
	HWND GetHWND() const;
	bool HasFocus() const;
	void Focus();
	void SetBounds(const RECT &bounds);
	void SetVisible(bool visible);
	void SetDarkMode(bool darkMode);

	// The size is in points.
	void SetFont(const std::wstring &name, int size);

	void ShowOutput(const std::wstring &text);

	void OnScrollBarMoved(int request);
	void OnMouseWheel(int delta);

private:
	struct Api;

	static constexpr int MAX_CONTROLS = 64;

	TerminalControl(HWND container, HWND terminalWindow, void *terminal, HWND scrollBar, int slot,
		const Callbacks &callbacks);

	static const Api *GetApi();
	static HWND CreateContainer(HWND parent);

	// The control doesn't tell which terminal a callback is for. So there's a separate function for
	// each of them.
	template <int Slot>
	static void __stdcall OnWriteStub(wchar_t *text);
	template <int Slot>
	static void __stdcall OnScrollStub(int top, int height, int total);

	LRESULT ContainerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	LRESULT TerminalWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	void SendTextWithoutKey(wchar_t character);
	bool HandleShortcut(WPARAM key);
	void CopySelection();
	void Paste();
	void ScrollTo(int top);
	void UpdateScrollBar();
	void UpdateTheme();
	void UpdateSize();

	static inline TerminalControl *s_controls[MAX_CONTROLS] = {};

	const HWND m_container;
	const HWND m_terminalWindow;
	void *const m_terminal;
	const HWND m_scrollBar;
	const int m_slot;
	const Callbacks m_callbacks;
	bool m_darkMode = true;
	std::wstring m_fontName = L"Consolas";
	int m_fontSize = 10;
	bool m_ignoreCharacter = false;
	bool m_altCombinationUsed = false;
	wchar_t m_highSurrogate = 0;
	ScrollState m_scroll;
	int m_wheelDelta = 0;
	std::unique_ptr<WindowSubclass> m_containerSubclass;
	std::unique_ptr<WindowSubclass> m_terminalSubclass;
};
