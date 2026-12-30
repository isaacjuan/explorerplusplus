// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Plugins/TabsApi/TabsApi.h"
#include "BrowserFake.h"
#include "BrowserTestBase.h"
#include "TabBar.h"
#include <gtest/gtest.h>

using namespace testing;

class TabsApiTest : public BrowserTestBase
{
protected:
	TabsApiTest() : m_tabsApi(&m_browserList, &m_tabList, &m_config)
	{
	}

	Plugins::TabsApi m_tabsApi;
};

TEST_F(TabsApiTest, GetActiveNoWindows)
{
	EXPECT_EQ(m_tabsApi.GetActive(), std::nullopt);
}

TEST_F(TabsApiTest, GetActiveNoTabs)
{
	auto *browser = AddBrowser();
	EXPECT_EQ(m_tabsApi.GetActive(), std::nullopt);

	// The last tab is removed before the window itself is.
	browser->AddTab(L"c:\\path", { .selected = true });
	browser->GetActiveTabBar()->CloseAllTabs();
	EXPECT_EQ(m_tabsApi.GetActive(), std::nullopt);
}

TEST_F(TabsApiTest, GetActive)
{
	auto *browser = AddBrowser();
	int tabId1 = browser->AddTabAndReturnId(L"c:\\path1", { .selected = true });
	int tabId2 = browser->AddTabAndReturnId(L"c:\\path2");

	auto activeTab = m_tabsApi.GetActive();
	ASSERT_NE(activeTab, std::nullopt);
	EXPECT_EQ(activeTab->id, tabId1);

	browser->GetActiveTabBar()->SelectTabAtIndex(1);

	activeTab = m_tabsApi.GetActive();
	ASSERT_NE(activeTab, std::nullopt);
	EXPECT_EQ(activeTab->id, tabId2);
}

TEST_F(TabsApiTest, GetActiveMultipleWindows)
{
	auto *browser1 = AddBrowser();
	int tabId1 = browser1->AddTabAndReturnId(L"c:\\path1", { .selected = true });

	auto *browser2 = AddBrowser();
	int tabId2 = browser2->AddTabAndReturnId(L"c:\\path2", { .selected = true });

	m_browserList.SetLastActive(browser1);
	auto activeTab = m_tabsApi.GetActive();
	ASSERT_NE(activeTab, std::nullopt);
	EXPECT_EQ(activeTab->id, tabId1);

	m_browserList.SetLastActive(browser2);
	activeTab = m_tabsApi.GetActive();
	ASSERT_NE(activeTab, std::nullopt);
	EXPECT_EQ(activeTab->id, tabId2);
}
