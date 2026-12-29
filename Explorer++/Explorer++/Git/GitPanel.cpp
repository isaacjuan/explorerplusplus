// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitPanel.h"
#include "AppServices.h"
#include "Browser.h"
#include "BrowserView.h"
#include "Config.h"
#include "Git/GitMonitor.h"
#include "Git/GitStatusText.h"
#include "Runtime.h"
#include "RuntimeHelper.h"
#include "ShellBrowser/NavigateParams.h"
#include "ShellBrowser/ShellBrowser.h"
#include "ShellBrowser/ShellBrowserView.h"
#include "ShellBrowser/ShellNavigationController.h"
#include "../Helper/ShellHelper.h"
#include <filesystem>

GitPanel::GitPanel(GitPanelView *view, Browser *browser, GitMonitor *monitor,
	AppServices *appServices) :
	m_view(view),
	m_browser(browser),
	m_monitor(monitor),
	m_config(appServices->GetConfig()),
	m_runtime(appServices->GetRuntime()),
	m_commandTarget(browser->GetCommandTargetManager(), this)
{
	m_view->SetDelegate(this);

	m_connections.push_back(
		m_monitor->AddStatusUpdatedObserver(std::bind(&GitPanel::OnStatusUpdated, this)));
	m_connections.push_back(m_browser->AddLifecycleStateChangedObserver(
		std::bind(&GitPanel::OnLifecycleStateChanged, this)));
}

GitPanel::~GitPanel()
{
	m_changesStopSource.request_stop();
	m_view->SetDelegate(nullptr);
}

void GitPanel::OnLifecycleStateChanged()
{
	if (m_browser->GetLifecycleState() != Browser::LifecycleState::Main)
	{
		m_changesStopSource.request_stop();
	}
}

void GitPanel::OnStatusUpdated()
{
	if (m_browser->GetLifecycleState() != Browser::LifecycleState::Main)
	{
		return;
	}

	const auto &status = m_monitor->GetStatus();

	if (!status || !m_config->showGitPanel.get())
	{
		Clear();
		return;
	}

	if (status != m_status)
	{
		m_status = status;
		m_view->SetSummary(Git::StatusText::GetSummary(*m_status));
		m_view->SetFiles(m_status->files, Git::StatusText::GetMessage(*m_status));
	}

	m_view->SetAvailable(true);
}

void GitPanel::Clear()
{
	if (m_view->IsAvailable() && IsChild(m_view->GetHWND(), GetFocus()))
	{
		m_browser->GetActiveShellBrowser()->GetView()->Focus();
	}

	m_changesStopSource.request_stop();
	m_status.reset();
	m_view->SetAvailable(false);
}

void GitPanel::OnRefreshClicked()
{
	if (m_status && !m_status->filesChecked && m_status->error.empty())
	{
		m_view->SetFiles({}, L"Looking for changes...");
		m_status.reset();
	}

	m_monitor->RefreshFully();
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
		weakSelf->m_browser->GetView()->ShowChangesInPanel(L"Changes: " + path, changes);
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
