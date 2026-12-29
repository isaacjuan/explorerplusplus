// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Git/GitItemStates.h"
#include "Git/GitRepository.h"
#include "Git/GitStatusText.h"
#include "ScopedTestDir.h"
#include "../Helper/StringHelper.h"
#include <git2.h>
#include <gtest/gtest.h>
#include <algorithm>
#include <filesystem>
#include <fstream>

using namespace Git;

// Each test uses a real repository in a temporary folder.
class GitRepositoryTest : public testing::Test
{
protected:
	void SetUp() override
	{
		git_libgit2_init();
		m_root = std::filesystem::weakly_canonical(m_testDir.GetPath()) / L"repository \u00e9";
		git_repository_init_options options;
		git_repository_init_options_init(&options, GIT_REPOSITORY_INIT_OPTIONS_VERSION);
		options.flags = GIT_REPOSITORY_INIT_MKPATH;
		options.initial_head = "main";
		ASSERT_EQ(git_repository_init_ext(&m_repository, ToUtf8(m_root).c_str(), &options), 0);
	}

	void TearDown() override
	{
		git_repository_free(m_repository);
		git_libgit2_shutdown();
	}

	static std::string ToUtf8(const std::filesystem::path &path)
	{
		return WideToUtf8(path.wstring());
	}

	void Write(const std::wstring &name, const std::string &content)
	{
		auto path = m_root / name;
		std::filesystem::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << content;
	}

	void Stage(const std::string &path)
	{
		git_index *index;
		ASSERT_EQ(git_repository_index(&index, m_repository), 0);
		ASSERT_EQ(git_index_add_bypath(index, path.c_str()), 0);
		ASSERT_EQ(git_index_write(index), 0);
		git_index_free(index);
	}

	git_oid Commit(const char *reference = "HEAD")
	{
		git_index *index;
		git_repository_index(&index, m_repository);
		git_index_read(index, true);
		git_oid treeId;
		EXPECT_EQ(git_index_write_tree(&treeId, index), 0);
		git_index_free(index);

		git_tree *tree;
		EXPECT_EQ(git_tree_lookup(&tree, m_repository, &treeId), 0);
		git_signature *signature;
		EXPECT_EQ(git_signature_new(&signature, "Test", "test@example.com", 1'000'000'000, 0), 0);

		git_oid parentId;
		git_commit *parent = nullptr;

		if (git_reference_name_to_id(&parentId, m_repository, "HEAD") == 0)
		{
			git_commit_lookup(&parent, m_repository, &parentId);
		}

		const git_commit *parents[] = { parent };
		git_oid commitId;
		EXPECT_EQ(git_commit_create(&commitId, m_repository, reference, signature, signature,
					  nullptr, "Test", tree, parent ? 1 : 0, parents),
			0);
		git_commit_free(parent);
		git_signature_free(signature);
		git_tree_free(tree);
		return commitId;
	}

	RepositoryStatus Read(const std::filesystem::path &folder)
	{
		auto status = ReadStatus(folder.wstring(), {}, {});
		EXPECT_TRUE(status);
		return status.value_or(RepositoryStatus{});
	}

	ScopedTestDir m_testDir;
	std::filesystem::path m_root;
	git_repository *m_repository = nullptr;
};

TEST_F(GitRepositoryTest, NotInRepository)
{
	EXPECT_EQ(ReadStatus(m_root.parent_path().wstring(), {}, {}), std::nullopt);
	EXPECT_EQ(ReadStatus((m_root / L"missing").wstring() + L"?", {}, {}), std::nullopt);
}

TEST_F(GitRepositoryTest, NoCommits)
{
	Write(L"new.txt", "a");
	Write(L"staged.txt", "a");
	Stage("staged.txt");

	auto status = Read(m_root);
	EXPECT_EQ(status.root, m_root.wstring());
	EXPECT_EQ(status.dataFolder, (m_root / L".git").wstring());
	EXPECT_EQ(status.branch, L"main");
	EXPECT_EQ(status.error, L"");
	EXPECT_EQ(status.files,
		(std::vector<ChangedFile>{ { L"new.txt", ChangeType::Untracked, false, true },
			{ L"staged.txt", ChangeType::Added, true, false } }));
	EXPECT_EQ(ReadChanges(m_root.wstring(), L"staged.txt", {}).substr(0, 2), L"@@");
}

TEST_F(GitRepositoryTest, Changes)
{
	for (const char *name : { "deleted.txt", "modified.txt", "partly.txt", "same.txt" })
	{
		Write(Utf8ToWide(name), "one\ntwo\n");
		Stage(name);
	}
	Write(L".gitignore", "*.log\n");
	Stage(".gitignore");
	Write(L"sub/file \u00e9.txt", "one\n");
	Stage("sub/file \xC3\xA9.txt");
	Commit();
	EXPECT_TRUE(Read(m_root).files.empty());

	std::filesystem::remove(m_root / L"deleted.txt");
	Write(L"modified.txt", "one\nthree\n");
	Write(L"partly.txt", "one\nthree\n");
	Stage("partly.txt");
	Write(L"partly.txt", "one\nfour\n");
	Write(L"sub/file \u00e9.txt", "two\n");
	Write(L"ignored.log", "a");
	Write(L"folder/a.txt", "a\n");
	Write(L"folder/b.txt", "b\n");

	// The status is for the whole repository, no matter which of its folders is used.
	auto status = Read(m_root / L"sub");
	EXPECT_EQ(status.root, m_root.wstring());
	EXPECT_TRUE(status.filesChecked);
	EXPECT_EQ(status.files,
		(std::vector<ChangedFile>{ { L"deleted.txt", ChangeType::Deleted, false, true },
			{ L"folder\\", ChangeType::Untracked, false, true },
			{ L"modified.txt", ChangeType::Modified, false, true },
			{ L"partly.txt", ChangeType::Modified, true, true },
			{ L"sub\\file \u00e9.txt", ChangeType::Modified, false, true } }));

	auto root = m_root.wstring();
	auto changes = ReadChanges(root, L"modified.txt", {});
	EXPECT_NE(changes.find(L"  one\n- two\n+ three\n"), std::wstring::npos) << WideToUtf8(changes);

	// This is relative to the last commit, so what was staged in between isn't shown.
	changes = ReadChanges(root, L"partly.txt", {});
	EXPECT_NE(changes.find(L"- two\n+ four\n"), std::wstring::npos) << WideToUtf8(changes);
	EXPECT_EQ(changes.find(L"three"), std::wstring::npos);

	changes = ReadChanges(root, L"sub\\file \u00e9.txt", {});
	EXPECT_NE(changes.find(L"- one\n+ two\n"), std::wstring::npos) << WideToUtf8(changes);

	changes = ReadChanges(root, L"folder\\", {});
	EXPECT_NE(changes.find(L"=== folder/a.txt ==="), std::wstring::npos) << WideToUtf8(changes);
	EXPECT_NE(changes.find(L"+ b\n"), std::wstring::npos);

	EXPECT_EQ(ReadChanges(root, L"same.txt", {}), L"There are no changes in the content.");
}

TEST_F(GitRepositoryTest, LargeAndBinaryChanges)
{
	std::string lines;
	for (int i = 0; i < 50'000; i++)
	{
		lines += "0123456789\n";
	}
	Write(L"long.txt", lines);
	Write(L"huge.txt", lines + lines);
	Write(L"binary.bin", std::string("a\0b", 3));

	auto changes = ReadChanges(m_root.wstring(), L"long.txt", {});
	EXPECT_LT(changes.size(), 250u * 1024);
	EXPECT_NE(changes.find(L"The rest of the changes isn't shown"), std::wstring::npos);

	for (const wchar_t *name : { L"huge.txt", L"binary.bin" })
	{
		EXPECT_TRUE(ReadChanges(m_root.wstring(), name, {}).starts_with(L"This is a binary"));
	}
}

TEST_F(GitRepositoryTest, AheadBehind)
{
	Write(L"a.txt", "1");
	Stage("a.txt");
	auto first = Commit();
	EXPECT_EQ(Read(m_root).ahead, std::nullopt);

	git_reference *reference;
	ASSERT_EQ(git_reference_create(&reference, m_repository, "refs/remotes/origin/main", &first, 0,
				  nullptr),
		0);
	git_reference_free(reference);

	git_config *config;
	ASSERT_EQ(git_repository_config(&config, m_repository), 0);
	git_config_set_string(config, "remote.origin.url", "https://example.com/test.git");
	git_config_set_string(config, "remote.origin.fetch", "+refs/heads/*:refs/remotes/origin/*");
	git_config_set_string(config, "branch.main.remote", "origin");
	git_config_set_string(config, "branch.main.merge", "refs/heads/main");
	git_config_free(config);

	Write(L"a.txt", "2");
	Stage("a.txt");
	auto second = Commit();

	auto status = Read(m_root);
	EXPECT_EQ(status.ahead, 1u);
	EXPECT_EQ(status.behind, 0u);

	ASSERT_EQ(git_repository_set_head_detached(m_repository, &second), 0);
	EXPECT_EQ(Read(m_root).branch.size(), 7u);
}

TEST_F(GitRepositoryTest, Stop)
{
	std::stop_source stopSource;
	stopSource.request_stop();
	EXPECT_EQ(ReadStatus(m_root.wstring(), {}, stopSource.get_token()), std::nullopt);
}

TEST_F(GitRepositoryTest, NetworkLocationIsSlow)
{
	EXPECT_FALSE(IsSlowLocation(m_root.wstring()));
	EXPECT_TRUE(IsSlowLocation(L"\\\\server\\share\\folder"));
}

TEST(GitStatusTextTest, Summary)
{
	RepositoryStatus status;
	status.branch = L"main";
	status.filesChecked = true;
	EXPECT_EQ(StatusText::GetSummary(status), L"main");
	EXPECT_EQ(StatusText::GetMessage(status), L"No changes.");

	status.ahead = 2;
	status.behind = 0;
	status.files.resize(1);
	EXPECT_EQ(StatusText::GetSummary(status), L"main  \u21912  -  1 change");
	EXPECT_EQ(StatusText::GetMessage(status), L"");

	status.behind = 3;
	status.files.clear();
	status.filesChecked = false;
	EXPECT_EQ(StatusText::GetSummary(status), L"main  \u21912  \u21933");
	EXPECT_NE(StatusText::GetMessage(status).find(L"refresh button"), std::wstring::npos);

	status.error = L"Error";
	EXPECT_EQ(StatusText::GetMessage(status), L"Error");
}

TEST(GitStatusTextTest, State)
{
	EXPECT_EQ(StatusText::GetState({ L"a", ChangeType::Modified, false, true }), L"Modified");
	EXPECT_EQ(StatusText::GetState({ L"a", ChangeType::Added, true, false }), L"New, staged");
	EXPECT_EQ(StatusText::GetState({ L"a", ChangeType::Modified, true, true }),
		L"Modified, partly staged");
	EXPECT_EQ(StatusText::GetState({ L"a", ChangeType::Conflicted, true, true }), L"Conflict");
}

class GitItemStatesTest : public testing::Test
{
protected:
	GitItemStatesTest()
	{
		m_status.root = L"C:\\Repo";
		m_status.files = { { L"a.txt", ChangeType::Modified, false, true },
			{ L"new\\", ChangeType::Untracked, false, true },
			{ L"Src\\b.txt", ChangeType::Added, true, false },
			{ L"Src\\deep\\c.txt", ChangeType::Deleted, false, true } };
	}

	RepositoryStatus m_status;
};

TEST_F(GitItemStatesTest, Root)
{
	for (const wchar_t *folder : { L"C:\\Repo", L"c:\\repo\\" })
	{
		auto states = GetItemStates(m_status, folder);
		EXPECT_EQ(states.GetState(L"A.TXT"), L"Modified");
		EXPECT_EQ(states.GetState(L"new"), L"Untracked");
		EXPECT_EQ(states.GetState(L"src"), L"Has changes");
		EXPECT_EQ(states.GetState(L"same.txt"), L"");
	}
}

TEST_F(GitItemStatesTest, Subfolder)
{
	auto states = GetItemStates(m_status, L"C:\\Repo\\src");
	EXPECT_EQ(states.GetState(L"b.txt"), L"New, staged");
	EXPECT_EQ(states.GetState(L"deep"), L"Has changes");
	EXPECT_EQ(states.GetState(L"a.txt"), L"");
}

TEST_F(GitItemStatesTest, UntrackedFolder)
{
	EXPECT_EQ(GetItemStates(m_status, L"C:\\Repo\\new").GetState(L"any"), L"Untracked");
	EXPECT_EQ(GetItemStates(m_status, L"C:\\Repo\\new\\sub").GetState(L"any"), L"Untracked");
}

TEST_F(GitItemStatesTest, OutsideRepository)
{
	EXPECT_EQ(GetItemStates(m_status, L"C:\\Repo2"), ItemStates{});
	EXPECT_EQ(GetItemStates(m_status, L"C:\\"), ItemStates{});
}

TEST_F(GitItemStatesTest, RepositoryInRootOfDrive)
{
	m_status.root = L"D:";
	EXPECT_EQ(GetItemStates(m_status, L"D:\\").GetState(L"a.txt"), L"Modified");
}
