// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <sol/sol.hpp>
#include <cstddef>
#include <memory>
#include <stop_token>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class Runtime;

namespace Plugins
{

struct FileScanResult;
struct TextExtractionResult;

// Exposes simple file helpers through the files.* Lua API. Paths and file contents are
// UTF-8 strings.
class FilesApi : public std::enable_shared_from_this<FilesApi>
{
public:
	static constexpr size_t DEFAULT_MAX_BYTES = 65536;

	explicit FilesApi(const Runtime *runtime);
	~FilesApi();

	// Reads at most maxBytes from the file at utf8Path. Returns the content, or std::nullopt with
	// error set on failure. UTF-8 and UTF-16 byte order marks are handled.
	static std::optional<std::string> ReadText(const std::string &utf8Path, size_t maxBytes,
		std::string &error);

	// Writes content to the file at utf8Path, overwriting any existing file.
	bool WriteText(const std::string &utf8Path, const std::string &content, std::string &error);

	// Lua-facing wrappers. Return (content) or (nil, error), and (true) or (nil, error).
	sol::variadic_results LuaReadText(sol::this_state state, const std::string &utf8Path,
		sol::optional<std::size_t> maxBytes);
	sol::variadic_results LuaWriteText(sol::this_state state, const std::string &utf8Path,
		const std::string &content);

	// Renames a file or folder within its current folder. newName can't contain a path and an
	// existing item is never overwritten.
	bool Rename(const std::string &utf8Path, const std::string &newName, std::string &error);
	sol::variadic_results LuaRename(sol::this_state state, const std::string &utf8Path,
		const std::string &newName);

	// Returns a per-user folder in which plugins can store their data, creating it if necessary.
	sol::variadic_results LuaGetDataDirectory(sol::this_state state);

	// Lists a folder on a background thread. options: { recursive = true, maxItems = 2000,
	// excludeFolders = { "name", ... } }. callback is called on the UI thread, as callback(result) or
	// callback(nil, error). result is { items, truncated, unreadableFolders } and each item has the
	// fields name, path, extension, isFolder, isOffline, size and modified.
	void Scan(const std::string &utf8Path, sol::table options, sol::protected_function callback);

	// Calculates the SHA-256 hash of the first maxBytes bytes of each file, on a background thread.
	// callback is called on the UI thread, as callback(hashes), where hashes is an array with a
	// string for each file, or false if the file couldn't be read.
	void Hash(sol::table utf8Paths, uint64_t maxBytes, sol::protected_function callback);

	// Extracts the text of a file on a background thread. Handles text files, documents (e.g. PDF and
	// Word), images and scanned PDFs. options: { maxBytes = 65536, ocr = true, maxOcrPages = 20 }.
	// callback is called on the UI thread, as callback(text, { source, truncated }), where source is
	// "text", "document" or "ocr", or callback(nil, error).
	void ExtractText(const std::string &utf8Path, sol::table options,
		sol::protected_function callback);

	// Moves a file into an existing folder, keeping its name. An existing item is never overwritten.
	bool Move(const std::string &utf8Path, const std::string &utf8Folder, std::string &error);
	sol::variadic_results LuaMove(sol::this_state state, const std::string &utf8Path,
		const std::string &utf8Folder);

	// Creates a folder. Succeeds if the folder already exists. The parent folder must exist.
	bool CreateFolder(const std::string &utf8Path, std::string &error);
	sol::variadic_results LuaCreateFolder(sol::this_state state, const std::string &utf8Path);

	// Moves items to the Recycle Bin. Windows asks the user first if an item can't be recycled and
	// would be permanently deleted instead. Returns the number of items that are gone afterwards.
	int Recycle(sol::table utf8Paths);

private:
	void InvokeHashCallback(int requestId, const std::vector<std::optional<std::string>> &hashes);
	void InvokeExtractCallback(int requestId, const TextExtractionResult &result);
	void InvokeScanCallback(int requestId, const FileScanResult &result);

	const Runtime *const m_runtime;
	int m_nextRequestId = 1;
	std::unordered_map<int, sol::protected_function> m_scanCallbacks;
	std::unordered_map<int, sol::protected_function> m_hashCallbacks;
	std::unordered_map<int, sol::protected_function> m_extractCallbacks;

	// Used to stop background work that can take a long time, when the plugin is unloaded.
	std::stop_source m_stopSource;
};

}
