// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/UiApi.h"
#include "Browser.h"
#include "BrowserList.h"
#include "BrowserView.h"
#include "Plugins/PluginDialogs.h"
#include "../Helper/StringHelper.h"

namespace
{

// A plugin callback can run while the application is in the background, in which case there's no
// active window. A dialog without an owner would leave the main window usable, and the dialog could
// end up hidden behind it.
HWND GetDialogOwner()
{
	HWND owner = GetActiveWindow();

	if (!owner)
	{
		EnumThreadWindows(
			GetCurrentThreadId(),
			[](HWND hwnd, LPARAM lParam) -> BOOL
			{
				if (!IsWindowVisible(hwnd) || !IsWindowEnabled(hwnd))
				{
					return TRUE;
				}

				*reinterpret_cast<HWND *>(lParam) = hwnd;
				return FALSE;
			},
			reinterpret_cast<LPARAM>(&owner));
	}

	return owner;
}

std::vector<std::wstring> ReadItems(const sol::table &items)
{
	std::vector<std::wstring> result;

	for (size_t i = 1; i <= items.size(); i++)
	{
		result.push_back(Utf8ToWide(items.get<std::string>(i)));
	}

	return result;
}

}

Plugins::UiApi::UiApi(BrowserList *browserList) : m_browserList(browserList)
{
}

bool Plugins::UiApi::ShowInPanel(const std::string &title, const std::string &text)
{
	auto *browser = m_browserList->GetLastActive();
	return browser
		&& browser->GetView()->ShowMessageInPanel(Utf8ToWide(title), Utf8ToWide(text));
}

void Plugins::UiApi::MessageBox(const std::string &text, sol::optional<std::string> title)
{
	if (ShowInPanel(title.value_or("Explorer++"), text))
	{
		return;
	}

	std::wstring wideText = Utf8ToWide(text);
	std::wstring wideTitle = title ? Utf8ToWide(*title) : L"Explorer++";

	::MessageBoxW(GetDialogOwner(), wideText.c_str(), wideTitle.c_str(), MB_OK | MB_ICONINFORMATION);
}

void Plugins::UiApi::ShowText(const std::string &title, const std::string &text)
{
	if (ShowInPanel(title, text))
	{
		return;
	}

	ShowTextDialog(GetDialogOwner(), Utf8ToWide(title), Utf8ToWide(text));
}

void Plugins::UiApi::ShowProgress(const std::string &title, const std::string &text)
{
	ShowInPanel(title, text);
}

bool Plugins::UiApi::Confirm(const std::string &text, sol::optional<std::string> title)
{
	return ::MessageBoxW(GetDialogOwner(), Utf8ToWide(text).c_str(),
			   Utf8ToWide(title.value_or("Explorer++")).c_str(),
			   MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2)
		== IDYES;
}

sol::optional<std::string> Plugins::UiApi::Prompt(const std::string &title,
	const std::string &label, sol::optional<std::string> initialText)
{
	auto text = ShowPromptDialog(GetDialogOwner(), Utf8ToWide(title), Utf8ToWide(label),
		Utf8ToWide(initialText.value_or("")));

	if (!text)
	{
		return sol::nullopt;
	}

	return WideToUtf8(*text);
}

sol::optional<int> Plugins::UiApi::Select(const std::string &title, const std::string &label,
	sol::table items)
{
	auto index = ShowSelectDialog(GetDialogOwner(), Utf8ToWide(title), Utf8ToWide(label),
		ReadItems(items));

	if (!index)
	{
		return sol::nullopt;
	}

	return *index + 1;
}

sol::object Plugins::UiApi::SelectMany(sol::this_state state, const std::string &title,
	const std::string &label, sol::table items, sol::optional<bool> initiallySelected)
{
	auto indexes = ShowMultiSelectDialog(GetDialogOwner(), Utf8ToWide(title), Utf8ToWide(label),
		ReadItems(items), initiallySelected.value_or(false));

	if (!indexes)
	{
		return sol::make_object(state, sol::nil);
	}

	auto result = sol::state_view(state).create_table();

	for (int index : *indexes)
	{
		result.add(index + 1);
	}

	return result;
}
