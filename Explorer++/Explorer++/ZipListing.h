// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

// Whether the file is, going by its name, a zip archive.
bool IsZipName(const std::wstring &name);

// Returns the part of a file that starts at the offset. It's shorter at the end of the file, and
// nothing is returned if it can't be read.
using ReadAt = std::function<std::optional<std::string>(uint64_t offset, size_t size)>;

// Describes the contents of a zip archive, using only the table of contents at the end of it, so
// that nothing is unpacked. Returns nothing if the file isn't a zip archive.
std::optional<std::wstring> ReadZipListing(uint64_t fileSize, const ReadAt &readAt);
