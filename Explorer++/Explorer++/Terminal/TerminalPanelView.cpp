// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalPanelView.h"
#include "../Config.h"
#include "../FontHelper.h"
#include "../ThemeManager.h"
#include "../../Helper/DpiCompatibility.h"
#include "../../Helper/WindowHelper.h"
#include "../../Helper/WindowSubclass.h"
#include <windowsx.h>
#include <algorithm>

namespace
{

struct ShellListItem
{
	TerminalShell shell;
	const wchar_t *name;
};

constexpr ShellListItem SHELL_ITEMS[] = {
	{ TerminalShell::PowerShell, L"PowerShell" },
	{ TerminalShell::PowerShellAdministrator, L"PowerShell (administrator)" },
	{ TerminalShell::CommandPrompt, L"Command Prompt" },
};

}

TerminalPanelView::TerminalPanelView(HWND parent, const Config *config,
	const ThemeManager *themeManager) :
	ViewBase(CreatePanel(parent), nullptr),
	m_config(config),
	m_themeManager(themeManager)
{
	auto create = [this](const wchar_t *className, const wchar_t *text, DWORD style, WORD id)
	{
		HWND hwnd = CreateWindow(className, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0,
			GetHWND(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
			GetModuleHandle(nullptr), nullptr);
		CHECK(hwnd);
		return hwnd;
	};
	m_shellList = create(WC_COMBOBOX, L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
		SHELL_LIST_ID);
	m_closeButton = create(WC_BUTTON, L"\u2715", WS_TABSTOP | BS_PUSHBUTTON, CLOSE_BUTTON_ID);
	m_scrollBar = create(WC_SCROLLBAR, L"", SBS_VERT, 0);

	for (const auto &item : SHELL_ITEMS)
	{
		ComboBox_AddString(m_shellList, item.name);
	}

	AddSubclass(std::make_unique<WindowSubclass>(GetHWND(),
		std::bind_front(&TerminalPanelView::WndProc, this)));
	UpdateFont();
	m_connections.push_back(
		m_config->mainFont.addObserver(std::bind(&TerminalPanelView::OnMainFontChanged, this)));
}

HWND TerminalPanelView::CreatePanel(HWND parent)
{
	static bool classRegistered = false;

	if (!classRegistered)
	{
		WNDCLASS windowClass = {};
		windowClass.lpfnWndProc = DefWindowProc;
		windowClass.hInstance = GetModuleHandle(nullptr);
		windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
		windowClass.lpszClassName = CLASS_NAME;
		auto res = RegisterClass(&windowClass);
		CHECK(res);

		classRegistered = true;
	}

	HWND hwnd = CreateWindowEx(WS_EX_CONTROLPARENT, CLASS_NAME, L"",
		WS_CHILD | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr,
		GetModuleHandle(nullptr), nullptr);
	CHECK(hwnd);
	return hwnd;
}

void TerminalPanelView::SetDelegate(TerminalPanelViewDelegate *delegate)
{
	m_delegate = delegate;
}

void TerminalPanelView::SetResizeRequestedCallback(std::function<void(int height)> callback)
{
	m_resizeRequestedCallback = std::move(callback);
}

void TerminalPanelView::SetRemoteShell(const std::wstring &name)
{
	// The shell on a server follows the local shells.
	int index = static_cast<int>(std::size(SHELL_ITEMS));

	if (m_hasRemoteShell)
	{
		ComboBox_DeleteString(m_shellList, index);
	}

	ComboBox_AddString(m_shellList, name.c_str());
	m_hasRemoteShell = true;
}

void TerminalPanelView::SelectShell(TerminalShell shell)
{
	if (shell == TerminalShell::Ssh)
	{
		ComboBox_SetCurSel(m_shellList, static_cast<int>(std::size(SHELL_ITEMS)));
		return;
	}

	auto item = std::ranges::find(SHELL_ITEMS, shell, &ShellListItem::shell);
	ComboBox_SetCurSel(m_shellList, static_cast<int>(item - std::begin(SHELL_ITEMS)));
}

void TerminalPanelView::SetMessage(const std::wstring &message)
{
	m_message = message;
	InvalidateRect(GetHWND(), nullptr, FALSE);
}

int TerminalPanelView::GetHeaderHeight() const
{
	// The height of the list depends on the font.
	RECT listRect;
	GetWindowRect(m_shellList, &listRect);
	return (std::max)(Scale(HEADER_HEIGHT), GetRectHeight(&listRect) + Scale(6));
}

RECT TerminalPanelView::GetTerminalBounds() const
{
	RECT rect;
	GetClientRect(GetHWND(), &rect);
	rect.top += Scale(RESIZE_EDGE_SIZE) + GetHeaderHeight();
	rect.left += Scale(6);
	rect.right -= DpiCompatibility::GetInstance().GetSystemMetricsForDpi(SM_CXVSCROLL,
		DpiCompatibility::GetInstance().GetDpiForWindow(GetHWND()));
	rect.bottom = (std::max)(rect.top, rect.bottom);
	rect.right = (std::max)(rect.left, rect.right);
	return rect;
}

HWND TerminalPanelView::GetScrollBar() const
{
	return m_scrollBar;
}

void TerminalPanelView::NotifyOutputAvailable(HWND panel, TerminalShell shell)
{
	PostMessage(panel, WM_APP_OUTPUT_AVAILABLE, static_cast<WPARAM>(shell), 0);
}

void TerminalPanelView::NotifyOutputAvailableLater(TerminalShell shell)
{
	// Timer messages have the lowest priority, so key presses are still handled while a program
	// writes a lot of text.
	SetTimer(GetHWND(), OUTPUT_TIMER_ID + static_cast<UINT_PTR>(shell), USER_TIMER_MINIMUM,
		nullptr);
}

LRESULT TerminalPanelView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_SIZE:
		UpdateLayout();
		break;

	case WM_DPICHANGED_AFTERPARENT:
		OnMainFontChanged();
		break;

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		OnPaint();
		return 0;

	case WM_COMMAND:
		if (lParam == 0 || !m_delegate)
		{
			break;
		}

		if (LOWORD(wParam) == SHELL_LIST_ID && HIWORD(wParam) == CBN_SELENDOK)
		{
			int index = ComboBox_GetCurSel(m_shellList);

			if (index >= 0 && index < static_cast<int>(std::size(SHELL_ITEMS)))
			{
				m_delegate->OnShellSelected(SHELL_ITEMS[index].shell);
			}
			else if (index == static_cast<int>(std::size(SHELL_ITEMS)) && m_hasRemoteShell)
			{
				m_delegate->OnShellSelected(TerminalShell::Ssh);
			}
			return 0;
		}

		if (LOWORD(wParam) == CLOSE_BUTTON_ID && HIWORD(wParam) == BN_CLICKED)
		{
			m_delegate->OnCloseClicked();
			return 0;
		}
		break;

	case WM_VSCROLL:
		if (reinterpret_cast<HWND>(lParam) == m_scrollBar && m_delegate)
		{
			m_delegate->OnScrollBarMoved(LOWORD(wParam));
			return 0;
		}
		break;

	case WM_APP_OUTPUT_AVAILABLE:
		if (m_delegate)
		{
			m_delegate->OnOutputAvailable(static_cast<TerminalShell>(wParam));
		}
		return 0;

	case WM_TIMER:
		if (wParam >= OUTPUT_TIMER_ID && wParam <= OUTPUT_TIMER_ID + static_cast<UINT_PTR>(TerminalShell::Ssh))
		{
			KillTimer(hwnd, wParam);

			if (m_delegate)
			{
				m_delegate->OnOutputAvailable(static_cast<TerminalShell>(wParam - OUTPUT_TIMER_ID));
			}
			return 0;
		}
		break;

	case WM_SETCURSOR:
		if (reinterpret_cast<HWND>(wParam) == hwnd)
		{
			POINT point;
			GetCursorPos(&point);
			ScreenToClient(hwnd, &point);

			if (!IsOnResizeEdge(point.y))
			{
				break;
			}

			SetCursor(LoadCursor(nullptr, IDC_SIZENS));
			return TRUE;
		}
		break;

	case WM_LBUTTONDOWN:
		if (IsOnResizeEdge(GET_Y_LPARAM(lParam)))
		{
			SetCapture(hwnd);
		}
		break;

	case WM_MOUSEMOVE:
		if (GetCapture() == hwnd)
		{
			OnMouseMove(GET_Y_LPARAM(lParam));
		}
		break;

	case WM_LBUTTONUP:
		if (GetCapture() == hwnd)
		{
			ReleaseCapture();
		}
		break;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool TerminalPanelView::IsOnResizeEdge(int y) const
{
	return y >= 0 && y < Scale(RESIZE_EDGE_SIZE);
}

void TerminalPanelView::OnMouseMove(int y)
{
	RECT rect;
	GetClientRect(GetHWND(), &rect);

	if (m_resizeRequestedCallback && y != 0)
	{
		m_resizeRequestedCallback(rect.bottom - y);
	}
}

int TerminalPanelView::Scale(int value) const
{
	return DpiCompatibility::GetInstance().ScaleValue(GetHWND(), value);
}

void TerminalPanelView::OnMainFontChanged()
{
	UpdateFont();
	UpdateLayout();
}

void TerminalPanelView::UpdateFont()
{
	auto font = CreateMainFont(m_config, GetHWND());
	SetWindowFont(m_shellList, font.get(), TRUE);
	SetWindowFont(m_closeButton, font.get(), TRUE);
	m_font = std::move(font);
}

void TerminalPanelView::UpdateLayout()
{
	RECT client;
	GetClientRect(GetHWND(), &client);

	RECT listRect;
	GetWindowRect(m_shellList, &listRect);
	int listHeight = GetRectHeight(&listRect);
	int headerTop = Scale(RESIZE_EDGE_SIZE);
	int headerHeight = GetHeaderHeight();
	int margin = Scale(6);
	int buttonSize = Scale(24);

	SetWindowPos(m_shellList, nullptr, margin, headerTop + (headerHeight - listHeight) / 2 - Scale(2),
		(std::max)(Scale(220), GetFontHeight(m_font.get()) * 12), Scale(200), SWP_NOZORDER | SWP_NOACTIVATE);
	SetWindowPos(m_closeButton, nullptr, client.right - margin - buttonSize,
		headerTop + (headerHeight - buttonSize) / 2 - Scale(2), buttonSize, buttonSize,
		SWP_NOZORDER | SWP_NOACTIVATE);

	RECT bounds = GetTerminalBounds();
	SetWindowPos(m_scrollBar, nullptr, bounds.right, bounds.top, client.right - bounds.right,
		GetRectHeight(&bounds), SWP_NOZORDER | SWP_NOACTIVATE);

	if (m_delegate)
	{
		m_delegate->OnTerminalAreaChanged();
	}

	InvalidateRect(GetHWND(), nullptr, FALSE);
}

void TerminalPanelView::OnPaint()
{
	PAINTSTRUCT ps;
	HDC hdc = BeginPaint(GetHWND(), &ps);
	const auto *colors = m_themeManager->GetCurrentColorProvider();

	RECT client;
	GetClientRect(GetHWND(), &client);
	FillRect(hdc, &client, colors->GetBackgroundBrush());

	RECT edge = { client.left, client.top, client.right, client.top + 1 };
	FillRect(hdc, &edge, colors->GetBorderBrush());

	if (!m_message.empty())
	{
		RECT bounds = GetTerminalBounds();
		auto selectFont = wil::SelectObject(hdc, m_font.get());
		SetBkMode(hdc, TRANSPARENT);
		SetTextColor(hdc, colors->GetTextColor());
		DrawText(hdc, m_message.c_str(), -1, &bounds, DT_WORDBREAK | DT_NOPREFIX);
	}

	EndPaint(GetHWND(), &ps);
}
