// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstdint>
#include <string>
#include <vector>

class BrowserList;

namespace Plugins
{

// Exposes the selected items of the active tab through the selection.* Lua API.
class SelectionApi
{
public:
	struct Item
	{
		std::string name;
		std::string path;
		std::string extension;
		bool isFolder = false;
		uint64_t size = 0;

		std::string ToString() const;
	};

	explicit SelectionApi(BrowserList *browserList);

	// Returns the selected items of the active browser's active tab. Strings are UTF-8.
	std::vector<Item> GetAll();

private:
	BrowserList *const m_browserList;
};

}
