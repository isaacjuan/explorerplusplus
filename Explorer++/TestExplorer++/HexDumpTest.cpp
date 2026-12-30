// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "HexDump.h"
#include <gtest/gtest.h>

using namespace std::string_view_literals;

TEST(HexDumpTest, BinaryData)
{
	EXPECT_FALSE(IsBinaryData(""));
	EXPECT_FALSE(IsBinaryData("text\r\n\twith \x1b[31m colors \xc3\xa9"));
	EXPECT_FALSE(IsBinaryData("\xff\xfe" "a\0b\0"sv));
	EXPECT_TRUE(IsBinaryData("MZ\0\0"sv));
	EXPECT_TRUE(IsBinaryData("\x89PNG\r\n\x1a\n"));
}

TEST(HexDumpTest, Format)
{
	EXPECT_EQ(FormatHexDump("", 8), L"");
	EXPECT_EQ(FormatHexDump("AB\0\xff" "C"sv, 4),
		L"0000  41 42 00 ff  AB..\n0004  43           C\n");
}

TEST(HexDumpTest, BytesPerLine)
{
	EXPECT_EQ(GetHexBytesPerLine(100), 16);
	EXPECT_EQ(GetHexBytesPerLine(71), 16);
	EXPECT_EQ(GetHexBytesPerLine(70), 8);
	EXPECT_EQ(GetHexBytesPerLine(39), 8);
	EXPECT_EQ(GetHexBytesPerLine(10), 4);
}
