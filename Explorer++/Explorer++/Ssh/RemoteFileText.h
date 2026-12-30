// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "SshConnection.h"
#include <string>
#include <vector>

// Decisions about the files of a server that don't need a window or a connection.
namespace Ssh
{

enum class FileColumn
{
	Name,
	Size,
	Modified,
	Permissions
};

// Returns the name under which a file of a server can be saved on this computer. The name from the
// server can't decide in which folder the file ends up.
std::wstring MakeSafeLocalName(const std::wstring &name);

// Whether opening a file of this type only shows its content. Anything else could run code.
bool IsSafeToOpen(const std::wstring &name);

// How a file of a server is shown in the preview. Only types that are shown without running a
// handler of another program are read as something other than text.
enum class PreviewKind
{
	Text,
	Markdown,
	Image
};

PreviewKind GetPreviewKind(const std::wstring &name);

// The name under which the copy for the preview is saved. The extension decides how Windows reads
// the file, so the name of the server isn't used.
std::wstring GetPreviewFileName(const std::wstring &name);

// E.g. "drwxr-xr-x".
std::wstring FormatPermissions(const RemoteFile &file);

// Folders come first.
void SortRemoteFiles(std::vector<RemoteFile> &files, FileColumn column, bool ascending);

}
