// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitStatusText.h"
#include "Git/GitRepository.h"
#include <format>

namespace
{

const wchar_t *GetChangeName(Git::ChangeType type)
{
	switch (type)
	{
	case Git::ChangeType::Added:
		return L"New";
	case Git::ChangeType::Deleted:
		return L"Deleted";
	case Git::ChangeType::Untracked:
		return L"Untracked";
	case Git::ChangeType::TypeChanged:
		return L"Type changed";
	case Git::ChangeType::Conflicted:
		return L"Conflict";
	default:
		return L"Modified";
	}
}

}

namespace Git::StatusText
{

std::wstring GetSummary(const RepositoryStatus &status)
{
	std::wstring summary = status.branch;

	if (status.ahead.value_or(0) > 0)
	{
		summary += std::format(L"  \u2191{}", *status.ahead);
	}

	if (status.behind.value_or(0) > 0)
	{
		summary += std::format(L"  \u2193{}", *status.behind);
	}

	if (status.filesChecked && !status.files.empty())
	{
		summary += std::format(L"  -  {} {}", status.files.size(),
			status.files.size() == 1 ? L"change" : L"changes");
	}

	return summary;
}

std::wstring GetState(const ChangedFile &file)
{
	std::wstring state = GetChangeName(file.type);

	if (file.staged && file.type != ChangeType::Conflicted)
	{
		state += file.unstaged ? L", partly staged" : L", staged";
	}

	return state;
}

std::wstring GetFolderWithChangesState()
{
	return L"Has changes";
}

std::wstring GetMessage(const RepositoryStatus &status)
{
	if (!status.error.empty())
	{
		return status.error;
	}

	if (!status.filesChecked)
	{
		return L"This repository is in cloud storage or on a network drive. Looking for changes can "
			   L"take long and download files, so it's only done when you click the refresh button.";
	}

	return status.files.empty() ? L"No changes." : L"";
}

}
