// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/SelectionApi.h"
#include "Browser.h"
#include "BrowserList.h"
#include "ShellBrowser/ShellBrowser.h"
#include "../Helper/Pidl.h"
#include "../Helper/ShellHelper.h"
#include "../Helper/StringHelper.h"
#include <filesystem>

std::string Plugins::SelectionApi::Item::ToString() const
{
	return name + " (" + path + ")";
}

Plugins::SelectionApi::SelectionApi(BrowserList *browserList) : m_browserList(browserList)
{
}

std::vector<Plugins::SelectionApi::Item> Plugins::SelectionApi::GetAll()
{
	std::vector<Item> items;

	if (!m_browserList)
	{
		return items;
	}

	auto *browser = m_browserList->GetLastActive();

	if (!browser)
	{
		return items;
	}

	auto *shellBrowser = browser->GetActiveShellBrowser();

	if (!shellBrowser)
	{
		return items;
	}

	for (const auto &pidl : shellBrowser->GetSelectedItemPidls())
	{
		std::wstring fullPath;

		if (FAILED(GetDisplayName(pidl.Raw(), SHGDN_FORPARSING, fullPath)))
		{
			continue;
		}

		std::wstring name;

		if (FAILED(GetDisplayName(pidl.Raw(), SHGDN_INFOLDER, name)) || name.empty())
		{
			name = std::filesystem::path(fullPath).filename().wstring();
		}

		Item item;
		item.name = WideToUtf8(name);
		item.path = WideToUtf8(fullPath);
		item.extension = WideToUtf8(std::filesystem::path(fullPath).extension().wstring());

		WIN32_FILE_ATTRIBUTE_DATA data = {};

		if (GetFileAttributesExW(fullPath.c_str(), GetFileExInfoStandard, &data))
		{
			item.isFolder = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
			item.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
		}

		items.push_back(std::move(item));
	}

	return items;
}
