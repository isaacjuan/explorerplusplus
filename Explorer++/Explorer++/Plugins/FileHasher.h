// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>

namespace Plugins
{

// Returns the SHA-256 hash of the first maxBytes bytes of a file (or the whole file, if it's
// smaller), as a hex string. Returns std::nullopt if the file couldn't be read, or a stop was
// requested. This blocks, so it shouldn't be called on the UI thread.
std::optional<std::string> HashFile(const std::wstring &path, uint64_t maxBytes,
	std::stop_token stopToken);

}
