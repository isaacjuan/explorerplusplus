// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstddef>
#include <stop_token>
#include <string>

namespace Plugins
{

enum class TextSource
{
	// The file itself is text.
	PlainText,

	// The text was extracted from a document (e.g. PDF or Word).
	Document,

	// The text was recognized in an image, or in the pages of a scanned PDF.
	Ocr
};

struct TextExtractionOptions
{
	// The maximum size of the (UTF-8) text that's returned.
	size_t maxBytes = 65536;

	// Whether to read documents. If not, only the content of text files is returned.
	bool documents = true;

	// Whether to recognize text in images and scanned PDFs.
	bool ocr = true;

	// The maximum number of pages text is recognized in.
	unsigned int maxOcrPages = 20;
};

struct TextExtractionResult
{
	// UTF-8. Never contains a partial character.
	std::string text;
	TextSource source = TextSource::PlainText;

	// Set if the file has more text, or more scanned pages, than was requested.
	bool truncated = false;

	// Non-empty if no text could be extracted.
	std::string error;
};

// Extracts the text of a file, using the parts of Windows that are also used by Windows Search
// (IFilter) and its built-in text recognition. Which document formats are supported therefore
// depends on what's installed; the formats of Microsoft Office need Office, for example.
//
// This blocks, so it shouldn't be called on the UI thread. COM must be initialized. If a stop is
// requested, the function returns early with an error.
TextExtractionResult ExtractText(const std::wstring &path, const TextExtractionOptions &options,
	std::stop_token stopToken);

}
