// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>

// The address of a server, as typed by the user. An address never contains a password.
namespace Ssh
{

inline constexpr uint16_t DEFAULT_PORT = 22;

struct Url
{
	// Empty if the address doesn't name a user.
	std::wstring user;

	// In lower case, without the brackets around an IPv6 address.
	std::wstring host;

	uint16_t port = DEFAULT_PORT;

	// Empty for the home directory of the user.
	std::wstring path;

	bool operator==(const Url &) const = default;
};

enum class UrlError
{
	Empty,
	UnsupportedScheme,
	PasswordInAddress,
	InvalidUser,
	InvalidHost,
	InvalidPort,
	InvalidPath
};

// Accepts "ssh://user@host:port/path", "sftp://..." and the same without the scheme.
std::variant<Url, UrlError> ParseUrl(std::wstring_view text);

// Paths on the server use "/" and are case-sensitive.
std::wstring JoinRemotePath(std::wstring_view directory, std::wstring_view name);
std::wstring GetRemoteParentPath(std::wstring_view path);

}
