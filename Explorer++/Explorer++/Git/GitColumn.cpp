// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/GitColumn.h"
#include "Browser.h"
#include "Git/GitItemStates.h"
#include "Git/GitMonitor.h"
#include "ShellBrowser/ShellBrowser.h"

GitColumn::GitColumn(Browser *browser, GitMonitor *monitor) :
	m_browser(browser),
	m_monitor(monitor),
	m_connection(monitor->AddStatusUpdatedObserver(std::bind(&GitColumn::OnStatusUpdated, this)))
{
}

void GitColumn::OnStatusUpdated()
{
	const auto &folder = m_monitor->GetFolder();

	if (folder.empty())
	{
		return;
	}

	const auto &status = m_monitor->GetStatus();
	m_browser->GetActiveShellBrowser()->SetGitItemStates(folder,
		status ? Git::GetItemStates(*status, folder) : Git::ItemStates{});
}
