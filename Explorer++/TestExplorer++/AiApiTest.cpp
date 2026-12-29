// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Plugins/AiApi.h"
#include "AiClient.h"
#include "Config.h"
#include <gtest/gtest.h>
#include <sol/sol.hpp>

// The model is left empty, so a request that the user agrees to fails with an error before anything is
// sent. That makes it possible to tell it apart from a request that was held back.
class AiApiTest : public testing::Test
{
protected:
	AiApiTest()
	{
		m_config.aiEndpoint = L"https://ai.example.com/v1";
		m_lua.open_libraries(sol::lib::base);
		m_lua["chat"] = [this](sol::protected_function callback) { m_aiApi->Ask("text", callback); };
		m_lua["embed"] = [this](std::string endpoint, sol::protected_function callback)
		{
			m_aiApi->Embed(m_lua.create_table_with(1, "text"),
				m_lua.create_table_with("endpoint", endpoint), callback);
		};
		m_lua["confirmSend"] = [this] { return m_aiApi->ConfirmSend("My files", std::string("Title")); };
		m_lua.script("function keepError(content, err) lastError = err end");
	}

	std::string LastError()
	{
		return m_lua["lastError"].get_or(std::string());
	}

	bool WasHeldBack()
	{
		return LastError().starts_with("Nothing was sent");
	}

	Config m_config;
	AiClient m_aiClient{ &m_config, nullptr };
	bool m_answer = true;
	std::vector<std::string> m_questions;
	sol::state m_lua;
	std::shared_ptr<Plugins::AiApi> m_aiApi = std::make_shared<Plugins::AiApi>(&m_aiClient,
		[this](const std::string &text, const std::string &)
		{
			m_questions.push_back(text);
			return m_answer;
		});
};

TEST_F(AiApiTest, RemoteChatIsHeldBackIfDeclined)
{
	m_answer = false;
	m_lua.script("chat(keepError)");
	ASSERT_EQ(m_questions.size(), 1u);
	EXPECT_NE(m_questions[0].find("https://ai.example.com/v1"), std::string::npos);
	EXPECT_TRUE(WasHeldBack());

	// Declining isn't remembered as an answer to later requests.
	m_answer = true;
	m_lua.script("chat(keepError)");
	EXPECT_EQ(m_questions.size(), 2u);
	EXPECT_NE(LastError(), "");
	EXPECT_FALSE(WasHeldBack());
}

TEST_F(AiApiTest, LocalChatIsNotQuestioned)
{
	m_config.aiEndpoint = L"http://127.0.0.1:11434/v1";
	m_lua.script("assert(confirmSend()); chat(keepError)");
	EXPECT_TRUE(m_questions.empty());
	EXPECT_FALSE(WasHeldBack());
}

TEST_F(AiApiTest, ConfirmSendCoversOneSeriesOfRequests)
{
	m_lua.script("assert(confirmSend()); chat(function() chat(function() chat(keepError) end) end)");
	ASSERT_EQ(m_questions.size(), 1u);
	EXPECT_TRUE(m_questions[0].starts_with("My files"));

	m_lua.script("chat(keepError)");
	EXPECT_EQ(m_questions.size(), 2u);
}

TEST_F(AiApiTest, ConsentIsForOneDestination)
{
	m_lua.script("assert(confirmSend())");
	m_config.aiEndpoint = L"https://other.example.com/v1";
	m_answer = false;
	m_lua.script("chat(keepError)");
	EXPECT_EQ(m_questions.size(), 2u);
	EXPECT_TRUE(WasHeldBack());
}

TEST_F(AiApiTest, RemoteEmbedIsQuestionedOncePerDestination)
{
	m_answer = false;
	m_lua.script("embed('', keepError)");
	EXPECT_EQ(m_questions.size(), 1u);
	EXPECT_TRUE(WasHeldBack());

	m_answer = true;
	m_lua.script("embed('', keepError); embed('', keepError)");
	EXPECT_EQ(m_questions.size(), 2u);
	EXPECT_FALSE(WasHeldBack());

	m_lua.script("embed('https://other.example.com/v1', keepError)");
	EXPECT_EQ(m_questions.size(), 3u);

	m_lua.script("embed('http://localhost:11434/v1', keepError)");
	EXPECT_EQ(m_questions.size(), 3u);
}
