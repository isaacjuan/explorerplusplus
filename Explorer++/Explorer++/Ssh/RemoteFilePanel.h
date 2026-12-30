// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "RemoteFilePanelView.h"
#include "RemoteOperations.h"
#include <boost/core/noncopyable.hpp>
#include <boost/signals2.hpp>
#include <atomic>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <vector>

class AppServices;
class Browser;

namespace Ssh
{

// Decides what the panel with the files of a server shows.
class RemoteFilePanel : private RemoteFilePanelViewDelegate, private boost::noncopyable
{
public:
	RemoteFilePanel(RemoteFilePanelView *view, Browser *browser, AppServices *appServices);
	~RemoteFilePanel();

	// Shows the home directory of a server.
	void SetConnection(std::shared_ptr<ShellInput> connection, const std::wstring &name);

	// Shows the files of the server again.
	void Show();

	// Shows details and a preview of what's selected here, in place of those of the local files.
	struct PreviewObserver
	{
		// Whether a preview would be seen, so that files aren't downloaded for nothing.
		std::function<bool()> isVisible;

		std::function<void(const std::vector<std::wstring> &lines, const std::wstring &previewFile)>
			show;

		// The local files are shown again.
		std::function<void()> end;
	};

	void SetPreviewObserver(PreviewObserver observer);

	// Called when the user opens another folder here.
	void SetFolderObserver(std::function<void(const std::wstring &folder)> observer);

	// Shows a folder that the shell on the server has changed to.
	void OpenFolder(const std::wstring &folder);

	// Called when the connection has ended.
	void OnConnectionClosed();

private:
	// Passes results from the thread of the connection to the UI thread.
	struct Results
	{
		std::mutex mutex;
		HWND panel = nullptr;
		std::deque<std::function<void()>> pending;

		void Add(std::function<void()> result);
	};

	// RemoteFilePanelViewDelegate
	void OnPathEntered(const std::wstring &path) override;
	void OnUpClicked() override;
	void OnRefreshClicked() override;
	void OnCloseClicked() override;
	void OnCancelRequested() override;
	void OnItemActivated(int index) override;
	void OnColumnClicked(FileColumn column) override;
	void OnResultsAvailable() override;
	void OnDownloadClicked(const std::vector<int> &indices) override;
	void OnUploadClicked(bool folders) override;
	void OnNewFolderClicked() override;
	void OnDeleteClicked(const std::vector<int> &indices) override;
	void OnItemRenamed(int index, const std::wstring &name) override;
	bool IsTransferring() const override;
	void OnSelectionChanged(const std::vector<int> &indices) override;

	using Operation =
		std::function<OperationResult(RemoteFiles &files, const OperationControl &control)>;

	// Runs an operation that changes or copies files. Only one runs at a time.
	void StartOperation(const std::wstring &verb, Operation operation);
	void OnOperationFinished(int operation, const std::wstring &verb, const std::string &folder,
		std::optional<OperationResult> result);
	void Upload(const std::vector<std::filesystem::path> &items, const std::string &folder);
	std::vector<RemoteFile> GetItems(const std::vector<int> &indices) const;

	void Hide();
	void List(const std::string &path, bool openedByUser = true);
	void OnListed(int request, bool openedByUser, std::optional<std::variant<RemoteListing, FileError>> result);
	void Download(const RemoteFile &file);
	void OnDownloaded(const std::filesystem::path &localFile, std::optional<std::wstring> error);
	void ShowFiles();
	void DeleteCopies();
	static void DeleteCopy(const std::filesystem::path &copy);
	void ShowPreview(const std::vector<std::wstring> &lines, const std::filesystem::path &file);

	RemoteFilePanelView *const m_view;
	Browser *const m_browser;
	const std::shared_ptr<Results> m_results = std::make_shared<Results>();
	std::shared_ptr<ShellInput> m_connection;
	std::wstring m_name;
	std::string m_path;
	std::function<void(const std::wstring &folder)> m_folderObserver;
	std::vector<RemoteFile> m_files;
	FileColumn m_sortColumn = FileColumn::Name;
	bool m_sortAscending = true;
	int m_listRequest = 0;
	bool m_transferring = false;
	int m_transfer = 0;
	std::stop_source m_transferStop;

	// Shown instead of the number of items the next time the folder is listed.
	std::wstring m_nextStatus;

	// The folder that's renamed once it's listed.
	std::string m_newFolder;

	PreviewObserver m_previewObserver;

	// Read by the thread of the connection, so that it can stop a preview that's no longer wanted.
	const std::shared_ptr<std::atomic<int>> m_previewRequest = std::make_shared<std::atomic<int>>();
	std::filesystem::path m_previewCopy;
	std::vector<std::filesystem::path> m_copies;
	std::vector<boost::signals2::scoped_connection> m_connections;
};

}
