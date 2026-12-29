// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

// Reads the state of Git repositories. Nothing here changes a repository, connects to a server or runs
// another program (e.g. a hook or filter that's set up in the repository). All of the functions can
// take a while, so they should be called on a background thread.
namespace Git
{

enum class ChangeType
{
	Modified,
	Added,
	Deleted,
	Untracked,
	TypeChanged,
	Conflicted
};

struct ChangedFile
{
	// Relative to the root of the repository, with backslashes. Ends with a backslash if it's a
	// folder, which is the case when everything in it is untracked.
	std::wstring path;

	ChangeType type = ChangeType::Modified;
	bool staged = false;
	bool unstaged = false;

	bool operator==(const ChangedFile &) const = default;
};

enum class ChangedLineType
{
	Unchanged,
	Added,
	Deleted,

	// The start of a part of the file that has changes (@@ ... @@).
	Section,

	// The name of a file, if there are several.
	File,

	// Information or an error, rather than a part of the file.
	Message
};

struct ChangedLine
{
	ChangedLineType type = ChangedLineType::Unchanged;
	std::wstring text;

	// The number of the line in the last commit and in the current file. 0 if it doesn't exist there.
	int oldNumber = 0;
	int newNumber = 0;

	bool operator==(const ChangedLine &) const = default;
};

struct RepositoryStatus
{
	// Doesn't end with a backslash.
	std::wstring root;

	// The folder with the data of the repository. This is usually, but not always, within the root.
	std::wstring dataFolder;

	// The first characters of the commit ID if no branch is checked out.
	std::wstring branch;

	// Only set if the branch has an upstream branch. This is as of the last fetch.
	std::optional<size_t> ahead;
	std::optional<size_t> behind;

	std::vector<ChangedFile> files;

	// False if looking for changes was skipped (see ReadStatus).
	bool filesChecked = false;

	// Set if the repository was found, but couldn't be read.
	std::wstring error;

	bool operator==(const RepositoryStatus &) const = default;
};

// Returns the status of the repository a folder is in, or std::nullopt if it isn't in one, or if the
// function was stopped.
//
// Looking for changes can mean that files have to be read. In a folder that's synchronized with the
// cloud, that can download them, and it's slow on a network drive. So, that's skipped in those
// locations, unless the root of the repository is in slowRootsToCheck.
std::optional<RepositoryStatus> ReadStatus(const std::wstring &folder,
	const std::set<std::wstring> &slowRootsToCheck, std::stop_token stopToken);

// Returns the differences between the last commit and the current state of a file or folder. The path
// is relative to the root. If something goes wrong, the error message is returned.
std::vector<ChangedLine> ReadChanges(const std::wstring &root, const std::wstring &path,
	std::stop_token stopToken);

// Whether files in this folder are in cloud storage or on a network drive.
bool IsSlowLocation(const std::wstring &folder);

}
