// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/PluginDialogs.h"
#include <windowsx.h>
#include <algorithm>

// The dialog templates are built in memory, rather than being defined in Explorer++.rc, so that the
// dialogs also work with translation DLLs that were built before these dialogs existed. The text
// shown is always supplied by the plugin.
namespace
{

constexpr WORD ID_LABEL = 1000;
constexpr WORD ID_INPUT = 1001;
constexpr WORD ID_TOGGLE_ALL = 1002;
constexpr WORD ID_COPY_ALL = 1003;

constexpr WORD CLASS_BUTTON = 0x0080;
constexpr WORD CLASS_EDIT = 0x0081;
constexpr WORD CLASS_STATIC = 0x0082;
constexpr WORD CLASS_LISTBOX = 0x0083;

class DialogTemplateBuilder
{
public:
	DialogTemplateBuilder(short width, short height)
	{
		DLGTEMPLATE header = {};
		header.style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | DS_FIXEDSYS | WS_POPUP | WS_CAPTION
			| WS_SYSMENU;
		header.cx = width;
		header.cy = height;
		Append(&header, sizeof(header));

		// No menu, the default window class and an empty title (which is set in WM_INITDIALOG).
		m_data.insert(m_data.end(), { 0, 0, 0 });

		m_data.push_back(8);
		constexpr wchar_t font[] = L"MS Shell Dlg";
		Append(font, sizeof(font));
	}

	void AddControl(WORD classAtom, WORD id, DWORD style, DWORD extendedStyle, short x, short y,
		short width, short height, const std::wstring &text = L"")
	{
		// Each item needs to be aligned on a DWORD boundary.
		if (m_data.size() % 2 != 0)
		{
			m_data.push_back(0);
		}

		DLGITEMTEMPLATE item = {};
		item.style = style | WS_CHILD | WS_VISIBLE;
		item.dwExtendedStyle = extendedStyle;
		item.x = x;
		item.y = y;
		item.cx = width;
		item.cy = height;
		item.id = id;
		Append(&item, sizeof(item));

		m_data.insert(m_data.end(), { 0xFFFF, classAtom });
		Append(text.c_str(), (text.size() + 1) * sizeof(wchar_t));

		// No creation data.
		m_data.push_back(0);

		reinterpret_cast<DLGTEMPLATE *>(m_data.data())->cdit++;
	}

	void AddOkCancel(short dialogWidth, short y)
	{
		AddControl(CLASS_BUTTON, IDOK, BS_DEFPUSHBUTTON | WS_TABSTOP, 0, dialogWidth - 111, y, 50,
			14, L"OK");
		AddControl(CLASS_BUTTON, IDCANCEL, BS_PUSHBUTTON | WS_TABSTOP, 0, dialogWidth - 57, y, 50,
			14, L"Cancel");
	}

	const DLGTEMPLATE *Get() const
	{
		return reinterpret_cast<const DLGTEMPLATE *>(m_data.data());
	}

private:
	void Append(const void *data, size_t size)
	{
		auto *words = static_cast<const WORD *>(data);
		m_data.insert(m_data.end(), words, words + size / sizeof(WORD));
	}

	std::vector<WORD> m_data;
};

struct PromptState
{
	const std::wstring &title;
	const std::wstring &label;
	std::wstring text;
};

struct TextState
{
	const std::wstring &title;
	std::wstring text;
};

struct SelectState
{
	const std::wstring &title;
	const std::wstring &label;
	const std::vector<std::wstring> &items;
	bool multiple = false;
	bool initiallySelected = false;
	std::vector<int> selectedIndexes;
};

INT_PTR CALLBACK PromptDialogProc(HWND dialog, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_INITDIALOG:
	{
		auto *state = reinterpret_cast<PromptState *>(lParam);
		SetWindowLongPtr(dialog, DWLP_USER, lParam);
		SetWindowTextW(dialog, state->title.c_str());
		SetDlgItemTextW(dialog, ID_LABEL, state->label.c_str());

		HWND edit = GetDlgItem(dialog, ID_INPUT);
		SetWindowTextW(edit, state->text.c_str());
		Edit_SetSel(edit, 0, -1);
		SetFocus(edit);

		// The focus has been set explicitly.
		return FALSE;
	}

	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case IDOK:
		{
			auto *state = reinterpret_cast<PromptState *>(GetWindowLongPtr(dialog, DWLP_USER));
			HWND edit = GetDlgItem(dialog, ID_INPUT);
			state->text.resize(GetWindowTextLengthW(edit) + 1);
			state->text.resize(GetWindowTextW(edit, state->text.data(),
				static_cast<int>(state->text.size())));
			EndDialog(dialog, IDOK);
			return TRUE;
		}

		case IDCANCEL:
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		break;
	}

	return FALSE;
}

INT_PTR CALLBACK TextDialogProc(HWND dialog, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_INITDIALOG:
	{
		auto *state = reinterpret_cast<TextState *>(lParam);
		SetWindowTextW(dialog, state->title.c_str());
		SetDlgItemTextW(dialog, ID_INPUT, state->text.c_str());

		// By default, all of the text would be selected.
		SetFocus(GetDlgItem(dialog, IDCANCEL));
		return FALSE;
	}

	case WM_COMMAND:
		switch (LOWORD(wParam))
		{
		case ID_COPY_ALL:
		{
			HWND edit = GetDlgItem(dialog, ID_INPUT);
			Edit_SetSel(edit, 0, -1);
			SendMessageW(edit, WM_COPY, 0, 0);
			return TRUE;
		}

		case IDOK:
		case IDCANCEL:
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		break;
	}

	return FALSE;
}

// An edit control only starts a new line at \r\n.
std::wstring NormalizeLineEndings(const std::wstring &text)
{
	std::wstring result;

	for (size_t i = 0; i < text.size(); i++)
	{
		if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n')
		{
			continue;
		}

		if (text[i] == L'\r' || text[i] == L'\n')
		{
			result += L"\r\n";
		}
		else
		{
			result += text[i];
		}
	}

	return result;
}

void PopulateList(HWND list, const std::vector<std::wstring> &items)
{
	HDC dc = GetDC(list);
	auto previousFont = SelectObject(dc, GetWindowFont(list));
	int maxWidth = 0;

	for (const auto &item : items)
	{
		ListBox_AddString(list, item.c_str());

		SIZE size;

		if (GetTextExtentPoint32W(dc, item.c_str(), static_cast<int>(item.size()), &size))
		{
			maxWidth = (std::max)(maxWidth, static_cast<int>(size.cx));
		}
	}

	SelectObject(dc, previousFont);
	ReleaseDC(list, dc);

	// Without this, long items would be cut off, with no way to scroll them into view.
	ListBox_SetHorizontalExtent(list, maxWidth + 10);
}

INT_PTR CALLBACK SelectDialogProc(HWND dialog, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_INITDIALOG:
	{
		auto *state = reinterpret_cast<SelectState *>(lParam);
		SetWindowLongPtr(dialog, DWLP_USER, lParam);
		SetWindowTextW(dialog, state->title.c_str());
		SetDlgItemTextW(dialog, ID_LABEL, state->label.c_str());

		HWND list = GetDlgItem(dialog, ID_INPUT);
		PopulateList(list, state->items);

		if (!state->multiple)
		{
			ListBox_SetCurSel(list, 0);
		}
		else if (state->initiallySelected)
		{
			ListBox_SetSel(list, TRUE, -1);
		}

		SetFocus(list);

		// The focus has been set explicitly.
		return FALSE;
	}

	case WM_COMMAND:
	{
		auto *state = reinterpret_cast<SelectState *>(GetWindowLongPtr(dialog, DWLP_USER));

		// When multiple items can be selected, a double-click simply turns an item on and off again.
		if (LOWORD(wParam) == IDOK
			|| (LOWORD(wParam) == ID_INPUT && HIWORD(wParam) == LBN_DBLCLK && !state->multiple))
		{
			HWND list = GetDlgItem(dialog, ID_INPUT);

			for (int i = 0; i < ListBox_GetCount(list); i++)
			{
				if (ListBox_GetSel(list, i) > 0)
				{
					state->selectedIndexes.push_back(i);
				}
			}

			EndDialog(dialog, IDOK);
			return TRUE;
		}

		if (LOWORD(wParam) == ID_TOGGLE_ALL)
		{
			HWND list = GetDlgItem(dialog, ID_INPUT);
			ListBox_SetSel(list, ListBox_GetSelCount(list) < ListBox_GetCount(list), -1);
			return TRUE;
		}

		if (LOWORD(wParam) == IDCANCEL)
		{
			EndDialog(dialog, IDCANCEL);
			return TRUE;
		}
		break;
	}
	}

	return FALSE;
}

bool ShowListDialog(HWND owner, SelectState &state)
{
	constexpr short width = 420;
	DialogTemplateBuilder builder(width, 240);
	builder.AddControl(CLASS_STATIC, ID_LABEL, SS_NOPREFIX, 0, 7, 7, width - 14, 18);
	builder.AddControl(CLASS_LISTBOX, ID_INPUT,
		LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_HSCROLL | WS_TABSTOP
			| (state.multiple ? LBS_MULTIPLESEL : 0),
		WS_EX_CLIENTEDGE, 7, 27, width - 14, 185);

	if (state.multiple)
	{
		builder.AddControl(CLASS_BUTTON, ID_TOGGLE_ALL, BS_PUSHBUTTON | WS_TABSTOP, 0, 7, 219, 60, 14,
			L"All / none");
	}

	builder.AddOkCancel(width, 219);

	return DialogBoxIndirectParamW(GetModuleHandle(nullptr), builder.Get(), owner, SelectDialogProc,
			   reinterpret_cast<LPARAM>(&state))
		== IDOK;
}

}

std::optional<std::wstring> Plugins::ShowPromptDialog(HWND owner, const std::wstring &title,
	const std::wstring &label, const std::wstring &initialText)
{
	constexpr short width = 280;
	DialogTemplateBuilder builder(width, 78);
	builder.AddControl(CLASS_STATIC, ID_LABEL, SS_NOPREFIX, 0, 7, 7, width - 14, 26);
	builder.AddControl(CLASS_EDIT, ID_INPUT, ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 7, 35,
		width - 14, 14);
	builder.AddOkCancel(width, 57);

	PromptState state{ title, label, initialText };
	auto result = DialogBoxIndirectParamW(GetModuleHandle(nullptr), builder.Get(), owner,
		PromptDialogProc, reinterpret_cast<LPARAM>(&state));

	return result == IDOK ? std::make_optional(state.text) : std::nullopt;
}

std::optional<int> Plugins::ShowSelectDialog(HWND owner, const std::wstring &title,
	const std::wstring &label, const std::vector<std::wstring> &items)
{
	SelectState state{ title, label, items };

	if (!ShowListDialog(owner, state) || state.selectedIndexes.empty())
	{
		return std::nullopt;
	}

	return state.selectedIndexes[0];
}

std::optional<std::vector<int>> Plugins::ShowMultiSelectDialog(HWND owner,
	const std::wstring &title, const std::wstring &label, const std::vector<std::wstring> &items,
	bool initiallySelected)
{
	SelectState state{ title, label, items, true, initiallySelected };

	if (!ShowListDialog(owner, state))
	{
		return std::nullopt;
	}

	return state.selectedIndexes;
}

void Plugins::ShowTextDialog(HWND owner, const std::wstring &title, const std::wstring &text)
{
	constexpr short width = 420;
	DialogTemplateBuilder builder(width, 260);
	builder.AddControl(CLASS_EDIT, ID_INPUT,
		ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE, 7, 7,
		width - 14, 225);
	builder.AddControl(CLASS_BUTTON, ID_COPY_ALL, BS_PUSHBUTTON | WS_TABSTOP, 0, 7, 239, 60, 14,
		L"Copy all");
	builder.AddControl(CLASS_BUTTON, IDCANCEL, BS_DEFPUSHBUTTON | WS_TABSTOP, 0, width - 57, 239, 50,
		14, L"Close");

	TextState state{ title, NormalizeLineEndings(text) };
	DialogBoxIndirectParamW(GetModuleHandle(nullptr), builder.Get(), owner, TextDialogProc,
		reinterpret_cast<LPARAM>(&state));
}
