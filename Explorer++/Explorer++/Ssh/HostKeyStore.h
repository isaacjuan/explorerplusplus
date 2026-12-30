// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Ssh
{

// The public key a server identifies itself with.
struct HostKey
{
	// E.g. "ssh-ed25519".
	std::string type;

	// The key in base64, as written in known_hosts.
	std::string data;
};

enum class HostKeyStatus
{
	Trusted,

	// Nothing is known about the server. The user has to confirm the key.
	Unknown,

	// Another key is known for the server. The connection has to be refused.
	Changed,

	Revoked,

	// A file with known servers exists, but can't be read. The connection has to be refused.
	Unavailable
};

std::string EncodeBase64(const void *data, size_t size);

// Returns nothing if the text isn't valid base64.
std::optional<std::vector<uint8_t>> DecodeBase64(std::string_view text);

// The known servers, in the format of OpenSSH. Keys the user confirms are added to the file of the
// application; the file of OpenSSH is only read.
class HostKeyStore
{
public:
	HostKeyStore(const std::filesystem::path &ownFile, const std::filesystem::path &openSshFile);

	// The host is expected in lower case (see Url).
	HostKeyStatus Check(const std::string &host, uint16_t port, const HostKey &key) const;

	// The types of the keys that are known for the server. These have to be asked for first, as a
	// key of another type is treated as a changed key.
	std::vector<std::string> GetKnownKeyTypes(const std::string &host, uint16_t port) const;

	// Only adds a key for a server nothing is known about.
	bool Add(const std::string &host, uint16_t port, const HostKey &key);

private:
	static constexpr uintmax_t MAX_FILE_SIZE = 4 * 1024 * 1024;

	struct Entry
	{
		std::string hosts;
		HostKey key;
		bool revoked = false;
	};

	// Returns the entries for the server from both files, or nothing if a file can't be read.
	std::optional<std::vector<Entry>> FindEntries(const std::string &host, uint16_t port) const;

	const std::filesystem::path m_ownFile;
	const std::filesystem::path m_openSshFile;
};

}
