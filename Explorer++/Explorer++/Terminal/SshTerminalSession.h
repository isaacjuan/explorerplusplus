// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "TerminalSession.h"
#include <memory>

namespace Ssh
{
class Connection;
class ShellInput;
}

// A shell on a server.
class SshTerminalSession : public TerminalSession
{
public:
	SshTerminalSession(std::unique_ptr<Ssh::Connection> connection, TerminalSize size,
		const Callbacks &callbacks, const std::wstring &markerId);
	~SshTerminalSession();

	void Write(const std::string &data) override;
	void Resize(TerminalSize size) override;

	// Used to reach the files of the server over the same connection.
	std::shared_ptr<Ssh::ShellInput> GetConnection() const;

private:
	const std::shared_ptr<Ssh::ShellInput> m_input;
};
