// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "TerminalShell.h"
#include <boost/core/noncopyable.hpp>
#include <functional>
#include <string>
#include <string_view>

struct TerminalSize
{
	short columns = 80;
	short rows = 25;

	bool operator==(const TerminalSize &) const = default;
};

// A shell that's running. Destroying this closes the shell and everything that was started in it.
class TerminalSession : private boost::noncopyable
{
public:
	// These are called from a background thread and can be called shortly after the session has been
	// destroyed. Taking a long time to process the output slows down the program that writes it.
	struct Callbacks
	{
		std::function<void(std::string_view data)> onOutput;

		// The message is empty if the shell was closed normally.
		std::function<void(const std::wstring &message)> onExit;
	};

	struct StartInfo
	{
		TerminalShell shell = TerminalShell::PowerShell;
		std::wstring markerId;
		std::wstring directory;
		TerminalSize size;
	};

	virtual ~TerminalSession() = default;

	virtual void Write(const std::string &data) = 0;
	virtual void Resize(TerminalSize size) = 0;
};
