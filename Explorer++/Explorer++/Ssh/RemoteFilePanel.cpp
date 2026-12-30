// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "RemoteFilePanel.h"
#include "../AppServices.h"
#include "../Browser.h"
#include "../ShellBrowser/NavigationEvents.h"
#include "../ShellBrowser/ShellBrowser.h"
#include "../ShellBrowser/ShellBrowserView.h"
#include "../TabEvents.h"
#include "SshUrl.h"
#include "Terminal/TerminalShell.h"
#include "../Helper/StringHelper.h"
#include <format>

namespace Ssh
{

namespace
{

// Larger files have to wait until files can be downloaded to a chosen folder.
constexpr uint64_t MAX_OPEN_SIZE = 200 * 1024 * 1024;

// Marks the file as coming from the internet, so that Windows and programs treat it with care.
void MarkAsDownloaded(const std::filesystem::path &file)
{
	auto stream = file.wstring() + L":Zone.Identifier";
	wil::unique_hfile handle(CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
		FILE_ATTRIBUTE_NORMAL, nullptr));

	if (handle)
	{
		constexpr std::string_view content = "[ZoneTransfer]\r\nZoneId=3\r\n";
		DWORD written;
		WriteFile(handle.get(), content.data(), static_cast<DWORD>(content.size()), &written,
			nullptr);
	}
}

std::wstring GetErrorText(FileError error)
{
	switch (error)
	{
	case FileError::NotFound:
		return L"It doesn't exist on the server.";

	case FileError::AccessDenied:
		return L"The server doesn't allow access.";

	case FileError::Cancelled:
		return L"Cancelled.";

	case FileError::Failed:
	default:
		return L"The server couldn't complete the request.";
	}
}

}

void RemoteFilePanel::Results::Add(std::function<void()> result)
{
	std::scoped_lock lock(mutex);

	if (!panel)
	{
		return;
	}

	pending.push_back(std::move(result));
	RemoteFilePanelView::NotifyResultsAvailable(panel);
}

RemoteFilePanel::RemoteFilePanel(RemoteFilePanelView *view, Browser *browser,
	AppServices *appServices) :
	m_view(view),
	m_browser(browser)
{
	m_results->panel = m_view->GetHWND();
	m_view->SetDelegate(this);

	// Opening a folder of this computer shows the files of this computer again.
	m_connections.push_back(appServices->GetNavigationEvents()->AddCommittedObserver(
		std::bind(&RemoteFilePanel::Hide, this),
		NavigationEventScope::ForActiveShellBrowser(*m_browser)));
	m_connections.push_back(appServices->GetTabEvents()->AddSelectedObserver(
		std::bind(&RemoteFilePanel::Hide, this), TabEventScope::ForBrowser(*m_browser)));
}

RemoteFilePanel::~RemoteFilePanel()
{
	m_view->SetDelegate(nullptr);
	m_downloadStop.request_stop();

	{
		std::scoped_lock lock(m_results->mutex);
		m_results->panel = nullptr;
		m_results->pending.clear();
	}

	DeleteCopies();
}

void RemoteFilePanel::SetConnection(std::shared_ptr<ShellInput> connection,
	const std::wstring &name)
{
	m_downloadStop.request_stop();
	m_downloading = false;
	m_connection = std::move(connection);
	m_name = name;
	m_path.clear();
	m_files.clear();
	ShowFiles();
	m_view->SetPath(L"");
	Show();
	List("", false);
}

void RemoteFilePanel::SetFolderObserver(
	std::function<void(const std::wstring &folder)> observer)
{
	m_folderObserver = std::move(observer);
}

void RemoteFilePanel::OpenFolder(const std::wstring &folder)
{
	List(WideToUtf8(folder), false);
}

void RemoteFilePanel::Show()
{
	if (!m_connection)
	{
		return;
	}

	// Commands of the menu and the toolbar act on the selection of the local file list, which can't be
	// seen while the files of the server are shown.
	ListView_SetItemState(m_browser->GetActiveShellBrowser()->GetView()->GetHWND(), -1, 0,
		LVIS_SELECTED);

	m_view->SetRequested(true);
	m_view->FocusList();
}

void RemoteFilePanel::Hide()
{
	m_view->SetRequested(false);
}

void RemoteFilePanel::OnConnectionClosed()
{
	m_connection.reset();
	m_downloading = false;
	m_files.clear();
	ShowFiles();
	m_view->SetStatus(L"The connection is closed. Connect again from the Tools menu.");
}

void RemoteFilePanel::OnPathEntered(const std::wstring &path)
{
	List(WideToUtf8(path));
	m_view->FocusList();
}

void RemoteFilePanel::OnUpClicked()
{
	if (!m_path.empty())
	{
		List(WideToUtf8(GetRemoteParentPath(Utf8ToWide(m_path))));
	}
}

void RemoteFilePanel::OnRefreshClicked()
{
	List(m_path);
}

void RemoteFilePanel::OnCloseClicked()
{
	Hide();
	m_browser->GetActiveShellBrowser()->GetView()->Focus();
}

void RemoteFilePanel::OnCancelRequested()
{
	if (m_downloading)
	{
		m_downloadStop.request_stop();
	}
}

void RemoteFilePanel::OnItemActivated(int index)
{
	if (index >= static_cast<int>(m_files.size()))
	{
		return;
	}

	const auto file = m_files[index];

	if (file.isDirectory)
	{
		List(WideToUtf8(JoinRemotePath(Utf8ToWide(m_path), Utf8ToWide(file.name))));
	}
	else
	{
		Download(file);
	}
}

void RemoteFilePanel::OnColumnClicked(FileColumn column)
{
	m_sortAscending = column != m_sortColumn || !m_sortAscending;
	m_sortColumn = column;
	ShowFiles();
}

void RemoteFilePanel::OnResultsAvailable()
{
	while (true)
	{
		std::function<void()> result;

		{
			std::scoped_lock lock(m_results->mutex);

			if (m_results->pending.empty())
			{
				return;
			}

			result = std::move(m_results->pending.front());
			m_results->pending.pop_front();
		}

		result();
	}
}

void RemoteFilePanel::List(const std::string &path, bool openedByUser)
{
	if (!m_connection)
	{
		return;
	}

	int request = ++m_listRequest;
	m_view->SetStatus(m_downloading ? L"The folder is opened after the download." : L"Loading\u2026");
	m_connection->Post(
		[this, results = m_results, path, request, openedByUser](RemoteFiles *files)
		{
			std::optional<std::variant<RemoteListing, FileError>> result;

			if (files)
			{
				result = files->List(path);
			}

			results->Add([this, request, openedByUser, result = std::move(result)]
				{ OnListed(request, openedByUser, result); });
		});
}

void RemoteFilePanel::OnListed(int request, bool openedByUser,
	std::optional<std::variant<RemoteListing, FileError>> result)
{
	// Only the folder that was asked for last is shown.
	if (request != m_listRequest)
	{
		return;
	}

	if (!result)
	{
		OnConnectionClosed();
		return;
	}

	if (const auto *error = std::get_if<FileError>(&*result))
	{
		m_view->SetPath(Utf8ToWide(m_path));
		m_view->SetStatus(GetErrorText(*error));
		return;
	}

	auto &listing = std::get<RemoteListing>(*result);
	bool changed = m_path != listing.path;
	m_path = listing.path;
	m_files = std::move(listing.files);
	m_view->SetPath(Utf8ToWide(m_path));
	ShowFiles();
	m_view->SetStatus(std::format(L"{}  \u2014  {} item{}{}", m_name, m_files.size(),
		m_files.size() == 1 ? L"" : L"s",
		listing.truncated ? L" (the folder has more, which aren't shown)" : L""));

	if (openedByUser && changed && m_folderObserver)
	{
		m_folderObserver(Utf8ToWide(m_path));
	}
}

void RemoteFilePanel::ShowFiles()
{
	SortRemoteFiles(m_files, m_sortColumn, m_sortAscending);
	m_view->SetFiles(m_files);
}

// Opening a file means downloading a copy of it. The copy is read-only, as changes to it wouldn't
// reach the server.
void RemoteFilePanel::Download(const RemoteFile &file)
{
	if (!m_connection || m_downloading)
	{
		return;
	}

	// Reading a pipe or a device may never end.
	constexpr uint32_t TYPE_MASK = 0170000;
	constexpr uint32_t REGULAR_FILE = 0100000;

	if ((file.permissions & TYPE_MASK) != 0 && (file.permissions & TYPE_MASK) != REGULAR_FILE)
	{
		m_view->SetStatus(L"Only regular files can be opened.");
		return;
	}

	if (file.size > MAX_OPEN_SIZE)
	{
		m_view->SetStatus(L"The file is too large to be opened from the server.");
		return;
	}

	// Each copy has its own folder, so that files with the same name don't collide.
	std::error_code error;
	auto folder = std::filesystem::temp_directory_path(error) / L"Explorer++ SSH"
		/ TerminalShellHelper::CreateMarkerId();
	std::filesystem::create_directories(folder, error);

	if (error)
	{
		m_view->SetStatus(L"The temporary folder can't be created.");
		return;
	}

	auto localFile = folder / MakeSafeLocalName(Utf8ToWide(file.name));
	auto remotePath = WideToUtf8(JoinRemotePath(Utf8ToWide(m_path), Utf8ToWide(file.name)));
	m_downloading = true;
	m_downloadStop = {};
	m_view->SetStatus(
		std::format(L"Downloading {}\u2026  (Esc cancels)", Utf8ToWide(file.name)));

	m_connection->Post(
		[this, results = m_results, remotePath, localFile,
			stopToken = m_downloadStop.get_token()](RemoteFiles *files)
		{
			std::optional<std::wstring> message;

			if (!files)
			{
				message = L"The connection is closed.";
			}
			else
			{
				wil::unique_hfile handle(CreateFileW(localFile.c_str(), GENERIC_WRITE, 0, nullptr,
					CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));

				if (!handle)
				{
					message = L"The file can't be saved.";
				}
				else
				{
					MarkAsDownloaded(localFile);

					// A file that reports a wrong size mustn't fill the disk.
					uint64_t total = 0;
					auto failure = files->Download(remotePath,
						[&](const char *data, size_t size)
						{
							DWORD written = 0;
							total += size;
							return !stopToken.stop_requested() && total <= MAX_OPEN_SIZE
								&& WriteFile(handle.get(), data, static_cast<DWORD>(size), &written,
									nullptr)
								&& written == size;
						});
					handle.reset();

					if (failure)
					{
						message = GetErrorText(*failure);
						DeleteFileW(localFile.c_str());
					}
					else
					{
						SetFileAttributesW(localFile.c_str(), FILE_ATTRIBUTE_READONLY);
					}
				}
			}

			results->Add([this, localFile, message] { OnDownloaded(localFile, message); });
		});
}

void RemoteFilePanel::OnDownloaded(const std::filesystem::path &localFile,
	std::optional<std::wstring> error)
{
	m_downloading = false;

	if (error)
	{
		m_view->SetStatus(*error);
		return;
	}

	m_copies.push_back(localFile);
	m_view->SetStatus(L"A read-only copy was downloaded. Changes aren't sent to the server.");

	auto name = localFile.filename().wstring();

	if (!IsSafeToOpen(name))
	{
		auto message = std::format(
			L"\"{}\" comes from a server. Opening this type of file can run code on this computer."
			L"\n\nOpen it anyway?",
			name);

		if (MessageBox(m_view->GetHWND(), message.c_str(), L"Open file from server",
				MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)
			!= IDYES)
		{
			return;
		}
	}

	SHELLEXECUTEINFO info = {};
	info.cbSize = sizeof(info);
	info.hwnd = m_view->GetHWND();
	info.lpFile = localFile.c_str();
	info.nShow = SW_SHOWNORMAL;
	ShellExecuteEx(&info);
}

void RemoteFilePanel::DeleteCopies()
{
	for (const auto &copy : m_copies)
	{
		// A copy that's no longer read-only may have been changed, so it's kept.
		DWORD attributes = GetFileAttributesW(copy.c_str());

		if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY))
		{
			std::error_code error;
			SetFileAttributesW(copy.c_str(), FILE_ATTRIBUTE_NORMAL);
			std::filesystem::remove(copy, error);
			std::filesystem::remove(copy.parent_path(), error);
		}
	}
}

}
