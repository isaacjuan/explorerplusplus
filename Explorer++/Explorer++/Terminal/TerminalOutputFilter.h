// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <string>
#include <string_view>
#include <vector>

// Finds and removes the sequences a shell uses to report its directory (see TerminalShell.h).
class TerminalOutputFilter
{
public:
	struct Prompt
	{
		std::wstring directory;
		bool canUseKey = false;
	};

	struct Result
	{
		std::wstring text;
		std::vector<Prompt> prompts;
	};

	TerminalOutputFilter(const std::wstring &markerId);

	// The data is UTF-8. Both characters and sequences can be split over multiple calls.
	Result Process(std::string_view data);

private:
	// A sequence that's longer than this isn't valid (the maximum length of a path is 32767).
	static constexpr size_t MAX_SEQUENCE_LENGTH = 40000;

	std::wstring Decode(std::string_view data);

	const std::wstring m_prefix;
	std::string m_incompleteCharacter;
	std::wstring m_incompleteSequence;
};
