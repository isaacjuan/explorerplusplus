// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalDirectorySync.h"

std::optional<std::wstring> TerminalDirectorySync::OnFolderChanged(const std::wstring &folder)
{
	m_folder = folder;
	m_lastRequested.clear();

	// When the shell is starting or changing its directory, this will be handled once it's done.
	if (m_state != State::AtPrompt)
	{
		return std::nullopt;
	}

	return MaybeChangeShellDirectory();
}

void TerminalDirectorySync::SetFolder(const std::wstring &folder)
{
	m_folder = folder;
	m_lastRequested.clear();
}

void TerminalDirectorySync::OnChangeSkipped()
{
	m_state = State::AtPrompt;
}

void TerminalDirectorySync::OnUserInput()
{
	if (m_state == State::AtPrompt)
	{
		m_state = State::Busy;
	}
}

TerminalDirectorySync::PromptAction TerminalDirectorySync::OnPrompt(const std::wstring &directory)
{
	bool changedByUser = (m_state == State::Busy || m_state == State::AtPrompt)
		&& !IsSame(directory, m_shellDirectory);
	bool followFolder = m_state == State::Starting || m_state == State::ChangingDirectory;

	m_state = State::AtPrompt;
	m_shellDirectory = directory;

	if (changedByUser && !directory.empty() && !IsSame(directory, m_folder))
	{
		return { .openFolder = directory };
	}

	if (followFolder)
	{
		return { .changeShellDirectory = MaybeChangeShellDirectory() };
	}

	return {};
}

std::optional<std::wstring> TerminalDirectorySync::MaybeChangeShellDirectory()
{
	// If the shell couldn't change to the folder (e.g. because it doesn't have access), there's no
	// point in trying again.
	if (m_folder.empty() || IsSame(m_folder, m_shellDirectory) || m_folder == m_lastRequested)
	{
		return std::nullopt;
	}

	m_state = State::ChangingDirectory;
	m_lastRequested = m_folder;
	return m_folder;
}

bool TerminalDirectorySync::IsSame(const std::wstring &path1, const std::wstring &path2) const
{
	if (m_caseSensitive)
	{
		return path1 == path2;
	}

	auto trim = [](std::wstring_view path)
	{
		while (path.ends_with('\\'))
		{
			path.remove_suffix(1);
		}

		return path;
	};

	auto trimmed1 = trim(path1);
	auto trimmed2 = trim(path2);
	return CompareStringOrdinal(trimmed1.data(), static_cast<int>(trimmed1.size()), trimmed2.data(),
			   static_cast<int>(trimmed2.size()), TRUE)
		== CSTR_EQUAL;
}
