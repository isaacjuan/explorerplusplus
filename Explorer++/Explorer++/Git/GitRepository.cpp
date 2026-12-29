// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitRepository.h"
#include "../Helper/StringHelper.h"
#include <git2.h>
#include <wil/resource.h>
#include <algorithm>
#include <format>
#include <map>
#include <memory>

#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "rpcrt4.lib")
#pragma comment(lib, "secur32.lib")
#pragma comment(lib, "ws2_32.lib")

namespace Git
{

namespace
{

constexpr size_t MAX_CHANGES_SIZE = 200 * 1024;

// Larger files are reported as binary, rather than being compared.
constexpr git_off_t MAX_COMPARED_FILE_SIZE = 1024 * 1024;

template <auto Free>
struct Deleter
{
	template <typename T>
	void operator()(T *object) const
	{
		Free(object);
	}
};

using RepositoryPtr = std::unique_ptr<git_repository, Deleter<git_repository_free>>;
using ReferencePtr = std::unique_ptr<git_reference, Deleter<git_reference_free>>;
using ObjectPtr = std::unique_ptr<git_object, Deleter<git_object_free>>;
using IndexPtr = std::unique_ptr<git_index, Deleter<git_index_free>>;
using DiffPtr = std::unique_ptr<git_diff, Deleter<git_diff_free>>;

// Passes the address of a raw pointer to a function that creates an object.
template <typename Ptr, typename Function>
int Create(Ptr &output, Function function)
{
	typename Ptr::pointer object = nullptr;
	int result = function(&object);
	output.reset(object);
	return result;
}

void InitializeLibrary()
{
	// This is never shut down, as requests can still be running when the application exits.
	static const int result = git_libgit2_init();
	UNREFERENCED_PARAMETER(result);
}

std::wstring GetLastGitError()
{
	const auto *error = git_error_last();
	return error && error->message ? Utf8ToWide(error->message) : L"Unknown error";
}

std::wstring ToNativePath(const char *path)
{
	auto nativePath = Utf8ToWide(path);
	std::ranges::replace(nativePath, '/', '\\');
	return nativePath;
}

std::wstring ToFolderPath(const char *path)
{
	auto folder = ToNativePath(path);

	// The backslash is needed in the case of a drive.
	if (folder.size() > 3 && folder.ends_with('\\'))
	{
		folder.pop_back();
	}

	return folder;
}

int OpenRepository(RepositoryPtr &repository, const std::wstring &folder, unsigned int flags)
{
	InitializeLibrary();
	return Create(repository, [&](git_repository **output)
		{ return git_repository_open_ext(output, WideToUtf8(folder).c_str(), flags, nullptr); });
}

std::wstring GetShortId(const git_oid *id)
{
	char text[8];
	git_oid_tostr(text, sizeof(text), id);
	return Utf8ToWide(text);
}

void ReadBranch(git_repository *repository, bool readUpstream, RepositoryStatus &status)
{
	ReferencePtr head;
	int result = Create(head,
		[&](git_reference **output) { return git_repository_head(output, repository); });

	if (result == GIT_EUNBORNBRANCH)
	{
		// There are no commits yet.
		if (Create(head, [&](git_reference **output)
				{ return git_reference_lookup(output, repository, "HEAD"); })
			== 0)
		{
			const char *target = git_reference_symbolic_target(head.get());
			std::wstring branch = target ? Utf8ToWide(target) : L"";
			constexpr std::wstring_view prefix = L"refs/heads/";
			status.branch = branch.starts_with(prefix) ? branch.substr(prefix.size()) : branch;
		}

		return;
	}

	if (result != 0)
	{
		status.error = GetLastGitError();
		return;
	}

	if (git_repository_head_detached(repository) == 1)
	{
		status.branch = GetShortId(git_reference_target(head.get()));
		return;
	}

	status.branch = Utf8ToWide(git_reference_shorthand(head.get()));

	if (!readUpstream)
	{
		return;
	}

	ReferencePtr upstream;

	if (Create(upstream,
			[&](git_reference **output) { return git_branch_upstream(output, head.get()); })
		!= 0)
	{
		return;
	}

	size_t ahead;
	size_t behind;

	if (git_reference_target(head.get()) && git_reference_target(upstream.get())
		&& git_graph_ahead_behind(&ahead, &behind, repository, git_reference_target(head.get()),
			   git_reference_target(upstream.get()))
			== 0)
	{
		status.ahead = ahead;
		status.behind = behind;
	}
}

int StopIfRequested(const git_diff *, const char *, const char *, void *payload)
{
	return static_cast<std::stop_token *>(payload)->stop_requested() ? GIT_EUSER : 0;
}

git_diff_options CreateDiffOptions(std::stop_token *stopToken)
{
	git_diff_options options;
	git_diff_options_init(&options, GIT_DIFF_OPTIONS_VERSION);
	options.flags = GIT_DIFF_INCLUDE_TYPECHANGE;
	options.progress_cb = StopIfRequested;
	options.payload = stopToken;
	return options;
}

// The tree is empty if there are no commits yet.
int GetHeadTree(ObjectPtr &tree, git_repository *repository)
{
	int result = Create(tree,
		[&](git_object **output) { return git_revparse_single(output, repository, "HEAD^{tree}"); });
	return result == GIT_ENOTFOUND && git_repository_head_unborn(repository) == 1 ? 0 : result;
}

ChangeType GetChangeType(git_delta_t delta)
{
	switch (delta)
	{
	case GIT_DELTA_ADDED:
		return ChangeType::Added;
	case GIT_DELTA_DELETED:
		return ChangeType::Deleted;
	case GIT_DELTA_UNTRACKED:
		return ChangeType::Untracked;
	case GIT_DELTA_TYPECHANGE:
		return ChangeType::TypeChanged;
	case GIT_DELTA_CONFLICTED:
		return ChangeType::Conflicted;
	default:
		return ChangeType::Modified;
	}
}

void AddFiles(const git_diff *diff, bool staged, std::map<std::string, ChangedFile> &files)
{
	for (size_t i = 0; i < git_diff_num_deltas(diff); i++)
	{
		const auto *delta = git_diff_get_delta(diff, i);
		const char *path = delta->new_file.path ? delta->new_file.path : delta->old_file.path;
		auto type = GetChangeType(delta->status);
		auto [itr, inserted] = files.try_emplace(path);
		auto &file = itr->second;

		// A file can be in both sets. A new file that was changed after it was staged is still new.
		if (inserted || type == ChangeType::Conflicted
			|| (type == ChangeType::Deleted && file.type != ChangeType::Conflicted))
		{
			file.type = type;
		}

		file.path = ToNativePath(path);
		(staged ? file.staged : file.unstaged) = true;
	}
}

// git_status_list_new() does the same, but can't be stopped.
int ReadFiles(git_repository *repository, std::stop_token stopToken, RepositoryStatus &status)
{
	ObjectPtr tree;
	IndexPtr index;
	DiffPtr staged;
	DiffPtr unstaged;
	auto options = CreateDiffOptions(&stopToken);
	int result = GetHeadTree(tree, repository);

	if (result == 0)
	{
		result = Create(index,
			[&](git_index **output) { return git_repository_index(output, repository); });
	}

	if (result == 0)
	{
		result = Create(staged,
			[&](git_diff **output)
			{
				return git_diff_tree_to_index(output, repository,
					reinterpret_cast<git_tree *>(tree.get()), index.get(), &options);
			});
	}

	if (result == 0)
	{
		options.flags |= GIT_DIFF_INCLUDE_UNTRACKED;
		result = Create(unstaged, [&](git_diff **output)
			{ return git_diff_index_to_workdir(output, repository, index.get(), &options); });
	}

	if (result != 0)
	{
		return result;
	}

	std::map<std::string, ChangedFile> files;
	AddFiles(staged.get(), true, files);
	AddFiles(unstaged.get(), false, files);

	for (auto &[path, file] : files)
	{
		status.files.push_back(std::move(file));
	}

	status.filesChecked = true;
	return 0;
}

bool IsInCloudFolder(const std::wstring &folder)
{
	// This function isn't available in versions of Windows before 10.
	using GetSyncRootInfo = HRESULT(WINAPI *)(LPCWSTR path, int infoClass, void *buffer,
		DWORD bufferLength, DWORD *returnedLength);
	constexpr int CLOUD_SYNC_ROOT_INFO_BASIC = 0;

	static const wil::unique_hmodule module(
		LoadLibraryEx(L"cldapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
	static const auto getSyncRootInfo = module
		? reinterpret_cast<GetSyncRootInfo>(GetProcAddress(module.get(), "CfGetSyncRootInfoByPath"))
		: nullptr;

	if (!getSyncRootInfo)
	{
		return false;
	}

	BYTE buffer[64];
	DWORD length;
	HRESULT hr = getSyncRootInfo(folder.c_str(), CLOUD_SYNC_ROOT_INFO_BASIC, buffer, sizeof(buffer),
		&length);
	return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_MORE_DATA)
		|| hr == HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
}

// Git doesn't know the encoding of a file. Text that isn't valid UTF-8 is most likely in the encoding
// that's used by older programs on this machine.
std::wstring DecodeLine(const std::string &text)
{
	auto size = static_cast<int>(text.size());

	if (size == 0 || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0) > 0)
	{
		return Utf8ToWide(text);
	}

	std::wstring decoded(MultiByteToWideChar(CP_ACP, 0, text.data(), size, nullptr, 0), L'\0');
	MultiByteToWideChar(CP_ACP, 0, text.data(), size, decoded.data(),
		static_cast<int>(decoded.size()));
	return decoded;
}

struct ChangesReader
{
	std::vector<ChangedLine> lines;
	size_t size = 0;
	std::string path;
	bool showPaths = false;
	std::stop_token stopToken;
};

int AddChangesLine(const git_diff_delta *delta, const git_diff_hunk *, const git_diff_line *line,
	void *payload)
{
	auto &changes = *static_cast<ChangesReader *>(payload);

	if (changes.stopToken.stop_requested() || changes.size >= MAX_CHANGES_SIZE)
	{
		return GIT_EUSER;
	}

	const char *path = delta->new_file.path ? delta->new_file.path : delta->old_file.path;

	if (changes.showPaths && changes.path != path)
	{
		changes.path = path;

		if (!changes.lines.empty())
		{
			changes.lines.push_back({ ChangedLineType::Message, L"" });
		}

		changes.lines.push_back({ ChangedLineType::File, Utf8ToWide(path) });
	}

	ChangedLine changedLine;

	switch (line->origin)
	{
	case GIT_DIFF_LINE_FILE_HDR:
		// This only has the names and IDs that Git uses internally.
		return 0;

	case GIT_DIFF_LINE_BINARY:
		changes.lines.push_back({ ChangedLineType::Message,
			L"This is a binary or very large file, so its content isn't compared." });
		return 0;

	case GIT_DIFF_LINE_HUNK_HDR:
		changedLine.type = ChangedLineType::Section;
		break;

	case GIT_DIFF_LINE_CONTEXT:
		changedLine.type = ChangedLineType::Unchanged;
		break;

	case GIT_DIFF_LINE_ADDITION:
		changedLine.type = ChangedLineType::Added;
		break;

	case GIT_DIFF_LINE_DELETION:
		changedLine.type = ChangedLineType::Deleted;
		break;

	default:
		// There's no line break at the end of the file.
		changedLine.type = ChangedLineType::Message;
		break;
	}

	if (changedLine.type != ChangedLineType::Section && changedLine.type != ChangedLineType::Message)
	{
		// This is -1 if the line doesn't exist in that version.
		changedLine.oldNumber = (std::max)(line->old_lineno, 0);
		changedLine.newNumber = (std::max)(line->new_lineno, 0);
	}

	// A single line can be larger than the limit.
	std::string text(line->content, (std::min)(line->content_len, MAX_CHANGES_SIZE));
	auto isLineBreak = [](char c) { return c == '\r' || c == '\n'; };

	while (!text.empty() && isLineBreak(text.back()))
	{
		text.pop_back();
	}

	while (!text.empty() && isLineBreak(text.front()))
	{
		text.erase(0, 1);
	}

	changes.size += text.size() + 1;
	changedLine.text = DecodeLine(text);
	changes.lines.push_back(std::move(changedLine));
	return 0;
}

}

bool IsSlowLocation(const std::wstring &folder)
{
	wchar_t volume[MAX_PATH];

	if (folder.starts_with(L"\\\\")
		|| (GetVolumePathName(folder.c_str(), volume, static_cast<DWORD>(std::size(volume)))
			&& GetDriveType(volume) == DRIVE_REMOTE))
	{
		return true;
	}

	return IsInCloudFolder(folder);
}

std::optional<RepositoryStatus> ReadStatus(const std::wstring &folder,
	const std::set<std::wstring> &slowRootsToCheck, std::stop_token stopToken)
{
	// Some folders only exist in the shell (e.g. a folder in a .zip file).
	if (!PathIsDirectory(folder.c_str()))
	{
		return std::nullopt;
	}

	RepositoryPtr repository;
	int result = OpenRepository(repository, folder, 0);

	if (stopToken.stop_requested() || result == GIT_ENOTFOUND)
	{
		return std::nullopt;
	}

	RepositoryStatus status;

	if (result == GIT_EOWNER)
	{
		// Git refuses these as well, since the settings in a repository can be harmful.
		status.root = folder;
		status.error = L"This repository belongs to another user, so it isn't read. If you trust it, "
					   L"add it to safe.directory in the settings of Git.";
		return status;
	}

	if (result != 0)
	{
		status.root = folder;
		status.error = GetLastGitError();
		return status;
	}

	const char *root = git_repository_workdir(repository.get());

	if (!root)
	{
		// A bare repository has no files that could have been changed.
		return std::nullopt;
	}

	status.root = ToFolderPath(root);
	status.dataFolder = ToFolderPath(git_repository_commondir(repository.get()));

	bool checkFiles = slowRootsToCheck.contains(status.root) || !IsSlowLocation(status.root);
	ReadBranch(repository.get(), checkFiles, status);

	if (checkFiles && status.error.empty() && !stopToken.stop_requested()
		&& ReadFiles(repository.get(), stopToken, status) != 0)
	{
		status.error = GetLastGitError();
	}

	if (stopToken.stop_requested())
	{
		return std::nullopt;
	}

	return status;
}

std::vector<ChangedLine> ReadChanges(const std::wstring &root, const std::wstring &path,
	std::stop_token stopToken)
{
	RepositoryPtr repository;

	if (OpenRepository(repository, root, GIT_REPOSITORY_OPEN_NO_SEARCH) != 0)
	{
		return { { ChangedLineType::Message, GetLastGitError() } };
	}

	auto gitPath = WideToUtf8(path);
	std::ranges::replace(gitPath, '\\', '/');
	char *pathspec = gitPath.data();

	auto options = CreateDiffOptions(&stopToken);
	options.flags |= GIT_DIFF_DISABLE_PATHSPEC_MATCH | GIT_DIFF_INCLUDE_UNTRACKED
		| GIT_DIFF_RECURSE_UNTRACKED_DIRS | GIT_DIFF_SHOW_UNTRACKED_CONTENT;
	options.pathspec = { &pathspec, 1 };
	options.max_size = MAX_COMPARED_FILE_SIZE;

	ObjectPtr tree;
	DiffPtr diff;

	if (GetHeadTree(tree, repository.get()) != 0
		|| Create(diff,
			   [&](git_diff **output)
			   {
				   return git_diff_tree_to_workdir_with_index(output, repository.get(),
					   reinterpret_cast<git_tree *>(tree.get()), &options);
			   })
			!= 0)
	{
		return { { ChangedLineType::Message, GetLastGitError() } };
	}

	ChangesReader changes;
	changes.showPaths = git_diff_num_deltas(diff.get()) > 1;
	changes.stopToken = stopToken;
	int result = git_diff_print(diff.get(), GIT_DIFF_FORMAT_PATCH, AddChangesLine, &changes);

	if (result != 0 && result != GIT_EUSER)
	{
		return { { ChangedLineType::Message, GetLastGitError() } };
	}

	if (changes.lines.empty())
	{
		return { { ChangedLineType::Message, L"There are no changes in the content." } };
	}

	if (result == GIT_EUSER)
	{
		changes.lines.push_back(
			{ ChangedLineType::Message, L"(The rest of the changes isn't shown.)" });
	}

	return std::move(changes.lines);
}

}
