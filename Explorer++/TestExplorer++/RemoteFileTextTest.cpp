// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Ssh/RemoteFileText.h"
#include <gtest/gtest.h>

using namespace Ssh;

TEST(RemoteFileTextTest, SafeLocalName)
{
	EXPECT_EQ(MakeSafeLocalName(L"report (2).txt"), L"report (2).txt");
	EXPECT_EQ(MakeSafeLocalName(L"..\\..\\evil.exe"), L".._.._evil.exe");
	EXPECT_EQ(MakeSafeLocalName(L"../../evil"), L".._.._evil");
	EXPECT_EQ(MakeSafeLocalName(L"a:b*c?d"), L"a_b_c_d");
	EXPECT_EQ(MakeSafeLocalName(L"a\nb"), L"a_b");
	EXPECT_EQ(MakeSafeLocalName(L"cod\u202Etxt.exe"), L"cod_txt.exe");
	EXPECT_EQ(MakeSafeLocalName(L"run.exe. . "), L"run.exe");
	EXPECT_EQ(MakeSafeLocalName(L".."), L"file");
	EXPECT_EQ(MakeSafeLocalName(L""), L"file");
	EXPECT_EQ(MakeSafeLocalName(L"con.txt"), L"_con.txt");
	EXPECT_EQ(MakeSafeLocalName(L"COM1"), L"_COM1");
	EXPECT_EQ(MakeSafeLocalName(L"console"), L"console");
}

TEST(RemoteFileTextTest, SafeToOpen)
{
	EXPECT_TRUE(IsSafeToOpen(L"notes.TXT"));
	EXPECT_TRUE(IsSafeToOpen(L"a.sh.log"));
	EXPECT_FALSE(IsSafeToOpen(L"setup.exe"));
	EXPECT_FALSE(IsSafeToOpen(L"script.py"));
	EXPECT_FALSE(IsSafeToOpen(L"page.html"));
	EXPECT_FALSE(IsSafeToOpen(L"link.lnk"));
	EXPECT_FALSE(IsSafeToOpen(L"Makefile"));
}

TEST(RemoteFileTextTest, Permissions)
{
	RemoteFile file;
	file.isDirectory = true;
	file.permissions = 040755;
	EXPECT_EQ(FormatPermissions(file), L"drwxr-xr-x");

	file.isDirectory = false;
	file.permissions = 0100640;
	EXPECT_EQ(FormatPermissions(file), L"-rw-r-----");
}

TEST(RemoteFileTextTest, Sort)
{
	std::vector<RemoteFile> files = { { .name = "b10", .size = 1 }, { .name = "b9", .size = 5 },
		{ .name = "z", .isDirectory = true } };
	auto names = [&files]
	{
		std::string result;

		for (const auto &file : files)
		{
			result += file.name + " ";
		}

		return result;
	};

	SortRemoteFiles(files, FileColumn::Name, true);
	EXPECT_EQ(names(), "z b9 b10 ");
	SortRemoteFiles(files, FileColumn::Size, true);
	EXPECT_EQ(names(), "z b10 b9 ");
	SortRemoteFiles(files, FileColumn::Name, false);
	EXPECT_EQ(names(), "z b10 b9 ");
}

TEST(RemoteFileTextTest, Preview)
{
	EXPECT_EQ(GetPreviewFileName(L"a.PNG"), L"preview.PNG");
	EXPECT_EQ(GetPreviewFileName(L"README.md"), L"preview.md");

	// Anything else is only read as text, whatever it claims to be.
	for (const auto *name : { L"run.sh", L"setup.exe", L"link.lnk", L"a.pdf", L".bashrc", L"Makefile" })
	{
		EXPECT_EQ(GetPreviewFileName(name), L"preview.txt");
	}
}
