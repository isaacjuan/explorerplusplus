// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitMonitor.h"
#include "AppServices.h"
#include "Browser.h"
#include "Config.h"
#include "Runtime.h"
#include "RuntimeHelper.h"
#include "ShellBrowser/Columns.h"
#include "ShellBrowser/NavigationEvents.h"
#include "ShellBrowser/ShellBrowser.h"
#include "ShellBrowser/ShellBrowserEvents.h"
#include "TabEvents.h"
#include "../Helper/MessageWindowHelper.h"
#include "../Helper/ShellHelper.h"
#include "../Helper/WindowSubclass.h"
#include <algorithm>

using namespace std::chrono_literals;

GitMonitor::GitMonitor(Browser *browser, AppServices *appServices) :
	m_browser(browser),
	m_config(appServices->GetConfig()),
	m_runtime(appServices->GetRuntime()),
	m_messageWindow(MessageWindowHelper::CreateMessageOnlyWindow()),
	m_messageWindowSubclass(std::make_unique<WindowSubclass>(m_messageWindow.get(),
		std::bind_front(&GitMonitor::MessageWindowSubclass, this)))
{
	m_connections.push_back(m_config->showGitPanel.addObserver(
		std::bind(&GitMonitor::OnFolderMayHaveChanged, this)));
	m_connections.push_back(m_browser->AddLifecycleStateChangedObserver(
		std::bind(&GitMonitor::OnLifecycleStateChanged, this)));
	// This also covers a change to the columns, since the folder is refreshed then.
	m_connections.push_back(appServices->GetNavigationEvents()->AddCommittedObserver(
		std::bind(&GitMonitor::OnFolderMayHaveChanged, this),
		NavigationEventScope::ForActiveShellBrowser(*m_browser)));
	m_connections.push_back(appServices->GetTabEvents()->AddSelectedObserver(
		std::bind(&GitMonitor::OnFolderMayHaveChanged, this),
		TabEventScope::ForBrowser(*m_browser)));
	m_connections.push_back(appServices->GetShellBrowserEvents()->AddViewModeChangedObserver(
		std::bind(&GitMonitor::OnFolderMayHaveChanged, this),
		ShellBrowserEventScope::ForActiveShellBrowser(*m_browser)));
}

GitMonitor::~GitMonitor()
{
	m_refreshStopSource.request_stop();
}

const std::optional<Git::RepositoryStatus> &GitMonitor::GetStatus() const
{
	return m_status;
}

const std::wstring &GitMonitor::GetFolder() const
{
	return m_folder;
}

boost::signals2::connection GitMonitor::AddStatusUpdatedObserver(
	const StatusUpdatedSignal::slot_type &observer)
{
	return m_statusUpdatedSignal.connect(observer);
}

LRESULT GitMonitor::MessageWindowSubclass(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_APP_FILES_CHANGED:
		OnRepositoryFilesChanged();
		return 0;

	case WM_TIMER:
		if (wParam == REFRESH_TIMER_ID)
		{
			Refresh();
			return 0;
		}
		break;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void GitMonitor::OnLifecycleStateChanged()
{
	if (m_browser->GetLifecycleState() == Browser::LifecycleState::Main)
	{
		OnFolderMayHaveChanged();
	}
	else
	{
		StopRefreshing();
		m_watchers.clear();
		m_watchedFolders.clear();
	}
}

bool GitMonitor::IsStatusShown() const
{
	if (m_config->showGitPanel.get())
	{
		return true;
	}

	const auto *shellBrowser = m_browser->GetActiveShellBrowser();

	if (shellBrowser->GetSortMode() == SortMode::GitStatus
		|| (shellBrowser->GetShowInGroups() && shellBrowser->GetGroupMode() == SortMode::GitStatus))
	{
		return true;
	}

	return shellBrowser->GetViewMode() == ViewMode::Details
		&& std::ranges::any_of(shellBrowser->GetColumnSet(FolderColumnSetType::FilesystemFolder),
			[](const Column_t &column)
			{ return column.type == ColumnType::GitStatus && column.checked; });
}

std::wstring GitMonitor::DetermineFolder() const
{
	std::wstring path;

	if (!IsStatusShown()
		|| FAILED(GetDisplayName(m_browser->GetActiveShellBrowser()->GetDirectory().Raw(),
			SHGDN_FORPARSING, path))
		|| path.starts_with(L"::"))
	{
		return {};
	}

	return path;
}

void GitMonitor::OnFolderMayHaveChanged()
{
	if (m_browser->GetLifecycleState() != Browser::LifecycleState::Main)
	{
		return;
	}

	auto folder = DetermineFolder();

	if (folder != m_folder)
	{
		m_folder = folder;
		StopRefreshing();

		if (m_folder.empty())
		{
			m_status.reset();
			UpdateWatchers();
		}
		else
		{
			Refresh();
		}
	}

	// The current tab may be a different one, even if the folder is the same.
	m_statusUpdatedSignal();
}

void GitMonitor::StopRefreshing()
{
	m_refreshStopSource.request_stop();
	m_refreshing = false;
	m_refreshAgain = false;
	KillTimer(m_messageWindow.get(), REFRESH_TIMER_ID);
}

void GitMonitor::RefreshFully()
{
	if (m_status && !m_status->filesChecked)
	{
		m_slowRootsToCheck.insert(m_status->root);
	}

	Refresh();
}

void GitMonitor::Refresh()
{
	KillTimer(m_messageWindow.get(), REFRESH_TIMER_ID);

	if (m_folder.empty() || m_browser->GetLifecycleState() != Browser::LifecycleState::Main)
	{
		return;
	}

	if (m_refreshing)
	{
		m_refreshAgain = true;
		return;
	}

	m_refreshing = true;
	m_refreshAgain = false;
	m_refreshStopSource = {};
	RefreshAsync(m_weakPtrFactory.GetWeakPtr(), m_runtime, m_folder, m_slowRootsToCheck,
		m_refreshStopSource.get_token());
}

concurrencpp::null_result GitMonitor::RefreshAsync(WeakPtr<GitMonitor> weakSelf,
	const Runtime *runtime, std::wstring folder, std::set<std::wstring> slowRootsToCheck,
	std::stop_token stopToken)
{
	co_await ResumeOnComStaThread(runtime);

	auto start = std::chrono::steady_clock::now();
	auto status = Git::ReadStatus(folder, slowRootsToCheck, stopToken);
	auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now() - start);

	co_await ResumeOnUiThread(runtime);

	if (weakSelf && !stopToken.stop_requested())
	{
		weakSelf->OnStatusRead(std::move(status), duration);
	}
}

void GitMonitor::OnStatusRead(std::optional<Git::RepositoryStatus> status,
	std::chrono::milliseconds duration)
{
	m_refreshing = false;
	m_lastDuration = duration;
	m_status = std::move(status);
	UpdateWatchers();

	if (m_refreshAgain)
	{
		m_refreshAgain = false;
		OnRepositoryFilesChanged();
	}

	m_statusUpdatedSignal();
}

void GitMonitor::UpdateWatchers()
{
	std::vector<std::wstring> folders;

	// If the files weren't checked, a change wouldn't make a difference.
	if (m_status && m_status->filesChecked && !Git::IsSlowLocation(m_status->root))
	{
		folders.push_back(m_status->root);

		// The data of a worktree or submodule is somewhere else.
		if (!m_status->dataFolder.starts_with(m_status->root + L"\\"))
		{
			folders.push_back(m_status->dataFolder);
		}
	}

	if (folders == m_watchedFolders)
	{
		return;
	}

	m_watchers.clear();
	m_watchedFolders = folders;

	for (const auto &folder : m_watchedFolders)
	{
		// The callback runs on another thread. If the window has been closed by then, the message is
		// simply lost.
		auto watcher = wil::make_folder_watcher_nothrow(folder.c_str(), true,
			wil::FolderChangeEvents::FileName | wil::FolderChangeEvents::DirectoryName
				| wil::FolderChangeEvents::LastWriteTime,
			[messageWindow = m_messageWindow.get()]
			{ PostMessage(messageWindow, WM_APP_FILES_CHANGED, 0, 0); });

		if (watcher)
		{
			m_watchers.push_back(std::move(watcher));
		}
	}
}

// Changes usually come in large numbers (e.g. when building a project). The delay limits the time
// that's spent on reading a large repository again and again.
void GitMonitor::OnRepositoryFilesChanged()
{
	// If this is already set, either the timer is running or a refresh will follow the current one.
	if (m_refreshAgain)
	{
		return;
	}

	m_refreshAgain = true;

	if (!m_refreshing)
	{
		auto delay = (std::max)(500ms, 4 * m_lastDuration);
		SetTimer(m_messageWindow.get(), REFRESH_TIMER_ID, static_cast<UINT>(delay.count()),
			nullptr);
	}
}
