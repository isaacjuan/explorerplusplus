// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "FontHelper.h"
#include "Config.h"
#include <gtest/gtest.h>

TEST(FontHelperTest, IsMonospaceFont)
{
	EXPECT_TRUE(IsMonospaceFont(L"Consolas"));
	EXPECT_TRUE(IsMonospaceFont(L"Courier New"));
	EXPECT_FALSE(IsMonospaceFont(L"Segoe UI"));
	EXPECT_FALSE(IsMonospaceFont(L"Font that does not exist"));
	EXPECT_FALSE(IsMonospaceFont(std::wstring(100, 'a')));
}

TEST(FontHelperTest, GetMonospaceFontName)
{
	Config config;
	EXPECT_EQ(GetMonospaceFontName(&config, L"Consolas"), L"Consolas");

	config.mainFont = CustomFont(L"Courier New", 9);
	EXPECT_EQ(GetMonospaceFontName(&config, L"Consolas"), L"Courier New");

	// Text that has to be aligned can't be shown in this font.
	config.mainFont = CustomFont(L"Segoe UI", 9);
	EXPECT_EQ(GetMonospaceFontName(&config, L"Consolas"), L"Consolas");
}
