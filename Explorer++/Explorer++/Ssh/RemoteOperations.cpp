// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "RemoteOperations.h"
#include "RemoteFileText.h"
#include "../Helper/StringHelper.h"
#include <wil/resource.h>
#include <algorithm>
#include <format>
#include <set>

namespace Ssh
{

namespace
{

// Folders nested more deeply than this are most likely a loop.
constexpr int MAX_DEPTH = 64;

void AddFailure(OperationResult &result, FileError error)
{
	if (error == FileError::Cancelled)
	{
		result.cancelled = true;
		return;
	}

	result.failed++;

	if (!result.firstError)
	{
		result.firstError = error;
	}
}

bool ShouldStop(OperationResult &result, const OperationControl &control)
{
	result.cancelled = result.cancelled || control.stopToken.stop_requested();
	return result.cancelled;
}

void ReportItem(const OperationControl &control, const std::string &name)
{
	if (control.onItem)
	{
		control.onItem(name);
	}
}

std::optional<std::vector<RemoteFile>> ListFolder(RemoteFiles &files, const std::string &path,
	OperationResult &result)
{
	auto listing = files.List(path);

	if (const auto *error = std::get_if<FileError>(&listing))
	{
		AddFailure(result, *error);
		return std::nullopt;
	}

	return std::move(std::get<RemoteListing>(listing).files);
}

void DeleteItem(RemoteFiles &files, const std::string &folder, const RemoteFile &item,
	const OperationControl &control, int depth, OperationResult &result)
{
	if (ShouldStop(result, control))
	{
		return;
	}

	auto path = AppendRemoteName(folder, item.name);
	ReportItem(control, item.name);
	std::optional<FileError> error;

	// The content of a link to a folder belongs to another folder, so only the link is removed.
	if (item.isDirectory && !item.isLink)
	{
		if (depth >= MAX_DEPTH)
		{
			AddFailure(result, FileError::Failed);
			return;
		}

		auto children = ListFolder(files, path, result);

		if (!children)
		{
			return;
		}

		for (const auto &child : *children)
		{
			DeleteItem(files, path, child, control, depth + 1, result);
		}

		if (ShouldStop(result, control))
		{
			return;
		}

		error = files.DeleteEmptyFolder(path);
	}
	else
	{
		error = files.DeleteSingleFile(path);
	}

	if (error)
	{
		AddFailure(result, *error);
	}
	else
	{
		result.done++;
	}
}

std::wstring GetLocalName(const std::string &remoteName)
{
	return MakeSafeLocalName(Utf8ToWide(remoteName));
}

std::wstring ToLower(std::wstring text)
{
	CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
	return text;
}

struct Download
{
	RemoteFiles &files;
	const OperationControl &control;
	bool replace;
	OperationResult result;

	// Names that only differ in case are the same file here, so only the first one is saved.
	std::set<std::wstring> written;

	void Item(const std::string &folder, const RemoteFile &item,
		const std::filesystem::path &localFolder, int depth)
	{
		if (ShouldStop(result, control))
		{
			return;
		}

		auto path = AppendRemoteName(folder, item.name);
		auto localPath = localFolder / GetLocalName(item.name);
		ReportItem(control, item.name);

		if (item.isLink && item.isDirectory)
		{
			result.skipped++;
			return;
		}

		std::error_code error;

		if (item.isDirectory)
		{
			std::filesystem::create_directory(localPath, error);

			if (error || depth >= MAX_DEPTH || !std::filesystem::is_directory(localPath, error))
			{
				AddFailure(result, FileError::Failed);
				return;
			}

			if (auto children = ListFolder(files, path, result))
			{
				for (const auto &child : *children)
				{
					Item(path, child, localPath, depth + 1);
				}
			}

			return;
		}

		// Reading a pipe or a device may never end.
		constexpr uint32_t TYPE_MASK = 0170000;
		constexpr uint32_t REGULAR_FILE = 0100000;
		constexpr uint32_t LINK = 0120000;
		auto type = item.permissions & TYPE_MASK;
		bool isOtherType = type != 0 && type != REGULAR_FILE && type != LINK;

		if (isOtherType || !written.insert(ToLower(localPath.wstring())).second
			|| (!replace && std::filesystem::exists(localPath, error)))
		{
			result.skipped++;
			return;
		}

		File(path, localPath);
	}

	// The file is only replaced once all of the new content has arrived.
	void File(const std::string &path, const std::filesystem::path &localPath)
	{
		auto partialPath = localPath;
		partialPath += L".part";

		wil::unique_hfile handle(CreateFileW(partialPath.c_str(), GENERIC_WRITE, 0, nullptr,
			CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));

		if (!handle)
		{
			AddFailure(result, FileError::Failed);
			return;
		}

		MarkAsDownloaded(partialPath);

		auto failure = files.Download(path,
			[&](const char *data, size_t size)
			{
				DWORD bytesWritten = 0;
				return !control.stopToken.stop_requested()
					&& WriteFile(handle.get(), data, static_cast<DWORD>(size), &bytesWritten,
						nullptr)
					&& bytesWritten == size;
			});
		handle.reset();

		if (!failure
			&& !MoveFileExW(partialPath.c_str(), localPath.c_str(),
				replace ? MOVEFILE_REPLACE_EXISTING : 0))
		{
			failure = FileError::Failed;
		}

		if (failure)
		{
			DeleteFileW(partialPath.c_str());
			AddFailure(result, *failure);
		}
		else
		{
			result.done++;
		}
	}
};

struct Upload
{
	RemoteFiles &files;
	const OperationControl &control;
	bool replace;
	OperationResult result;

	void Item(const std::filesystem::path &localPath, const std::string &folder, int depth)
	{
		if (ShouldStop(result, control))
		{
			return;
		}

		auto name = WideToUtf8(localPath.filename().wstring());
		auto path = AppendRemoteName(folder, name);
		ReportItem(control, name);

		std::error_code error;
		auto status = std::filesystem::symlink_status(localPath, error);

		if (std::filesystem::is_directory(status))
		{
			Folder(localPath, path, depth);
		}
		else if (std::filesystem::is_regular_file(status))
		{
			File(localPath, path);
		}
		else
		{
			// A link or junction may lead anywhere, e.g. back to the folder that's uploaded.
			result.skipped++;
		}
	}

	void Folder(const std::filesystem::path &localPath, const std::string &path, int depth)
	{
		if (auto failure = files.MakeFolder(path))
		{
			// A folder that's already there is filled.
			auto info = files.GetInfo(path);
			const auto *existing = std::get_if<RemoteFile>(&info);

			if (!existing || !existing->isDirectory)
			{
				AddFailure(result, *failure);
				return;
			}
		}

		std::error_code error;
		std::filesystem::directory_iterator iterator(localPath, error);

		if (error || depth >= MAX_DEPTH)
		{
			AddFailure(result, FileError::Failed);
			return;
		}

		for (; iterator != std::filesystem::directory_iterator(); iterator.increment(error))
		{
			Item(iterator->path(), path, depth + 1);
		}

		if (error)
		{
			AddFailure(result, FileError::Failed);
		}
	}

	void File(const std::filesystem::path &localPath, const std::string &path)
	{
		wil::unique_hfile handle(CreateFileW(localPath.c_str(), GENERIC_READ, FILE_SHARE_READ,
			nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));

		if (!handle)
		{
			AddFailure(result, FileError::Failed);
			return;
		}

		bool readFailed = false;
		auto failure = files.Upload(path,
			[&](char *buffer, size_t size) -> std::optional<size_t>
			{
				DWORD bytesRead = 0;

				if (control.stopToken.stop_requested())
				{
					return std::nullopt;
				}

				if (!ReadFile(handle.get(), buffer, static_cast<DWORD>(size), &bytesRead, nullptr))
				{
					readFailed = true;
					return std::nullopt;
				}

				return bytesRead;
			},
			replace);

		if (failure == FileError::AlreadyExists)
		{
			result.skipped++;
		}
		else if (failure)
		{
			AddFailure(result, readFailed ? FileError::Failed : *failure);
		}
		else
		{
			result.done++;
		}
	}
};

}

std::string AppendRemoteName(const std::string &folder, const std::string &name)
{
	return folder + (folder.ends_with('/') ? "" : "/") + name;
}

bool IsValidRemoteName(const std::wstring &name)
{
	return !name.empty() && name != L"." && name != L".."
		&& std::ranges::none_of(name,
			[](wchar_t c) { return c == '/' || c < 0x20 || (c >= 0x7F && c <= 0x9F); });
}

std::string GetNewFolderName(const std::vector<RemoteFile> &files)
{
	std::string name = "New folder";

	for (int i = 2;
		 std::ranges::any_of(files, [&name](const RemoteFile &file) { return file.name == name; });
		 i++)
	{
		name = std::format("New folder ({})", i);
	}

	return name;
}

OperationResult DeleteItems(RemoteFiles &files, const std::string &folder,
	const std::vector<RemoteFile> &items, const OperationControl &control)
{
	OperationResult result;

	for (const auto &item : items)
	{
		DeleteItem(files, folder, item, control, 0, result);
	}

	return result;
}

bool HasLocalConflicts(const std::vector<RemoteFile> &items,
	const std::filesystem::path &localFolder)
{
	return std::ranges::any_of(items,
		[&localFolder](const RemoteFile &item)
		{
			std::error_code error;
			return std::filesystem::exists(localFolder / GetLocalName(item.name), error);
		});
}

OperationResult DownloadItems(RemoteFiles &files, const std::string &folder,
	const std::vector<RemoteFile> &items, const std::filesystem::path &localFolder, bool replace,
	const OperationControl &control)
{
	Download download{ files, control, replace };

	for (const auto &item : items)
	{
		download.Item(folder, item, localFolder, 0);
	}

	return download.result;
}

bool HasRemoteConflicts(RemoteFiles &files, const std::vector<std::filesystem::path> &localItems,
	const std::string &folder)
{
	return std::ranges::any_of(localItems,
		[&](const std::filesystem::path &item)
		{
			auto path = AppendRemoteName(folder, WideToUtf8(item.filename().wstring()));
			return std::holds_alternative<RemoteFile>(files.GetInfo(path));
		});
}

OperationResult UploadItems(RemoteFiles &files,
	const std::vector<std::filesystem::path> &localItems, const std::string &folder, bool replace,
	const OperationControl &control)
{
	Upload upload{ files, control, replace };

	for (const auto &item : localItems)
	{
		upload.Item(item, folder, 0);
	}

	return upload.result;
}

void MarkAsDownloaded(const std::filesystem::path &file)
{
	auto stream = file.wstring() + L":Zone.Identifier";
	wil::unique_hfile handle(CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, nullptr));

	if (handle)
	{
		constexpr std::string_view content = "[ZoneTransfer]\r\nZoneId=3\r\n";
		DWORD written;
		WriteFile(handle.get(), content.data(), static_cast<DWORD>(content.size()), &written,
			nullptr);
	}
}

}
