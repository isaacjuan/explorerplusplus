// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "SshUrl.h"
#include <filesystem>
#include <string>
#include <vector>

namespace Ssh
{

// Returns the address as "user@host", followed by the port and the path if needed. It never contains
// a password.
std::wstring FormatUrl(const Url &url);

// The servers the user has signed in to, so that they don't have to be typed again. Only the address
// and the user name are kept, never a password.
class ServerList
{
public:
	static constexpr size_t MAX_SERVERS = 20;

	explicit ServerList(const std::filesystem::path &file);

	// The server that was used last comes first. Lines that aren't a valid address with a user are
	// ignored.
	std::vector<std::wstring> Load() const;

	// Moves the server to the start of the list.
	bool Add(const Url &url);

private:
	const std::filesystem::path m_file;
};

}
