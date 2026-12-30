// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Git/ChangesRenderer.h"
#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace Git;
using namespace testing;

namespace
{

const std::vector<ChangedLine> CHANGES = { { ChangedLineType::Section, L"@@ -99,2 +99,2 @@" },
	{ ChangedLineType::Unchanged, L"int a;", 99, 99 },
	{ ChangedLineType::Deleted, L"\tif (b) { \\", 100, 0 },
	{ ChangedLineType::Added, L"\tif (\u00e9) {", 0, 100 } };

}

TEST(ChangesRendererTest, Rtf)
{
	auto rtf =
		RenderChangesAsRtf(CHANGES, { .addedColor = RGB(1, 2, 3), .deletedColor = RGB(4, 5, 6) });

	EXPECT_THAT(rtf, StartsWith("{\\rtf1"));
	EXPECT_THAT(rtf, HasSubstr("Consolas"));
	EXPECT_THAT(rtf, HasSubstr("\\red1\\green2\\blue3;\\red4\\green5\\blue6;"));

	// The numbers are aligned, no matter how many digits they have.
	EXPECT_THAT(rtf, HasSubstr("\\cf4 @@ -99,2 +99,2 @@\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\cf5  99  99 \\cf1  int a;\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\cf5 100     \\cf3 -    if (b) \\{ \\\\\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\cf5     100 \\cf2 +    if (\\u233?) \\{}"));
}

TEST(ChangesRendererTest, Tabs)
{
	auto rtf = RenderChangesAsRtf({ { ChangedLineType::Added, L"\tif\t(a)", 0, 1 },
									  { ChangedLineType::Added, L"abcd\te", 0, 2 } },
		{});
	EXPECT_NE(rtf.find("+    if  (a)"), std::string::npos);
	EXPECT_NE(rtf.find("+abcd    e"), std::string::npos);
	EXPECT_EQ(rtf.find("\\tab"), std::string::npos);
}

TEST(ChangesRendererTest, Text)
{
	EXPECT_EQ(GetChangesAsText(CHANGES),
		L"@@ -99,2 +99,2 @@\r\n int a;\r\n-\tif (b) { \\\r\n+\tif (\u00e9) {\r\n");
}

TEST(ChangesRendererTest, Message)
{
	std::vector<ChangedLine> message = { { ChangedLineType::Message, L"No changes" } };
	EXPECT_THAT(RenderChangesAsRtf(message, {}), HasSubstr("\\pard \\cf1 No changes}"));
	EXPECT_THAT(RenderChangesAsRtf({}, {}), EndsWith("}"));
}
