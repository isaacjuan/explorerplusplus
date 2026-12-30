// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "RemoteFilePanel.h"
#include "../AppServices.h"
#include "../Browser.h"
#include "../HexDump.h"
#include "../ZipListing.h"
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

	case FileError::AlreadyExists:
		return L"There's already something with that name.";

	case FileError::Failed:
	default:
		return L"The server couldn't complete the request.";
	}
}

// A preview doesn't need more than the start of a text. Images need the whole file.
constexpr size_t MAX_PREVIEW_TEXT_SIZE = 64 * 1024;
constexpr uint64_t MAX_PREVIEW_IMAGE_SIZE = 10 * 1024 * 1024;

bool SaveCopy(const std::filesystem::path &localFile, const std::string &content);

// Only the end of an archive on the server is read, so it can be of any size.
bool SaveZipListing(RemoteFiles &files, const std::string &remotePath,
	const std::filesystem::path &localFile, uint64_t fileSize, const std::function<bool()> &isWanted)
{
	auto listing = ReadZipListing(fileSize,
		[&](uint64_t offset, size_t size) -> std::optional<std::string>
		{
			if (!isWanted())
			{
				return std::nullopt;
			}

			auto data = files.ReadRange(remotePath, offset, size);

			if (auto *content = std::get_if<std::string>(&data))
			{
				return std::move(*content);
			}

			return std::nullopt;
		});

	return listing && isWanted() && SaveCopy(localFile, WideToUtf8(*listing));
}

// Saves the part of a file that's needed for its preview. Returns false if there's nothing to show.
// The name of the file is changed if the content turns out not to be text.
bool SavePreview(RemoteFiles &files, const std::string &remotePath,
	std::filesystem::path &localFile, PreviewKind kind, const std::function<bool()> &isWanted)
{
	bool isImage = kind == PreviewKind::Image;
	size_t limit = isImage ? static_cast<size_t>(MAX_PREVIEW_IMAGE_SIZE) : MAX_PREVIEW_TEXT_SIZE;
	std::string content;
	bool truncated = false;
	auto failure = files.Download(remotePath,
		[&](const char *data, size_t size)
		{
			if (!isWanted())
			{
				return false;
			}

			truncated = content.size() + size > limit;
			content.append(data, (std::min)(size, limit - content.size()));
			return !truncated;
		});

	// A file that's longer than needed ends the download early.
	if (!isWanted() || (failure && !(truncated && failure == FileError::Cancelled))
		|| (isImage && truncated))
	{
		return false;
	}

	if (!isImage)
	{
		if (IsBinaryData(content))
		{
			// No program is registered for this type, so none reads the content.
			localFile.replace_filename(L"preview.eppbin");
		}
		// Cutting within a character would spoil the whole text.
		else if (auto end = content.rfind('\n'); truncated && end != std::string::npos)
		{
			content.resize(end + 1);
		}
	}

	return SaveCopy(localFile, content);
}

bool SaveCopy(const std::filesystem::path &localFile, const std::string &content)
{
	wil::unique_hfile handle(CreateFileW(localFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
		FILE_ATTRIBUTE_NORMAL, nullptr));
	DWORD written = 0;

	if (!handle
		|| !WriteFile(handle.get(), content.data(), static_cast<DWORD>(content.size()), &written,
			nullptr))
	{
		return false;
	}

	handle.reset();
	MarkAsDownloaded(localFile);
	SetFileAttributesW(localFile.c_str(), FILE_ATTRIBUTE_READONLY);
	return true;
}

// Lets the user choose files or a folder of this computer. Returns nothing if that was cancelled.
std::vector<std::filesystem::path> ChooseLocalItems(HWND parent, bool folders, bool several,
	const wchar_t *title)
{
	auto dialog = wil::CoCreateInstanceNoThrow<IFileOpenDialog>(CLSID_FileOpenDialog);
	FILEOPENDIALOGOPTIONS options = 0;

	if (!dialog || FAILED(dialog->GetOptions(&options)))
	{
		return {};
	}

	options |= FOS_FORCEFILESYSTEM | (folders ? FOS_PICKFOLDERS : 0)
		| (several ? FOS_ALLOWMULTISELECT : 0);
	dialog->SetOptions(options);
	dialog->SetTitle(title);
	wil::com_ptr_nothrow<IShellItemArray> results;
	DWORD count = 0;

	if (FAILED(dialog->Show(parent)) || FAILED(dialog->GetResults(&results))
		|| FAILED(results->GetCount(&count)))
	{
		return {};
	}

	std::vector<std::filesystem::path> paths;

	for (DWORD i = 0; i < count; i++)
	{
		wil::com_ptr_nothrow<IShellItem> item;
		wil::unique_cotaskmem_string path;

		if (SUCCEEDED(results->GetItemAt(i, &item))
			&& SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
		{
			paths.emplace_back(path.get());
		}
	}

	return paths;
}

// Returns whether existing items are replaced, or nothing if the user cancels.
std::optional<bool> AskAboutConflicts(HWND parent, const wchar_t *place)
{
	auto message = std::format(
		L"Some of these items already exist {}.\n\nReplace the files that exist?\n\nYes replaces "
		L"them, No keeps them and copies the rest.",
		place);
	int choice = MessageBox(parent, message.c_str(), L"Replace files",
		MB_ICONWARNING | MB_YESNOCANCEL | MB_DEFBUTTON2);

	if (choice == IDYES)
	{
		return true;
	}

	if (choice == IDNO)
	{
		return false;
	}

	return std::nullopt;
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
	m_transferStop.request_stop();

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
	m_transferStop.request_stop();
	m_transferring = false;
	m_nextStatus.clear();
	m_newFolder.clear();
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
	OnSelectionChanged({});
}

void RemoteFilePanel::Hide()
{
	m_view->SetRequested(false);
	++*m_previewRequest;

	if (m_previewObserver.end)
	{
		m_previewObserver.end();
	}
}

void RemoteFilePanel::SetPreviewObserver(PreviewObserver observer)
{
	m_previewObserver = std::move(observer);
}

void RemoteFilePanel::ShowPreview(const std::vector<std::wstring> &lines,
	const std::filesystem::path &file)
{
	if (!m_view->IsRequested() || !m_previewObserver.show)
	{
		return;
	}

	m_previewObserver.show(lines, file.wstring());

	// Only the copy that's shown is kept.
	if (m_previewCopy != file)
	{
		DeleteCopy(m_previewCopy);
		m_previewCopy = file;
	}
}

void RemoteFilePanel::OnSelectionChanged(const std::vector<int> &indices)
{
	// Any preview that's still being downloaded isn't needed anymore.
	int request = ++*m_previewRequest;

	if (!m_view->IsRequested() || !m_previewObserver.isVisible || !m_previewObserver.isVisible())
	{
		return;
	}

	auto items = GetItems(indices);

	if (items.size() != 1)
	{
		ShowPreview({ m_name, Utf8ToWide(m_path),
						items.empty() ? std::wstring()
									  : std::format(L"{} items selected", items.size()) },
			{});
		return;
	}

	const auto &file = items[0];
	auto name = Utf8ToWide(file.name);
	std::vector<std::wstring> lines = { name,
		file.isDirectory ? std::wstring(L"Folder") : m_view->GetText(file, FileColumn::Size),
		L"Modified: " + m_view->GetText(file, FileColumn::Modified),
		m_view->GetText(file, FileColumn::Permissions) };
	ShowPreview(lines, {});

	constexpr uint32_t TYPE_MASK = 0170000;
	constexpr uint32_t REGULAR_FILE = 0100000;
	auto type = file.permissions & TYPE_MASK;
	auto kind = GetPreviewKind(name);

	if (!m_connection || file.isDirectory || file.size == 0 || (type != 0 && type != REGULAR_FILE)
		|| (kind == PreviewKind::Image && file.size > MAX_PREVIEW_IMAGE_SIZE))
	{
		return;
	}

	std::error_code error;
	auto folder = std::filesystem::temp_directory_path(error) / L"Explorer++ SSH"
		/ TerminalShellHelper::CreateMarkerId();
	std::filesystem::create_directories(folder, error);

	if (error)
	{
		return;
	}

	bool isZip = IsZipName(name);
	auto localFile = folder / (isZip ? L"preview.epplisting" : GetPreviewFileName(name));
	m_connection->Post(
		[this, results = m_results, latest = m_previewRequest, request, kind, lines,
			requestedFile = localFile, isZip, fileSize = file.size,
			remotePath = AppendRemoteName(m_path, file.name)](RemoteFiles *files)
		{
			auto localFile = requestedFile;

			std::function<bool()> isWanted = [&] { return latest->load() == request; };
			bool saved = files && isZip
				&& SaveZipListing(*files, remotePath, localFile, fileSize, isWanted);

			// Something that's only named like an archive is shown like any other file.
			if (files && !saved)
			{
				if (isZip)
				{
					localFile.replace_filename(GetPreviewFileName(L""));
				}

				saved = SavePreview(*files, remotePath, localFile, kind, isWanted);
			}

			if (saved)
			{
				results->Add(
					[this, request, lines, localFile]
					{
						if (request == m_previewRequest->load())
						{
							ShowPreview(lines, localFile);
						}
						else
						{
							DeleteCopy(localFile);
						}
					});
			}
			else
			{
				std::error_code removeError;
				std::filesystem::remove(localFile.parent_path(), removeError);
			}
		});
}

void RemoteFilePanel::OnConnectionClosed()
{
	m_connection.reset();
	m_transferring = false;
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
	if (m_transferring)
	{
		m_transferStop.request_stop();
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
	m_view->SetStatus(m_transferring ? L"The folder is opened after the download." : L"Loading\u2026");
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
	auto status = std::format(L"{}  \u2014  {} item{}{}", m_name, m_files.size(),
		m_files.size() == 1 ? L"" : L"s",
		listing.truncated ? L" (the folder has more, which aren't shown)" : L"");
	m_view->SetStatus(m_nextStatus.empty() ? status : std::exchange(m_nextStatus, {}));

	if (auto newFolder = std::exchange(m_newFolder, {}); !newFolder.empty())
	{
		auto itr = std::ranges::find(m_files, newFolder, &RemoteFile::name);

		if (itr != m_files.end())
		{
			m_view->StartRename(static_cast<int>(itr - m_files.begin()));
		}
	}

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
	if (!m_connection || m_transferring)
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
	m_transferring = true;
	m_transferStop = {};
	m_view->SetStatus(
		std::format(L"Downloading {}\u2026  (Esc cancels)", Utf8ToWide(file.name)));

	m_connection->Post(
		[this, results = m_results, remotePath, localFile,
			stopToken = m_transferStop.get_token()](RemoteFiles *files)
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
	m_transferring = false;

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

bool RemoteFilePanel::IsTransferring() const
{
	return m_transferring;
}

std::vector<RemoteFile> RemoteFilePanel::GetItems(const std::vector<int> &indices) const
{
	std::vector<RemoteFile> items;

	for (int index : indices)
	{
		if (index >= 0 && index < static_cast<int>(m_files.size()))
		{
			items.push_back(m_files[index]);
		}
	}

	return items;
}

void RemoteFilePanel::StartOperation(const std::wstring &verb, Operation operation)
{
	if (!m_connection || m_transferring)
	{
		return;
	}

	m_transferring = true;
	m_transferStop = {};
	int id = ++m_transfer;
	m_view->SetStatus(std::format(L"{}\u2026  (Esc cancels)", verb));

	m_connection->Post(
		[this, results = m_results, id, verb, folder = m_path, operation = std::move(operation),
			stopToken = m_transferStop.get_token()](RemoteFiles *files)
		{
			std::optional<OperationResult> result;

			if (files)
			{
				std::chrono::steady_clock::time_point lastUpdate;
				OperationControl control = { stopToken,
					[&](const std::string &name)
					{
						// Updating for each of many small files would keep the window busy.
						auto now = std::chrono::steady_clock::now();

						if (now - lastUpdate < std::chrono::milliseconds(200))
						{
							return;
						}

						lastUpdate = now;
						results->Add(
							[this, id, verb, name]
							{
								if (id == m_transfer && m_transferring)
								{
									m_view->SetStatus(std::format(L"{} {}\u2026  (Esc cancels)", verb,
										Utf8ToWide(name)));
								}
							});
					} };
				result = operation(*files, control);
			}

			results->Add([this, id, verb, folder, result]
				{ OnOperationFinished(id, verb, folder, result); });
		});
}

void RemoteFilePanel::OnOperationFinished(int operation, const std::wstring &verb,
	const std::string &folder, std::optional<OperationResult> result)
{
	if (operation != m_transfer || !m_transferring)
	{
		return;
	}

	m_transferring = false;

	if (!result)
	{
		OnConnectionClosed();
		return;
	}

	auto status = std::format(L"{}{}: {} done", verb, result->cancelled ? L" cancelled" : L"",
		result->done);

	if (result->skipped)
	{
		status += std::format(L", {} skipped", result->skipped);
	}

	if (result->failed)
	{
		status += std::format(L", {} failed. {}", result->failed,
			GetErrorText(result->firstError.value_or(FileError::Failed)));
	}

	m_view->SetStatus(status);

	if (folder == m_path)
	{
		m_nextStatus = status;
		List(m_path, false);
	}
}

void RemoteFilePanel::OnDownloadClicked(const std::vector<int> &indices)
{
	auto items = GetItems(indices);
	auto connection = m_connection;
	auto folder = m_path;

	if (items.empty() || !connection || m_transferring)
	{
		return;
	}

	// A dialog handles messages, so the window may be closed while it's shown.
	auto results = m_results;
	auto chosen = ChooseLocalItems(m_view->GetHWND(), true, false, L"Download to");

	if (!results->panel || chosen.empty() || connection != m_connection)
	{
		return;
	}

	bool replace = false;

	if (HasLocalConflicts(items, chosen[0]))
	{
		auto choice = AskAboutConflicts(m_view->GetHWND(), L"in that folder");

		if (!results->panel || !choice || connection != m_connection)
		{
			return;
		}

		replace = *choice;
	}

	StartOperation(L"Download",
		[items, folder, localFolder = chosen[0], replace](RemoteFiles &files,
			const OperationControl &control)
		{ return DownloadItems(files, folder, items, localFolder, replace, control); });
}

void RemoteFilePanel::OnUploadClicked(bool folders)
{
	auto connection = m_connection;
	auto folder = m_path;

	if (!connection || folder.empty() || m_transferring)
	{
		return;
	}

	auto results = m_results;
	auto items = ChooseLocalItems(m_view->GetHWND(), folders, true,
		folders ? L"Upload folders" : L"Upload files");

	if (!results->panel || items.empty() || connection != m_connection)
	{
		return;
	}

	Upload(items, folder);
}

// Asks the server first whether anything would be replaced.
void RemoteFilePanel::Upload(const std::vector<std::filesystem::path> &items,
	const std::string &folder)
{
	auto connection = m_connection;
	m_view->SetStatus(L"Checking the server\u2026");

	connection->Post(
		[this, results = m_results, connection = std::weak_ptr(connection), items,
			folder](RemoteFiles *files)
		{
			if (!files)
			{
				return;
			}

			bool conflicts = HasRemoteConflicts(*files, items, folder);
			results->Add(
				[this, results, connection, items, folder, conflicts]
				{
					auto current = connection.lock();

					if (!current || current != m_connection || m_transferring)
					{
						return;
					}

					bool replace = false;

					if (conflicts)
					{
						auto choice = AskAboutConflicts(m_view->GetHWND(), L"on the server");

						if (!results->panel || current != m_connection)
						{
							return;
						}

						if (!choice)
						{
							m_view->SetStatus(L"Upload cancelled.");
							return;
						}

						replace = *choice;
					}

					StartOperation(L"Upload",
						[items, folder, replace](RemoteFiles &files,
							const OperationControl &control)
						{ return UploadItems(files, items, folder, replace, control); });
				});
		});
}

void RemoteFilePanel::OnNewFolderClicked()
{
	if (!m_connection || m_path.empty() || m_transferring)
	{
		return;
	}

	auto name = GetNewFolderName(m_files);
	auto path = AppendRemoteName(m_path, name);
	m_newFolder = name;

	StartOperation(L"New folder",
		[path](RemoteFiles &files, const OperationControl &)
		{
			OperationResult result;

			if (auto error = files.MakeFolder(path))
			{
				result.failed = 1;
				result.firstError = error;
			}
			else
			{
				result.done = 1;
			}

			return result;
		});
}

void RemoteFilePanel::OnDeleteClicked(const std::vector<int> &indices)
{
	auto items = GetItems(indices);
	auto connection = m_connection;
	auto folder = m_path;

	if (items.empty() || !connection || m_transferring)
	{
		return;
	}

	bool hasFolder = std::ranges::any_of(items,
		[](const RemoteFile &item) { return item.isDirectory && !item.isLink; });
	auto what = items.size() == 1 ? std::format(L"\"{}\"", Utf8ToWide(items[0].name))
								  : std::format(L"these {} items", items.size());
	auto message = std::format(L"Permanently delete {} from {}?{}\n\nThere's no recycle bin on the "
							   L"server, so this can't be undone.",
		what, m_name, hasFolder ? L"\n\nFolders are deleted with everything in them." : L"");
	auto results = m_results;

	if (MessageBox(m_view->GetHWND(), message.c_str(), L"Delete from server",
			MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)
			!= IDYES
		|| !results->panel || connection != m_connection)
	{
		return;
	}

	StartOperation(L"Delete",
		[items, folder](RemoteFiles &files, const OperationControl &control)
		{ return DeleteItems(files, folder, items, control); });
}

void RemoteFilePanel::OnItemRenamed(int index, const std::wstring &name)
{
	auto items = GetItems({ index });

	if (items.empty() || name == Utf8ToWide(items[0].name))
	{
		return;
	}

	if (!IsValidRemoteName(name))
	{
		m_view->SetStatus(L"That name can't be used.");
		return;
	}

	auto from = AppendRemoteName(m_path, items[0].name);
	auto to = AppendRemoteName(m_path, WideToUtf8(name));

	StartOperation(L"Rename",
		[from, to](RemoteFiles &files, const OperationControl &)
		{
			OperationResult result;

			if (auto error = files.Rename(from, to))
			{
				result.failed = 1;
				result.firstError = error;
			}
			else
			{
				result.done = 1;
			}

			return result;
		});
}

void RemoteFilePanel::DeleteCopies()
{
	for (const auto &copy : m_copies)
	{
		DeleteCopy(copy);
	}

	DeleteCopy(m_previewCopy);
}

void RemoteFilePanel::DeleteCopy(const std::filesystem::path &copy)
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
