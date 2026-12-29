// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "MarkdownRenderer.h"
#include <gmock/gmock.h>
#include <gtest/gtest.h>

using namespace testing;

namespace
{

std::string Render(const std::string &markdown)
{
	return RenderMarkdownAsRtf(markdown, { .fontName = L"Segoe UI", .fontSize = 180 });
}

// Braces that don't match would break the rest of the document.
void CheckBraces(const std::string &rtf)
{
	int depth = 0;

	for (size_t i = 0; i < rtf.size(); i++)
	{
		if (rtf[i] == '\\')
		{
			i++;
		}
		else if (rtf[i] == '{' || rtf[i] == '}')
		{
			depth += rtf[i] == '{' ? 1 : -1;
			ASSERT_TRUE(depth > 0 || i == rtf.size() - 1);
		}
	}

	EXPECT_EQ(depth, 0);
}

}

TEST(MarkdownRendererTest, Text)
{
	auto rtf = Render("# Title\n\nSome **bold**, *italic*, ~~old~~ and `code`.");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr("\\fs29\\cf1\\li0\\sb0\\sa120\\b Title\\par"));
	EXPECT_THAT(rtf,
		HasSubstr("Some {\\b bold}, {\\i italic}, {\\strike old} and {\\f1 code}.\\par"));
}

TEST(MarkdownRendererTest, SpecialCharacters)
{
	auto rtf = Render("a\\\\b {x} \xC3\xA9 \xF0\x9F\x98\x80 &lt;&#65;");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr("a\\\\b \\{x\\} \\u233? \\u-10179?\\u-8704? <A"));
}

TEST(MarkdownRendererTest, Lists)
{
	auto rtf = Render("- one\n  1. first\n  2. second\n- [x] done\n- [ ] open\n");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr("\\u8226?\\tab one\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\li600"));
	EXPECT_THAT(rtf, HasSubstr(" 2.\\tab second\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\u9745?\\tab done\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\u9744?\\tab open\\par"));
}

TEST(MarkdownRendererTest, CodeBlock)
{
	auto rtf = Render("```cpp\nint a;\n\n  **b**\n```\ntext");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr(" int a;\\line \\line   **b**\\par"));
}

TEST(MarkdownRendererTest, Table)
{
	auto rtf = Render("| A | B |\n|---|--:|\n| 1 | **2** |\n");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr("\\b A\\cell"));
	EXPECT_THAT(rtf, HasSubstr("\\cellx3000"));
	EXPECT_THAT(rtf, HasSubstr("\\qr\\f0\\fs18\\cf1 {\\b 2}\\cell"));
}

TEST(MarkdownRendererTest, LinksImagesAndHtml)
{
	auto rtf = Render("[site](https://example.com) ![logo](a.png)\n\n<p align=\"center\">\n  "
					  "<!-- hidden --> <b>Shown</b>\n</p>\n\none<br>two");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr("{\\cf2\\ul site} {\\i [Image: logo]}"));
	EXPECT_THAT(rtf, HasSubstr(" Shown\\par"));
	EXPECT_THAT(rtf, HasSubstr("one\\line two"));
	EXPECT_THAT(rtf, Not(HasSubstr("hidden")));
	EXPECT_THAT(rtf, Not(HasSubstr("example.com")));
}

TEST(MarkdownRendererTest, FrontMatter)
{
	auto rtf = Render("---\r\nname: test\r\n---\r\n\r\n# Title\r\n");
	CheckBraces(rtf);
	EXPECT_THAT(rtf, HasSubstr("name: test\\par"));
	EXPECT_THAT(rtf, HasSubstr("\\b Title\\par"));
	EXPECT_THAT(Render("---\n---\ntext"), HasSubstr("text\\par"));
}

TEST(MarkdownRendererTest, UnusualInput)
{
	CheckBraces(Render(""));
	CheckBraces(Render("<div"));
	CheckBraces(Render("-\n-\n"));
	CheckBraces(Render(std::string(5000, '>') + "a"));
	CheckBraces(Render("**a [b `c"));
}
