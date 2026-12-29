// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "Git/GitRepository.h"
#include "../Helper/WeakPtr.h"
#include "../Helper/WeakPtrFactory.h"
#include <boost/core/noncopyable.hpp>
#include <boost/signals2.hpp>
#include <concurrencpp/concurrencpp.h>
#include <wil/filesystem.h>
#include <wil/resource.h>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

class AppServices;
class Browser;
struct Config;
class Runtime;
class WindowSubclass;

// Keeps track of the repository that the current folder of a window is in. The repository is read in
// the background, and again whenever its files change. Nothing is read unless the status is shown
// somewhere: in the Git panel or in the Git column.
class GitMonitor : private boost::noncopyable
{
public:
	using StatusUpdatedSignal = boost::signals2::signal<void()>;

	GitMonitor(Browser *browser, AppServices *appServices);
	~GitMonitor();

	// Empty if the current folder isn't in a repository. Directly after a navigation, this is still
	// the status of the previous repository.
	const std::optional<Git::RepositoryStatus> &GetStatus() const;

	// The current folder, or empty if it isn't in the file system or nothing has to be read.
	const std::wstring &GetFolder() const;

	// Reads the repository again. Changes are then looked for, even in a slow location.
	void RefreshFully();

	// Signaled when the status was read (even if it's the same as before) and when the current tab or
	// folder changes.
	boost::signals2::connection AddStatusUpdatedObserver(
		const StatusUpdatedSignal::slot_type &observer);

private:
	static constexpr UINT WM_APP_FILES_CHANGED = WM_APP + 1;
	static constexpr UINT_PTR REFRESH_TIMER_ID = 1;

	LRESULT MessageWindowSubclass(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

	void OnLifecycleStateChanged();
	void OnFolderMayHaveChanged();
	bool IsStatusShown() const;
	std::wstring DetermineFolder() const;

	void Refresh();
	static concurrencpp::null_result RefreshAsync(WeakPtr<GitMonitor> weakSelf,
		const Runtime *runtime, std::wstring folder, std::set<std::wstring> slowRootsToCheck,
		std::stop_token stopToken);
	void OnStatusRead(std::optional<Git::RepositoryStatus> status,
		std::chrono::milliseconds duration);
	void StopRefreshing();
	void UpdateWatchers();
	void OnRepositoryFilesChanged();

	Browser *const m_browser;
	Config *const m_config;
	const Runtime *const m_runtime;

	// Receives the notifications from the watchers and the timer.
	const wil::unique_hwnd m_messageWindow;
	const std::unique_ptr<WindowSubclass> m_messageWindowSubclass;

	std::wstring m_folder;
	std::optional<Git::RepositoryStatus> m_status;
	std::set<std::wstring> m_slowRootsToCheck;
	StatusUpdatedSignal m_statusUpdatedSignal;

	std::stop_source m_refreshStopSource;
	bool m_refreshing = false;
	bool m_refreshAgain = false;
	std::chrono::milliseconds m_lastDuration{ 0 };

	std::vector<std::wstring> m_watchedFolders;
	std::vector<wil::unique_folder_watcher_nothrow> m_watchers;

	std::vector<boost::signals2::scoped_connection> m_connections;
	WeakPtrFactory<GitMonitor> m_weakPtrFactory{ this };
};
