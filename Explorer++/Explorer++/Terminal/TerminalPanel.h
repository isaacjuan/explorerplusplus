// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "TerminalPanelView.h"
#include <boost/core/noncopyable.hpp>
#include <boost/signals2.hpp>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

class AppServices;
class Browser;
struct Config;
class DarkModeManager;

namespace Ssh
{
class Connection;
class ShellInput;
}

// Manages the terminals of a window. There's one for each shell that has been chosen; switching to
// another shell doesn't stop the previous one.
class TerminalPanel : private TerminalPanelViewDelegate, private boost::noncopyable
{
public:
	TerminalPanel(TerminalPanelView *view, Browser *browser, AppServices *appServices);
	~TerminalPanel();

	// Tells about the connection to a server: when it has started, when the user chooses it in the
	// list and when it has ended.
	struct RemoteObservers
	{
		std::function<void(std::shared_ptr<Ssh::ShellInput> connection, const std::wstring &name)>
			onStarted;
		std::function<void()> onSelected;
		std::function<void()> onClosed;

		// The shell on the server has changed to another directory.
		std::function<void(const std::wstring &directory)> onDirectoryChanged;
	};

	void SetRemoteObservers(RemoteObservers observers);

	// The user has opened another folder of the server, so the shell there follows.
	void OnRemoteFolderChanged(const std::wstring &folder);

	// Shows a terminal on a server. A terminal on another server is closed.
	void OpenRemoteTerminal(std::unique_ptr<Ssh::Connection> connection, const std::wstring &name);

private:
	struct Terminal;

	// TerminalPanelViewDelegate
	void OnShellSelected(TerminalShell shell) override;
	void OnCloseClicked() override;
	void OnTerminalAreaChanged() override;
	void OnOutputAvailable(TerminalShell shell) override;
	void OnScrollBarMoved(int request) override;

	void OnVisibilityChanged();
	void OnDarkModeChanged(bool darkMode);
	void OnFontChanged();
	void UpdateFont(TerminalControl *control) const;
	void OnBrowserStateChanged();

	bool IsVisible() const;
	Terminal *GetActiveTerminal() const;
	void ShowActiveTerminal();
	std::unique_ptr<Terminal> CreateTerminal(TerminalShell shell);
	void StartShell(Terminal *terminal);
	bool OnUserInput(Terminal *terminal, WPARAM key);
	void OnShellExited(Terminal *terminal, const std::wstring &message);

	std::wstring GetFolder() const;
	void SyncDirectory();
	void ChangeDirectory(Terminal *terminal, const std::wstring &directory);

	TerminalPanelView *const m_view;
	Browser *const m_browser;
	Config *const m_config;
	const DarkModeManager *const m_darkModeManager;
	TerminalShell m_shell;

	// Waiting until the terminal on the server can be started.
	std::unique_ptr<Ssh::Connection> m_remoteConnection;
	std::wstring m_remoteName;
	RemoteObservers m_remoteObservers;

	std::map<TerminalShell, std::unique_ptr<Terminal>> m_terminals;
	std::vector<boost::signals2::scoped_connection> m_connections;
};
