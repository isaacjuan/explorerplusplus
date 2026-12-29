// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitPanelView.h"
#include "Git/GitStatusText.h"
#include "../ThemeManager.h"
#include "../../Helper/DpiCompatibility.h"
#include "../../Helper/WindowHelper.h"
#include "../../Helper/WindowSubclass.h"
#include <windowsx.h>
#include <algorithm>

GitPanelView::GitPanelView(HWND parent, const ThemeManager *themeManager) :
	ViewBase(CreatePanel(parent), nullptr),
	m_themeManager(themeManager)
{
	auto create = [this](const wchar_t *className, const wchar_t *text, DWORD style, WORD id)
	{
		HWND hwnd = CreateWindow(className, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0,
			0, 0, GetHWND(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)),
			GetModuleHandle(nullptr), nullptr);
		CHECK(hwnd);
		return hwnd;
	};
	m_refreshButton = create(WC_BUTTON, L"\u21BB", BS_PUSHBUTTON, REFRESH_BUTTON_ID);
	m_closeButton = create(WC_BUTTON, L"\u2715", BS_PUSHBUTTON, CLOSE_BUTTON_ID);

	// The items are requested when they're drawn, as there can be thousands of them.
	m_list = create(WC_LISTVIEW, L"",
		LVS_REPORT | LVS_OWNERDATA | LVS_NOCOLUMNHEADER | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
		LIST_ID);
	ListView_SetExtendedListViewStyle(m_list,
		LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);

	LVCOLUMN column = {};
	ListView_InsertColumn(m_list, 0, &column);
	ListView_InsertColumn(m_list, 1, &column);

	AddSubclass(std::make_unique<WindowSubclass>(GetHWND(),
		std::bind_front(&GitPanelView::WndProc, this)));
	UpdateFont();
}

HWND GitPanelView::CreatePanel(HWND parent)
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

void GitPanelView::SetDelegate(GitPanelViewDelegate *delegate)
{
	m_delegate = delegate;
}

void GitPanelView::SetWidthRequestedCallback(std::function<void(int width)> callback)
{
	m_widthRequestedCallback = std::move(callback);
}

void GitPanelView::SetHeightRequestedCallback(std::function<void(int height)> callback)
{
	m_heightRequestedCallback = std::move(callback);
}

void GitPanelView::SetAvailabilityChangedCallback(std::function<void()> callback)
{
	m_availabilityChangedCallback = std::move(callback);
}

void GitPanelView::SetAvailable(bool available)
{
	if (available == m_available)
	{
		return;
	}

	m_available = available;

	if (m_availabilityChangedCallback)
	{
		m_availabilityChangedCallback();
	}
}

bool GitPanelView::IsAvailable() const
{
	return m_available;
}

void GitPanelView::SetSummary(const std::wstring &summary)
{
	m_summary = summary;
	InvalidateRect(GetHWND(), nullptr, FALSE);
}

void GitPanelView::SetFiles(const std::vector<Git::ChangedFile> &files, const std::wstring &message)
{
	const auto *selectedFile = GetFile(ListView_GetNextItem(m_list, -1, LVNI_SELECTED));
	std::wstring selectedPath = selectedFile ? selectedFile->path : L"";

	m_files = files;
	m_message = message;

	// The user didn't select anything here, so the delegate shouldn't be notified.
	m_updatingFiles = true;
	ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	ListView_SetItemCountEx(m_list, static_cast<int>(m_files.size()), LVSICF_NOSCROLL);

	auto itr = std::ranges::find(m_files, selectedPath, &Git::ChangedFile::path);

	if (itr != m_files.end())
	{
		ListView_SetItemState(m_list, static_cast<int>(itr - m_files.begin()),
			LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	}

	m_updatingFiles = false;
	UpdateLayout();
	InvalidateRect(m_list, nullptr, TRUE);
}

void GitPanelView::NotifyRepositoryFilesChanged(HWND panel)
{
	PostMessage(panel, WM_APP_FILES_CHANGED, 0, 0);
}

void GitPanelView::StartRefreshTimer(UINT delay)
{
	SetTimer(GetHWND(), REFRESH_TIMER_ID, delay, nullptr);
}

void GitPanelView::StopRefreshTimer()
{
	KillTimer(GetHWND(), REFRESH_TIMER_ID);
}

LRESULT GitPanelView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_SIZE:
		UpdateLayout();
		break;

	case WM_DPICHANGED_AFTERPARENT:
		UpdateFont();
		UpdateLayout();
		break;

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		OnPaint();
		return 0;

	case WM_COMMAND:
		if (lParam != 0 && HIWORD(wParam) == BN_CLICKED && m_delegate)
		{
			if (LOWORD(wParam) == REFRESH_BUTTON_ID)
			{
				m_delegate->OnRefreshClicked();
				return 0;
			}

			if (LOWORD(wParam) == CLOSE_BUTTON_ID)
			{
				m_delegate->OnCloseClicked();
				return 0;
			}
		}
		break;

	case WM_NOTIFY:
		if (auto *header = reinterpret_cast<NMHDR *>(lParam); header->hwndFrom == m_list)
		{
			if (auto result = OnListNotification(header))
			{
				return *result;
			}
		}
		break;

	case WM_APP_FILES_CHANGED:
		if (m_delegate)
		{
			m_delegate->OnRepositoryFilesChanged();
		}
		return 0;

	case WM_TIMER:
		if (wParam == REFRESH_TIMER_ID)
		{
			StopRefreshTimer();

			if (m_delegate)
			{
				m_delegate->OnRefreshTimer();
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

			if (auto edge = GetResizeEdge(point))
			{
				SetCursor(LoadCursor(nullptr,
					*edge == ResizeEdge::Top ? IDC_SIZENS : IDC_SIZEWE));
				return TRUE;
			}
		}
		break;

	case WM_LBUTTONDOWN:
		m_resizing = GetResizeEdge({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });

		if (m_resizing)
		{
			SetCapture(hwnd);
		}
		break;

	case WM_MOUSEMOVE:
		OnMouseMove({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
		break;

	case WM_LBUTTONUP:
		if (m_resizing)
		{
			ReleaseCapture();
		}
		break;

	case WM_CAPTURECHANGED:
		m_resizing.reset();
		break;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

std::optional<LRESULT> GitPanelView::OnListNotification(NMHDR *header)
{
	switch (header->code)
	{
	case LVN_GETDISPINFO:
	{
		auto &item = reinterpret_cast<NMLVDISPINFO *>(header)->item;
		const auto *file = GetFile(item.iItem);

		if (file && WI_IsFlagSet(item.mask, LVIF_TEXT) && item.cchTextMax > 0)
		{
			auto text = item.iSubItem == 0 ? Git::StatusText::GetState(*file) : file->path;
			StringCchCopy(item.pszText, item.cchTextMax, text.c_str());
		}
		return 0;
	}

	case LVN_ITEMCHANGED:
	{
		const auto *change = reinterpret_cast<NMLISTVIEW *>(header);
		const auto *file = GetFile(change->iItem);

		if (!m_updatingFiles && m_delegate && file && WI_IsFlagSet(change->uNewState, LVIS_SELECTED)
			&& WI_IsFlagClear(change->uOldState, LVIS_SELECTED))
		{
			m_delegate->OnFileSelected(*file);
		}
		return 0;
	}

	case LVN_ITEMACTIVATE:
		if (const auto *file = GetFile(reinterpret_cast<NMITEMACTIVATE *>(header)->iItem);
			m_delegate && file)
		{
			// The list can be updated while the file is being shown.
			auto activatedFile = *file;
			m_delegate->OnFileActivated(activatedFile);
		}
		return 0;

	case NM_SETFOCUS:
		if (m_delegate)
		{
			m_delegate->OnListFocused();
		}
		return 0;
	}

	return std::nullopt;
}

const Git::ChangedFile *GitPanelView::GetFile(int index) const
{
	return index >= 0 && index < static_cast<int>(m_files.size()) ? &m_files[index] : nullptr;
}

std::optional<GitPanelView::ResizeEdge> GitPanelView::GetResizeEdge(const POINT &point) const
{
	int edgeSize = Scale(RESIZE_EDGE_SIZE);

	if (point.y >= 0 && point.y < edgeSize)
	{
		return ResizeEdge::Top;
	}

	if (point.x >= 0 && point.x < edgeSize)
	{
		return ResizeEdge::Left;
	}

	return std::nullopt;
}

void GitPanelView::OnMouseMove(const POINT &point)
{
	RECT rect;
	GetClientRect(GetHWND(), &rect);

	if (m_resizing == ResizeEdge::Top && m_heightRequestedCallback && point.y != 0)
	{
		m_heightRequestedCallback(rect.bottom - point.y);
	}
	else if (m_resizing == ResizeEdge::Left && m_widthRequestedCallback && point.x != 0)
	{
		m_widthRequestedCallback(rect.right - point.x);
	}
}

int GitPanelView::Scale(int value) const
{
	return DpiCompatibility::GetInstance().ScaleValue(GetHWND(), value);
}

void GitPanelView::UpdateFont()
{
	NONCLIENTMETRICS metrics = {};
	metrics.cbSize = sizeof(metrics);
	auto &dpiCompatibility = DpiCompatibility::GetInstance();
	dpiCompatibility.SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics,
		0, dpiCompatibility.GetDpiForWindow(GetHWND()));

	wil::unique_hfont font(CreateFontIndirect(&metrics.lfMessageFont));

	for (HWND control : { m_refreshButton, m_closeButton, m_list })
	{
		SetWindowFont(control, font.get(), TRUE);
	}

	m_font = std::move(font);
}

RECT GitPanelView::GetListBounds() const
{
	RECT rect;
	GetClientRect(GetHWND(), &rect);
	rect.top = (std::min)(rect.bottom, rect.top + Scale(RESIZE_EDGE_SIZE + HEADER_HEIGHT));
	rect.left = (std::min)(rect.right, rect.left + Scale(RESIZE_EDGE_SIZE + 3));
	return rect;
}

void GitPanelView::UpdateLayout()
{
	RECT client;
	GetClientRect(GetHWND(), &client);

	int buttonSize = Scale(24);
	int buttonTop = Scale(RESIZE_EDGE_SIZE) + (Scale(HEADER_HEIGHT) - buttonSize) / 2 - Scale(2);
	int closeLeft = client.right - Scale(6) - buttonSize;

	SetWindowPos(m_closeButton, nullptr, closeLeft, buttonTop, buttonSize, buttonSize,
		SWP_NOZORDER | SWP_NOACTIVATE);
	SetWindowPos(m_refreshButton, nullptr, closeLeft - Scale(4) - buttonSize, buttonTop, buttonSize,
		buttonSize, SWP_NOZORDER | SWP_NOACTIVATE);

	RECT bounds = GetListBounds();
	SetWindowPos(m_list, nullptr, bounds.left, bounds.top, GetRectWidth(&bounds),
		GetRectHeight(&bounds), SWP_NOZORDER | SWP_NOACTIVATE);
	ShowWindow(m_list, m_files.empty() ? SW_HIDE : SW_SHOW);

	RECT listClient;
	GetClientRect(m_list, &listClient);
	int stateWidth = Scale(140);
	ListView_SetColumnWidth(m_list, 0, stateWidth);
	ListView_SetColumnWidth(m_list, 1,
		(std::max)(Scale(120), static_cast<int>(listClient.right) - stateWidth));

	InvalidateRect(GetHWND(), nullptr, FALSE);
}

void GitPanelView::OnPaint()
{
	PAINTSTRUCT ps;
	HDC hdc = BeginPaint(GetHWND(), &ps);
	const auto *colors = m_themeManager->GetCurrentColorProvider();

	RECT client;
	GetClientRect(GetHWND(), &client);
	FillRect(hdc, &client, colors->GetBackgroundBrush());

	RECT topEdge = { client.left, client.top, client.right, client.top + 1 };
	FillRect(hdc, &topEdge, colors->GetBorderBrush());
	RECT leftEdge = { client.left, client.top, client.left + 1, client.bottom };
	FillRect(hdc, &leftEdge, colors->GetBorderBrush());

	auto selectFont = wil::SelectObject(hdc, m_font.get());
	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, colors->GetTextColor());

	RECT listBounds = GetListBounds();
	RECT header = { listBounds.left + Scale(4), Scale(RESIZE_EDGE_SIZE), client.right - Scale(66),
		listBounds.top - Scale(4) };
	DrawText(hdc, m_summary.c_str(), -1, &header,
		DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

	if (m_files.empty())
	{
		InflateRect(&listBounds, -Scale(4), -Scale(4));
		DrawText(hdc, m_message.c_str(), -1, &listBounds, DT_WORDBREAK | DT_NOPREFIX);
	}

	EndPaint(GetHWND(), &ps);
}
