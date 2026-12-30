// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "SshTerminalSession.h"
#include "Ssh/SshConnection.h"
#include "TerminalShell.h"
#include <thread>

SshTerminalSession::SshTerminalSession(std::unique_ptr<Ssh::Connection> connection,
	TerminalSize size, const Callbacks &callbacks, const std::wstring &markerId) :
	m_input(std::make_shared<Ssh::ShellInput>())
{
	m_input->Resize(size.columns, size.rows);

	// Closing the connection can take a moment, so the thread isn't waited for.
	std::thread(
		[input = m_input, callbacks, markerId, connection = std::move(connection)]
		{
			std::wstring message;
			auto getSetup = [&markerId](
								const std::string &loginShell) -> std::optional<Ssh::ShellSetup>
			{
				if (auto setup = TerminalShellHelper::BuildRemoteShellSetup(loginShell, markerId))
				{
					return Ssh::ShellSetup{ setup->first, setup->second };
				}

				return std::nullopt;
			};

			switch (connection->RunShell(*input, callbacks.onOutput, getSetup))
			{
			case Ssh::ShellEnd::NotStarted:
				message = L"The server didn't start a shell.";
				break;

			case Ssh::ShellEnd::ConnectionLost:
				message = L"The connection to the server was lost.";
				break;

			case Ssh::ShellEnd::Closed:
				break;
			}

			callbacks.onExit(message);
		})
		.detach();
}

SshTerminalSession::~SshTerminalSession()
{
	m_input->Stop();
}

std::shared_ptr<Ssh::ShellInput> SshTerminalSession::GetConnection() const
{
	return m_input;
}

void SshTerminalSession::Write(const std::string &data)
{
	m_input->Write(data);
}

void SshTerminalSession::Resize(TerminalSize size)
{
	m_input->Resize(size.columns, size.rows);
}
