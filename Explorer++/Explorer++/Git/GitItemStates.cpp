// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitItemStates.h"
#include "Git/GitRepository.h"
#include "Git/GitStatusText.h"

namespace Git
{

namespace
{

bool StartsWithIgnoringCase(const std::wstring &text, const std::wstring &prefix)
{
	return text.size() >= prefix.size()
		&& CompareStringOrdinal(text.c_str(), static_cast<int>(prefix.size()), prefix.c_str(),
			   static_cast<int>(prefix.size()), true)
		== CSTR_EQUAL;
}

}

bool ItemStates::CaseInsensitiveLess::operator()(const std::wstring &first,
	const std::wstring &second) const
{
	return CompareStringOrdinal(first.c_str(), static_cast<int>(first.size()), second.c_str(),
			   static_cast<int>(second.size()), true)
		== CSTR_LESS_THAN;
}

std::wstring ItemStates::GetState(const std::wstring &itemName) const
{
	auto itr = m_states.find(itemName);
	return itr != m_states.end() ? itr->second : m_defaultState;
}

ItemStates GetItemStates(const RepositoryStatus &status, const std::wstring &folder)
{
	auto folderPrefix = folder.ends_with(L'\\') ? folder : folder + L"\\";
	auto rootPrefix = status.root + L"\\";

	if (status.root.empty() || !StartsWithIgnoringCase(folderPrefix, rootPrefix))
	{
		return {};
	}

	// Empty if the folder is the root. Otherwise, this ends with a backslash.
	auto relativeFolder = folderPrefix.substr(rootPrefix.size());
	ItemStates states;

	for (const auto &file : status.files)
	{
		if (file.path.ends_with(L'\\') && StartsWithIgnoringCase(relativeFolder, file.path))
		{
			// Everything in this folder is untracked.
			states.m_defaultState = StatusText::GetState(file);
			continue;
		}

		if (!StartsWithIgnoringCase(file.path, relativeFolder))
		{
			continue;
		}

		auto path = file.path.substr(relativeFolder.size());
		auto separator = path.find(L'\\');
		auto name = path.substr(0, separator);
		bool isItem = separator == std::wstring::npos || separator == path.size() - 1;
		states.m_states[name] =
			isItem ? StatusText::GetState(file) : StatusText::GetFolderWithChangesState();
	}

	return states;
}

}
