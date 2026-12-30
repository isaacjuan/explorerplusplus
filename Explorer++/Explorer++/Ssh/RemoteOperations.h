// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "SshConnection.h"
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// Operations on the files of a server that may consist of many steps. They run on the thread of the
// connection and don't show anything.
namespace Ssh
{

struct OperationControl
{
	std::stop_token stopToken;

	// Called with the name of each item that's started.
	std::function<void(const std::string &name)> onItem;
};

struct OperationResult
{
	// Numbers of files and folders.
	size_t done = 0;

	// Items that existed and were kept, and links, which aren't followed.
	size_t skipped = 0;

	size_t failed = 0;
	std::optional<FileError> firstError;
	bool cancelled = false;
};

// Appends a name to a path of the server, without changing any byte of either.
std::string AppendRemoteName(const std::string &folder, const std::string &name);

// Whether a name typed by the user can be given to a file of a server.
bool IsValidRemoteName(const std::wstring &name);

// Returns a name like "New folder (2)" that no item has.
std::string GetNewFolderName(const std::vector<RemoteFile> &files);

// Deletes the items of a folder, including the content of folders. There's no way back.
OperationResult DeleteItems(RemoteFiles &files, const std::string &folder,
	const std::vector<RemoteFile> &items, const OperationControl &control);

// Whether downloading the items would replace something in the local folder.
bool HasLocalConflicts(const std::vector<RemoteFile> &items,
	const std::filesystem::path &localFolder);

OperationResult DownloadItems(RemoteFiles &files, const std::string &folder,
	const std::vector<RemoteFile> &items, const std::filesystem::path &localFolder, bool replace,
	const OperationControl &control);

// Whether uploading would replace something in the folder of the server.
bool HasRemoteConflicts(RemoteFiles &files, const std::vector<std::filesystem::path> &localItems,
	const std::string &folder);

OperationResult UploadItems(RemoteFiles &files,
	const std::vector<std::filesystem::path> &localItems, const std::string &folder, bool replace,
	const OperationControl &control);

// Marks a file as coming from the internet, so that Windows and programs treat it with care.
void MarkAsDownloaded(const std::filesystem::path &file);

}
