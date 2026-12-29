// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Plugins/TextExtractor.h"
#include "ResourceTestHelper.h"
#include "ScopedTestDir.h"
#include <gtest/gtest.h>
#include <objbase.h>
#include <filesystem>
#include <format>
#include <fstream>

using namespace Plugins;
using namespace std::string_literals;

class TextExtractorTest : public testing::Test
{
protected:
	TextExtractionResult Extract(const std::wstring &name, const std::string &content,
		const TextExtractionOptions &options = {})
	{
		auto path = m_testDir.GetPath() / name;
		std::ofstream(path, std::ios::binary) << content;
		return ExtractText(path.wstring(), options, {});
	}

	// Builds a PDF with a single page that contains a line of text.
	static std::string BuildPdf(const std::string &text)
	{
		auto stream = std::format("BT /F1 24 Tf 20 100 Td ({}) Tj ET", text);
		std::vector<std::string> objects = {
			"<< /Type /Catalog /Pages 2 0 R >>",
			"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
			"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 200] /Contents 4 0 R "
			"/Resources << /Font << /F1 5 0 R >> >> >>",
			std::format("<< /Length {} >>\nstream\n{}\nendstream", stream.size(), stream),
			"<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
		};

		std::string pdf = "%PDF-1.4\n";
		std::string offsets;

		for (size_t i = 0; i < objects.size(); i++)
		{
			offsets += std::format("{:010} 00000 n \n", pdf.size());
			pdf += std::format("{} 0 obj\n{}\nendobj\n", i + 1, objects[i]);
		}

		auto xref = pdf.size();
		return pdf
			+ std::format("xref\n0 6\n0000000000 65535 f \n{}trailer\n<< /Size 6 /Root 1 0 R "
						  ">>\nstartxref\n{}\n%%EOF",
				offsets, xref);
	}

	void SetUp() override
	{
		ASSERT_TRUE(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)));
	}

	void TearDown() override
	{
		CoUninitialize();
	}

	ScopedTestDir m_testDir;
};

TEST_F(TextExtractorTest, PlainText)
{
	auto result = Extract(L"a.txt", "hello");
	EXPECT_EQ(result.text, "hello");
	EXPECT_EQ(result.source, TextSource::PlainText);
	EXPECT_FALSE(result.truncated);
	EXPECT_TRUE(result.error.empty());

	EXPECT_EQ(Extract(L"utf16.txt", "\xFF\xFEh\0i\0"s).text, "hi");
	EXPECT_TRUE(Extract(L"empty.txt", "").error.empty());
	EXPECT_FALSE(
		ExtractText((m_testDir.GetPath() / L"missing.txt").wstring(), {}, {}).error.empty());
}

TEST_F(TextExtractorTest, PlainTextLimit)
{
	auto exact = Extract(L"a.txt", "0123", { .maxBytes = 4 });
	EXPECT_EQ(exact.text, "0123");
	EXPECT_FALSE(exact.truncated);

	auto limited = Extract(L"a.txt", "01234", { .maxBytes = 4 });
	EXPECT_EQ(limited.text, "0123");
	EXPECT_TRUE(limited.truncated);

	// The euro sign is three bytes long, and must not be cut in half.
	EXPECT_EQ(Extract(L"a.txt", "ab\xE2\x82\xAC", { .maxBytes = 4 }).text, "ab");
	EXPECT_EQ(Extract(L"a.txt", "ab\xE2\x82\xAC", { .maxBytes = 5 }).text, "ab\xE2\x82\xAC");

	std::string utf16 = "\xFF\xFE";
	for (int i = 0; i < 20; i++)
	{
		utf16 += "a\0"s;
	}
	EXPECT_TRUE(Extract(L"utf16.txt", utf16, { .maxBytes = 20 }).truncated);
}

TEST_F(TextExtractorTest, Pdf)
{
	std::string text = "The quick brown fox jumps over the lazy dog near the riverbank.";
	auto result = Extract(L"a.pdf", BuildPdf(text));
	EXPECT_THAT(result.text, testing::HasSubstr("quick brown fox"));
	EXPECT_EQ(result.source, TextSource::Document);
	EXPECT_FALSE(result.truncated);

	auto limited = Extract(L"a.pdf", BuildPdf(text), { .maxBytes = 10 });
	EXPECT_LE(limited.text.size(), 10u);
	EXPECT_TRUE(limited.truncated);

	EXPECT_FALSE(Extract(L"broken.pdf", "%PDF-1.4 broken").error.empty());
}

TEST_F(TextExtractorTest, Workbook)
{
	auto path = GetResourcePath(L"Workbook.xlsx").wstring();
	auto result = ExtractText(path, {}, {});
	EXPECT_EQ(result.text,
		"Sheet: Timber\n"
		"Item\tQuantity\tPrice\tDelivery\n"
		"Spruce beam\t120\t14.5\t2026-06-15\n"
		"OSB panel\t\t\tunknown\n"
		"Total\t\t1740\n"
		"\n"
		"Sheet: Notes\n"
		"\tTwo lines\n");
	EXPECT_EQ(result.source, TextSource::Document);
	EXPECT_FALSE(result.truncated);

	auto limited = ExtractText(path, { .maxBytes = 30 }, {});
	EXPECT_EQ(limited.text, "Sheet: Timber\nItem\tQuantity\tPr");
	EXPECT_TRUE(limited.truncated);

	EXPECT_FALSE(Extract(L"broken.xlsx", "PK\x03\x04\0\0broken"s).error.empty());
}

TEST_F(TextExtractorTest, UnreadableFiles)
{
	EXPECT_FALSE(Extract(L"a.bin", "a\0b"s).error.empty());
	EXPECT_FALSE(Extract(L"a.png", "not an image").error.empty());
	EXPECT_FALSE(Extract(L"b.png", "", { .ocr = false }).error.empty());

	std::stop_source stopSource;
	stopSource.request_stop();
	auto path = m_testDir.GetPath() / L"a.txt";
	std::ofstream(path) << "hello";
	EXPECT_FALSE(ExtractText(path.wstring(), {}, stopSource.get_token()).error.empty());
}

TEST_F(TextExtractorTest, AnsiText)
{
	// Not valid UTF-8, so this has to be text in the code page of the system.
	auto result = Extract(L"a.txt", "caf\xE9");
	EXPECT_TRUE(result.text.starts_with("caf"));
	EXPECT_GT(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, result.text.data(),
				  static_cast<int>(result.text.size()), nullptr, 0),
		0);
}
