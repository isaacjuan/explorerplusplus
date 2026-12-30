// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Ssh/ServerList.h"
#include "ScopedTestDir.h"
#include <gtest/gtest.h>
#include <format>
#include <fstream>

using namespace Ssh;

namespace
{

Url Parse(const std::wstring &address)
{
	return std::get<Url>(ParseUrl(address));
}

}

TEST(ServerListTest, Format)
{
	for (const auto *address : { L"me@example.com", L"me@example.com:2222/var/log",
			 L"domain@me@host", L"me@[fe80::1]:23", L"me@[::1]" })
	{
		EXPECT_EQ(FormatUrl(Parse(address)), address);
	}
}

TEST(ServerListTest, AddAndLoad)
{
	ScopedTestDir directory;
	ServerList list(directory.GetPath() / L"folder" / L"ssh_servers");
	EXPECT_TRUE(list.Load().empty());

	EXPECT_TRUE(list.Add(Parse(L"a@one")));
	EXPECT_TRUE(list.Add(Parse(L"b@two:2222")));
	EXPECT_TRUE(list.Add(Parse(L"ssh://a@ONE")));
	EXPECT_EQ(list.Load(), (std::vector<std::wstring>{ L"a@one", L"b@two:2222" }));

	// Without a user, there's nothing to fill in.
	EXPECT_FALSE(list.Add(Parse(L"three")));

	for (size_t i = 0; i < ServerList::MAX_SERVERS + 5; i++)
	{
		EXPECT_TRUE(list.Add(Parse(std::format(L"u@host{}", i))));
	}

	ASSERT_EQ(list.Load().size(), ServerList::MAX_SERVERS);
	EXPECT_EQ(list.Load().front(), L"u@host24");
}

TEST(ServerListTest, InvalidLinesAreIgnored)
{
	ScopedTestDir directory;
	auto file = directory.GetPath() / L"ssh_servers";
	std::ofstream(file, std::ios::binary)
		<< "me:secret@host\r\n\r\nnouser\r\nhttp://me@host\r\nme@host\r\n";
	EXPECT_EQ(ServerList(file).Load(), (std::vector<std::wstring>{ L"me@host" }));
}
