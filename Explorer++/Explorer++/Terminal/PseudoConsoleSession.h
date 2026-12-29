// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "TerminalPipe.h"
#include "TerminalSession.h"
#include <memory>

// Runs a shell with the same rights as this process. This requires Windows 10, version 1809.
class PseudoConsoleSession : public TerminalSession
{
public:
	// Throws an exception if the shell can't be started.
	PseudoConsoleSession(const StartInfo &startInfo, const Callbacks &callbacks);
	~PseudoConsoleSession();

	static bool IsSupported();

	void Write(const std::string &data) override;
	void Resize(TerminalSize size) override;

private:
	struct State;

	const std::shared_ptr<State> m_state;
	TerminalPipeWriter m_writer;
};
