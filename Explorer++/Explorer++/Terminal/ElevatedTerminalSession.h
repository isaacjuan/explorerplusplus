// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "TerminalPipe.h"
#include "TerminalSession.h"
#include <memory>

// Runs PowerShell as an administrator.
//
// A process without administrator rights can't start such a shell in a console of its own. So a
// second instance of this application is started as an administrator, which makes Windows ask the
// user for permission. That instance has no window: it runs the shell and passes the input and output
// through two named pipes.
//
// The pipes are protected as follows:
// - Their name is random and they can only be opened by this user and by administrators, not from
//   another machine.
// - This process only accepts a connection from the process it started.
// - The other instance only connects to a process that runs the same executable, doesn't let that
//   process act on its behalf and only ever starts PowerShell, from a protected folder.
//
// That doesn't protect against a program that already controls this process (or sends it key
// presses), which is also the case for "sudo" when that's set up to run within the same window.
class ElevatedTerminalSession : public TerminalSession
{
public:
	// The user is asked for permission in the background. If that's denied, onExit is called.
	ElevatedTerminalSession(HWND owner, const StartInfo &startInfo, const Callbacks &callbacks);
	~ElevatedTerminalSession();

	void Write(const std::string &data) override;
	void Resize(TerminalSize size) override;

private:
	struct State;

	const std::shared_ptr<State> m_state;
};

namespace ElevatedTerminalHost
{

// Runs the shell within the instance that was started as an administrator. Returns once the shell or
// the other side has been closed.
bool Run(const std::wstring &pipeId);

}
