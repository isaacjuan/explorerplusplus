// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalPanel.h"
#include "../AppServices.h"
#include "../Browser.h"
#include "../BrowserView.h"
#include "../Config.h"
#include "../DarkModeManager.h"
#include "../FontHelper.h"
#include "../ShellBrowser/NavigationEvents.h"
#include "../ShellBrowser/ShellBrowser.h"
#include "../ShellBrowser/ShellBrowserView.h"
#include "../TabEvents.h"
#include "ElevatedTerminalSession.h"
#include "PseudoConsoleSession.h"
#include "Ssh/SshConnection.h"
#include "SshTerminalSession.h"
#include "TerminalDirectorySync.h"
#include "TerminalOutputFilter.h"
#include "../../Helper/ProcessHelper.h"
#include "../../Helper/ShellHelper.h"
#include "../../Helper/StringHelper.h"
#include <wil/result.h>
#include <condition_variable>
#include <format>
#include <mutex>
#include <ranges>

namespace
{

// Passes output from the thread that reads it to the UI thread.
class OutputBuffer
{
public:
	struct Content
	{
		std::string data;
		// Whether this has to be called again, without waiting for another notification.
		bool checkAgain = false;
		std::optional<std::wstring> exitMessage;
	};

	// Returns true if the UI thread needs to be notified. Waits if there's already a lot of data.
	bool Append(std::string_view data)
	{
		std::unique_lock lock(m_mutex);
		m_changed.wait(lock, [this] { return m_closed || m_data.size() < MAX_SIZE; });
		m_data += data;
		return !std::exchange(m_notified, true);
	}

	bool SetExited(const std::wstring &message)
	{
		std::scoped_lock lock(m_mutex);
		m_exitMessage = message;
		return !std::exchange(m_notified, true);
	}

	Content Take()
	{
		std::scoped_lock lock(m_mutex);
		Content content;
		content.data = m_data.substr(0, CHUNK_SIZE);
		m_data.erase(0, CHUNK_SIZE);

		// A program that keeps writing would otherwise result in one notification after another. Those
		// are handled before input from the user, so the window would stop responding.
		content.checkAgain = !content.data.empty();

		if (!content.checkAgain)
		{
			content.exitMessage = std::exchange(m_exitMessage, std::nullopt);
		}

		m_notified = content.checkAgain;
		m_changed.notify_all();
		return content;
	}

	void Close()
	{
		std::scoped_lock lock(m_mutex);
		m_closed = true;
		m_changed.notify_all();
	}

private:
	static constexpr size_t MAX_SIZE = 1024 * 1024;
	static constexpr size_t CHUNK_SIZE = 64 * 1024;

	std::mutex m_mutex;
	std::condition_variable m_changed;
	std::string m_data;
	std::optional<std::wstring> m_exitMessage;
	bool m_notified = false;
	bool m_closed = false;
};

}

struct TerminalPanel::Terminal
{
	~Terminal()
	{
		CloseSession();
	}

	void CloseSession()
	{
		if (output)
		{
			output->Close();
		}

		session.reset();
	}

	TerminalShell shell;
	TerminalSize size;
	std::shared_ptr<OutputBuffer> output;
	std::unique_ptr<TerminalSession> session;
	std::optional<TerminalOutputFilter> filter;
	TerminalDirectorySync sync;
	bool canUseKey = false;
	std::unique_ptr<TerminalControl> control;
};

TerminalPanel::TerminalPanel(TerminalPanelView *view, Browser *browser, AppServices *appServices) :
	m_view(view),
	m_browser(browser),
	m_config(appServices->GetConfig()),
	m_darkModeManager(appServices->GetDarkModeManager()),
	m_shell(m_config->terminalShell)
{
	// Starting Explorer++ shouldn't result in a question to run something as an administrator.
	if (m_shell != TerminalShell::CommandPrompt)
	{
		m_shell = TerminalShell::PowerShell;
	}

	m_view->SelectShell(m_shell);
	m_view->SetDelegate(this);

	m_connections.push_back(
		m_config->showTerminal.addObserver(std::bind(&TerminalPanel::OnVisibilityChanged, this)));
	m_connections.push_back(appServices->GetDarkModeManager()->AddDarkModeStatusChangedObserver(
		std::bind_front(&TerminalPanel::OnDarkModeChanged, this)));
	m_connections.push_back(
		m_config->mainFont.addObserver(std::bind(&TerminalPanel::OnFontChanged, this)));
	m_connections.push_back(m_browser->AddLifecycleStateChangedObserver(
		std::bind(&TerminalPanel::OnBrowserStateChanged, this)));
	m_connections.push_back(appServices->GetNavigationEvents()->AddCommittedObserver(
		std::bind(&TerminalPanel::SyncDirectory, this),
		NavigationEventScope::ForActiveShellBrowser(*m_browser)));
	m_connections.push_back(appServices->GetTabEvents()->AddSelectedObserver(
		std::bind(&TerminalPanel::SyncDirectory, this), TabEventScope::ForBrowser(*m_browser)));
}

TerminalPanel::~TerminalPanel()
{
	m_view->SetDelegate(nullptr);
}

void TerminalPanel::OnBrowserStateChanged()
{
	if (m_browser->GetLifecycleState() == Browser::LifecycleState::WillClose)
	{
		// This closes the shells.
		m_terminals.clear();
		m_remoteConnection.reset();
	}
	else
	{
		ShowActiveTerminal();
	}
}

bool TerminalPanel::IsVisible() const
{
	return m_config->showTerminal.get()
		&& m_browser->GetLifecycleState() == Browser::LifecycleState::Main;
}

TerminalPanel::Terminal *TerminalPanel::GetActiveTerminal() const
{
	auto itr = m_terminals.find(m_shell);
	return itr == m_terminals.end() ? nullptr : itr->second.get();
}

void TerminalPanel::OnVisibilityChanged()
{
	if (m_browser->GetLifecycleState() != Browser::LifecycleState::Main)
	{
		return;
	}

	if (m_config->showTerminal.get())
	{
		ShowActiveTerminal();

		// The setting applies to all windows, but only one of them can have the focus.
		if (auto *terminal = GetActiveTerminal(); terminal && m_browser->GetView()->IsActive())
		{
			terminal->control->Focus();
		}
	}
	else if (IsChild(m_view->GetHWND(), GetFocus()) || !GetFocus())
	{
		m_browser->GetActiveShellBrowser()->GetView()->Focus();
	}
}

void TerminalPanel::OnDarkModeChanged(bool darkMode)
{
	for (auto &terminal : m_terminals | std::views::values)
	{
		terminal->control->SetDarkMode(darkMode);
	}
}

void TerminalPanel::OnFontChanged()
{
	for (auto &terminal : m_terminals | std::views::values)
	{
		UpdateFont(terminal->control.get());
	}
}

void TerminalPanel::UpdateFont(TerminalControl *control) const
{
	constexpr int DEFAULT_SIZE = 10;

	// Unlike Consolas, this font isn't available in every version of Windows.
	static const std::wstring defaultName =
		IsMonospaceFont(L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas";

	const auto &mainFont = m_config->mainFont.get();
	control->SetFont(GetMonospaceFontName(m_config, defaultName),
		mainFont ? mainFont->GetSize() : DEFAULT_SIZE);
}

void TerminalPanel::OnShellSelected(TerminalShell shell)
{
	m_shell = shell;

	if (shell != TerminalShell::PowerShellAdministrator && shell != TerminalShell::Ssh)
	{
		m_config->terminalShell = shell;
	}

	ShowActiveTerminal();

	if (auto *terminal = GetActiveTerminal())
	{
		terminal->control->Focus();
	}

	if (shell == TerminalShell::Ssh && m_remoteObservers.onSelected)
	{
		m_remoteObservers.onSelected();
	}
}

void TerminalPanel::OpenRemoteTerminal(std::unique_ptr<Ssh::Connection> connection,
	const std::wstring &name)
{
	m_terminals.erase(TerminalShell::Ssh);
	m_remoteConnection = std::move(connection);
	m_remoteName = name;
	m_shell = TerminalShell::Ssh;
	m_view->SetRemoteShell(name);
	m_view->SelectShell(m_shell);

	if (m_config->showTerminal.get())
	{
		ShowActiveTerminal();
	}
	else
	{
		// This shows the terminal.
		m_config->showTerminal = true;
	}

	if (auto *terminal = GetActiveTerminal())
	{
		terminal->control->Focus();
	}
}

void TerminalPanel::SetRemoteObservers(RemoteObservers observers)
{
	m_remoteObservers = std::move(observers);
}

void TerminalPanel::OnRemoteFolderChanged(const std::wstring &folder)
{
	auto itr = m_terminals.find(TerminalShell::Ssh);

	if (itr == m_terminals.end() || !itr->second->session)
	{
		return;
	}

	if (auto directory = itr->second->sync.OnFolderChanged(folder))
	{
		ChangeDirectory(itr->second.get(), *directory);
	}
}

void TerminalPanel::OnCloseClicked()
{
	m_config->showTerminal = false;
}

void TerminalPanel::OnScrollBarMoved(int request)
{
	if (auto *terminal = GetActiveTerminal())
	{
		terminal->control->OnScrollBarMoved(request);
	}
}

void TerminalPanel::OnTerminalAreaChanged()
{
	ShowActiveTerminal();
}

// Creates the terminal if that hasn't been done yet. The shell isn't started before the panel has a
// size, as text would otherwise be wrapped at the wrong position.
void TerminalPanel::ShowActiveTerminal()
{
	RECT bounds = m_view->GetTerminalBounds();

	if (!IsVisible() || IsRectEmpty(&bounds))
	{
		return;
	}

	auto *terminal = GetActiveTerminal();

	if (!terminal)
	{
		auto newTerminal = CreateTerminal(m_shell);

		if (!newTerminal)
		{
			m_view->SetMessage(
				L"The terminal isn't available. It requires Windows 10 (version 1809) or later, and "
				L"the file Microsoft.Terminal.Control.dll in the folder of Explorer++.");
			return;
		}

		terminal = newTerminal.get();
		m_terminals.emplace(m_shell, std::move(newTerminal));
	}

	terminal->control->SetBounds(bounds);

	for (auto &[shell, otherTerminal] : m_terminals)
	{
		otherTerminal->control->SetVisible(shell == m_shell);
	}

	if (!terminal->filter)
	{
		StartShell(terminal);
	}

	SyncDirectory();
}

std::unique_ptr<TerminalPanel::Terminal> TerminalPanel::CreateTerminal(TerminalShell shell)
{
	if (!PseudoConsoleSession::IsSupported())
	{
		return nullptr;
	}

	auto terminal = std::make_unique<Terminal>();
	terminal->shell = shell;

	auto *terminalPointer = terminal.get();
	terminal->control = TerminalControl::MaybeCreate(m_view->GetHWND(), m_view->GetScrollBar(),
		{ .onInput =
				[terminalPointer](std::wstring_view text)
			{
				if (terminalPointer->session)
				{
					terminalPointer->session->Write(WideToUtf8(text));
				}
			},
			.onUserInput =
				[this, terminalPointer](WPARAM key) { return OnUserInput(terminalPointer, key); },
			.onResized =
				[terminalPointer](TerminalSize size)
			{
				if (terminalPointer->size != size)
				{
					terminalPointer->size = size;

					if (terminalPointer->session)
					{
						terminalPointer->session->Resize(size);
					}
				}
			} });

	if (!terminal->control)
	{
		return nullptr;
	}

	terminal->control->SetDarkMode(m_darkModeManager->IsDarkModeEnabled());
	UpdateFont(terminal->control.get());
	return terminal;
}

void TerminalPanel::StartShell(Terminal *terminal)
{
	terminal->CloseSession();

	auto markerId = TerminalShellHelper::CreateMarkerId();
	terminal->filter.emplace(markerId);
	terminal->sync = TerminalDirectorySync(terminal->shell == TerminalShell::Ssh);
	terminal->canUseKey = false;
	terminal->output = std::make_shared<OutputBuffer>();

	// The connection can only be used once. Signing in again needs the password.
	if (terminal->shell == TerminalShell::Ssh && !m_remoteConnection)
	{
		return;
	}

	auto notify = [panel = m_view->GetHWND(), shell = terminal->shell]
	{ TerminalPanelView::NotifyOutputAvailable(panel, shell); };
	TerminalSession::Callbacks callbacks = {
		.onOutput =
			[output = terminal->output, notify](std::string_view data)
		{
			if (output->Append(data))
			{
				notify();
			}
		},
		.onExit =
			[output = terminal->output, notify](const std::wstring &message)
		{
			if (output->SetExited(message))
			{
				notify();
			}
		}
	};
	TerminalSession::StartInfo startInfo = { terminal->shell, markerId, GetFolder(),
		terminal->size };

	if (terminal->shell == TerminalShell::Ssh)
	{
		auto session = std::make_unique<SshTerminalSession>(std::move(m_remoteConnection),
			terminal->size, callbacks, markerId);
		auto connection = session->GetConnection();
		terminal->session = std::move(session);

		if (m_remoteObservers.onStarted)
		{
			m_remoteObservers.onStarted(std::move(connection), m_remoteName);
		}
		return;
	}

	// If Explorer++ is running as an administrator, the shell will be as well.
	if (terminal->shell == TerminalShell::PowerShellAdministrator && !IsProcessElevated())
	{
		terminal->control->ShowOutput(L"Waiting for permission to run as an administrator...\r\n");
		terminal->session = std::make_unique<ElevatedTerminalSession>(
			GetAncestor(m_view->GetHWND(), GA_ROOT), startInfo, callbacks);
		return;
	}

	try
	{
		terminal->session = std::make_unique<PseudoConsoleSession>(startInfo, callbacks);
	}
	catch (const std::system_error &e)
	{
		OnShellExited(terminal,
			std::format(L"The shell couldn't be started (error 0x{:08x}).",
				static_cast<uint32_t>(e.code().value())));
	}
}

void TerminalPanel::OnShellExited(Terminal *terminal, const std::wstring &message)
{
	terminal->CloseSession();

	if (terminal->shell == TerminalShell::Ssh && m_remoteObservers.onClosed)
	{
		m_remoteObservers.onClosed();
	}

	// Programs can leave the terminal in a different mode, so that's reset first. Leaving the alternate
	// screen moves the cursor to the position that was saved last, which is why it's saved here.
	terminal->control->ShowOutput(L"\x1b" L"7\x1b[?1049l\x1b[!p\x1b[?1000l\x1b[?1002l\x1b[?1003l\x1b[?9001l"
								  L"\x1b[?25h\r\n\x1b[33m"
		+ (message.empty() ? L"The shell has been closed." : message)
		+ (terminal->shell == TerminalShell::Ssh
				? L" Connect again from the Tools menu."
				: L" Press Enter to start it again.")
		+ L"\x1b[0m\r\n");
}

bool TerminalPanel::OnUserInput(Terminal *terminal, WPARAM key)
{
	if (!terminal->session)
	{
		if (key == VK_RETURN && terminal->shell != TerminalShell::Ssh)
		{
			StartShell(terminal);
			SyncDirectory();
		}

		return false;
	}

	terminal->sync.OnUserInput();
	return true;
}

void TerminalPanel::OnOutputAvailable(TerminalShell shell)
{
	auto itr = m_terminals.find(shell);

	if (itr == m_terminals.end())
	{
		return;
	}

	auto *terminal = itr->second.get();
	auto content = terminal->output->Take();
	auto result = terminal->filter->Process(content.data);
	terminal->control->ShowOutput(result.text);

	for (const auto &prompt : result.prompts)
	{
		terminal->canUseKey = prompt.canUseKey;
		auto action = terminal->sync.OnPrompt(prompt.directory);

		if (action.changeShellDirectory)
		{
			ChangeDirectory(terminal, *action.changeShellDirectory);
		}

		if (action.openFolder && shell == TerminalShell::Ssh)
		{
			// A server can only change which of its own folders is shown, never a folder of this
			// computer.
			terminal->sync.SetFolder(*action.openFolder);

			if (m_remoteObservers.onDirectoryChanged)
			{
				m_remoteObservers.onDirectoryChanged(*action.openFolder);
			}
		}
		else if (action.openFolder && shell == m_shell && IsVisible())
		{
			// This can close or replace the current tab, but not this window.
			m_browser->OpenItem(*action.openFolder, OpenFolderDisposition::CurrentTab);
		}
	}

	if (content.checkAgain)
	{
		m_view->NotifyOutputAvailableLater(shell);
	}
	else if (content.exitMessage)
	{
		OnShellExited(terminal, *content.exitMessage);
	}
}

// Returns an empty string for folders without a path (e.g. This PC).
std::wstring TerminalPanel::GetFolder() const
{
	const auto *shellBrowser = m_browser->GetActiveShellBrowser();
	std::wstring path;

	if (FAILED(GetDisplayName(shellBrowser->GetDirectory().Raw(), SHGDN_FORPARSING, path))
		|| path.starts_with(L"::") || !PathIsDirectory(path.c_str()))
	{
		return {};
	}

	return path;
}

void TerminalPanel::SyncDirectory()
{
	auto *terminal = GetActiveTerminal();

	if (!IsVisible() || !terminal || !terminal->session || terminal->shell == TerminalShell::Ssh)
	{
		return;
	}

	if (auto directory = terminal->sync.OnFolderChanged(GetFolder()))
	{
		ChangeDirectory(terminal, *directory);
	}
}

void TerminalPanel::ChangeDirectory(Terminal *terminal, const std::wstring &directory)
{
	auto input = TerminalShellHelper::BuildChangeDirectoryInput(terminal->shell, directory,
		terminal->canUseKey);

	if (input && terminal->session)
	{
		terminal->session->Write(WideToUtf8(*input));
	}
	else
	{
		terminal->sync.OnChangeSkipped();
	}
}
