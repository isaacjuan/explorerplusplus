// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "ZipListing.h"
#include <gtest/gtest.h>

namespace
{

std::string Number(uint64_t value, int size)
{
	std::string result;

	for (int i = 0; i < size; i++)
	{
		result += static_cast<char>((value >> (8 * i)) & 0xff);
	}

	return result;
}

std::string Entry(const std::string &name, uint32_t size, uint16_t flags = 0)
{
	return "PK\x01\x02" + Number(0, 4) + Number(flags, 2) + Number(0, 10) + Number(size, 4)
		+ Number(size, 4) + Number(name.size(), 2) + Number(0, 16) + name;
}

std::string Archive(const std::string &table, uint16_t count, const std::string &comment = "")
{
	return "content" + table + "PK\x05\x06" + Number(0, 4) + Number(count, 2) + Number(count, 2)
		+ Number(table.size(), 4) + Number(7, 4) + Number(comment.size(), 2) + comment;
}

std::optional<std::wstring> Read(const std::string &archive)
{
	return ReadZipListing(archive.size(),
		[&](uint64_t offset, size_t size) -> std::optional<std::string>
		{ return archive.substr(static_cast<size_t>(offset), size); });
}

}

TEST(ZipListingTest, Names)
{
	EXPECT_TRUE(IsZipName(L"a.zip"));
	EXPECT_TRUE(IsZipName(L"Package.NUPKG"));
	EXPECT_FALSE(IsZipName(L"zip"));
	EXPECT_FALSE(IsZipName(L"a.zip.txt"));
}

TEST(ZipListingTest, Listing)
{
	auto listing = Read(Archive(Entry("folder/", 0) + Entry("folder/a.txt", 5, 1)
			+ Entry("bad\nname\xe2\x80\xae.exe", 1, 0x800),
		3, "comment with PK\x05\x06 in it"));
	ASSERT_TRUE(listing);
	EXPECT_TRUE(listing->starts_with(L"2 files, "));
	EXPECT_NE(listing->find(L"Password protected"), std::wstring::npos);
	EXPECT_NE(listing->find(L"folder/a.txt"), std::wstring::npos);
	EXPECT_NE(listing->find(L"bad?name?.exe"), std::wstring::npos);
}

TEST(ZipListingTest, Incomplete)
{
	auto listing = Read(Archive(Entry("a", 1), 2));
	ASSERT_TRUE(listing);
	EXPECT_TRUE(listing->starts_with(L"At least 1 file, "));
}

TEST(ZipListingTest, NotAnArchive)
{
	EXPECT_FALSE(Read(""));
	EXPECT_FALSE(Read("text that is long enough to have a record at its end"));
	EXPECT_FALSE(Read(Archive("garbage that is not an entry of the table of contents", 1)));

	// The stated size of the table is larger than the file.
	auto archive = Archive(Entry("a", 1), 1);
	archive.replace(archive.size() - 10, 4, Number(0xfffffff0, 4));
	EXPECT_FALSE(Read(archive));
}
