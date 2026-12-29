// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitPanel.h"
#include "AppServices.h"
#include "Browser.h"
#include "BrowserView.h"
#include "Config.h"
#include "Git/GitStatusText.h"
#include "ShellBrowser/NavigationEvents.h"
#include "Runtime.h"
#include "RuntimeHelper.h"
#include "ShellBrowser/NavigateParams.h"
#include "ShellBrowser/ShellBrowser.h"
#include "ShellBrowser/ShellBrowserView.h"
#include "ShellBrowser/ShellNavigationController.h"
#include "TabEvents.h"
#include "../Helper/ShellHelper.h"
#include <algorithm>
#include <filesystem>

using namespace std::chrono_literals;

GitPanel::GitPanel(GitPanelView *view, Browser *browser, AppServices *appServices) :
	m_view(view),
	m_browser(browser),
	m_config(appServices->GetConfig()),
	m_runtime(appServices->GetRuntime()),
	m_commandTarget(browser->GetCommandTargetManager(), this)
{
	m_view->SetDelegate(this);

	m_connections.push_back(m_config->showGitPanel.addObserver(
		std::bind(&GitPanel::OnFolderMayHaveChanged, this)));
	m_connections.push_back(m_browser->AddLifecycleStateChangedObserver(
		std::bind(&GitPanel::OnBrowserStateChanged, this)));
	m_connections.push_back(appServices->GetNavigationEvents()->AddCommittedObserver(
		std::bind(&GitPanel::OnFolderMayHaveChanged, this),
		NavigationEventScope::ForActiveShellBrowser(*m_browser)));
	m_connections.push_back(appServices->GetTabEvents()->AddSelectedObserver(
		std::bind(&GitPanel::OnFolderMayHaveChanged, this), TabEventScope::ForBrowser(*m_browser)));
}

GitPanel::~GitPanel()
{
	m_refreshStopSource.request_stop();
	m_changesStopSource.request_stop();
	m_view->SetDelegate(nullptr);
}

void GitPanel::OnBrowserStateChanged()
{
	if (m_browser->GetLifecycleState() == Browser::LifecycleState::Main)
	{
		OnFolderMayHaveChanged();
	}
	else
	{
		m_refreshStopSource.request_stop();
		m_changesStopSource.request_stop();
		m_view->StopRefreshTimer();
		m_watchers.clear();
	}
}

bool GitPanel::IsActive() const
{
	return m_config->showGitPanel.get()
		&& m_browser->GetLifecycleState() == Browser::LifecycleState::Main;
}

std::wstring GitPanel::GetFolder() const
{
	std::wstring path;

	if (FAILED(GetDisplayName(m_browser->GetActiveShellBrowser()->GetDirectory().Raw(),
			SHGDN_FORPARSING, path))
		|| path.starts_with(L"::"))
	{
		return {};
	}

	return path;
}

void GitPanel::OnFolderMayHaveChanged()
{
	if (m_browser->GetLifecycleState() != Browser::LifecycleState::Main)
	{
		return;
	}

	auto folder = IsActive() ? GetFolder() : L"";

	if (folder == m_folder)
	{
		return;
	}

	m_folder = folder;
	m_refreshStopSource.request_stop();
	m_refreshing = false;

	if (m_folder.empty())
	{
		Clear();
		return;
	}

	Refresh();
}

void GitPanel::Clear()
{
	if (m_view->IsAvailable() && IsChild(m_view->GetHWND(), GetFocus())
		&& m_browser->GetLifecycleState() == Browser::LifecycleState::Main)
	{
		m_browser->GetActiveShellBrowser()->GetView()->Focus();
	}

	m_changesStopSource.request_stop();
	m_view->StopRefreshTimer();
	m_status.reset();
	UpdateWatchers();
	m_view->SetAvailable(false);
}

void GitPanel::Refresh()
{
	if (m_folder.empty() || !IsActive())
	{
		return;
	}

	if (m_refreshing)
	{
		m_refreshAgain = true;
		return;
	}

	m_view->StopRefreshTimer();
	m_refreshing = true;
	m_refreshAgain = false;
	m_refreshStopSource = {};
	RefreshAsync(m_weakPtrFactory.GetWeakPtr(), m_runtime, m_folder, m_slowRootsToCheck,
		m_refreshStopSource.get_token());
}

concurrencpp::null_result GitPanel::RefreshAsync(WeakPtr<GitPanel> weakSelf, const Runtime *runtime,
	std::wstring folder, std::set<std::wstring> slowRootsToCheck, std::stop_token stopToken)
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

void GitPanel::OnStatusRead(std::optional<Git::RepositoryStatus> status,
	std::chrono::milliseconds duration)
{
	m_refreshing = false;
	m_lastDuration = duration;

	if (!status)
	{
		Clear();
		return;
	}

	if (status != m_status)
	{
		m_status = std::move(status);
		m_view->SetSummary(Git::StatusText::GetSummary(*m_status));
		m_view->SetFiles(m_status->files, Git::StatusText::GetMessage(*m_status));
	}

	UpdateWatchers();
	m_view->SetAvailable(true);

	if (m_refreshAgain)
	{
		m_refreshAgain = false;
		OnRepositoryFilesChanged();
	}
}

void GitPanel::UpdateWatchers()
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
		auto watcher = wil::make_folder_watcher_nothrow(folder.c_str(), true,
			wil::FolderChangeEvents::FileName | wil::FolderChangeEvents::DirectoryName
				| wil::FolderChangeEvents::LastWriteTime,
			[panel = m_view->GetHWND()] { GitPanelView::NotifyRepositoryFilesChanged(panel); });

		if (watcher)
		{
			m_watchers.push_back(std::move(watcher));
		}
	}
}

// Changes usually come in large numbers (e.g. when building a project). The delay limits the time
// that's spent on reading a large repository again and again.
void GitPanel::OnRepositoryFilesChanged()
{
	if (m_refreshing)
	{
		m_refreshAgain = true;
		return;
	}

	if (m_refreshAgain)
	{
		// The timer is already running.
		return;
	}

	m_refreshAgain = true;
	auto delay = (std::max)(500ms, 4 * m_lastDuration);
	m_view->StartRefreshTimer(static_cast<UINT>(delay.count()));
}

void GitPanel::OnRefreshTimer()
{
	Refresh();
}

void GitPanel::OnRefreshClicked()
{
	if (m_status && !m_status->filesChecked && m_status->error.empty())
	{
		m_slowRootsToCheck.insert(m_status->root);
		m_view->SetFiles({}, L"Looking for changes...");
		m_status.reset();
	}

	Refresh();
}

void GitPanel::OnCloseClicked()
{
	m_config->showGitPanel = false;
}

void GitPanel::OnListFocused()
{
	m_commandTarget.TargetFocused();
}

bool GitPanel::IsCommandEnabled(int command) const
{
	UNREFERENCED_PARAMETER(command);
	return false;
}

void GitPanel::ExecuteCommand(int command)
{
	UNREFERENCED_PARAMETER(command);
}

void GitPanel::OnFileSelected(const Git::ChangedFile &file)
{
	if (!m_status)
	{
		return;
	}

	m_changesStopSource.request_stop();
	m_changesStopSource = {};
	ShowChangesAsync(m_weakPtrFactory.GetWeakPtr(), m_runtime, m_status->root, file.path,
		m_changesStopSource.get_token());
}

concurrencpp::null_result GitPanel::ShowChangesAsync(WeakPtr<GitPanel> weakSelf,
	const Runtime *runtime, std::wstring root, std::wstring path, std::stop_token stopToken)
{
	co_await ResumeOnComStaThread(runtime);

	auto changes = Git::ReadChanges(root, path, stopToken);

	co_await ResumeOnUiThread(runtime);

	if (weakSelf && !stopToken.stop_requested())
	{
		weakSelf->m_browser->GetView()->ShowMessageInPanel(L"Changes: " + path, changes);
	}
}

// Shows the file in the current tab. If it was deleted, the closest folder that still exists is shown.
void GitPanel::OnFileActivated(const Git::ChangedFile &file)
{
	if (!m_status)
	{
		return;
	}

	std::filesystem::path path = m_status->root + L"\\" + file.path;

	if (!path.has_filename())
	{
		path = path.parent_path();
	}

	unique_pidl_absolute pidlItem;
	HRESULT hr = ParseDisplayNameForNavigation(path.wstring(), pidlItem);
	auto folder = path.parent_path();
	std::error_code error;

	while (folder.has_relative_path() && !std::filesystem::is_directory(folder, error))
	{
		folder = folder.parent_path();
	}

	unique_pidl_absolute pidlFolder;

	if (FAILED(ParseDisplayNameForNavigation(folder.wstring(), pidlFolder)))
	{
		return;
	}

	auto navigateParams = NavigateParams::Normal(pidlFolder.get());

	if (SUCCEEDED(hr))
	{
		navigateParams.itemsToSelect.emplace_back(pidlItem.get());
	}

	auto *shellBrowser = m_browser->GetActiveShellBrowser();
	shellBrowser->GetNavigationController()->Navigate(navigateParams);
	m_browser->GetActiveShellBrowser()->GetView()->Focus();
}
