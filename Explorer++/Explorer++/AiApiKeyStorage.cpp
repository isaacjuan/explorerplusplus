// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "AiApiKeyStorage.h"
#include "Config.h"
#include <wil/resource.h>
#include <wincrypt.h>
#include <optional>
#include <vector>

#pragma comment(lib, "crypt32.lib")

namespace
{

constexpr wchar_t ENCRYPTED_PREFIX[] = L"dpapi:";

// Clears the data before it's freed, as it can contain the key.
struct LocalBlob : DATA_BLOB
{
	LocalBlob() : DATA_BLOB{}
	{
	}

	~LocalBlob()
	{
		if (pbData)
		{
			SecureZeroMemory(pbData, cbData);
			LocalFree(pbData);
		}
	}

	LocalBlob(const LocalBlob &) = delete;
	LocalBlob &operator=(const LocalBlob &) = delete;
};

std::optional<std::wstring> Encrypt(const std::wstring &text)
{
	DATA_BLOB input = { static_cast<DWORD>(text.size() * sizeof(wchar_t)),
		reinterpret_cast<BYTE *>(const_cast<wchar_t *>(text.data())) };
	LocalBlob output;

	if (!CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
			&output))
	{
		return std::nullopt;
	}

	constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
	DWORD length = 0;

	if (!CryptBinaryToString(output.pbData, output.cbData, flags, nullptr, &length))
	{
		return std::nullopt;
	}

	std::wstring encoded(length, '\0');

	if (!CryptBinaryToString(output.pbData, output.cbData, flags, encoded.data(), &length))
	{
		return std::nullopt;
	}

	encoded.resize(length);
	return encoded;
}

std::optional<std::wstring> Decrypt(const std::wstring &encoded)
{
	auto encodedLength = static_cast<DWORD>(encoded.size());
	DWORD size = 0;

	if (encoded.empty()
		|| !CryptStringToBinary(encoded.c_str(), encodedLength, CRYPT_STRING_BASE64, nullptr, &size,
			nullptr, nullptr))
	{
		return std::nullopt;
	}

	std::vector<BYTE> data(size);

	if (!CryptStringToBinary(encoded.c_str(), encodedLength, CRYPT_STRING_BASE64, data.data(), &size,
			nullptr, nullptr))
	{
		return std::nullopt;
	}

	DATA_BLOB input = { size, data.data() };
	LocalBlob output;

	if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
			&output))
	{
		return std::nullopt;
	}

	return std::wstring(reinterpret_cast<const wchar_t *>(output.pbData),
		output.cbData / sizeof(wchar_t));
}

}

namespace AiApiKeyStorage
{

void Load(const std::wstring &storedValue, Config &config)
{
	config.aiApiKey.clear();
	config.unreadableAiApiKey.clear();

	if (!storedValue.starts_with(ENCRYPTED_PREFIX))
	{
		config.aiApiKey = storedValue;
		return;
	}

	auto key = Decrypt(storedValue.substr(std::size(ENCRYPTED_PREFIX) - 1));

	if (key)
	{
		config.aiApiKey = *key;
	}
	else
	{
		LOG(WARNING) << "The stored AI API key can't be decrypted by this user on this machine";
		config.unreadableAiApiKey = storedValue;
	}
}

std::wstring Save(const Config &config)
{
	if (config.aiApiKey.empty())
	{
		return config.unreadableAiApiKey;
	}

	auto encrypted = Encrypt(config.aiApiKey);

	if (!encrypted)
	{
		LOG(WARNING) << "The AI API key can't be encrypted, so it isn't stored";
		return {};
	}

	return ENCRYPTED_PREFIX + *encrypted;
}

}
