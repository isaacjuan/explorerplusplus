// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Ssh/RemoteOperations.h"
#include "ScopedTestDir.h"
#include <gtest/gtest.h>
#include <fstream>
#include <map>

using namespace Ssh;

namespace
{

constexpr uint32_t FOLDER_MODE = 040755;
constexpr uint32_t FILE_MODE = 0100644;

// Keeps files in memory. A folder has no content.
class FakeFiles : public RemoteFiles
{
public:
	std::map<std::string, std::optional<std::string>> items = { { "/", std::nullopt } };
	std::map<std::string, bool> links;

	std::variant<RemoteListing, FileError> List(const std::string &path) override
	{
		RemoteListing listing;
		listing.path = path;
		auto prefix = path.ends_with('/') ? path : path + "/";

		for (const auto &[itemPath, content] : items)
		{
			if (itemPath != path && itemPath.starts_with(prefix)
				&& itemPath.find('/', prefix.size()) == std::string::npos)
			{
				listing.files.push_back(std::get<RemoteFile>(GetInfo(itemPath)));
			}
		}

		return listing;
	}

	std::variant<RemoteFile, FileError> GetInfo(const std::string &path) override
	{
		auto itr = items.find(path);

		if (itr == items.end())
		{
			return FileError::NotFound;
		}

		RemoteFile file;
		file.name = path.substr(path.find_last_of('/') + 1);
		file.isDirectory = !itr->second;
		file.isLink = links.contains(path);
		file.permissions = file.isDirectory ? FOLDER_MODE : FILE_MODE;
		return file;
	}

	std::optional<FileError> Download(const std::string &path, const DataCallback &onData) override
	{
		auto itr = items.find(path);

		if (itr == items.end() || !itr->second)
		{
			return FileError::NotFound;
		}

		return onData(itr->second->data(), itr->second->size())
			? std::nullopt
			: std::optional(FileError::Cancelled);
	}

	std::variant<std::string, FileError> ReadRange(const std::string &path, uint64_t offset,
		size_t size) override
	{
		auto itr = items.find(path);

		if (itr == items.end() || !itr->second)
		{
			return FileError::NotFound;
		}

		return itr->second->substr(
			(std::min)(static_cast<size_t>(offset), itr->second->size()), size);
	}

	std::optional<FileError> Upload(const std::string &path, const ReadCallback &read,
		bool replace) override
	{
		if (!replace && items.contains(path))
		{
			return FileError::AlreadyExists;
		}

		std::string content;
		char buffer[4];

		while (true)
		{
			auto size = read(buffer, sizeof(buffer));

			if (!size)
			{
				return FileError::Cancelled;
			}

			if (*size == 0)
			{
				break;
			}

			content.append(buffer, *size);
		}

		items[path] = content;
		return std::nullopt;
	}

	std::optional<FileError> MakeFolder(const std::string &path) override
	{
		return items.emplace(path, std::nullopt).second ? std::nullopt
														: std::optional(FileError::AlreadyExists);
	}

	std::optional<FileError> DeleteSingleFile(const std::string &path) override
	{
		return items.erase(path) ? std::nullopt : std::optional(FileError::NotFound);
	}

	std::optional<FileError> DeleteEmptyFolder(const std::string &path) override
	{
		if (!std::get<RemoteListing>(List(path)).files.empty())
		{
			return FileError::Failed;
		}

		return DeleteSingleFile(path);
	}

	std::optional<FileError> Rename(const std::string &, const std::string &) override
	{
		return FileError::Failed;
	}
};

void WriteLocal(const std::filesystem::path &path, const std::string &content)
{
	std::ofstream(path, std::ios::binary) << content;
}

std::string ReadLocal(const std::filesystem::path &path)
{
	std::ifstream file(path, std::ios::binary);
	return { std::istreambuf_iterator<char>(file), {} };
}

}

TEST(RemoteOperationsTest, Names)
{
	EXPECT_EQ(AppendRemoteName("/", "a"), "/a");
	EXPECT_EQ(AppendRemoteName("/a", "b"), "/a/b");
	EXPECT_TRUE(IsValidRemoteName(L"a b'c"));

	for (const auto *name : { L"", L".", L"..", L"a/b", L"a\nb" })
	{
		EXPECT_FALSE(IsValidRemoteName(name));
	}

	EXPECT_EQ(GetNewFolderName({}), "New folder");
	EXPECT_EQ(GetNewFolderName({ { .name = "New folder" }, { .name = "New folder (2)" } }),
		"New folder (3)");
}

TEST(RemoteOperationsTest, DeleteDoesNotFollowLinks)
{
	FakeFiles files;
	files.items["/keep"] = std::nullopt;
	files.items["/keep/file"] = "x";
	files.items["/a"] = std::nullopt;
	files.items["/a/b"] = std::nullopt;
	files.items["/a/b/c"] = "x";
	files.items["/a/link"] = std::nullopt;
	files.links["/a/link"] = true;

	auto result = DeleteItems(files, "/", { std::get<RemoteFile>(files.GetInfo("/a")) }, {});
	EXPECT_EQ(result.done, 4u);
	EXPECT_EQ(result.failed, 0u);
	EXPECT_EQ(files.items.size(), 3u);
	EXPECT_TRUE(files.items.contains("/keep/file"));
}

TEST(RemoteOperationsTest, Download)
{
	FakeFiles files;
	files.items["/a"] = std::nullopt;
	files.items["/a/File"] = "first";
	files.items["/a/file"] = "second";
	files.items["/a/..\\evil"] = "x";

	ScopedTestDir directory;
	auto items = std::vector{ std::get<RemoteFile>(files.GetInfo("/a")) };
	EXPECT_FALSE(HasLocalConflicts(items, directory.GetPath()));
	auto result = DownloadItems(files, "/", items, directory.GetPath(), false, {});

	// The two names that only differ in case would be the same file.
	EXPECT_EQ(result.done, 2u);
	EXPECT_EQ(result.skipped, 1u);
	EXPECT_EQ(ReadLocal(directory.GetPath() / L"a" / L"File"), "first");
	EXPECT_EQ(ReadLocal(directory.GetPath() / L"a" / L".._evil"), "x");
	EXPECT_TRUE(HasLocalConflicts(items, directory.GetPath()));

	files.items["/a/File"] = "changed";
	DownloadItems(files, "/", items, directory.GetPath(), false, {});
	EXPECT_EQ(ReadLocal(directory.GetPath() / L"a" / L"File"), "first");
	DownloadItems(files, "/", items, directory.GetPath(), true, {});
	EXPECT_EQ(ReadLocal(directory.GetPath() / L"a" / L"File"), "changed");
}

TEST(RemoteOperationsTest, Upload)
{
	ScopedTestDir directory;
	auto folder = directory.GetPath() / L"up";
	std::filesystem::create_directories(folder / L"inner");
	WriteLocal(folder / L"inner" / L"data", "0123456789");
	WriteLocal(folder / L"empty", "");

	FakeFiles files;
	EXPECT_FALSE(HasRemoteConflicts(files, { folder }, "/"));
	auto result = UploadItems(files, { folder }, "/", false, {});
	EXPECT_EQ(result.done, 2u);
	EXPECT_EQ(files.items.at("/up/inner/data"), "0123456789");
	EXPECT_EQ(files.items.at("/up/empty"), "");
	EXPECT_TRUE(HasRemoteConflicts(files, { folder }, "/"));

	WriteLocal(folder / L"inner" / L"data", "new");
	result = UploadItems(files, { folder }, "/", false, {});
	EXPECT_EQ(result.skipped, 2u);
	EXPECT_EQ(files.items.at("/up/inner/data"), "0123456789");
	UploadItems(files, { folder }, "/", true, {});
	EXPECT_EQ(files.items.at("/up/inner/data"), "new");
}

TEST(RemoteOperationsTest, Cancel)
{
	FakeFiles files;
	files.items["/a"] = "x";
	std::stop_source stopSource;
	stopSource.request_stop();

	auto result = DeleteItems(files, "/", { std::get<RemoteFile>(files.GetInfo("/a")) },
		{ stopSource.get_token() });
	EXPECT_TRUE(result.cancelled);
	EXPECT_TRUE(files.items.contains("/a"));
}
