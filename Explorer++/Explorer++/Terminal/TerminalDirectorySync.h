// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <optional>
#include <string>

// Decides when the directory of a shell should follow the folder that's open and the other way
// around. A command is only ever given to a shell that's waiting at an empty prompt, so that it
// can't end up in a program that's running, or in a command that's being typed.
class TerminalDirectorySync
{
public:
	struct PromptAction
	{
		std::optional<std::wstring> changeShellDirectory;
		std::optional<std::wstring> openFolder;
	};

	// The folders of this computer are compared without regard to case, those of a server aren't.
	explicit TerminalDirectorySync(bool caseSensitive = false) : m_caseSensitive(caseSensitive)
	{
	}

	// Sets the folder that's open, without changing the directory of the shell.
	void SetFolder(const std::wstring &folder);

	// Called when another folder is opened. The folder is empty if it doesn't have a path. Returns
	// the directory the shell should change to, if any.
	std::optional<std::wstring> OnFolderChanged(const std::wstring &folder);

	// Called when the shell can't be told to change to the directory that was returned.
	void OnChangeSkipped();

	// Called when the user presses a key in the terminal.
	void OnUserInput();

	// Called when the shell shows a prompt.
	PromptAction OnPrompt(const std::wstring &directory);

private:
	enum class State
	{
		Starting,
		AtPrompt,

		// The directory of the shell is being changed by this class.
		ChangingDirectory,

		// The user is typing, or a command is running.
		Busy
	};

	bool IsSame(const std::wstring &path1, const std::wstring &path2) const;
	std::optional<std::wstring> MaybeChangeShellDirectory();

	bool m_caseSensitive;
	State m_state = State::Starting;
	std::wstring m_folder;
	std::wstring m_shellDirectory;
	std::wstring m_lastRequested;
};
