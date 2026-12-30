// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "ConnectDialog.h"
#include "MainResource.h"
#include "ServerList.h"
#include "SshUrl.h"
#include "../Helper/StringHelper.h"
#include "../Helper/WindowHelper.h"
#include <wil/resource.h>
#include <format>
#include <mutex>
#include <thread>

namespace Ssh
{

struct ConnectDialog::Attempt
{
	ConnectRequest request;

	// Saved once the user is signed in. It doesn't contain the password.
	Url url;

	std::stop_source stopSource;

	std::mutex mutex;
	HWND dialog = nullptr;
	std::variant<std::unique_ptr<Connection>, ConnectFailure> result;
};

namespace
{

std::filesystem::path GetFolder(REFKNOWNFOLDERID folderId)
{
	wil::unique_cotaskmem_string path;
	return SUCCEEDED(SHGetKnownFolderPath(folderId, 0, nullptr, &path))
		? std::filesystem::path(path.get())
		: std::filesystem::path();
}

ServerList CreateServerList()
{
	return ServerList(GetFolder(FOLDERID_RoamingAppData) / L"Explorer++" / L"ssh_servers");
}

// The keys the user has confirmed. The file of OpenSSH is only read.
HostKeyStore CreateHostKeyStore()
{
	return HostKeyStore(GetFolder(FOLDERID_RoamingAppData) / L"Explorer++" / L"known_hosts",
		GetFolder(FOLDERID_Profile) / L".ssh" / L"known_hosts");
}

std::wstring GetUrlErrorText(UrlError error)
{
	switch (error)
	{
	case UrlError::Empty:
		return L"Enter the address of the server.";

	case UrlError::UnsupportedScheme:
		return L"The address has to be an SSH or SFTP address.";

	case UrlError::PasswordInAddress:
		return L"Don't put the password in the address. Enter it in the password box.";

	case UrlError::InvalidUser:
		return L"The user name in the address isn't valid.";

	case UrlError::InvalidPort:
		return L"The port has to be a number from 1 to 65535.";

	case UrlError::InvalidHost:
	case UrlError::InvalidPath:
	default:
		return L"The address isn't valid.";
	}
}

std::wstring GetConnectErrorText(const ConnectFailure &failure)
{
	auto fingerprint =
		failure.serverKey ? Utf8ToWide(failure.serverKey->fingerprint) : std::wstring();

	switch (failure.error)
	{
	case ConnectError::HostNotFound:
		return L"The server wasn't found.";

	case ConnectError::CannotConnect:
		return L"The server can't be reached.";

	case ConnectError::Timeout:
		return L"The server didn't answer in time.";

	case ConnectError::HandshakeFailed:
		return L"No secure connection could be set up. The server may not be an SSH server, or it "
			   L"only offers outdated encryption.";

	case ConnectError::ChangedHostKey:
		return std::format(
			L"The key of the server has changed. Someone may be impersonating the server, so no "
			L"connection was made.\n\nKey that was received:\n{}\n\nIf the server really has a new "
			L"key, remove the old one from the known_hosts file.",
			fingerprint);

	case ConnectError::RevokedHostKey:
		return std::format(L"The key of the server is marked as revoked:\n{}", fingerprint);

	case ConnectError::KnownHostsUnavailable:
		return L"The list of known servers can't be read, so the server can't be checked.";

	case ConnectError::NoSupportedLogin:
		return L"The server doesn't allow signing in with a password.";

	case ConnectError::LoginFailed:
		return L"Signing in failed. Check the user name and password. Logins that ask for more "
			   L"than a password aren't supported.";

	case ConnectError::Cancelled:
	case ConnectError::UnknownHostKey:
	default:
		return L"No connection was made.";
	}
}

}

ConnectDialog *ConnectDialog::Create(const ResourceLoader *resourceLoader, HWND parent,
	ConnectedServer *result)
{
	return new ConnectDialog(resourceLoader, parent, result);
}

ConnectDialog::ConnectDialog(const ResourceLoader *resourceLoader, HWND parent,
	ConnectedServer *result) :
	BaseDialog(resourceLoader, IDD_CONNECT_SSH, parent, DialogSizingType::None),
	m_result(result)
{
}

ConnectDialog::~ConnectDialog()
{
	CancelAttempt();
}

INT_PTR ConnectDialog::OnInitDialog()
{
	HWND address = GetDlgItem(m_hDlg, IDC_CONNECT_SSH_ADDRESS);

	for (const auto &server : CreateServerList().Load())
	{
		ComboBox_AddString(address, server.c_str());
	}

	// With the server that was used last filled in, only the password is left to type.
	if (ComboBox_GetCount(address) > 0)
	{
		ComboBox_SetCurSel(address, 0);
		OnServerSelected();
		SetFocus(GetDlgItem(m_hDlg, IDC_CONNECT_SSH_PASSWORD));
	}
	else
	{
		SetFocus(address);
	}

	CenterWindow(GetParent(m_hDlg), m_hDlg);
	return 0;
}

INT_PTR ConnectDialog::OnCommand(WPARAM wParam, LPARAM lParam)
{
	UNREFERENCED_PARAMETER(lParam);

	switch (LOWORD(wParam))
	{
	case IDC_CONNECT_SSH_ADDRESS:
		if (HIWORD(wParam) == CBN_SELCHANGE)
		{
			OnServerSelected();
		}
		break;

	case IDOK:
		OnConnect();
		break;

	case IDCANCEL:
		OnClose();
		break;
	}

	return 0;
}

void ConnectDialog::OnServerSelected()
{
	HWND address = GetDlgItem(m_hDlg, IDC_CONNECT_SSH_ADDRESS);
	int index = ComboBox_GetCurSel(address);

	if (index == CB_ERR)
	{
		return;
	}

	// The text of the control is only updated after the notification, so the list is used.
	std::wstring server(ComboBox_GetLBTextLen(address, index) + 1, L'\0');
	ComboBox_GetLBText(address, index, server.data());
	auto parsed = ParseUrl(server.c_str());

	if (const auto *url = std::get_if<Url>(&parsed))
	{
		SetDlgItemText(m_hDlg, IDC_CONNECT_SSH_USER, url->user.c_str());
	}

	SetDlgItemText(m_hDlg, IDC_CONNECT_SSH_PASSWORD, L"");
}

INT_PTR ConnectDialog::OnClose()
{
	CancelAttempt();
	EndDialog(m_hDlg, RETURN_CANCEL);
	return 0;
}

INT_PTR ConnectDialog::OnPrivateMessage(UINT uMsg, WPARAM wParam, LPARAM lParam)
{
	UNREFERENCED_PARAMETER(wParam);
	UNREFERENCED_PARAMETER(lParam);

	if (uMsg == WM_APP_CONNECTED)
	{
		OnAttemptFinished();
	}

	return 0;
}

void ConnectDialog::OnConnect()
{
	if (m_attempt)
	{
		return;
	}

	auto parsed = ParseUrl(GetWindowString(GetDlgItem(m_hDlg, IDC_CONNECT_SSH_ADDRESS)));

	if (auto *error = std::get_if<UrlError>(&parsed))
	{
		ShowError(GetUrlErrorText(*error), IDC_CONNECT_SSH_ADDRESS);
		return;
	}

	const auto &url = std::get<Url>(parsed);
	auto user = GetWindowString(GetDlgItem(m_hDlg, IDC_CONNECT_SSH_USER));

	if (user.empty())
	{
		user = url.user;
	}

	if (user.empty())
	{
		ShowError(L"Enter the user name.", IDC_CONNECT_SSH_USER);
		return;
	}

	auto password = GetWindowString(GetDlgItem(m_hDlg, IDC_CONNECT_SSH_PASSWORD));

	auto attempt = std::make_shared<Attempt>();
	attempt->request.user = WideToUtf8(user);
	attempt->request.host = WideToUtf8(url.host);
	attempt->request.port = url.port;
	attempt->request.password = Secret(WideToUtf8(password));
	attempt->url = url;
	attempt->url.user = user;
	attempt->dialog = m_hDlg;
	SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));

	m_attempt = attempt;
	SetBusy(true);
	SetStatus(L"Connecting\u2026");

	std::thread(
		[attempt]
		{
			auto store = CreateHostKeyStore();
			auto result =
				Connection::Open(attempt->request, store, attempt->stopSource.get_token());

			std::lock_guard lock(attempt->mutex);
			attempt->result = std::move(result);

			if (attempt->dialog)
			{
				PostMessage(attempt->dialog, WM_APP_CONNECTED, 0, 0);
			}
		})
		.detach();
}

void ConnectDialog::OnAttemptFinished()
{
	if (!m_attempt)
	{
		return;
	}

	auto attempt = std::move(m_attempt);
	std::variant<std::unique_ptr<Connection>, ConnectFailure> result;

	{
		std::lock_guard lock(attempt->mutex);
		result = std::move(attempt->result);
	}

	SetBusy(false);
	SetStatus(L"");

	if (auto *failure = std::get_if<ConnectFailure>(&result))
	{
		if (failure->error == ConnectError::UnknownHostKey && failure->serverKey)
		{
			OnUnknownHostKey(*failure->serverKey);
		}
		else
		{
			ShowError(GetConnectErrorText(*failure), IDC_CONNECT_SSH_ADDRESS);
		}

		return;
	}

	// A list that can't be written doesn't keep the user from connecting.
	CreateServerList().Add(attempt->url);

	m_result->connection = std::move(std::get<std::unique_ptr<Connection>>(result));
	m_result->name =
		Utf8ToWide(attempt->request.user) + L"@" + Utf8ToWide(attempt->request.host);
	EndDialog(m_hDlg, RETURN_OK);
}

void ConnectDialog::OnUnknownHostKey(const ServerKey &serverKey)
{
	auto parsed = ParseUrl(GetWindowString(GetDlgItem(m_hDlg, IDC_CONNECT_SSH_ADDRESS)));
	const auto *url = std::get_if<Url>(&parsed);

	if (!url)
	{
		return;
	}

	auto message = std::format(
		L"This is the first connection to {}.\n\nIts {} key has the fingerprint:\n{}\n\nCompare it "
		L"with the fingerprint given by the administrator of the server. Trust this key?",
		url->host, Utf8ToWide(serverKey.key.type), Utf8ToWide(serverKey.fingerprint));

	if (MessageBox(m_hDlg, message.c_str(), L"Unknown server",
			MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)
		!= IDYES)
	{
		return;
	}

	auto store = CreateHostKeyStore();

	if (!store.Add(WideToUtf8(url->host), url->port, serverKey.key))
	{
		ShowError(L"The key couldn't be saved.", IDC_CONNECT_SSH_ADDRESS);
		return;
	}

	// The server is checked again against the saved key.
	OnConnect();
}

void ConnectDialog::CancelAttempt()
{
	if (!m_attempt)
	{
		return;
	}

	m_attempt->stopSource.request_stop();

	std::lock_guard lock(m_attempt->mutex);
	m_attempt->dialog = nullptr;
}

void ConnectDialog::SetBusy(bool busy)
{
	for (int controlId :
		{ IDC_CONNECT_SSH_ADDRESS, IDC_CONNECT_SSH_USER, IDC_CONNECT_SSH_PASSWORD, IDOK })
	{
		EnableWindow(GetDlgItem(m_hDlg, controlId), !busy);
	}

	if (busy)
	{
		SetFocus(GetDlgItem(m_hDlg, IDCANCEL));
	}
}

void ConnectDialog::SetStatus(const std::wstring &status)
{
	SetDlgItemText(m_hDlg, IDC_CONNECT_SSH_STATUS, status.c_str());
}

void ConnectDialog::ShowError(const std::wstring &message, int controlId)
{
	MessageBox(m_hDlg, message.c_str(), L"Connect to SSH Server", MB_ICONWARNING | MB_OK);
	SetFocus(GetDlgItem(m_hDlg, controlId));
}

}
