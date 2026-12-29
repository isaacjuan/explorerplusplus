// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "AiApiKeyStorage.h"
#include "Config.h"
#include "ConfigRegistryStorage.h"
#include "RegistryStorageTestHelper.h"
#include "../Helper/RegistrySettings.h"
#include <gtest/gtest.h>
#include <wil/registry.h>

using namespace std::string_literals;

TEST(AiApiKeyStorageTest, KeyIsEncrypted)
{
	Config config;
	config.aiApiKey = L"test-key-\u00e9";
	auto stored = AiApiKeyStorage::Save(config);
	EXPECT_TRUE(stored.starts_with(L"dpapi:"));
	EXPECT_EQ(stored.find(L"test"), std::wstring::npos);

	Config loadedConfig;
	AiApiKeyStorage::Load(stored, loadedConfig);
	EXPECT_EQ(loadedConfig, config);
}

TEST(AiApiKeyStorageTest, PlainTextKeyIsAcceptedAndEncrypted)
{
	Config config;
	AiApiKeyStorage::Load(L"test-key", config);
	EXPECT_EQ(config.aiApiKey, L"test-key");
	EXPECT_TRUE(AiApiKeyStorage::Save(config).starts_with(L"dpapi:"));
}

TEST(AiApiKeyStorageTest, NoKey)
{
	Config config;
	AiApiKeyStorage::Load(L"", config);
	EXPECT_EQ(config, Config());
	EXPECT_EQ(AiApiKeyStorage::Save(config), L"");
}

TEST(AiApiKeyStorageTest, UnreadableKeyIsKeptUntilReplaced)
{
	for (const auto &stored : { L"dpapi:"s, L"dpapi:AQID"s, L"dpapi:???"s })
	{
		Config config;
		AiApiKeyStorage::Load(stored, config);

		// It must never be used as a key.
		EXPECT_EQ(config.aiApiKey, L"");
		EXPECT_EQ(AiApiKeyStorage::Save(config), stored);

		config.aiApiKey = L"new-key";
		Config loadedConfig;
		AiApiKeyStorage::Load(AiApiKeyStorage::Save(config), loadedConfig);
		EXPECT_EQ(loadedConfig.aiApiKey, L"new-key");
	}
}

class AiApiKeyRegistryStorageTest : public RegistryStorageTest
{
};

TEST_F(AiApiKeyRegistryStorageTest, PlainTextKeyIsReplaced)
{
	Config config;
	config.aiApiKey = L"test-key";
	ConfigRegistryStorage::Save(m_applicationTestKey.get(), config);

	wil::unique_hkey settingsKey;
	ASSERT_EQ(RegOpenKeyEx(m_applicationTestKey.get(), L"Settings", 0, KEY_READ | KEY_WRITE,
				  &settingsKey),
		ERROR_SUCCESS);
	RegistrySettings::SaveString(settingsKey.get(), L"AiApiKey", L"test-key");

	Config loadedConfig;
	ConfigRegistryStorage::Load(m_applicationTestKey.get(), loadedConfig);
	EXPECT_EQ(loadedConfig.aiApiKey, L"test-key");
	ConfigRegistryStorage::Save(m_applicationTestKey.get(), loadedConfig);

	std::wstring stored;
	RegistrySettings::ReadString(settingsKey.get(), L"AiApiKey", stored);
	EXPECT_TRUE(stored.starts_with(L"dpapi:"));
}
