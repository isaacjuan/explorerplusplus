// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "BaseDialog.h"
#include "SshConnection.h"
#include <memory>
#include <stop_token>

namespace Ssh
{

struct ConnectedServer
{
	std::unique_ptr<Connection> connection;

	// "user@host".
	std::wstring name;
};

// Asks for the address, user and password of a server and connects to it. Connecting is done on
// another thread.
class ConnectDialog : public BaseDialog
{
public:
	// The result is set if the user is signed in when the dialog closes, so it has to exist until
	// then.
	static ConnectDialog *Create(const ResourceLoader *resourceLoader, HWND parent,
		ConnectedServer *result);

protected:
	INT_PTR OnInitDialog() override;
	INT_PTR OnCommand(WPARAM wParam, LPARAM lParam) override;
	INT_PTR OnPrivateMessage(UINT uMsg, WPARAM wParam, LPARAM lParam) override;
	INT_PTR OnClose() override;

private:
	// Shared with the thread that connects, which may still be running after the dialog is closed.
	struct Attempt;

	static constexpr UINT WM_APP_CONNECTED = WM_APP + 1;

	ConnectDialog(const ResourceLoader *resourceLoader, HWND parent, ConnectedServer *result);
	~ConnectDialog();

	void OnServerSelected();
	void OnConnect();
	void OnAttemptFinished();
	void OnUnknownHostKey(const ServerKey &serverKey);
	void CancelAttempt();
	void SetBusy(bool busy);
	void SetStatus(const std::wstring &status);
	void ShowError(const std::wstring &message, int controlId);

	ConnectedServer *const m_result;
	std::shared_ptr<Attempt> m_attempt;
};

}
