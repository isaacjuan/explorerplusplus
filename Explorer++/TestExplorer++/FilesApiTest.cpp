// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Plugins/FilesApi.h"
#include "Plugins/FileHasher.h"
#include "Plugins/FileScanner.h"
#include "ScopedTestDir.h"
#include "../Helper/StringHelper.h"
#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>

using namespace Plugins;

class FilesApiTest : public testing::Test
{
protected:
	std::filesystem::path CreateFileIn(const std::filesystem::path &folder,
		const std::wstring &name, const std::string &content = "abc")
	{
		std::filesystem::create_directories(folder);
		auto path = folder / name;
		std::ofstream(path, std::ios::binary) << content;
		return path;
	}

	std::string ToUtf8(const std::filesystem::path &path)
	{
		return WideToUtf8(path.wstring());
	}

	ScopedTestDir m_testDir;
	FilesApi m_filesApi{ nullptr };
};

TEST_F(FilesApiTest, ScanRecursive)
{
	auto root = m_testDir.GetPath();
	CreateFileIn(root, L"a.txt", "hello");
	CreateFileIn(root / L"sub", L"b.txt");
	CreateFileIn(root / L"Node_Modules", L"c.txt");
	auto hidden = CreateFileIn(root, L"hidden.txt");
	SetFileAttributesW(hidden.c_str(), FILE_ATTRIBUTE_HIDDEN);

	auto result = ScanFolder(root.wstring(), { .excludeFolders = { L"node_modules" } });

	std::vector<std::wstring> names;
	for (const auto &item : result.items)
	{
		names.push_back(item.name);
	}

	EXPECT_THAT(names, testing::UnorderedElementsAre(L"a.txt", L"sub", L"b.txt"));
	EXPECT_FALSE(result.truncated);
	EXPECT_TRUE(result.error.empty());

	auto itr = std::ranges::find(result.items, L"a.txt", &FileScanItem::name);
	EXPECT_EQ(itr->size, 5u);
	EXPECT_GT(itr->modified, 1'500'000'000);
}

TEST_F(FilesApiTest, ScanLimits)
{
	auto root = m_testDir.GetPath();
	CreateFileIn(root / L"sub", L"a.txt");
	CreateFileIn(root / L"sub", L"b.txt");

	EXPECT_EQ(ScanFolder(root.wstring(), { .recursive = false }).items.size(), 1u);

	auto exact = ScanFolder(root.wstring(), { .maxItems = 3 });
	EXPECT_EQ(exact.items.size(), 3u);
	EXPECT_FALSE(exact.truncated);

	auto limited = ScanFolder(root.wstring(), { .maxItems = 2 });
	EXPECT_EQ(limited.items.size(), 2u);
	EXPECT_TRUE(limited.truncated);

	EXPECT_FALSE(ScanFolder((root / L"missing").wstring(), {}).error.empty());
}

TEST_F(FilesApiTest, Rename)
{
	auto root = m_testDir.GetPath();
	auto source = CreateFileIn(root, L"a.txt", "source");
	auto existing = CreateFileIn(root, L"b.txt", "existing");
	std::string error;

	for (const char *name : { "", "..\\c.txt", "sub/c.txt", "c.txt:stream", "c.", "c ", ".." })
	{
		EXPECT_FALSE(m_filesApi.Rename(ToUtf8(source), name, error)) << name;
	}

	// An existing file must never be overwritten.
	EXPECT_FALSE(m_filesApi.Rename(ToUtf8(source), "b.txt", error));
	EXPECT_EQ(m_filesApi.ReadText(ToUtf8(existing), 0, error), "existing");

	EXPECT_TRUE(m_filesApi.Rename(ToUtf8(source), "c.txt", error));
	EXPECT_FALSE(std::filesystem::exists(source));
	EXPECT_EQ(m_filesApi.ReadText(ToUtf8(root / L"c.txt"), 0, error), "source");
}

TEST_F(FilesApiTest, ReadTextLimit)
{
	auto path = CreateFileIn(m_testDir.GetPath(), L"a.txt", "0123456789");
	std::string error;
	EXPECT_EQ(m_filesApi.ReadText(ToUtf8(path), 4, error), "0123");
	EXPECT_EQ(m_filesApi.ReadText(ToUtf8(path), 1'000'000'000, error), "0123456789");
}

TEST_F(FilesApiTest, HashFile)
{
	auto path = CreateFileIn(m_testDir.GetPath(), L"a.txt", "abc").wstring();
	auto longer = CreateFileIn(m_testDir.GetPath(), L"b.txt", "abcdef").wstring();
	auto expected = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";

	EXPECT_EQ(HashFile(path, 1000, {}), expected);
	EXPECT_EQ(HashFile(longer, 3, {}), expected);
	EXPECT_NE(HashFile(longer, 1000, {}), expected);
	EXPECT_EQ(HashFile(path + L"missing", 1000, {}), std::nullopt);

	// These need several reads and an empty one, respectively.
	auto large = CreateFileIn(m_testDir.GetPath(), L"c.txt", std::string(3'000'000, 'a')).wstring();
	auto larger = CreateFileIn(m_testDir.GetPath(), L"d.txt", std::string(3'000'001, 'a')).wstring();
	EXPECT_NE(HashFile(large, UINT64_MAX, {}), HashFile(larger, UINT64_MAX, {}));
	EXPECT_EQ(HashFile(large, UINT64_MAX, {}), HashFile(larger, 3'000'000, {}));
	auto empty = CreateFileIn(m_testDir.GetPath(), L"e.txt", "").wstring();
	EXPECT_EQ(HashFile(empty, 1000, {}),
		"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

	std::stop_source stopSource;
	stopSource.request_stop();
	EXPECT_EQ(HashFile(path, 1000, stopSource.get_token()), std::nullopt);
}

TEST_F(FilesApiTest, MoveAndCreateFolder)
{
	auto root = m_testDir.GetPath();
	auto source = CreateFileIn(root, L"a.txt", "source");
	auto existing = CreateFileIn(root / L"taken", L"a.txt", "existing");
	std::string error;

	// An existing file must never be overwritten.
	EXPECT_FALSE(m_filesApi.Move(ToUtf8(source), ToUtf8(root / L"taken"), error));
	EXPECT_EQ(m_filesApi.ReadText(ToUtf8(existing), 0, error), "existing");
	EXPECT_FALSE(m_filesApi.Move(ToUtf8(source), ToUtf8(root / L"missing"), error));
	EXPECT_FALSE(m_filesApi.Move(ToUtf8(source), "relative", error));

	EXPECT_TRUE(m_filesApi.CreateFolder(ToUtf8(root / L"new"), error));
	EXPECT_TRUE(m_filesApi.CreateFolder(ToUtf8(root / L"new"), error));
	EXPECT_FALSE(m_filesApi.CreateFolder(ToUtf8(source), error));
	EXPECT_TRUE(m_filesApi.Move(ToUtf8(source), ToUtf8(root / L"new"), error));
	EXPECT_TRUE(std::filesystem::exists(root / L"new" / L"a.txt"));
	EXPECT_FALSE(std::filesystem::exists(source));
}
