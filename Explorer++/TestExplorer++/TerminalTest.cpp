// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Terminal/PseudoConsoleSession.h"
#include "Terminal/TerminalDirectorySync.h"
#include "Terminal/TerminalOutputFilter.h"
#include "Terminal/TerminalShell.h"
#include "../Helper/StringHelper.h"
#include <gtest/gtest.h>
#include <condition_variable>
#include <filesystem>
#include <mutex>

using namespace testing;

namespace
{

constexpr wchar_t MARKER_ID[] = L"0123456789abcdef0123456789abcdef";
const std::string MARKER = "\x1b]9009;0123456789abcdef0123456789abcdef;";

}

TEST(TerminalOutputFilterTest, RemovesMarkers)
{
	TerminalOutputFilter filter(MARKER_ID);
	auto result = filter.Process("a\x1b[1m" + MARKER + "1;C:\\Te st\x07PS> " + MARKER
		+ "0;D:\\x;y\x1b\\end");
	EXPECT_EQ(result.text, L"a\x1b[1mPS> end");
	ASSERT_EQ(result.prompts.size(), 2u);
	EXPECT_EQ(result.prompts[0].directory, L"C:\\Te st");
	EXPECT_TRUE(result.prompts[0].canUseKey);
	EXPECT_EQ(result.prompts[1].directory, L"D:\\x;y");
	EXPECT_FALSE(result.prompts[1].canUseKey);
}

TEST(TerminalOutputFilterTest, IgnoresOtherIds)
{
	TerminalOutputFilter filter(MARKER_ID);
	std::string text = "\x1b]9009;ffffffffffffffffffffffffffffffff;1;C:\\\x07\x1b]0;title\x07";
	auto result = filter.Process(text);
	EXPECT_EQ(result.text, Utf8ToWide(text));
	EXPECT_TRUE(result.prompts.empty());
}

// The output can be split at any position.
TEST(TerminalOutputFilterTest, SplitData)
{
	std::string data =
		"\xe2\x82\xac\x1b[0m\xf0\x9f\x98\x80" + MARKER + "1;C:\\\xc3\xa9\x1b\\\xc3\xa9\x1b]0;t\x07";

	for (size_t chunkSize = 1; chunkSize < data.size(); chunkSize++)
	{
		TerminalOutputFilter filter(MARKER_ID);
		std::wstring text;
		std::vector<TerminalOutputFilter::Prompt> prompts;

		for (size_t i = 0; i < data.size(); i += chunkSize)
		{
			auto result = filter.Process(std::string_view(data).substr(i, chunkSize));
			text += result.text;
			prompts.insert(prompts.end(), result.prompts.begin(), result.prompts.end());
		}

		EXPECT_EQ(text, L"\u20ac\x1b[0m\xd83d\xde00\u00e9\x1b]0;t\x07") << chunkSize;
		ASSERT_EQ(prompts.size(), 1u) << chunkSize;
		EXPECT_EQ(prompts[0].directory, L"C:\\\u00e9");
	}
}

TEST(TerminalOutputFilterTest, UnfinishedMarker)
{
	TerminalOutputFilter filter(MARKER_ID);
	auto result = filter.Process(MARKER + std::string(50000, 'a'));
	EXPECT_EQ(result.text.size(), MARKER.size() + 50000);
}

TEST(TerminalShellTest, ChangeDirectory)
{
	using TerminalShellHelper::BuildChangeDirectoryInput;
	EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::CommandPrompt, L"C:\\a & b", false),
		L"cd /d \"C:\\a & b\"\r");
	EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::PowerShell, L"C:\\it's \u2019$(x)`", false),
		L"Set-Location -LiteralPath 'C:\\it''s \u2019\u2019$(x)`'\r");

	// This is the base64 encoded path, followed by the key.
	EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::PowerShell, L"C:\\", true),
		L"QwA6AFwA\x1b[135;0;0;1;0;1_\x1b[135;0;0;0;0;1_");
}

TEST(TerminalShellTest, ChangeDirectoryUnsafe)
{
	using TerminalShellHelper::BuildChangeDirectoryInput;

	for (const auto *path : { L"", L"C:\\a\rcalc", L"C:\\a\x1b", L"C:\\\"&calc", L"C:\\a\x9b" })
	{
		EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::CommandPrompt, path, false),
			std::nullopt);
		EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::PowerShell, path, false), std::nullopt);
		EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::PowerShell, path, true), std::nullopt);
	}

	EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::CommandPrompt, L"C:\\%PATH%", false),
		std::nullopt);
	EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::CommandPrompt, L"\\\\server\\x", false),
		std::nullopt);
}

TEST(TerminalShellTest, MarkerId)
{
	auto markerId = TerminalShellHelper::CreateMarkerId();
	EXPECT_TRUE(TerminalShellHelper::IsValidMarkerId(markerId));
	EXPECT_NE(markerId, TerminalShellHelper::CreateMarkerId());
	EXPECT_FALSE(TerminalShellHelper::IsValidMarkerId(L""));
	EXPECT_FALSE(TerminalShellHelper::IsValidMarkerId(markerId + L"0"));
	EXPECT_FALSE(TerminalShellHelper::IsValidMarkerId(L"..\\..\\0000000000000000000000000"));
}

TEST(TerminalDirectorySyncTest, FollowsFolder)
{
	TerminalDirectorySync sync;

	// The shell hasn't shown a prompt yet.
	EXPECT_EQ(sync.OnFolderChanged(L"C:\\a"), std::nullopt);
	EXPECT_EQ(sync.OnPrompt(L"C:\\Users\\x").changeShellDirectory, L"C:\\a");

	// The folder changes twice while the shell is still changing its directory. That shouldn't be
	// seen as the user having changed the directory.
	EXPECT_EQ(sync.OnFolderChanged(L"C:\\b"), std::nullopt);
	EXPECT_EQ(sync.OnFolderChanged(L"C:\\c"), std::nullopt);
	auto action = sync.OnPrompt(L"C:\\a");
	EXPECT_EQ(action.changeShellDirectory, L"C:\\c");
	EXPECT_EQ(action.openFolder, std::nullopt);
	action = sync.OnPrompt(L"C:\\c");
	EXPECT_EQ(action.changeShellDirectory, std::nullopt);
	EXPECT_EQ(action.openFolder, std::nullopt);

	EXPECT_EQ(sync.OnFolderChanged(L"C:\\d"), L"C:\\d");
}

TEST(TerminalDirectorySyncTest, NeverInterruptsUser)
{
	TerminalDirectorySync sync;
	sync.OnFolderChanged(L"C:\\a");
	sync.OnPrompt(L"C:\\a");

	sync.OnUserInput();
	EXPECT_EQ(sync.OnFolderChanged(L"C:\\b"), std::nullopt);

	// The command is done. The next one shouldn't unexpectedly run in another directory.
	auto action = sync.OnPrompt(L"C:\\a");
	EXPECT_EQ(action.changeShellDirectory, std::nullopt);
	EXPECT_EQ(action.openFolder, std::nullopt);
}

TEST(TerminalDirectorySyncTest, OpensFolder)
{
	TerminalDirectorySync sync;
	sync.OnFolderChanged(L"C:\\a");
	sync.OnPrompt(L"c:\\A\\");
	sync.OnUserInput();
	EXPECT_EQ(sync.OnPrompt(L"C:\\b").openFolder, L"C:\\b");
	EXPECT_EQ(sync.OnFolderChanged(L"C:\\b"), std::nullopt);
}

TEST(TerminalDirectorySyncTest, FailedChange)
{
	TerminalDirectorySync sync;
	sync.OnFolderChanged(L"X:\\a");
	EXPECT_EQ(sync.OnPrompt(L"C:\\").changeShellDirectory, L"X:\\a");
	auto action = sync.OnPrompt(L"C:\\");
	EXPECT_EQ(action.changeShellDirectory, std::nullopt);
	EXPECT_EQ(action.openFolder, std::nullopt);
}

TEST(TerminalDirectorySyncTest, FolderWithoutPath)
{
	TerminalDirectorySync sync;
	sync.OnFolderChanged(L"C:\\a");
	sync.OnPrompt(L"C:\\a");
	EXPECT_EQ(sync.OnFolderChanged(L""), std::nullopt);
	sync.OnUserInput();
	EXPECT_EQ(sync.OnPrompt(L"C:\\a").openFolder, std::nullopt);
}

// These tests start a real shell.
class PseudoConsoleSessionTest : public TestWithParam<TerminalShell>
{
protected:
	struct Output
	{
		std::mutex mutex;
		std::condition_variable changed;
		TerminalOutputFilter filter{ MARKER_ID };
		std::wstring text;
		std::vector<TerminalOutputFilter::Prompt> prompts;
		bool exited = false;
	};

	void SetUp() override
	{
		if (!PseudoConsoleSession::IsSupported())
		{
			GTEST_SKIP();
		}

		m_directory = std::filesystem::canonical(std::filesystem::temp_directory_path())
			/ L"Explorer++ it's a $(test) & \u00e9";
		std::filesystem::create_directories(m_directory);

		TerminalSession::StartInfo startInfo = { GetParam(), MARKER_ID,
			std::filesystem::canonical(std::filesystem::temp_directory_path()) };
		m_session = std::make_unique<PseudoConsoleSession>(startInfo,
			TerminalSession::Callbacks{ .onOutput =
											[output = m_output](std::string_view data)
										{
											std::scoped_lock lock(output->mutex);
											auto result = output->filter.Process(data);
											output->text += result.text;
											output->prompts.insert(output->prompts.end(),
												result.prompts.begin(), result.prompts.end());
											output->changed.notify_all();
										},
				.onExit =
					[output = m_output](const std::wstring &)
				{
					std::scoped_lock lock(output->mutex);
					output->exited = true;
					output->changed.notify_all();
				} });

		// The console asks for this when it starts, as the terminal would.
		m_session->Write("\x1b[?61c");
	}

	void TearDown() override
	{
		m_session.reset();
		std::error_code error;
		std::filesystem::remove(m_directory, error);
	}

	bool WaitFor(std::function<bool()> condition)
	{
		std::unique_lock lock(m_output->mutex);
		return m_output->changed.wait_for(lock, std::chrono::seconds(30), condition);
	}

	std::filesystem::path m_directory;
	std::shared_ptr<Output> m_output = std::make_shared<Output>();
	std::unique_ptr<PseudoConsoleSession> m_session;
};

TEST_P(PseudoConsoleSessionTest, ChangeDirectoryAndExit)
{
	ASSERT_TRUE(WaitFor([this] { return !m_output->prompts.empty(); })) << WideToUtf8(m_output->text);
	bool canUseKey = m_output->prompts[0].canUseKey;

	for (bool useKey : { false, true })
	{
		if (useKey && !canUseKey)
		{
			continue;
		}

		for (const auto &directory : { m_directory, m_directory.parent_path() })
		{
			auto input = TerminalShellHelper::BuildChangeDirectoryInput(GetParam(),
				directory.wstring(), useKey);
			ASSERT_TRUE(input);
			m_session->Write(WideToUtf8(*input));
			EXPECT_TRUE(WaitFor(
				[&] { return m_output->prompts.back().directory == directory.wstring(); }))
				<< WideToUtf8(m_output->prompts.back().directory) << " key " << useKey << "\n"
				<< WideToUtf8(m_output->text);
		}
	}

	m_session->Write("exit\r");
	EXPECT_TRUE(WaitFor([this] { return m_output->exited; }));
}

INSTANTIATE_TEST_SUITE_P(Shells, PseudoConsoleSessionTest,
	Values(TerminalShell::PowerShell, TerminalShell::CommandPrompt));

TEST(RemoteTerminalTest, ChangeDirectory)
{
	using TerminalShellHelper::BuildChangeDirectoryInput;
	EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::Ssh, L"/home/it's $(x) `y` !", false),
		L" cd -- '/home/it'\\''s $(x) `y` !'\r");

	for (const auto *path : { L"", L"relative", L"C:\\Windows", L"/a\nb", L"/a\u001b", L"/a\uFFFD" })
	{
		EXPECT_EQ(BuildChangeDirectoryInput(TerminalShell::Ssh, path, false), std::nullopt);
	}
}

TEST(RemoteTerminalTest, ShellSetup)
{
	auto id = TerminalShellHelper::CreateMarkerId();

	for (const char *shell : { "/bin/bash", "/usr/bin/zsh" })
	{
		auto setup = TerminalShellHelper::BuildRemoteShellSetup(shell, id);
		ASSERT_TRUE(setup.has_value());

		// The echo of the command mustn't be mistaken for what it writes.
		EXPECT_EQ(setup->first.find(setup->second), std::string::npos);
		EXPECT_TRUE(setup->first.ends_with('\r'));
	}

	for (const char *shell : { "", "bash", "/bin/fish", "/bin/sh", "$SHELL", "\"$SHELL\"" })
	{
		EXPECT_EQ(TerminalShellHelper::BuildRemoteShellSetup(shell, id), std::nullopt);
	}
}

TEST(RemoteTerminalTest, CaseSensitiveSync)
{
	TerminalDirectorySync sync(true);
	sync.OnPrompt(L"/home/a");
	EXPECT_EQ(sync.OnFolderChanged(L"/home/A"), L"/home/A");
	EXPECT_EQ(sync.OnPrompt(L"/home/A").openFolder, std::nullopt);
	sync.OnUserInput();
	EXPECT_EQ(sync.OnPrompt(L"/tmp").openFolder, L"/tmp");

	// Going back to the folder that was open before is also reported.
	sync.SetFolder(L"/tmp");
	sync.OnUserInput();
	EXPECT_EQ(sync.OnPrompt(L"/home/A").openFolder, L"/home/A");
}

