// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <boost/core/noncopyable.hpp>
#include <boost/signals2.hpp>

class Browser;
class GitMonitor;

// Fills the Git column of the current tab.
class GitColumn : private boost::noncopyable
{
public:
	GitColumn(Browser *browser, GitMonitor *monitor);

private:
	void OnStatusUpdated();

	Browser *const m_browser;
	GitMonitor *const m_monitor;
	boost::signals2::scoped_connection m_connection;
};
