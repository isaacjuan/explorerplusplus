// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

// These values are used when loading and saving data and shouldn't be changed.
enum class TerminalShell
{
	PowerShell = 0,
	PowerShellAdministrator = 1,
	CommandPrompt = 2,

	// A shell on a server. This is never saved.
	Ssh = 3
};

namespace TerminalShellHelper
{

struct Command
{
	std::wstring application;
	std::wstring commandLine;
	std::vector<std::pair<std::wstring, std::wstring>> environment;
};

// Returns an empty string if the variable doesn't exist.
std::wstring GetEnvironmentValue(const std::wstring &name);

// The shells are set up to report their directory each time they show a prompt. That's done with an
// escape sequence which contains a random ID, so that text shown by a program (e.g. the contents of
// a file) can't be mistaken for it.
std::wstring CreateMarkerId();
bool IsValidMarkerId(const std::wstring &markerId);

// Returns the commands that can be used to start the shell, in order of preference.
std::vector<Command> BuildCommands(TerminalShell shell, const std::wstring &markerId);

// Returns the command that makes a shell on a server report its directory, or nothing if the shell
// isn't bash or zsh. The second value is what the shell writes before the directory.
std::optional<std::pair<std::string, std::string>> BuildRemoteShellSetup(
	const std::string &loginShell, const std::wstring &markerId);

// Returns the input that makes the shell change its directory, or nothing if that can't be done
// safely. If canUseKey is set, PowerShell has a key that changes the directory without adding a
// command to its history.
std::optional<std::wstring> BuildChangeDirectoryInput(TerminalShell shell, const std::wstring &path,
	bool canUseKey);

}
