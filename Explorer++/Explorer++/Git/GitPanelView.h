// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "../ViewBase.h"
#include "Git/GitRepository.h"
#include <wil/resource.h>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class ThemeManager;

class GitPanelViewDelegate
{
public:
	virtual ~GitPanelViewDelegate() = default;

	virtual void OnRefreshClicked() = 0;
	virtual void OnCloseClicked() = 0;
	virtual void OnFileSelected(const Git::ChangedFile &file) = 0;
	virtual void OnFileActivated(const Git::ChangedFile &file) = 0;
	virtual void OnListFocused() = 0;
	virtual void OnRepositoryFilesChanged() = 0;
	virtual void OnRefreshTimer() = 0;
};

// The panel at the bottom of the window, to the right of the terminal: a summary, buttons to refresh
// and close and, below that, the list of changed files.
class GitPanelView : public ViewBase
{
public:
	GitPanelView(HWND parent, const ThemeManager *themeManager);

	void SetDelegate(GitPanelViewDelegate *delegate);
	void SetWidthRequestedCallback(std::function<void(int width)> callback);
	void SetHeightRequestedCallback(std::function<void(int height)> callback);
	void SetAvailabilityChangedCallback(std::function<void()> callback);

	// The panel only takes up space while there's a repository to show.
	void SetAvailable(bool available);
	bool IsAvailable() const;

	void SetSummary(const std::wstring &summary);

	// The message is shown if there are no files.
	void SetFiles(const std::vector<Git::ChangedFile> &files, const std::wstring &message);

	// Results in a call to OnRepositoryFilesChanged. This can be called from any thread, even when the
	// window has already been closed.
	static void NotifyRepositoryFilesChanged(HWND panel);

	// Results in a call to OnRefreshTimer, unless this is called again before that.
	void StartRefreshTimer(UINT delay);
	void StopRefreshTimer();

private:
	static constexpr wchar_t CLASS_NAME[] = L"Explorer++GitPanelClass";
	static constexpr UINT WM_APP_FILES_CHANGED = WM_APP + 1;
	static constexpr UINT_PTR REFRESH_TIMER_ID = 1;
	static constexpr int RESIZE_EDGE_SIZE = 5;
	static constexpr int HEADER_HEIGHT = 32;
	static constexpr WORD REFRESH_BUTTON_ID = 1;
	static constexpr WORD CLOSE_BUTTON_ID = 2;
	static constexpr WORD LIST_ID = 3;

	enum class ResizeEdge
	{
		Top,
		Left
	};

	static HWND CreatePanel(HWND parent);

	LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	std::optional<LRESULT> OnListNotification(NMHDR *header);
	void OnPaint();
	void OnMouseMove(const POINT &point);
	std::optional<ResizeEdge> GetResizeEdge(const POINT &point) const;
	const Git::ChangedFile *GetFile(int index) const;
	RECT GetListBounds() const;
	int Scale(int value) const;
	void UpdateFont();
	void UpdateLayout();

	const ThemeManager *const m_themeManager;
	GitPanelViewDelegate *m_delegate = nullptr;
	std::function<void(int width)> m_widthRequestedCallback;
	std::function<void(int height)> m_heightRequestedCallback;
	std::function<void()> m_availabilityChangedCallback;
	bool m_available = false;
	std::optional<ResizeEdge> m_resizing;

	wil::unique_hfont m_font;
	std::wstring m_summary;
	std::wstring m_message;
	std::vector<Git::ChangedFile> m_files;
	bool m_updatingFiles = false;

	HWND m_refreshButton;
	HWND m_closeButton;
	HWND m_list;
};
