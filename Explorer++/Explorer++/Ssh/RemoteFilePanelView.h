// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "../ViewBase.h"
#include "RemoteFileText.h"
#include <boost/signals2.hpp>
#include <wil/com.h>
#include <wil/resource.h>
#include <commoncontrols.h>
#include <functional>
#include <string>
#include <vector>

struct Config;
class ThemeManager;

namespace Ssh
{

class RemoteFilePanelViewDelegate
{
public:
	virtual ~RemoteFilePanelViewDelegate() = default;

	virtual void OnPathEntered(const std::wstring &path) = 0;
	virtual void OnUpClicked() = 0;
	virtual void OnRefreshClicked() = 0;
	virtual void OnCloseClicked() = 0;
	virtual void OnCancelRequested() = 0;
	virtual void OnItemActivated(int index) = 0;
	virtual void OnColumnClicked(FileColumn column) = 0;
	virtual void OnDownloadClicked(const std::vector<int> &indices) = 0;
	virtual void OnUploadClicked(bool folders) = 0;
	virtual void OnNewFolderClicked() = 0;
	virtual void OnDeleteClicked(const std::vector<int> &indices) = 0;
	virtual void OnItemRenamed(int index, const std::wstring &name) = 0;
	virtual bool IsTransferring() const = 0;

	// Called once the selection has stopped changing.
	virtual void OnSelectionChanged(const std::vector<int> &indices) = 0;
	virtual void OnResultsAvailable() = 0;
};

// Shows the files of a server in place of the file list: the path, buttons and, below that, the
// files.
class RemoteFilePanelView : public ViewBase
{
public:
	RemoteFilePanelView(HWND parent, const Config *config, const ThemeManager *themeManager);

	void SetDelegate(RemoteFilePanelViewDelegate *delegate);
	void SetVisibilityChangedCallback(std::function<void()> callback);

	// Whether the panel should be shown. The window that contains it places it.
	void SetRequested(bool requested);
	bool IsRequested() const;

	void SetPath(const std::wstring &path);
	void SetFiles(const std::vector<RemoteFile> &files);
	void SetStatus(const std::wstring &status);
	void FocusList();

	// The text of a column, as shown in the list.
	std::wstring GetText(const RemoteFile &file, FileColumn column) const;

	// Lets the user type a new name for an item.
	void StartRename(int index);

	// Results in a call to OnResultsAvailable. This can be called from any thread.
	static void NotifyResultsAvailable(HWND panel);

private:
	static constexpr wchar_t CLASS_NAME[] = L"Explorer++RemoteFilePanelClass";
	static constexpr UINT WM_APP_RESULTS_AVAILABLE = WM_APP + 1;
	static constexpr WORD UP_BUTTON_ID = 1;
	static constexpr WORD REFRESH_BUTTON_ID = 2;
	static constexpr WORD CLOSE_BUTTON_ID = 3;
	static constexpr WORD PATH_ID = 4;
	static constexpr WORD LIST_ID = 5;

	static constexpr UINT_PTR SELECTION_TIMER_ID = 1;

	// Moving quickly through the list shouldn't download a preview for each file.
	static constexpr UINT SELECTION_DELAY = 250;

	// The commands of the context menu.
	static constexpr WORD OPEN_COMMAND_ID = 100;
	static constexpr WORD DOWNLOAD_COMMAND_ID = 101;
	static constexpr WORD UPLOAD_FILES_COMMAND_ID = 102;
	static constexpr WORD UPLOAD_FOLDER_COMMAND_ID = 103;
	static constexpr WORD NEW_FOLDER_COMMAND_ID = 104;
	static constexpr WORD RENAME_COMMAND_ID = 105;
	static constexpr WORD DELETE_COMMAND_ID = 106;
	static constexpr WORD CANCEL_COMMAND_ID = 107;

	static HWND CreatePanel(HWND parent);

	LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	LRESULT PathProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	std::optional<LRESULT> OnListNotification(NMHDR *header);
	void OnContextMenu(POINT point);
	bool OnMenuCommand(WORD id);
	std::vector<int> GetSelectedItems() const;
	void OnPaint();
	int GetIconIndex(const RemoteFile &file) const;
	int Scale(int value) const;
	void UpdateFont();
	void OnMainFontChanged();
	void UpdateLayout();

	const Config *const m_config;
	const ThemeManager *const m_themeManager;
	RemoteFilePanelViewDelegate *m_delegate = nullptr;
	std::function<void()> m_visibilityChangedCallback;
	bool m_requested = false;

	wil::unique_hfont m_font;
	wil::com_ptr_nothrow<IImageList> m_images;
	std::wstring m_status;
	std::vector<RemoteFile> m_files;
	HWND m_upButton;
	HWND m_refreshButton;
	HWND m_closeButton;
	HWND m_path;
	HWND m_list;
	std::vector<boost::signals2::scoped_connection> m_connections;
};

}
