// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/FilesApi.h"
#include "Plugins/FileHasher.h"
#include "Plugins/FileScanner.h"
#include "Plugins/TextExtractor.h"
#include "Runtime.h"
#include "RuntimeHelper.h"
#include "../Helper/FileOperations.h"
#include "../Helper/ShellHelper.h"
#include "../Helper/StringHelper.h"
#include <concurrencpp/concurrencpp.h>
#include <wil/resource.h>
#include <ShlObj.h>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <system_error>

namespace
{

std::string ErrnoMessage(int error)
{
	return std::generic_category().message(error);
}

concurrencpp::null_result ScanAsync(const Runtime *runtime, std::wstring path,
	Plugins::FileScanOptions options, std::function<void(const Plugins::FileScanResult &)> callback)
{
	co_await ResumeOnComStaThread(runtime);
	auto result = Plugins::ScanFolder(path, options);
	co_await ResumeOnUiThread(runtime);
	callback(result);
}

concurrencpp::null_result HashAsync(const Runtime *runtime, std::vector<std::wstring> paths,
	uint64_t maxBytes, std::stop_token stopToken,
	std::function<void(const std::vector<std::optional<std::string>> &)> callback)
{
	co_await ResumeOnComStaThread(runtime);

	std::vector<std::optional<std::string>> hashes;

	for (const auto &path : paths)
	{
		hashes.push_back(Plugins::HashFile(path, maxBytes, stopToken));
	}

	co_await ResumeOnUiThread(runtime);
	callback(hashes);
}

concurrencpp::null_result ExtractTextAsync(const Runtime *runtime, std::wstring path,
	Plugins::TextExtractionOptions options, std::stop_token stopToken,
	std::function<void(const Plugins::TextExtractionResult &)> callback)
{
	co_await ResumeOnComStaThread(runtime);
	auto result = Plugins::ExtractText(path, options, stopToken);
	co_await ResumeOnUiThread(runtime);
	callback(result);
}

// Returns either (value) or (nil, error).
template <typename T>
sol::variadic_results MakeResults(sol::this_state state, bool succeeded, const T &value,
	const std::string &error)
{
	sol::variadic_results results;

	if (succeeded)
	{
		results.push_back(sol::make_object(state, value));
	}
	else
	{
		results.push_back(sol::make_object(state, sol::nil));
		results.push_back(sol::make_object(state, error));
	}

	return results;
}

}

Plugins::FilesApi::FilesApi(const Runtime *runtime) : m_runtime(runtime)
{
}

Plugins::FilesApi::~FilesApi()
{
	// Without this, hashing a large file or reading a long scan could hold up the application when it's closed.
	m_stopSource.request_stop();
}

std::optional<std::string> Plugins::FilesApi::ReadText(const std::string &utf8Path,
	size_t maxBytes, std::string &error)
{
	std::wstring path = Utf8ToWide(utf8Path);

	if (path.empty())
	{
		error = "Path is empty.";
		return std::nullopt;
	}

	if (maxBytes == 0)
	{
		maxBytes = DEFAULT_MAX_BYTES;
	}

	// Don't allocate more than is needed when a large limit is passed in.
	std::error_code sizeError;
	auto fileSize = std::filesystem::file_size(path, sizeError);

	if (!sizeError && fileSize < maxBytes)
	{
		maxBytes = static_cast<size_t>(fileSize);
	}

	FILE *file = nullptr;
	errno_t openResult = _wfopen_s(&file, path.c_str(), L"rb");

	if (openResult != 0 || !file)
	{
		error = std::format("Failed to open '{}' for reading: {}", utf8Path,
			ErrnoMessage(openResult));
		return std::nullopt;
	}

	std::string content;
	content.resize(maxBytes);

	size_t bytesRead = std::fread(content.data(), 1, maxBytes, file);
	bool readFailed = std::ferror(file) != 0;
	int readError = errno;
	std::fclose(file);

	if (readFailed)
	{
		error = std::format("Failed to read '{}': {}", utf8Path, ErrnoMessage(readError));
		return std::nullopt;
	}

	content.resize(bytesRead);

	auto byteAt = [&content](size_t index)
	{ return static_cast<unsigned char>(content[index]); };

	if (content.size() >= 3 && byteAt(0) == 0xEF && byteAt(1) == 0xBB && byteAt(2) == 0xBF)
	{
		// UTF-8 byte order mark.
		content.erase(0, 3);
	}
	else if (content.size() >= 2 && byteAt(0) == 0xFF && byteAt(1) == 0xFE)
	{
		// UTF-16 little endian.
		size_t payloadSize = ((content.size() - 2) / 2) * 2;
		std::wstring wide(payloadSize / 2, L'\0');
		std::memcpy(wide.data(), content.data() + 2, payloadSize);
		content = WideToUtf8(wide);
	}
	else if (content.size() >= 2 && byteAt(0) == 0xFE && byteAt(1) == 0xFF)
	{
		// UTF-16 big endian.
		size_t payloadSize = ((content.size() - 2) / 2) * 2;
		std::wstring wide(payloadSize / 2, L'\0');

		for (size_t i = 0; i < wide.size(); i++)
		{
			wide[i] = static_cast<wchar_t>((byteAt(2 + i * 2) << 8) | byteAt(3 + i * 2));
		}

		content = WideToUtf8(wide);
	}

	return content;
}

bool Plugins::FilesApi::WriteText(const std::string &utf8Path, const std::string &content,
	std::string &error)
{
	std::wstring path = Utf8ToWide(utf8Path);

	if (path.empty())
	{
		error = "Path is empty.";
		return false;
	}

	FILE *file = nullptr;
	errno_t openResult = _wfopen_s(&file, path.c_str(), L"wb");

	if (openResult != 0 || !file)
	{
		error = std::format("Failed to open '{}' for writing: {}", utf8Path,
			ErrnoMessage(openResult));
		return false;
	}

	size_t bytesWritten =
		content.empty() ? 0 : std::fwrite(content.data(), 1, content.size(), file);
	bool writeFailed = bytesWritten != content.size();
	int writeError = errno;
	int closeResult = std::fclose(file);

	if (writeFailed)
	{
		error = std::format("Failed to write '{}': {}", utf8Path, ErrnoMessage(writeError));
		return false;
	}

	if (closeResult != 0)
	{
		error = std::format("Failed to close '{}': {}", utf8Path, ErrnoMessage(closeResult));
		return false;
	}

	return true;
}

sol::variadic_results Plugins::FilesApi::LuaReadText(sol::this_state state,
	const std::string &utf8Path, sol::optional<std::size_t> maxBytes)
{
	sol::state_view lua(state);
	sol::variadic_results results;

	std::string error;
	auto content = ReadText(utf8Path, maxBytes.value_or(DEFAULT_MAX_BYTES), error);

	if (content)
	{
		results.push_back(sol::make_object(lua, *content));
	}
	else
	{
		results.push_back(sol::make_object(lua, sol::nil));
		results.push_back(sol::make_object(lua, error));
	}

	return results;
}

sol::variadic_results Plugins::FilesApi::LuaWriteText(sol::this_state state,
	const std::string &utf8Path, const std::string &content)
{
	sol::state_view lua(state);
	sol::variadic_results results;

	std::string error;

	if (WriteText(utf8Path, content, error))
	{
		results.push_back(sol::make_object(lua, true));
	}
	else
	{
		results.push_back(sol::make_object(lua, sol::nil));
		results.push_back(sol::make_object(lua, error));
	}

	return results;
}

bool Plugins::FilesApi::Rename(const std::string &utf8Path, const std::string &newName,
	std::string &error)
{
	std::filesystem::path source = Utf8ToWide(utf8Path);
	std::wstring name = Utf8ToWide(newName);

	// Windows silently strips trailing dots and spaces, which would result in a different name.
	if (name.empty() || name.find_first_of(L"\\/:*?\"<>|") != std::wstring::npos
		|| std::ranges::any_of(name, [](wchar_t c) { return c < 32; }) || name.back() == L'.'
		|| name.back() == L' ')
	{
		error = std::format("'{}' is not a valid file name.", newName);
		return false;
	}

	if (!source.is_absolute() || !source.has_filename())
	{
		error = "An absolute path is required.";
		return false;
	}

	// Without MOVEFILE_REPLACE_EXISTING, this fails if the target exists.
	if (!MoveFileExW(source.c_str(), (source.parent_path() / name).c_str(), 0))
	{
		error = std::format("Failed to rename '{}': {}", utf8Path,
			std::system_category().message(static_cast<int>(GetLastError())));
		return false;
	}

	return true;
}

sol::variadic_results Plugins::FilesApi::LuaRename(sol::this_state state,
	const std::string &utf8Path, const std::string &newName)
{
	std::string error;
	bool succeeded = Rename(utf8Path, newName, error);
	return MakeResults(state, succeeded, true, error);
}

sol::variadic_results Plugins::FilesApi::LuaGetDataDirectory(sol::this_state state)
{
	wil::unique_cotaskmem_string localAppData;
	HRESULT hr = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData);

	if (FAILED(hr))
	{
		return MakeResults(state, false, "", "The local application data folder wasn't found.");
	}

	auto directory = std::filesystem::path(localAppData.get()) / L"Explorer++" / L"PluginData";
	std::error_code error;
	std::filesystem::create_directories(directory, error);

	return MakeResults(state, !error, WideToUtf8(directory.wstring()),
		"The plugin data folder couldn't be created.");
}

void Plugins::FilesApi::Scan(const std::string &utf8Path, sol::table options,
	sol::protected_function callback)
{
	FileScanOptions scanOptions;
	scanOptions.recursive = options.get_or("recursive", scanOptions.recursive);
	scanOptions.maxItems = options.get_or("maxItems", scanOptions.maxItems);

	if (sol::optional<sol::table> excludeFolders = options["excludeFolders"])
	{
		for (size_t i = 1; i <= excludeFolders->size(); i++)
		{
			scanOptions.excludeFolders.push_back(
				Utf8ToWide(excludeFolders->get<std::string>(i)));
		}
	}

	int requestId = m_nextRequestId++;
	m_scanCallbacks.insert_or_assign(requestId, std::move(callback));

	ScanAsync(m_runtime, Utf8ToWide(utf8Path), std::move(scanOptions),
		[weak = weak_from_this(), requestId](const FileScanResult &result)
		{
			if (auto self = weak.lock())
			{
				self->InvokeScanCallback(requestId, result);
			}
		});
}

void Plugins::FilesApi::InvokeScanCallback(int requestId, const FileScanResult &result)
{
	auto node = m_scanCallbacks.extract(requestId);

	if (node.empty())
	{
		return;
	}

	auto &callback = node.mapped();
	sol::protected_function_result callbackResult;

	if (!result.error.empty())
	{
		callbackResult = callback(sol::nil, result.error);
	}
	else
	{
		sol::state_view lua(callback.lua_state());
		auto items = lua.create_table(static_cast<int>(result.items.size()), 0);

		for (size_t i = 0; i < result.items.size(); i++)
		{
			const auto &item = result.items[i];
			auto extension = std::filesystem::path(item.name).extension().wstring();
			items.raw_set(i + 1,
				lua.create_table_with("name", WideToUtf8(item.name), "path", WideToUtf8(item.path),
					"extension", WideToUtf8(extension), "isFolder", item.isFolder, "isOffline",
					item.isOffline, "size", item.size,
					"modified", item.modified));
		}

		callbackResult = callback(lua.create_table_with("items", items, "truncated",
			result.truncated, "unreadableFolders", result.unreadableFolders));
	}

	if (!callbackResult.valid())
	{
		sol::error error = callbackResult;
		LOG(WARNING) << "Scan callback failed: " << error.what();
	}
}

void Plugins::FilesApi::Hash(sol::table utf8Paths, uint64_t maxBytes,
	sol::protected_function callback)
{
	std::vector<std::wstring> paths;

	for (size_t i = 1; i <= utf8Paths.size(); i++)
	{
		paths.push_back(Utf8ToWide(utf8Paths.get<std::string>(i)));
	}

	int requestId = m_nextRequestId++;
	m_hashCallbacks.insert_or_assign(requestId, std::move(callback));

	HashAsync(m_runtime, std::move(paths), maxBytes, m_stopSource.get_token(),
		[weak = weak_from_this(), requestId](const std::vector<std::optional<std::string>> &hashes)
		{
			if (auto self = weak.lock())
			{
				self->InvokeHashCallback(requestId, hashes);
			}
		});
}

void Plugins::FilesApi::InvokeHashCallback(int requestId,
	const std::vector<std::optional<std::string>> &hashes)
{
	auto node = m_hashCallbacks.extract(requestId);

	if (node.empty())
	{
		return;
	}

	auto &callback = node.mapped();
	auto table = sol::state_view(callback.lua_state()).create_table();

	for (const auto &hash : hashes)
	{
		if (hash)
		{
			table.add(*hash);
		}
		else
		{
			table.add(false);
		}
	}

	sol::protected_function_result callbackResult = callback(table);

	if (!callbackResult.valid())
	{
		sol::error error = callbackResult;
		LOG(WARNING) << "Hash callback failed: " << error.what();
	}
}

void Plugins::FilesApi::ExtractText(const std::string &utf8Path, sol::table options,
	sol::protected_function callback)
{
	TextExtractionOptions extractionOptions;
	extractionOptions.maxBytes = options.get_or("maxBytes", extractionOptions.maxBytes);
	extractionOptions.ocr = options.get_or("ocr", extractionOptions.ocr);
	extractionOptions.maxOcrPages = options.get_or("maxOcrPages", extractionOptions.maxOcrPages);

	int requestId = m_nextRequestId++;
	m_extractCallbacks.insert_or_assign(requestId, std::move(callback));

	ExtractTextAsync(m_runtime, Utf8ToWide(utf8Path), extractionOptions, m_stopSource.get_token(),
		[weak = weak_from_this(), requestId](const TextExtractionResult &result)
		{
			if (auto self = weak.lock())
			{
				self->InvokeExtractCallback(requestId, result);
			}
		});
}

void Plugins::FilesApi::InvokeExtractCallback(int requestId, const TextExtractionResult &result)
{
	auto node = m_extractCallbacks.extract(requestId);

	if (node.empty())
	{
		return;
	}

	auto &callback = node.mapped();
	sol::protected_function_result callbackResult;

	if (!result.error.empty())
	{
		callbackResult = callback(sol::nil, result.error);
	}
	else
	{
		const char *source = result.source == TextSource::Ocr ? "ocr"
			: result.source == TextSource::Document			  ? "document"
															  : "text";
		callbackResult = callback(result.text,
			sol::state_view(callback.lua_state())
				.create_table_with("source", source, "truncated", result.truncated));
	}

	if (!callbackResult.valid())
	{
		sol::error error = callbackResult;
		LOG(WARNING) << "Extract text callback failed: " << error.what();
	}
}

bool Plugins::FilesApi::Move(const std::string &utf8Path, const std::string &utf8Folder,
	std::string &error)
{
	std::filesystem::path source = Utf8ToWide(utf8Path);
	std::filesystem::path folder = Utf8ToWide(utf8Folder);

	if (!source.is_absolute() || !source.has_filename() || !folder.is_absolute())
	{
		error = "Absolute paths are required.";
		return false;
	}

	// Without MOVEFILE_REPLACE_EXISTING, this fails if the target exists.
	if (!MoveFileExW(source.c_str(), (folder / source.filename()).c_str(), 0))
	{
		error = std::format("Failed to move '{}': {}", utf8Path,
			std::system_category().message(static_cast<int>(GetLastError())));
		return false;
	}

	return true;
}

sol::variadic_results Plugins::FilesApi::LuaMove(sol::this_state state, const std::string &utf8Path,
	const std::string &utf8Folder)
{
	std::string error;
	bool succeeded = Move(utf8Path, utf8Folder, error);
	return MakeResults(state, succeeded, true, error);
}

bool Plugins::FilesApi::CreateFolder(const std::string &utf8Path, std::string &error)
{
	std::filesystem::path path = Utf8ToWide(utf8Path);
	std::error_code errorCode;

	if (!path.is_absolute())
	{
		error = "An absolute path is required.";
		return false;
	}

	std::filesystem::create_directory(path, errorCode);

	if (!std::filesystem::is_directory(path))
	{
		error = std::format("Failed to create the folder '{}'.", utf8Path);
		return false;
	}

	return true;
}

sol::variadic_results Plugins::FilesApi::LuaCreateFolder(sol::this_state state,
	const std::string &utf8Path)
{
	std::string error;
	bool succeeded = CreateFolder(utf8Path, error);
	return MakeResults(state, succeeded, true, error);
}

int Plugins::FilesApi::Recycle(sol::table utf8Paths)
{
	std::vector<std::wstring> paths;
	std::vector<unique_pidl_absolute> pidls;
	std::vector<PCIDLIST_ABSOLUTE> rawPidls;

	for (size_t i = 1; i <= utf8Paths.size(); i++)
	{
		std::wstring path = Utf8ToWide(utf8Paths.get<std::string>(i));
		unique_pidl_absolute pidl;

		if (SUCCEEDED(SHParseDisplayName(path.c_str(), nullptr, wil::out_param(pidl), 0, nullptr)))
		{
			rawPidls.push_back(pidl.get());
			pidls.push_back(std::move(pidl));
			paths.push_back(std::move(path));
		}
	}

	if (rawPidls.empty())
	{
		return 0;
	}

	FileOperations::DeleteFiles(GetActiveWindow(), rawPidls, false, false);

	// The operation can be partly cancelled, so what matters is what's actually gone.
	return static_cast<int>(std::ranges::count_if(paths, [](const std::wstring &path)
		{ return GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES; }));
}
