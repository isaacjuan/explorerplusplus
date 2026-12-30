// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "RemoteFilePanelView.h"
#include "../Config.h"
#include "../FontHelper.h"
#include "../ThemeManager.h"
#include "../Helper/DpiCompatibility.h"
#include "../Helper/StringHelper.h"
#include "../Helper/WindowHelper.h"
#include "../Helper/WindowSubclass.h"
#include <format>

namespace Ssh
{

namespace
{

constexpr int HEADER_HEIGHT = 30;
constexpr int STATUS_HEIGHT = 22;

std::wstring FormatSize(uint64_t size)
{
	wchar_t text[32] = {};
	StrFormatByteSizeW(static_cast<LONGLONG>(size), text, static_cast<UINT>(std::size(text)));
	return text;
}

std::wstring FormatTime(int64_t seconds)
{
	if (seconds <= 0)
	{
		return {};
	}

	// The time is converted from seconds since 1970 to intervals of 100 ns since 1601.
	ULARGE_INTEGER value;
	value.QuadPart = (static_cast<uint64_t>(seconds) + 11644473600ULL) * 10000000ULL;
	FILETIME fileTime = { value.LowPart, value.HighPart };
	SYSTEMTIME utc;
	SYSTEMTIME local;

	if (!FileTimeToSystemTime(&fileTime, &utc)
		|| !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local))
	{
		return {};
	}

	return std::format(L"{:04}-{:02}-{:02} {:02}:{:02}", local.wYear, local.wMonth, local.wDay,
		local.wHour, local.wMinute);
}

}

RemoteFilePanelView::RemoteFilePanelView(HWND parent, const Config *config,
	const ThemeManager *themeManager) :
	ViewBase(CreatePanel(parent), nullptr),
	m_config(config),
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
	m_upButton = create(WC_BUTTON, L"\u2191", BS_PUSHBUTTON, UP_BUTTON_ID);
	m_refreshButton = create(WC_BUTTON, L"\u21BB", BS_PUSHBUTTON, REFRESH_BUTTON_ID);
	m_path = create(WC_EDIT, L"", WS_BORDER | ES_AUTOHSCROLL, PATH_ID);
	m_closeButton = create(WC_BUTTON, L"\u2715", BS_PUSHBUTTON, CLOSE_BUTTON_ID);

	// The items are requested when they're drawn, as there can be thousands of them.
	m_list = create(WC_LISTVIEW, L"", LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS
			| LVS_SHAREIMAGELISTS | LVS_EDITLABELS,
		LIST_ID);
	ListView_SetExtendedListViewStyle(m_list,
		LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);

	// The icons are the ones of the file types on this computer. Nothing of the server is needed.
	if (SUCCEEDED(SHGetImageList(SHIL_SMALL, IID_PPV_ARGS(&m_images))))
	{
		ListView_SetImageList(m_list, reinterpret_cast<HIMAGELIST>(m_images.get()), LVSIL_SMALL);
	}

	const std::pair<const wchar_t *, int> columns[] = { { L"Name", 320 }, { L"Size", 100 },
		{ L"Modified", 150 }, { L"Permissions", 100 } };

	for (int i = 0; i < static_cast<int>(std::size(columns)); i++)
	{
		LVCOLUMN column = {};
		column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
		column.fmt = i == 1 ? LVCFMT_RIGHT : LVCFMT_LEFT;
		column.cx = Scale(columns[i].second);
		column.pszText = const_cast<wchar_t *>(columns[i].first);
		ListView_InsertColumn(m_list, i, &column);
	}

	AddSubclass(std::make_unique<WindowSubclass>(GetHWND(),
		std::bind_front(&RemoteFilePanelView::WndProc, this)));
	AddSubclass(std::make_unique<WindowSubclass>(m_path,
		std::bind_front(&RemoteFilePanelView::PathProc, this)));
	UpdateFont();
	m_connections.push_back(
		m_config->mainFont.addObserver(std::bind(&RemoteFilePanelView::OnMainFontChanged, this)));
}

void RemoteFilePanelView::OnMainFontChanged()
{
	UpdateFont();
	UpdateLayout();
}

HWND RemoteFilePanelView::CreatePanel(HWND parent)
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

void RemoteFilePanelView::SetDelegate(RemoteFilePanelViewDelegate *delegate)
{
	m_delegate = delegate;
}

void RemoteFilePanelView::SetVisibilityChangedCallback(std::function<void()> callback)
{
	m_visibilityChangedCallback = std::move(callback);
}

void RemoteFilePanelView::SetRequested(bool requested)
{
	if (requested == m_requested)
	{
		return;
	}

	m_requested = requested;

	if (m_visibilityChangedCallback)
	{
		m_visibilityChangedCallback();
	}
}

bool RemoteFilePanelView::IsRequested() const
{
	return m_requested;
}

void RemoteFilePanelView::SetPath(const std::wstring &path)
{
	SetWindowText(m_path, path.c_str());
}

void RemoteFilePanelView::SetFiles(const std::vector<RemoteFile> &files)
{
	m_files = files;
	ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
	ListView_SetItemCountEx(m_list, static_cast<int>(m_files.size()), 0);
	InvalidateRect(m_list, nullptr, TRUE);
}

void RemoteFilePanelView::SetStatus(const std::wstring &status)
{
	m_status = status;
	InvalidateRect(GetHWND(), nullptr, FALSE);
}

void RemoteFilePanelView::FocusList()
{
	SetFocus(m_list);
}

void RemoteFilePanelView::StartRename(int index)
{
	SetFocus(m_list);
	ListView_SetItemState(m_list, -1, 0, LVIS_SELECTED);
	ListView_SetItemState(m_list, index, LVIS_SELECTED | LVIS_FOCUSED,
		LVIS_SELECTED | LVIS_FOCUSED);
	ListView_EnsureVisible(m_list, index, FALSE);
	ListView_EditLabel(m_list, index);
}

std::vector<int> RemoteFilePanelView::GetSelectedItems() const
{
	std::vector<int> indices;

	for (int index = ListView_GetNextItem(m_list, -1, LVNI_SELECTED); index != -1;
		 index = ListView_GetNextItem(m_list, index, LVNI_SELECTED))
	{
		if (index < static_cast<int>(m_files.size()))
		{
			indices.push_back(index);
		}
	}

	return indices;
}

void RemoteFilePanelView::OnContextMenu(POINT point)
{
	auto selected = GetSelectedItems();

	// The menu was opened with the keyboard.
	if (point.x == -1 && point.y == -1)
	{
		RECT bounds = {};

		if (!selected.empty())
		{
			ListView_GetItemRect(m_list, selected[0], &bounds, LVIR_LABEL);
		}

		point = { bounds.left, bounds.bottom };
		ClientToScreen(m_list, &point);
	}

	wil::unique_hmenu menu(CreatePopupMenu());
	auto add = [&menu](WORD id, const wchar_t *text, bool enabled = true)
	{ AppendMenu(menu.get(), MF_STRING | (enabled ? MF_ENABLED : MF_GRAYED), id, text); };
	auto addSeparator = [&menu] { AppendMenu(menu.get(), MF_SEPARATOR, 0, nullptr); };
	bool transferring = m_delegate && m_delegate->IsTransferring();

	if (!selected.empty())
	{
		add(OPEN_COMMAND_ID, L"&Open", selected.size() == 1);
		add(DOWNLOAD_COMMAND_ID, L"&Download to\u2026", !transferring);
		addSeparator();
	}

	add(UPLOAD_FILES_COMMAND_ID, L"&Upload files\u2026", !transferring);
	add(UPLOAD_FOLDER_COMMAND_ID, L"Upload &folder\u2026", !transferring);
	add(NEW_FOLDER_COMMAND_ID, L"&New folder", !transferring);

	if (!selected.empty())
	{
		addSeparator();
		add(RENAME_COMMAND_ID, L"Rena&me\tF2", selected.size() == 1 && !transferring);
		add(DELETE_COMMAND_ID, L"De&lete\tDel", !transferring);
	}

	addSeparator();

	if (transferring)
	{
		add(CANCEL_COMMAND_ID, L"&Cancel transfer\tEsc");
	}

	add(REFRESH_BUTTON_ID, L"&Refresh\tF5");

	// The choice arrives as a WM_COMMAND message.
	TrackPopupMenu(menu.get(), TPM_LEFTALIGN | TPM_RIGHTBUTTON, point.x, point.y, 0, GetHWND(),
		nullptr);
}

bool RemoteFilePanelView::OnMenuCommand(WORD id)
{
	if (!m_delegate)
	{
		return false;
	}

	auto selected = GetSelectedItems();

	switch (id)
	{
	case OPEN_COMMAND_ID:
		if (selected.size() == 1)
		{
			m_delegate->OnItemActivated(selected[0]);
		}
		return true;

	case DOWNLOAD_COMMAND_ID:
		m_delegate->OnDownloadClicked(selected);
		return true;

	case UPLOAD_FILES_COMMAND_ID:
	case UPLOAD_FOLDER_COMMAND_ID:
		m_delegate->OnUploadClicked(id == UPLOAD_FOLDER_COMMAND_ID);
		return true;

	case NEW_FOLDER_COMMAND_ID:
		m_delegate->OnNewFolderClicked();
		return true;

	case RENAME_COMMAND_ID:
		if (selected.size() == 1)
		{
			StartRename(selected[0]);
		}
		return true;

	case DELETE_COMMAND_ID:
		m_delegate->OnDeleteClicked(selected);
		return true;

	case CANCEL_COMMAND_ID:
		m_delegate->OnCancelRequested();
		return true;

	case REFRESH_BUTTON_ID:
		m_delegate->OnRefreshClicked();
		return true;
	}

	return false;
}

void RemoteFilePanelView::NotifyResultsAvailable(HWND panel)
{
	PostMessage(panel, WM_APP_RESULTS_AVAILABLE, 0, 0);
}

LRESULT RemoteFilePanelView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_SIZE:
		UpdateLayout();
		break;

	case WM_TIMER:
		if (wParam == SELECTION_TIMER_ID)
		{
			KillTimer(hwnd, SELECTION_TIMER_ID);

			if (m_delegate)
			{
				m_delegate->OnSelectionChanged(GetSelectedItems());
			}

			return 0;
		}
		break;

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		OnPaint();
		return 0;

	case WM_APP_RESULTS_AVAILABLE:
		if (m_delegate)
		{
			m_delegate->OnResultsAvailable();
		}
		return 0;

	case WM_CONTEXTMENU:
		if (reinterpret_cast<HWND>(wParam) == m_list)
		{
			OnContextMenu({ GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) });
			return 0;
		}
		break;

	case WM_COMMAND:
		if (lParam == 0 && OnMenuCommand(LOWORD(wParam)))
		{
			return 0;
		}

		if (lParam != 0 && HIWORD(wParam) == BN_CLICKED && m_delegate)
		{
			switch (LOWORD(wParam))
			{
			case UP_BUTTON_ID:
				m_delegate->OnUpClicked();
				return 0;

			case REFRESH_BUTTON_ID:
				m_delegate->OnRefreshClicked();
				return 0;

			case CLOSE_BUTTON_ID:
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
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT RemoteFilePanelView::PathProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	if (msg == WM_KEYDOWN && wParam == VK_RETURN && m_delegate)
	{
		m_delegate->OnPathEntered(GetWindowString(m_path));
		return 0;
	}

	// This prevents the sound an edit control makes for these keys.
	if (msg == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE))
	{
		return 0;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

std::optional<LRESULT> RemoteFilePanelView::OnListNotification(NMHDR *header)
{
	auto isValid = [this](int index)
	{ return index >= 0 && index < static_cast<int>(m_files.size()); };

	switch (header->code)
	{
	case LVN_GETDISPINFO:
	{
		auto &item = reinterpret_cast<NMLVDISPINFO *>(header)->item;

		if (!isValid(item.iItem))
		{
			return 0;
		}

		const auto &file = m_files[item.iItem];

		if (WI_IsFlagSet(item.mask, LVIF_TEXT) && item.cchTextMax > 0)
		{
			auto text = GetText(file, static_cast<FileColumn>(item.iSubItem));
			StringCchCopy(item.pszText, item.cchTextMax, text.c_str());
		}

		if (WI_IsFlagSet(item.mask, LVIF_IMAGE))
		{
			item.iImage = GetIconIndex(file);
		}
		return 0;
	}

	case LVN_ITEMACTIVATE:
		if (int index = reinterpret_cast<NMITEMACTIVATE *>(header)->iItem;
			m_delegate && isValid(index))
		{
			m_delegate->OnItemActivated(index);
		}
		return 0;

	case LVN_ITEMCHANGED:
	case LVN_ODSTATECHANGED:
		SetTimer(GetHWND(), SELECTION_TIMER_ID, SELECTION_DELAY, nullptr);
		return 0;

	case LVN_BEGINLABELEDIT:
		// Returning TRUE prevents the edit.
		return m_delegate && !m_delegate->IsTransferring() ? FALSE : TRUE;

	case LVN_ENDLABELEDIT:
	{
		const auto &item = reinterpret_cast<NMLVDISPINFO *>(header)->item;

		if (m_delegate && item.pszText && isValid(item.iItem))
		{
			m_delegate->OnItemRenamed(item.iItem, item.pszText);
		}

		// The name is shown once the server has changed it.
		return FALSE;
	}

	case LVN_COLUMNCLICK:
		if (m_delegate)
		{
			m_delegate->OnColumnClicked(
				static_cast<FileColumn>(reinterpret_cast<NMLISTVIEW *>(header)->iSubItem));
		}
		return 0;

	case LVN_KEYDOWN:
		if (m_delegate)
		{
			switch (reinterpret_cast<NMLVKEYDOWN *>(header)->wVKey)
			{
			case VK_BACK:
				m_delegate->OnUpClicked();
				break;

			case VK_F2:
				OnMenuCommand(RENAME_COMMAND_ID);
				break;

			case VK_DELETE:
				OnMenuCommand(DELETE_COMMAND_ID);
				break;

			case VK_F5:
				m_delegate->OnRefreshClicked();
				break;

			case VK_ESCAPE:
				m_delegate->OnCancelRequested();
				break;
			}
		}
		return 0;
	}

	return std::nullopt;
}

std::wstring RemoteFilePanelView::GetText(const RemoteFile &file, FileColumn column) const
{
	switch (column)
	{
	case FileColumn::Name:
		return Utf8ToWide(file.name);

	case FileColumn::Size:
		return file.isDirectory ? L"" : FormatSize(file.size);

	case FileColumn::Modified:
		return FormatTime(file.modified);

	case FileColumn::Permissions:
		return FormatPermissions(file);
	}

	return {};
}

int RemoteFilePanelView::GetIconIndex(const RemoteFile &file) const
{
	// Only the extension is used to find the icon, so the name of the server doesn't matter.
	auto name = Utf8ToWide(file.name);
	auto dot = name.rfind('.');
	auto placeholder = L"file"
		+ (dot == std::wstring::npos ? std::wstring() : MakeSafeLocalName(name.substr(dot)));
	SHFILEINFO info = {};
	SHGetFileInfo(file.isDirectory ? L"folder" : placeholder.c_str(),
		file.isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL, &info, sizeof(info),
		SHGFI_SYSICONINDEX | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES);
	return info.iIcon;
}

void RemoteFilePanelView::OnPaint()
{
	PAINTSTRUCT ps;
	HDC hdc = BeginPaint(GetHWND(), &ps);
	const auto *colors = m_themeManager->GetCurrentColorProvider();

	RECT client;
	GetClientRect(GetHWND(), &client);
	FillRect(hdc, &client, colors->GetBackgroundBrush());

	RECT bounds = { client.left + Scale(6), client.bottom - Scale(STATUS_HEIGHT),
		client.right - Scale(6), client.bottom };
	auto selectFont = wil::SelectObject(hdc, m_font.get());
	SetBkMode(hdc, TRANSPARENT);
	SetTextColor(hdc, colors->GetTextColor());
	DrawText(hdc, m_status.c_str(), -1, &bounds,
		DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

	EndPaint(GetHWND(), &ps);
}

int RemoteFilePanelView::Scale(int value) const
{
	return DpiCompatibility::GetInstance().ScaleValue(GetHWND(), value);
}

void RemoteFilePanelView::UpdateFont()
{
	auto font = CreateMainFont(m_config, GetHWND());

	for (HWND hwnd : { m_upButton, m_refreshButton, m_closeButton, m_path, m_list })
	{
		SetWindowFont(hwnd, font.get(), TRUE);
	}

	m_font = std::move(font);
}

void RemoteFilePanelView::UpdateLayout()
{
	RECT client;
	GetClientRect(GetHWND(), &client);

	int margin = Scale(2);
	int height = Scale(HEADER_HEIGHT) - 2 * margin;
	int button = Scale(28);
	int width = client.right;

	auto place = [](HWND hwnd, int x, int y, int cx, int cy)
	{ SetWindowPos(hwnd, nullptr, x, y, (std::max)(cx, 0), (std::max)(cy, 0), SWP_NOZORDER | SWP_NOACTIVATE); };

	place(m_upButton, margin, margin, button, height);
	place(m_refreshButton, 2 * margin + button, margin, button, height);
	place(m_path, 3 * margin + 2 * button, margin, width - 3 * button - 5 * margin, height);
	place(m_closeButton, width - margin - button, margin, button, height);
	place(m_list, 0, Scale(HEADER_HEIGHT), width,
		client.bottom - Scale(HEADER_HEIGHT) - Scale(STATUS_HEIGHT));
	InvalidateRect(GetHWND(), nullptr, FALSE);
}

}
