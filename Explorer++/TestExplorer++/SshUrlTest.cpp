// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Ssh/SshUrl.h"
#include <gtest/gtest.h>

using namespace Ssh;

namespace
{

void ExpectUrl(const std::wstring &text, const Url &expected)
{
	auto result = ParseUrl(text);
	ASSERT_TRUE(std::holds_alternative<Url>(result)) << text;
	EXPECT_EQ(std::get<Url>(result), expected) << text;
}

void ExpectError(const std::wstring &text, UrlError expected)
{
	auto result = ParseUrl(text);
	ASSERT_TRUE(std::holds_alternative<UrlError>(result)) << text;
	EXPECT_EQ(std::get<UrlError>(result), expected) << text;
}

}

TEST(SshUrlTest, Parse)
{
	ExpectUrl(L"example.com", { L"", L"example.com", 22, L"" });
	ExpectUrl(L"  Example.COM  ", { L"", L"example.com", 22, L"" });
	ExpectUrl(L"me@example.com:2222", { L"me", L"example.com", 2222, L"" });
	ExpectUrl(L"ssh://me@example.com/var/My Files", { L"me", L"example.com", 22, L"/var/My Files" });
	ExpectUrl(L"SFTP://example.com:22/", { L"", L"example.com", 22, L"/" });
	ExpectUrl(L"user@domain.com@10.0.0.1", { L"user@domain.com", L"10.0.0.1", 22, L"" });
	ExpectUrl(L"DOMAIN\\me@host", { L"DOMAIN\\me", L"host", 22, L"" });
	ExpectUrl(L"host/a@b:c", { L"", L"host", 22, L"/a@b:c" });
	ExpectUrl(L"[2001:DB8::1]:2222", { L"", L"2001:db8::1", 2222, L"" });
	ExpectUrl(L"me@fe80::1%12", { L"me", L"fe80::1%12", 22, L"" });
}

TEST(SshUrlTest, Errors)
{
	ExpectError(L"  ", UrlError::Empty);
	ExpectError(L"http://example.com", UrlError::UnsupportedScheme);
	ExpectError(L"me:secret@example.com", UrlError::PasswordInAddress);
	ExpectError(L"ssh://me:@example.com", UrlError::PasswordInAddress);
	ExpectError(L"@example.com", UrlError::InvalidUser);
	ExpectError(L"me@", UrlError::InvalidHost);
	ExpectError(L"-oProxyCommand", UrlError::InvalidHost);
	ExpectError(L"two words", UrlError::InvalidHost);
	ExpectError(L"host,other", UrlError::InvalidHost);
	ExpectError(L"*.example.com", UrlError::InvalidHost);
	ExpectError(L"[::1]x", UrlError::InvalidHost);
	ExpectError(L"[::1", UrlError::InvalidHost);
	ExpectError(L"host:", UrlError::InvalidPort);
	ExpectError(L"host:0", UrlError::InvalidPort);
	ExpectError(L"host:65536", UrlError::InvalidPort);
	ExpectError(L"host:22x", UrlError::InvalidPort);
	ExpectError(L"host/a\nb", UrlError::InvalidPath);
}

TEST(SshUrlTest, RemotePaths)
{
	EXPECT_EQ(JoinRemotePath(L"/", L"a"), L"/a");
	EXPECT_EQ(JoinRemotePath(L"/a", L"B"), L"/a/B");
	EXPECT_EQ(JoinRemotePath(L"/a/", L"b"), L"/a/b");

	EXPECT_EQ(GetRemoteParentPath(L"/a/b"), L"/a");
	EXPECT_EQ(GetRemoteParentPath(L"/a/b/"), L"/a");
	EXPECT_EQ(GetRemoteParentPath(L"/a"), L"/");
	EXPECT_EQ(GetRemoteParentPath(L"/"), L"/");
}
