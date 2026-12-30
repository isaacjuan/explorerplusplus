// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "ServerList.h"
#include "../Helper/StringHelper.h"
#include <algorithm>
#include <format>
#include <fstream>

namespace Ssh
{

std::wstring FormatUrl(const Url &url)
{
	auto host = url.host.find(':') == std::wstring::npos ? url.host : L"[" + url.host + L"]";
	auto address = url.user + L"@" + host;

	if (url.port != DEFAULT_PORT)
	{
		address += std::format(L":{}", url.port);
	}

	return address + url.path;
}

ServerList::ServerList(const std::filesystem::path &file) : m_file(file)
{
}

std::vector<std::wstring> ServerList::Load() const
{
	std::vector<std::wstring> servers;
	std::ifstream file(m_file, std::ios::binary);
	std::string line;

	while (servers.size() < MAX_SERVERS && std::getline(file, line))
	{
		if (line.ends_with('\r'))
		{
			line.pop_back();
		}

		// The file may have been edited, so each line is checked again.
		auto address = Utf8ToWide(line);
		auto parsed = ParseUrl(address);
		const auto *url = std::get_if<Url>(&parsed);

		if (url && !url->user.empty() && std::ranges::find(servers, address) == servers.end())
		{
			servers.push_back(address);
		}
	}

	return servers;
}

bool ServerList::Add(const Url &url)
{
	auto address = FormatUrl(url);
	auto parsed = ParseUrl(address);
	const auto *parsedUrl = std::get_if<Url>(&parsed);

	// Only what's read back as the same server is saved.
	if (url.user.empty() || !parsedUrl || *parsedUrl != url)
	{
		return false;
	}

	auto servers = Load();
	std::erase(servers, address);
	servers.insert(servers.begin(), address);

	if (servers.size() > MAX_SERVERS)
	{
		servers.resize(MAX_SERVERS);
	}

	std::error_code error;
	std::filesystem::create_directories(m_file.parent_path(), error);

	// The list is replaced as a whole, so that it's never left partly written.
	auto temporaryFile = m_file;
	temporaryFile += L".new";
	std::ofstream file(temporaryFile, std::ios::binary | std::ios::trunc);

	for (const auto &server : servers)
	{
		file << WideToUtf8(server) << '\n';
	}

	file.close();

	if (file.fail())
	{
		return false;
	}

	std::filesystem::rename(temporaryFile, m_file, error);
	return !error;
}

}
