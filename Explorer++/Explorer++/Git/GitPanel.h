// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "BrowserCommandTarget.h"
#include "Git/GitPanelView.h"
#include "Git/GitRepository.h"
#include "ScopedBrowserCommandTarget.h"
#include "../Helper/WeakPtr.h"
#include "../Helper/WeakPtrFactory.h"
#include <boost/core/noncopyable.hpp>
#include <boost/signals2.hpp>
#include <concurrencpp/concurrencpp.h>
#include <wil/filesystem.h>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <vector>

class AppServices;
class Browser;
struct Config;
class Runtime;

// Shows the state of the repository that the current folder is in. The panel is hidden when the folder
// isn't in a repository.
class GitPanel : private GitPanelViewDelegate,
				 private BrowserCommandTarget,
				 private boost::noncopyable
{
public:
	GitPanel(GitPanelView *view, Browser *browser, AppServices *appServices);
	~GitPanel();

private:
	// GitPanelViewDelegate
	void OnRefreshClicked() override;
	void OnCloseClicked() override;
	void OnFileSelected(const Git::ChangedFile &file) override;
	void OnFileActivated(const Git::ChangedFile &file) override;
	void OnListFocused() override;
	void OnRepositoryFilesChanged() override;
	void OnRefreshTimer() override;

	// BrowserCommandTarget. While the list has the focus, a command such as Delete shouldn't apply to
	// the files that are selected in the current tab.
	bool IsCommandEnabled(int command) const override;
	void ExecuteCommand(int command) override;

	void OnFolderMayHaveChanged();
	void OnBrowserStateChanged();
	bool IsActive() const;
	std::wstring GetFolder() const;
	void Clear();

	void Refresh();
	static concurrencpp::null_result RefreshAsync(WeakPtr<GitPanel> weakSelf,
		const Runtime *runtime, std::wstring folder, std::set<std::wstring> slowRootsToCheck,
		std::stop_token stopToken);
	void OnStatusRead(std::optional<Git::RepositoryStatus> status,
		std::chrono::milliseconds duration);
	void UpdateWatchers();

	static concurrencpp::null_result ShowChangesAsync(WeakPtr<GitPanel> weakSelf,
		const Runtime *runtime, std::wstring root, std::wstring path, std::stop_token stopToken);

	GitPanelView *const m_view;
	Browser *const m_browser;
	Config *const m_config;
	const Runtime *const m_runtime;
	ScopedBrowserCommandTarget m_commandTarget;

	std::wstring m_folder;
	std::optional<Git::RepositoryStatus> m_status;
	std::set<std::wstring> m_slowRootsToCheck;

	std::stop_source m_refreshStopSource;
	bool m_refreshing = false;
	bool m_refreshAgain = false;
	std::chrono::milliseconds m_lastDuration{ 0 };
	std::stop_source m_changesStopSource;

	std::vector<std::wstring> m_watchedFolders;
	std::vector<wil::unique_folder_watcher_nothrow> m_watchers;

	std::vector<boost::signals2::scoped_connection> m_connections;
	WeakPtrFactory<GitPanel> m_weakPtrFactory{ this };
};
