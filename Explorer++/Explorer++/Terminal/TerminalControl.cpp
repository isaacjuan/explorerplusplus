// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalControl.h"
#include "../../Helper/DpiCompatibility.h"
#include "../../Helper/ProcessHelper.h"
#include "../../Helper/WindowHelper.h"
#include <wil/resource.h>
#include <algorithm>
#include <array>
#include <filesystem>
#include <utility>

namespace
{

constexpr wchar_t CONTAINER_CLASS_NAME[] = L"Explorer++TerminalContainerClass";
constexpr int FONT_SIZE = 10;

// These match the declarations in HwndTerminal.hpp of Windows Terminal.
struct ControlSize
{
	int32_t width;
	int32_t height;
};

struct ControlTheme
{
	COLORREF background;
	COLORREF foreground;
	COLORREF selectionBackground;
	uint32_t cursorStyle;
	COLORREF colorTable[16];
};

constexpr uint32_t CURSOR_STYLE_BLINKING_BAR = 5;

// The "Campbell" color scheme of Windows Terminal.
constexpr ControlTheme DARK_THEME = { RGB(12, 12, 12), RGB(204, 204, 204), RGB(90, 90, 90),
	CURSOR_STYLE_BLINKING_BAR,
	{ RGB(12, 12, 12), RGB(197, 15, 31), RGB(19, 161, 14), RGB(193, 156, 0), RGB(0, 55, 218),
		RGB(136, 23, 152), RGB(58, 150, 221), RGB(204, 204, 204), RGB(118, 118, 118),
		RGB(231, 72, 86), RGB(22, 198, 12), RGB(249, 241, 165), RGB(59, 120, 255), RGB(180, 0, 158),
		RGB(97, 214, 214), RGB(242, 242, 242) } };

// Based on the "One Half Light" color scheme of Windows Terminal. White and yellow are darker, as
// PowerShell uses them for text.
constexpr ControlTheme LIGHT_THEME = { RGB(255, 255, 255), RGB(56, 58, 66), RGB(191, 206, 255),
	CURSOR_STYLE_BLINKING_BAR,
	{ RGB(56, 58, 66), RGB(228, 86, 73), RGB(64, 128, 63), RGB(153, 104, 1), RGB(1, 103, 173),
		RGB(166, 38, 164), RGB(9, 117, 143), RGB(90, 92, 100), RGB(110, 112, 122),
		RGB(196, 48, 43), RGB(40, 110, 45), RGB(140, 90, 0), RGB(20, 80, 200), RGB(140, 30, 140),
		RGB(0, 100, 120), RGB(56, 58, 66) } };

const wchar_t *GetFontName()
{
	static const bool cascadiaAvailable = []
	{
		LOGFONT font = {};
		font.lfCharSet = DEFAULT_CHARSET;
		wcscpy_s(font.lfFaceName, L"Cascadia Mono");
		bool found = false;
		auto hdc = wil::GetDC(nullptr);
		EnumFontFamiliesEx(hdc.get(), &font,
			[](const LOGFONT *, const TEXTMETRIC *, DWORD, LPARAM data)
			{
				*reinterpret_cast<bool *>(data) = true;
				return 0;
			},
			reinterpret_cast<LPARAM>(&found), 0);
		return found;
	}();
	return cascadiaAvailable ? L"Cascadia Mono" : L"Consolas";
}

bool IsKeyDown(int key)
{
	return GetKeyState(key) < 0;
}

std::wstring ReadClipboardText(HWND hwnd)
{
	if (!OpenClipboard(hwnd))
	{
		return {};
	}

	auto closeClipboard = wil::scope_exit([] { CloseClipboard(); });
	HANDLE data = GetClipboardData(CF_UNICODETEXT);

	if (!data)
	{
		return {};
	}

	wil::unique_hglobal_locked lockedData(data);
	auto *text = static_cast<const wchar_t *>(lockedData.get());
	return text ? std::wstring(text, wcsnlen(text, GlobalSize(data) / sizeof(wchar_t))) : L"";
}

void WriteClipboardText(HWND hwnd, const std::wstring &text)
{
	size_t size = (text.size() + 1) * sizeof(wchar_t);
	wil::unique_hglobal global(GlobalAlloc(GMEM_MOVEABLE, size));

	if (!global || !OpenClipboard(hwnd))
	{
		return;
	}

	auto closeClipboard = wil::scope_exit([] { CloseClipboard(); });

	{
		wil::unique_hglobal_locked lockedGlobal(global.get());
		memcpy(lockedGlobal.get(), text.c_str(), size);
	}

	EmptyClipboard();

	if (SetClipboardData(CF_UNICODETEXT, global.get()))
	{
		global.release();
	}
}

}

struct TerminalControl::Api
{
	HRESULT(__stdcall *create)(HWND parent, void **hwnd, void **terminal);
	void(__stdcall *destroy)(void *terminal);
	void(__stdcall *sendOutput)(void *terminal, const wchar_t *text);
	void(__stdcall *registerScrollCallback)(void *terminal, void(__stdcall *callback)(int, int, int));
	void(__stdcall *registerWriteCallback)(void *terminal, void(__stdcall *callback)(wchar_t *));
	HRESULT(__stdcall *resize)(void *terminal, int32_t width, int32_t height, ControlSize *size);
	void(__stdcall *scroll)(void *terminal, int top);
	const wchar_t *(__stdcall *getSelection)(void *terminal);
	bool(__stdcall *isSelectionActive)(void *terminal);
	void(__stdcall *setTheme)(void *terminal, ControlTheme theme, const wchar_t *fontName,
		int32_t fontSize, int dpi);
	void(__stdcall *sendKey)(void *terminal, WORD key, WORD scanCode, WORD flags, bool down);
	void(__stdcall *sendCharacter)(void *terminal, wchar_t character, WORD scanCode, WORD flags);
	void(__stdcall *setFocused)(void *terminal, bool focused);
};

const TerminalControl::Api *TerminalControl::GetApi()
{
	static const auto api = []() -> std::optional<Api>
	{
		auto path = std::filesystem::path(GetCurrentProcessPath())
						.replace_filename(L"Microsoft.Terminal.Control.dll");

		// The libraries it depends on are all part of Windows.
		HMODULE module =
			LoadLibraryEx(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);

		if (!module)
		{
			return std::nullopt;
		}

		Api functions = {};
		bool complete = true;
		auto load = [module, &complete](auto &function, const char *name)
		{
			function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
				GetProcAddress(module, name));
			complete = complete && function;
		};
		load(functions.create, "CreateTerminal");
		load(functions.destroy, "DestroyTerminal");
		load(functions.sendOutput, "TerminalSendOutput");
		load(functions.registerScrollCallback, "TerminalRegisterScrollCallback");
		load(functions.registerWriteCallback, "TerminalRegisterWriteCallback");
		load(functions.resize, "TerminalTriggerResize");
		load(functions.scroll, "TerminalUserScroll");
		load(functions.getSelection, "TerminalGetSelection");
		load(functions.isSelectionActive, "TerminalIsSelectionActive");
		load(functions.setTheme, "TerminalSetTheme");
		load(functions.sendKey, "TerminalSendKeyEvent");
		load(functions.sendCharacter, "TerminalSendCharEvent");
		load(functions.setFocused, "TerminalSetFocused");
		return complete ? std::make_optional(functions) : std::nullopt;
	}();
	return api ? &*api : nullptr;
}

template <int Slot>
void __stdcall TerminalControl::OnWriteStub(wchar_t *text)
{
	wil::unique_cotaskmem_string ownedText(text);

	if (auto *control = s_controls[Slot]; control && text)
	{
		control->m_callbacks.onInput(text);
	}
}

template <int Slot>
void __stdcall TerminalControl::OnScrollStub(int top, int height, int total)
{
	// The terminal is locked while this is called, so none of its functions can be used here.
	if (auto *control = s_controls[Slot])
	{
		control->m_scroll = { top, height, total };
		control->UpdateScrollBar();
	}
}

HWND TerminalControl::CreateContainer(HWND parent)
{
	static bool classRegistered = false;

	if (!classRegistered)
	{
		WNDCLASS windowClass = {};
		windowClass.lpfnWndProc = DefWindowProc;
		windowClass.hInstance = GetModuleHandle(nullptr);
		windowClass.hCursor = LoadCursor(nullptr, IDC_IBEAM);
		windowClass.lpszClassName = CONTAINER_CLASS_NAME;
		auto res = RegisterClass(&windowClass);
		CHECK(res);

		classRegistered = true;
	}

	HWND hwnd = CreateWindowEx(WS_EX_CONTROLPARENT, CONTAINER_CLASS_NAME, L"",
		WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr,
		GetModuleHandle(nullptr), nullptr);
	CHECK(hwnd);
	return hwnd;
}

std::unique_ptr<TerminalControl> TerminalControl::MaybeCreate(HWND parent, HWND scrollBar,
	const Callbacks &callbacks)
{
	const auto *api = GetApi();
	auto slot = std::ranges::find(s_controls, nullptr);

	if (!api || slot == std::end(s_controls))
	{
		return nullptr;
	}

	HWND container = CreateContainer(parent);
	void *terminalWindow = nullptr;
	void *terminal = nullptr;

	if (FAILED(api->create(container, &terminalWindow, &terminal)))
	{
		DestroyWindow(container);
		return nullptr;
	}

	return std::unique_ptr<TerminalControl>(
		new TerminalControl(container, static_cast<HWND>(terminalWindow), terminal, scrollBar,
			static_cast<int>(slot - std::begin(s_controls)), callbacks));
}

TerminalControl::TerminalControl(HWND container, HWND terminalWindow, void *terminal,
	HWND scrollBar, int slot, const Callbacks &callbacks) :
	m_container(container),
	m_terminalWindow(terminalWindow),
	m_terminal(terminal),
	m_scrollBar(scrollBar),
	m_slot(slot),
	m_callbacks(callbacks)
{
	s_controls[m_slot] = this;

	static constexpr auto writeStubs = []<int... Slots>(std::integer_sequence<int, Slots...>) {
		return std::array{ &TerminalControl::OnWriteStub<Slots>... };
	}(std::make_integer_sequence<int, MAX_CONTROLS>());
	static constexpr auto scrollStubs = []<int... Slots>(std::integer_sequence<int, Slots...>) {
		return std::array{ &TerminalControl::OnScrollStub<Slots>... };
	}(std::make_integer_sequence<int, MAX_CONTROLS>());
	GetApi()->registerWriteCallback(m_terminal, writeStubs[m_slot]);
	GetApi()->registerScrollCallback(m_terminal, scrollStubs[m_slot]);

	m_containerSubclass = std::make_unique<WindowSubclass>(m_container,
		std::bind_front(&TerminalControl::ContainerWndProc, this));
	m_terminalSubclass = std::make_unique<WindowSubclass>(m_terminalWindow,
		std::bind_front(&TerminalControl::TerminalWndProc, this));

	UpdateTheme();
}

TerminalControl::~TerminalControl()
{
	s_controls[m_slot] = nullptr;
	m_terminalSubclass.reset();
	m_containerSubclass.reset();
	GetApi()->destroy(m_terminal);
	DestroyWindow(m_container);
}

HWND TerminalControl::GetHWND() const
{
	return m_container;
}

bool TerminalControl::HasFocus() const
{
	return GetFocus() == m_terminalWindow;
}

void TerminalControl::Focus()
{
	SetFocus(m_terminalWindow);
}

void TerminalControl::SetBounds(const RECT &bounds)
{
	SetWindowPos(m_container, nullptr, bounds.left, bounds.top, GetRectWidth(&bounds),
		GetRectHeight(&bounds), SWP_NOZORDER | SWP_NOACTIVATE);
}

void TerminalControl::SetVisible(bool visible)
{
	ShowWindow(m_container, visible ? SW_SHOWNA : SW_HIDE);

	if (visible)
	{
		// The scroll bar is shared by all terminals.
		UpdateScrollBar();
	}
}

void TerminalControl::SetDarkMode(bool darkMode)
{
	if (darkMode != m_darkMode)
	{
		m_darkMode = darkMode;
		UpdateTheme();
	}
}

void TerminalControl::UpdateTheme()
{
	GetApi()->setTheme(m_terminal, m_darkMode ? DARK_THEME : LIGHT_THEME, GetFontName(), FONT_SIZE,
		static_cast<int>(DpiCompatibility::GetInstance().GetDpiForWindow(m_container)));
}

void TerminalControl::ShowOutput(const std::wstring &text)
{
	if (!text.empty())
	{
		GetApi()->sendOutput(m_terminal, text.c_str());
	}
}

LRESULT TerminalControl::ContainerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_SIZE:
	{
		int width = LOWORD(lParam);
		int height = HIWORD(lParam);
		ControlSize size = {};

		if (width > 0 && height > 0
			&& SUCCEEDED(GetApi()->resize(m_terminal, width, height, &size)))
		{
			m_callbacks.onResized({ static_cast<short>((std::min)(size.width, 1000)),
				static_cast<short>((std::min)(size.height, 1000)) });
		}
	}
		return 0;

	case WM_DPICHANGED_AFTERPARENT:
	{
		UpdateTheme();

		// The number of characters that fit has changed.
		RECT rect;
		GetClientRect(hwnd, &rect);
		SendMessage(hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(rect.right, rect.bottom));
	}
		return 0;

	case WM_ERASEBKGND:
		return 1;

	// This is sent by the terminal if the program that's running doesn't use the mouse itself.
	case WM_MOUSEWHEEL:
		OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
		return 0;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT TerminalControl::TerminalWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	auto scanCode = static_cast<WORD>(LOBYTE(HIWORD(lParam)));
	auto flags = static_cast<WORD>(HIWORD(lParam) & 0xff00);
	auto key = static_cast<WORD>(wParam);

	switch (msg)
	{
	case WM_GETDLGCODE:
		return DLGC_WANTALLKEYS;

	case WM_SETFOCUS:
		GetApi()->setFocused(m_terminal, true);
		break;

	case WM_KILLFOCUS:
		GetApi()->setFocused(m_terminal, false);
		break;

	case WM_MOUSEACTIVATE:
		SetFocus(hwnd);
		break;

	case WM_KEYDOWN:
	case WM_SYSKEYDOWN:
		m_ignoreCharacter = false;

		// Alt opens the menu and Alt+F4 closes the window.
		if (msg == WM_SYSKEYDOWN && (key == VK_MENU || (key == VK_F4 && IsKeyDown(VK_MENU))))
		{
			m_altCombinationUsed = key != VK_MENU;
			break;
		}

		m_altCombinationUsed = true;

		// The message for the character has already been posted. It can arrive while a shortcut is being
		// handled, as pasting can show a message box. PowerShell would then paste the text itself.
		m_ignoreCharacter = true;

		if (HandleShortcut(key))
		{
			return 0;
		}

		m_ignoreCharacter = false;

		if (key != VK_SHIFT && key != VK_CONTROL && key != VK_MENU && key != VK_LWIN
			&& key != VK_RWIN && key != VK_CAPITAL && key != VK_NUMLOCK)
		{
			if (!m_callbacks.onUserInput(key))
			{
				m_ignoreCharacter = true;
				return 0;
			}

			// Show the prompt again if the user has scrolled up.
			ScrollTo(m_scroll.total - m_scroll.height);
		}

		if (key != VK_PACKET)
		{
			GetApi()->sendKey(m_terminal, key, scanCode, flags, true);
		}
		return 0;

	case WM_KEYUP:
	case WM_SYSKEYUP:
		if (key == VK_MENU)
		{
			// Releasing Alt opens the menu, unless it was used together with another key.
			if (std::exchange(m_altCombinationUsed, false))
			{
				return 0;
			}
			break;
		}

		if (key != VK_PACKET)
		{
			GetApi()->sendKey(m_terminal, key, scanCode, flags, false);
		}
		return 0;

	case WM_CHAR:
		if (std::exchange(m_ignoreCharacter, false))
		{
			return 0;
		}

		if (scanCode == 0)
		{
			SendTextWithoutKey(static_cast<wchar_t>(wParam));
		}
		else
		{
			GetApi()->sendCharacter(m_terminal, static_cast<wchar_t>(wParam), scanCode, flags);
		}
		return 0;

	// Without this, Alt combined with a character would open a menu.
	case WM_SYSCHAR:
		if (wParam != VK_SPACE)
		{
			return 0;
		}
		break;

	case WM_RBUTTONDOWN:
		SetFocus(hwnd);

		if (GetApi()->isSelectionActive(m_terminal))
		{
			CopySelection();
		}
		else
		{
			Paste();
		}
		return 0;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

// Touch keyboards and programs that enter text (e.g. password managers) send characters that don't
// belong to a key. The control would make up a key for those, which can be one that doesn't exist and
// makes PowerShell crash. So these are sent as text.
void TerminalControl::SendTextWithoutKey(wchar_t character)
{
	if (IS_HIGH_SURROGATE(character))
	{
		m_highSurrogate = character;
		return;
	}

	std::wstring text;

	if (wchar_t highSurrogate = std::exchange(m_highSurrogate, L'\0'); IS_LOW_SURROGATE(character))
	{
		if (!highSurrogate)
		{
			return;
		}

		text += highSurrogate;
	}

	text += character;

	if (m_callbacks.onUserInput(0))
	{
		m_callbacks.onInput(text);
	}
}

bool TerminalControl::HandleShortcut(WPARAM key)
{
	bool control = IsKeyDown(VK_CONTROL) && !IsKeyDown(VK_MENU);
	bool shift = IsKeyDown(VK_SHIFT);

	// Without a selection, Ctrl+C stops the program that's running.
	if (control && (key == 'C' || key == VK_INSERT)
		&& (shift || GetApi()->isSelectionActive(m_terminal)))
	{
		CopySelection();
		return true;
	}

	if ((control && key == 'V') || (shift && !control && key == VK_INSERT))
	{
		Paste();
		return true;
	}

	if (control && shift && (key == VK_UP || key == VK_DOWN))
	{
		ScrollTo(m_scroll.top + (key == VK_UP ? -1 : 1));
		return true;
	}

	if (control && shift && (key == VK_PRIOR || key == VK_NEXT))
	{
		ScrollTo(m_scroll.top + (key == VK_PRIOR ? -m_scroll.height : m_scroll.height));
		return true;
	}

	return false;
}

void TerminalControl::CopySelection()
{
	if (!GetApi()->isSelectionActive(m_terminal))
	{
		return;
	}

	// This also clears the selection.
	wil::unique_cotaskmem_string text(const_cast<wchar_t *>(GetApi()->getSelection(m_terminal)));

	if (text)
	{
		WriteClipboardText(m_terminalWindow, text.get());
	}
}

void TerminalControl::Paste()
{
	auto clipboardText = ReadClipboardText(m_terminalWindow);
	std::wstring text;

	for (size_t i = 0; i < clipboardText.size(); i++)
	{
		wchar_t c = clipboardText[i];

		if (c == '\n')
		{
			if (i == 0 || clipboardText[i - 1] != '\r')
			{
				text += L'\r';
			}
		}
		// Other control characters could press keys the user can't see in the text.
		else if (c == '\r' || c == '\t' || (c >= 0x20 && (c < 0x7f || c > 0x9f)))
		{
			text += c;
		}
	}

	if (text.empty())
	{
		return;
	}

	if (text.find('\r') != std::wstring::npos)
	{
		auto preview = clipboardText.substr(0, 500);

		if (preview.size() < clipboardText.size())
		{
			preview += L"\u2026";
		}

		auto message = L"This text has more than one line, so commands in it may run right away. "
					   L"Paste it into the terminal?\n\n"
			+ preview;

		if (MessageBox(GetAncestor(m_container, GA_ROOT), message.c_str(), L"Terminal",
				MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)
			!= IDYES)
		{
			return;
		}
	}

	if (m_callbacks.onUserInput(0))
	{
		m_callbacks.onInput(text);
	}
}

void TerminalControl::ScrollTo(int top)
{
	int newTop = std::clamp(top, 0, (std::max)(0, m_scroll.total - m_scroll.height));

	if (newTop != m_scroll.top)
	{
		m_scroll.top = newTop;
		GetApi()->scroll(m_terminal, newTop);
		UpdateScrollBar();
	}
}

void TerminalControl::OnMouseWheel(int delta)
{
	UINT lines = 3;
	SystemParametersInfo(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);

	if (lines == WHEEL_PAGESCROLL)
	{
		lines = static_cast<UINT>((std::max)(m_scroll.height, 1));
	}

	// Some devices send many small movements.
	m_wheelDelta += delta * static_cast<int>(lines);
	int linesToScroll = m_wheelDelta / WHEEL_DELTA;
	m_wheelDelta %= WHEEL_DELTA;
	ScrollTo(m_scroll.top - linesToScroll);
}

void TerminalControl::OnScrollBarMoved(int request)
{
	SCROLLINFO info = {};
	info.cbSize = sizeof(info);
	info.fMask = SIF_ALL;
	GetScrollInfo(m_scrollBar, SB_CTL, &info);

	switch (request)
	{
	case SB_LINEUP:
		ScrollTo(m_scroll.top - 1);
		break;

	case SB_LINEDOWN:
		ScrollTo(m_scroll.top + 1);
		break;

	case SB_PAGEUP:
		ScrollTo(m_scroll.top - m_scroll.height);
		break;

	case SB_PAGEDOWN:
		ScrollTo(m_scroll.top + m_scroll.height);
		break;

	case SB_TOP:
		ScrollTo(0);
		break;

	case SB_BOTTOM:
		ScrollTo(m_scroll.total);
		break;

	case SB_THUMBTRACK:
	case SB_THUMBPOSITION:
		ScrollTo(info.nTrackPos);
		break;
	}
}

void TerminalControl::UpdateScrollBar()
{
	if (!WI_IsFlagSet(GetWindowLongPtr(m_container, GWL_STYLE), WS_VISIBLE))
	{
		return;
	}

	SCROLLINFO info = {};
	info.cbSize = sizeof(info);
	info.fMask = SIF_PAGE | SIF_POS | SIF_RANGE | SIF_DISABLENOSCROLL;
	info.nMax = (std::max)(m_scroll.total - 1, 0);
	info.nPage = static_cast<UINT>((std::max)(m_scroll.height, 0));
	info.nPos = m_scroll.top;
	SetScrollInfo(m_scrollBar, SB_CTL, &info, TRUE);
}
