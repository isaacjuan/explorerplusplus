// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <map>
#include <string>

namespace Git
{

struct RepositoryStatus;

// The states of the items in a single folder, as text. An item without changes has no state.
class ItemStates
{
public:
	std::wstring GetState(const std::wstring &itemName) const;

	bool operator==(const ItemStates &) const = default;

private:
	struct CaseInsensitiveLess
	{
		bool operator()(const std::wstring &first, const std::wstring &second) const;
	};

	friend ItemStates GetItemStates(const RepositoryStatus &status, const std::wstring &folder);

	std::map<std::wstring, std::wstring, CaseInsensitiveLess> m_states;

	// Applies to all of the items that aren't listed above.
	std::wstring m_defaultState;
};

// The result is empty if the folder isn't in the repository.
ItemStates GetItemStates(const RepositoryStatus &status, const std::wstring &folder);

}
