// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "ShellTreeView/ShellTreeNode.h"
#include "DirectoryWatcher.h"
#include "PidlTestHelper.h"
#include <gtest/gtest.h>

using Group = ShellTreeSortKey::Group;

namespace
{

std::unique_ptr<ShellTreeNode> CreateNode(ShellTreeNodeType type, const std::wstring &path)
{
	auto pidl = CreateSimplePidlForTest(path);
	wil::com_ptr_nothrow<IShellItem2> shellItem;
	EXPECT_HRESULT_SUCCEEDED(SHCreateItemFromIDList(pidl.Raw(), IID_PPV_ARGS(&shellItem)));
	return std::make_unique<ShellTreeNode>(type, pidl.Raw(), shellItem.get());
}

}

TEST(ShellTreeSortKeyTest, Compare)
{
	ShellTreeSortKey drive{ Group::Drive, L"Z:\\" };
	ShellTreeSortKey virtualItem{ Group::Virtual, L"b" };
	ShellTreeSortKey folder2{ Group::FileSystem, L"folder 2" };
	ShellTreeSortKey folder10{ Group::FileSystem, L"Folder 10" };

	EXPECT_LT(drive.Compare(virtualItem, true), 0);
	EXPECT_LT(virtualItem.Compare(folder2, true), 0);
	EXPECT_GT(folder2.Compare(drive, true), 0);

	EXPECT_LT(folder2.Compare(folder10, true), 0);
	EXPECT_GT(folder2.Compare(folder10, false), 0);
	EXPECT_EQ(folder2.Compare(folder2, true), 0);
}

TEST(ShellTreeSortKeyTest, Create)
{
	auto key = ShellTreeSortKey::Create(CreateSimplePidlForTest(L"C:\\Fake folder").Raw());
	EXPECT_EQ(key, (ShellTreeSortKey{ Group::FileSystem, L"Fake folder" }));
}

TEST(ShellTreeNodeTest, FindChildContaining)
{
	auto root = CreateNode(ShellTreeNodeType::Root, L"C:\\Fake");
	auto *child1 = root->AddChild(CreateNode(ShellTreeNodeType::Child, L"C:\\Fake\\One"));
	auto *child2 = root->AddChild(CreateNode(ShellTreeNodeType::Child, L"C:\\Fake\\Two"));

	bool isExactMatch = false;
	EXPECT_EQ(
		root->FindChildContaining(CreateSimplePidlForTest(L"C:\\Fake\\one").Raw(), isExactMatch),
		child1);
	EXPECT_TRUE(isExactMatch);

	EXPECT_EQ(root->FindChildContaining(CreateSimplePidlForTest(L"C:\\Fake\\Two\\Three").Raw(),
				  isExactMatch),
		child2);
	EXPECT_FALSE(isExactMatch);

	EXPECT_EQ(
		root->FindChildContaining(CreateSimplePidlForTest(L"C:\\Fake\\Four").Raw(), isExactMatch),
		nullptr);
	EXPECT_EQ(root->FindChildContaining(CreateSimplePidlForTest(L"C:\\Fake").Raw(), isExactMatch),
		nullptr);
}
