// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/FileHasher.h"
#include <bcrypt.h>
#include <wil/resource.h>
#include <algorithm>
#include <array>
#include <format>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

std::optional<std::string> Plugins::HashFile(const std::wstring &path, uint64_t maxBytes,
	std::stop_token stopToken)
{
	wil::unique_hfile file(CreateFileW(path.c_str(), GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
		FILE_FLAG_SEQUENTIAL_SCAN, nullptr));

	if (!file)
	{
		return std::nullopt;
	}

	// The hash needs to be destroyed before the algorithm.
	wil::unique_bcrypt_algorithm algorithm;
	wil::unique_bcrypt_hash hash;

	if (!BCRYPT_SUCCESS(
			BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0))
		|| !BCRYPT_SUCCESS(BCryptCreateHash(algorithm.get(), &hash, nullptr, 0, nullptr, 0, 0)))
	{
		return std::nullopt;
	}

	LARGE_INTEGER fileSize;

	if (!GetFileSizeEx(file.get(), &fileSize))
	{
		return std::nullopt;
	}

	// Clearing a large buffer takes longer than hashing a small file, so the buffer is only as large
	// as it needs to be. If the file grows in the meantime, it's simply read in more steps.
	constexpr uint64_t MAX_BUFFER_SIZE = 1024 * 1024;
	auto bytesExpected = (std::min)(maxBytes, static_cast<uint64_t>(fileSize.QuadPart));
	std::vector<UCHAR> buffer(
		static_cast<size_t>(std::clamp<uint64_t>(bytesExpected, 1, MAX_BUFFER_SIZE)));
	uint64_t remaining = maxBytes;

	while (remaining > 0)
	{
		if (stopToken.stop_requested())
		{
			return std::nullopt;
		}

		DWORD bytesRead = 0;
		auto bytesToRead = static_cast<DWORD>((std::min<uint64_t>)(remaining, buffer.size()));

		if (!ReadFile(file.get(), buffer.data(), bytesToRead, &bytesRead, nullptr))
		{
			return std::nullopt;
		}

		if (bytesRead == 0)
		{
			break;
		}

		if (!BCRYPT_SUCCESS(BCryptHashData(hash.get(), buffer.data(), bytesRead, 0)))
		{
			return std::nullopt;
		}

		remaining -= bytesRead;
	}

	std::array<UCHAR, 32> digest;

	if (!BCRYPT_SUCCESS(
			BCryptFinishHash(hash.get(), digest.data(), static_cast<ULONG>(digest.size()), 0)))
	{
		return std::nullopt;
	}

	std::string result;

	for (UCHAR byte : digest)
	{
		result += std::format("{:02x}", byte);
	}

	return result;
}
