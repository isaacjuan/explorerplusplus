// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <string>

namespace Git
{

struct ChangedFile;
struct RepositoryStatus;

// The texts shown in the Git panel and column.
namespace StatusText
{

// For example, "main  ↑2 ↓1  -  3 changes".
std::wstring GetSummary(const RepositoryStatus &status);

// For example, "Modified, staged".
std::wstring GetState(const ChangedFile &file);

// The state of a folder that has changes somewhere in it.
std::wstring GetFolderWithChangesState();

// Shown instead of the list if there's nothing to list. Otherwise empty.
std::wstring GetMessage(const RepositoryStatus &status);

}

}
