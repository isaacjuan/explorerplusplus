// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <string>

struct Config;

// The API key is encrypted with DPAPI before it's stored, so that it can only be read by the same
// Windows user on the same machine.
namespace AiApiKeyStorage
{

inline constexpr wchar_t SETTING_NAME[] = L"AiApiKey";

// Sets the API key in config from a stored value. The value can also be a key in plain text, as saved
// by earlier versions. That's replaced by an encrypted value the next time the settings are saved.
void Load(const std::wstring &storedValue, Config &config);

// Returns the value to store. This never contains the key in plain text: if encryption fails, the key
// isn't stored.
std::wstring Save(const Config &config);

}
