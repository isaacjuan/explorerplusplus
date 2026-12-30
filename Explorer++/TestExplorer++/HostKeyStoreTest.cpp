// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Ssh/HostKeyStore.h"
#include "ScopedTestDir.h"
#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <fstream>

using namespace Ssh;
using namespace testing;

namespace
{

const HostKey KEY = { "ssh-ed25519",
	"AAAAC3NzaC1lZDI1NTE5AAAAIAODFV5ULM/Tjv7XNezrUIrOIRvhtwtaYSQACVzwYsoA" };
const HostKey OTHER_KEY = { "ssh-ed25519", "AAAAC3NzaC1lZDI1NTE5AAAAIOtherKey" };
const HostKey RSA_KEY = { "ssh-rsa", "AAAAB3NzaC1yc2EAAAADAQABAAAAgQ" };

// "example.com" and "[example.com]:2222", as hashed by "ssh-keygen -H".
const std::string HASHED_HOST = "|1|zOw3shFZ98o+OLVJogdT5XQqhg8=|C5r59jyKV3YRLkQMSFuISQbUro0=";
const std::string HASHED_HOST_WITH_PORT =
	"|1|zXltaxd8dYJ1jV4E6pXJxHioVNw=|6ydICuQe3+ssKH5umZWaD2Inlnk=";

std::string Line(const std::string &hosts, const HostKey &key)
{
	return hosts + " " + key.type + " " + key.data + "\n";
}

}

class HostKeyStoreTest : public Test
{
protected:
	HostKeyStoreTest() :
		m_ownFile(m_testDir.GetPath() / L"app \u00e9" / L"known_hosts"),
		m_openSshFile(m_testDir.GetPath() / L"openssh_known_hosts"),
		m_store(m_ownFile, m_openSshFile)
	{
	}

	static void WriteFile(const std::filesystem::path &path, const std::string &text)
	{
		std::filesystem::create_directories(path.parent_path());
		std::ofstream file(path, std::ios::binary);
		file << text;
	}

	static std::string ReadFile(const std::filesystem::path &path)
	{
		std::ifstream file(path, std::ios::binary);
		return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
	}

	ScopedTestDir m_testDir;
	const std::filesystem::path m_ownFile;
	const std::filesystem::path m_openSshFile;
	HostKeyStore m_store;
};

TEST_F(HostKeyStoreTest, AddAndCheck)
{
	EXPECT_EQ(m_store.Check("example.com", 22, KEY), HostKeyStatus::Unknown);
	ASSERT_TRUE(m_store.Add("example.com", 22, KEY));
	ASSERT_TRUE(m_store.Add("example.com", 2222, OTHER_KEY));

	EXPECT_EQ(m_store.Check("example.com", 22, KEY), HostKeyStatus::Trusted);
	EXPECT_EQ(m_store.Check("example.com", 2222, OTHER_KEY), HostKeyStatus::Trusted);
	EXPECT_EQ(m_store.Check("other.com", 22, KEY), HostKeyStatus::Unknown);
	EXPECT_EQ(ReadFile(m_ownFile),
		Line("example.com", KEY) + Line("[example.com]:2222", OTHER_KEY));
	EXPECT_FALSE(std::filesystem::exists(m_openSshFile));
}

TEST_F(HostKeyStoreTest, ChangedKey)
{
	WriteFile(m_openSshFile, Line("example.com", KEY));

	EXPECT_EQ(m_store.Check("example.com", 22, OTHER_KEY), HostKeyStatus::Changed);
	EXPECT_EQ(m_store.Check("example.com", 22, RSA_KEY), HostKeyStatus::Changed);
	EXPECT_FALSE(m_store.Add("example.com", 22, OTHER_KEY));
	EXPECT_FALSE(std::filesystem::exists(m_ownFile));
}

TEST_F(HostKeyStoreTest, OpenSshFormat)
{
	WriteFile(m_openSshFile,
		"# comment\r\n\r\n" + Line(HASHED_HOST, KEY) + Line(HASHED_HOST_WITH_PORT, KEY)
			+ Line("alias,10.0.0.?,*.Test,!bad.test", KEY) + Line("@cert-authority *", OTHER_KEY));

	EXPECT_EQ(m_store.Check("example.com", 22, KEY), HostKeyStatus::Trusted);
	EXPECT_EQ(m_store.Check("example.com", 2222, KEY), HostKeyStatus::Trusted);
	EXPECT_EQ(m_store.Check("example.com", 23, KEY), HostKeyStatus::Unknown);
	EXPECT_EQ(m_store.Check("example.org", 22, KEY), HostKeyStatus::Unknown);
	EXPECT_EQ(m_store.Check("10.0.0.5", 22, KEY), HostKeyStatus::Trusted);
	EXPECT_EQ(m_store.Check("good.test", 22, KEY), HostKeyStatus::Trusted);
	EXPECT_EQ(m_store.Check("bad.test", 22, KEY), HostKeyStatus::Unknown);
}

TEST_F(HostKeyStoreTest, RevokedKey)
{
	WriteFile(m_ownFile, Line("example.com", KEY));
	WriteFile(m_openSshFile, Line("@revoked *", KEY));

	EXPECT_EQ(m_store.Check("example.com", 22, KEY), HostKeyStatus::Revoked);
}

TEST_F(HostKeyStoreTest, KnownKeyTypes)
{
	WriteFile(m_ownFile, Line("example.com", RSA_KEY));
	WriteFile(m_openSshFile, Line("example.com", KEY) + Line("example.com", OTHER_KEY));

	EXPECT_THAT(m_store.GetKnownKeyTypes("example.com", 22),
		ElementsAre("ssh-rsa", "ssh-ed25519"));
	EXPECT_THAT(m_store.GetKnownKeyTypes("other.com", 22), IsEmpty());
}

TEST_F(HostKeyStoreTest, AddKeepsExistingLines)
{
	// The last line doesn't end with a newline.
	auto existing = "other.com " + KEY.type + " " + KEY.data;
	WriteFile(m_ownFile, existing);

	ASSERT_TRUE(m_store.Add("example.com", 22, KEY));
	EXPECT_EQ(ReadFile(m_ownFile), existing + "\n" + Line("example.com", KEY));
}

TEST_F(HostKeyStoreTest, InvalidValuesAreNotAdded)
{
	EXPECT_FALSE(m_store.Add("*", 22, KEY));
	EXPECT_FALSE(m_store.Add("a,b", 22, KEY));
	EXPECT_FALSE(m_store.Add("a\nb", 22, KEY));
	EXPECT_FALSE(m_store.Add("example.com", 22, { KEY.type, "data\nevil ssh-rsa AAAA" }));
	EXPECT_FALSE(std::filesystem::exists(m_ownFile));
}

TEST_F(HostKeyStoreTest, UnreadableFile)
{
	std::filesystem::create_directories(m_openSshFile);

	EXPECT_EQ(m_store.Check("example.com", 22, KEY), HostKeyStatus::Unavailable);
	EXPECT_FALSE(m_store.Add("example.com", 22, KEY));
}
