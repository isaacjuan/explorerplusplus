// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/FileScanner.h"
#include "../Helper/StringHelper.h"
#include <wil/resource.h>
#include <algorithm>
#include <deque>
#include <filesystem>
#include <format>

namespace
{

int64_t FileTimeToUnixSeconds(const FILETIME &fileTime)
{
	constexpr int64_t TICKS_PER_SECOND = 10'000'000;
	constexpr int64_t UNIX_EPOCH_OFFSET_SECONDS = 11'644'473'600;

	ULARGE_INTEGER ticks;
	ticks.LowPart = fileTime.dwLowDateTime;
	ticks.HighPart = fileTime.dwHighDateTime;
	return static_cast<int64_t>(ticks.QuadPart) / TICKS_PER_SECOND - UNIX_EPOCH_OFFSET_SECONDS;
}

bool IsExcluded(const std::wstring &name, const std::vector<std::wstring> &excludeFolders)
{
	return std::ranges::any_of(excludeFolders, [&name](const std::wstring &excluded)
		{ return CompareStringOrdinal(name.c_str(), -1, excluded.c_str(), -1, TRUE) == CSTR_EQUAL; });
}

}

Plugins::FileScanResult Plugins::ScanFolder(const std::wstring &path,
	const FileScanOptions &options)
{
	FileScanResult result;
	std::deque<std::wstring> pending = { path };
	bool isRoot = true;

	while (!pending.empty())
	{
		std::filesystem::path folder = std::move(pending.front());
		pending.pop_front();

		WIN32_FIND_DATAW data;
		wil::unique_hfind find(FindFirstFileExW((folder / L"*").c_str(), FindExInfoBasic, &data,
			FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH));

		if (!find)
		{
			DWORD error = GetLastError();

			// An empty drive root contains no entries at all, not even "." and "..".
			if (error != ERROR_FILE_NOT_FOUND)
			{
				if (isRoot)
				{
					result.error = std::format("Failed to list '{}' (error {})",
						WideToUtf8(folder.wstring()), error);
					return result;
				}

				result.unreadableFolders++;
			}

			isRoot = false;
			continue;
		}

		isRoot = false;

		do
		{
			std::wstring name = data.cFileName;

			if (name == L"." || name == L".."
				|| WI_IsAnyFlagSet(data.dwFileAttributes,
					FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))
			{
				continue;
			}

			bool isFolder = WI_IsFlagSet(data.dwFileAttributes, FILE_ATTRIBUTE_DIRECTORY);

			if (isFolder && IsExcluded(name, options.excludeFolders))
			{
				continue;
			}

			if (result.items.size() >= options.maxItems)
			{
				result.truncated = true;
				return result;
			}

			FileScanItem item;
			item.name = name;
			item.path = (folder / name).wstring();
			item.isFolder = isFolder;
			item.size = (static_cast<uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
			item.isOffline = WI_IsAnyFlagSet(data.dwFileAttributes,
				FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS);
			item.modified = FileTimeToUnixSeconds(data.ftLastWriteTime);

			if (isFolder && options.recursive
				&& WI_IsFlagClear(data.dwFileAttributes, FILE_ATTRIBUTE_REPARSE_POINT))
			{
				pending.push_back(item.path);
			}

			result.items.push_back(std::move(item));
		} while (FindNextFileW(find.get(), &data));
	}

	return result;
}
