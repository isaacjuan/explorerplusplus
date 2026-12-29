// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Plugins
{

struct FileScanOptions
{
	bool recursive = true;

	// The scan stops once this many items have been collected.
	size_t maxItems = 2000;

	// Names of folders that won't be listed or entered (case-insensitive).
	std::vector<std::wstring> excludeFolders;
};

struct FileScanItem
{
	std::wstring name;
	std::wstring path;
	bool isFolder = false;
	uint64_t size = 0;

	// Last write time, in seconds since the Unix epoch.
	int64_t modified = 0;

	// Set for cloud files (e.g. in OneDrive) whose content isn't stored on this machine. Reading
	// such a file would download it.
	bool isOffline = false;
};

struct FileScanResult
{
	std::vector<FileScanItem> items;

	// Set if the scan stopped early because maxItems was reached.
	bool truncated = false;

	// The number of subfolders that couldn't be read (e.g. because access was denied).
	size_t unreadableFolders = 0;

	// Non-empty if the root folder itself couldn't be read.
	std::string error;
};

// Lists the contents of a folder, breadth first. Hidden and system items are skipped and reparse
// points (junctions, symbolic links) are listed, but never followed. This blocks, so it shouldn't
// be called on the UI thread.
FileScanResult ScanFolder(const std::wstring &path, const FileScanOptions &options);

}
