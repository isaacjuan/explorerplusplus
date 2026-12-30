// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "HostKeyStore.h"
#include <bcrypt.h>
#include <wincrypt.h>
#include <wil/resource.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <sstream>
#include <string_view>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace Ssh
{

namespace
{

// The name a server is listed under.
std::string GetHostName(const std::string &host, uint16_t port)
{
	if (port == 22)
	{
		return host;
	}

	return "[" + host + "]:" + std::to_string(port);
}

// Supports "*" and "?".
bool MatchesPattern(std::string_view pattern, std::string_view text)
{
	size_t patternIndex = 0;
	size_t textIndex = 0;
	size_t starIndex = std::string_view::npos;
	size_t starTextIndex = 0;

	auto toLower = [](char character)
	{ return character >= 'A' && character <= 'Z' ? static_cast<char>(character + 32) : character; };

	while (textIndex < text.size())
	{
		if (patternIndex < pattern.size() && pattern[patternIndex] == '*')
		{
			starIndex = patternIndex++;
			starTextIndex = textIndex;
		}
		else if (patternIndex < pattern.size()
			&& (pattern[patternIndex] == '?'
				|| toLower(pattern[patternIndex]) == toLower(text[textIndex])))
		{
			patternIndex++;
			textIndex++;
		}
		else if (starIndex != std::string_view::npos)
		{
			patternIndex = starIndex + 1;
			textIndex = ++starTextIndex;
		}
		else
		{
			return false;
		}
	}

	return pattern.find_first_not_of('*', patternIndex) == std::string_view::npos;
}

// A hashed name has the form "|1|salt|HMAC-SHA1(salt, name)".
bool MatchesHash(std::string_view hashed, const std::string &name)
{
	constexpr std::string_view prefix = "|1|";

	if (!hashed.starts_with(prefix))
	{
		return false;
	}

	hashed.remove_prefix(prefix.size());
	auto separator = hashed.find('|');

	if (separator == std::string_view::npos)
	{
		return false;
	}

	auto salt = DecodeBase64(hashed.substr(0, separator));
	auto expected = DecodeBase64(hashed.substr(separator + 1));

	if (!salt || !expected)
	{
		return false;
	}

	// The hash needs to be destroyed before the algorithm.
	wil::unique_bcrypt_algorithm algorithm;
	wil::unique_bcrypt_hash hash;
	std::array<uint8_t, 20> digest;
	return BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, nullptr,
			   BCRYPT_ALG_HANDLE_HMAC_FLAG))
		&& BCRYPT_SUCCESS(BCryptCreateHash(algorithm.get(), &hash, nullptr, 0, salt->data(),
			static_cast<ULONG>(salt->size()), 0))
		&& BCRYPT_SUCCESS(BCryptHashData(hash.get(),
			reinterpret_cast<PUCHAR>(const_cast<char *>(name.data())),
			static_cast<ULONG>(name.size()), 0))
		&& BCRYPT_SUCCESS(BCryptFinishHash(hash.get(), digest.data(),
			static_cast<ULONG>(digest.size()), 0))
		&& std::ranges::equal(digest, *expected);
}

// The hosts field is either one hashed name or a list of patterns. A pattern starting with "!"
// excludes a server.
bool MatchesHosts(std::string_view hosts, const std::string &name)
{
	if (hosts.starts_with('|'))
	{
		return MatchesHash(hosts, name);
	}

	bool matches = false;

	while (!hosts.empty())
	{
		auto separator = hosts.find(',');
		auto pattern = hosts.substr(0, separator);
		hosts.remove_prefix(separator == std::string_view::npos ? hosts.size() : separator + 1);

		if (pattern.starts_with('!'))
		{
			if (MatchesPattern(pattern.substr(1), name))
			{
				return false;
			}
		}
		else if (MatchesPattern(pattern, name))
		{
			matches = true;
		}
	}

	return matches;
}

bool IsSingleWord(const std::string &text)
{
	return !text.empty() && text.find_first_of(std::string_view(" \t\r\n\0", 5)) == std::string::npos;
}

}

std::string EncodeBase64(const void *data, size_t size)
{
	constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
	const auto *bytes = static_cast<const BYTE *>(data);
	DWORD length = 0;

	if (!CryptBinaryToStringA(bytes, static_cast<DWORD>(size), flags, nullptr, &length))
	{
		return {};
	}

	std::string result(length, '\0');

	if (!CryptBinaryToStringA(bytes, static_cast<DWORD>(size), flags, result.data(), &length))
	{
		return {};
	}

	// The length no longer includes the terminating null character.
	result.resize(length);
	return result;
}

std::optional<std::vector<uint8_t>> DecodeBase64(std::string_view text)
{
	DWORD size = 0;

	if (text.empty()
		|| !CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64,
			nullptr, &size, nullptr, nullptr))
	{
		return std::nullopt;
	}

	std::vector<uint8_t> result(size);

	if (!CryptStringToBinaryA(text.data(), static_cast<DWORD>(text.size()), CRYPT_STRING_BASE64,
			result.data(), &size, nullptr, nullptr))
	{
		return std::nullopt;
	}

	result.resize(size);
	return result;
}

HostKeyStore::HostKeyStore(const std::filesystem::path &ownFile,
	const std::filesystem::path &openSshFile) :
	m_ownFile(ownFile),
	m_openSshFile(openSshFile)
{
}

HostKeyStatus HostKeyStore::Check(const std::string &host, uint16_t port, const HostKey &key) const
{
	auto entries = FindEntries(host, port);

	if (!entries)
	{
		return HostKeyStatus::Unavailable;
	}

	auto isSameKey = [&key](const Entry &entry)
	{ return entry.key.type == key.type && entry.key.data == key.data; };

	if (std::ranges::any_of(*entries,
			[&isSameKey](const Entry &entry) { return entry.revoked && isSameKey(entry); }))
	{
		return HostKeyStatus::Revoked;
	}

	bool known = false;

	for (const auto &entry : *entries)
	{
		if (entry.revoked)
		{
			continue;
		}

		if (isSameKey(entry))
		{
			return HostKeyStatus::Trusted;
		}

		known = true;
	}

	return known ? HostKeyStatus::Changed : HostKeyStatus::Unknown;
}

std::vector<std::string> HostKeyStore::GetKnownKeyTypes(const std::string &host, uint16_t port) const
{
	std::vector<std::string> types;
	auto entries = FindEntries(host, port);

	if (!entries)
	{
		return types;
	}

	for (const auto &entry : *entries)
	{
		if (!entry.revoked && std::ranges::find(types, entry.key.type) == types.end())
		{
			types.push_back(entry.key.type);
		}
	}

	return types;
}

bool HostKeyStore::Add(const std::string &host, uint16_t port, const HostKey &key)
{
	// Characters with a special meaning in the hosts field can't be part of a name.
	if (!IsSingleWord(host) || host.find_first_of(",*?!|#@") != std::string::npos
		|| !IsSingleWord(key.type) || !IsSingleWord(key.data)
		|| Check(host, port, key) != HostKeyStatus::Unknown)
	{
		return false;
	}

	std::error_code error;
	std::filesystem::create_directories(m_ownFile.parent_path(), error);

	bool needsNewline = false;

	if (std::ifstream existing(m_ownFile, std::ios::binary | std::ios::ate);
		existing && existing.tellg() > 0)
	{
		existing.seekg(-1, std::ios::end);
		needsNewline = existing.get() != '\n';
	}

	std::ofstream file(m_ownFile, std::ios::binary | std::ios::app);

	if (needsNewline)
	{
		file << '\n';
	}

	file << GetHostName(host, port) << ' ' << key.type << ' ' << key.data << '\n';
	file.close();
	return !file.fail();
}

std::optional<std::vector<HostKeyStore::Entry>> HostKeyStore::FindEntries(const std::string &host,
	uint16_t port) const
{
	const auto name = GetHostName(host, port);
	std::vector<Entry> entries;

	for (const auto &path : { m_ownFile, m_openSshFile })
	{
		std::error_code error;
		auto status = std::filesystem::status(path, error);

		if (status.type() == std::filesystem::file_type::not_found)
		{
			continue;
		}

		if (error || !std::filesystem::is_regular_file(status)
			|| std::filesystem::file_size(path, error) > MAX_FILE_SIZE || error)
		{
			return std::nullopt;
		}

		std::ifstream file(path, std::ios::binary);

		if (!file)
		{
			return std::nullopt;
		}

		std::string line;

		while (std::getline(file, line))
		{
			if (line.starts_with("\xEF\xBB\xBF"))
			{
				line.erase(0, 3);
			}

			std::istringstream fields(line);
			Entry entry;
			fields >> entry.hosts;

			if (entry.hosts.empty() || entry.hosts.starts_with('#'))
			{
				continue;
			}

			if (entry.hosts.starts_with('@'))
			{
				// Certificates aren't supported, so "@cert-authority" lines are skipped.
				if (entry.hosts != "@revoked")
				{
					continue;
				}

				entry.revoked = true;
				fields >> entry.hosts;
			}

			fields >> entry.key.type >> entry.key.data;

			if (!entry.key.data.empty() && MatchesHosts(entry.hosts, name))
			{
				entries.push_back(std::move(entry));
			}
		}

		if (file.bad())
		{
			return std::nullopt;
		}
	}

	return entries;
}

}
