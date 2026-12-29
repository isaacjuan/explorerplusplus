// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "AiClient.h"
#include "Config.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

TEST(AiClientTest, BuildChatCompletionsUrl)
{
	EXPECT_EQ(BuildChatCompletionsUrl(L"http://127.0.0.1:8080/v1"),
		"http://127.0.0.1:8080/v1/chat/completions");
	EXPECT_EQ(BuildChatCompletionsUrl(L"http://127.0.0.1:8080/v1/"),
		"http://127.0.0.1:8080/v1/chat/completions");
	EXPECT_EQ(BuildChatCompletionsUrl(L"  https://api.example.com/v1  "),
		"https://api.example.com/v1/chat/completions");
	EXPECT_EQ(BuildChatCompletionsUrl(L"127.0.0.1:8080/v1"),
		"http://127.0.0.1:8080/v1/chat/completions");
	EXPECT_EQ(BuildChatCompletionsUrl(L"http://127.0.0.1:8080/v1/chat/completions"),
		"http://127.0.0.1:8080/v1/chat/completions");
	EXPECT_EQ(BuildChatCompletionsUrl(L""), "");
	EXPECT_EQ(BuildChatCompletionsUrl(L"   "), "");
}

TEST(AiClientTest, BuildChatRequestBody)
{
	std::vector<AiMessage> messages = {
		{ "system", "You are helpful." },
		{ "user", "Hello" },
	};

	std::string body = BuildChatRequestBody("test-model", messages);

	auto json = nlohmann::json::parse(body);
	EXPECT_EQ(json.at("model"), "test-model");
	EXPECT_EQ(json.at("stream"), false);

	const auto &jsonMessages = json.at("messages");
	ASSERT_EQ(jsonMessages.size(), 2u);
	EXPECT_EQ(jsonMessages.at(0).at("role"), "system");
	EXPECT_EQ(jsonMessages.at(0).at("content"), "You are helpful.");
	EXPECT_EQ(jsonMessages.at(1).at("role"), "user");
	EXPECT_EQ(jsonMessages.at(1).at("content"), "Hello");
}

TEST(AiClientTest, ParseChatResponseBodySuccess)
{
	auto result = ParseChatResponseBody(200,
		R"({"choices":[{"message":{"role":"assistant","content":"Hello there"}}]})");

	ASSERT_TRUE(result.content.has_value());
	EXPECT_EQ(*result.content, "Hello there");
	EXPECT_FALSE(result.error.has_value());
}

TEST(AiClientTest, ParseChatResponseBodyArrayContent)
{
	auto result = ParseChatResponseBody(200,
		R"({"choices":[{"message":{"role":"assistant","content":[{"type":"text","text":"Part 1 "},{"type":"text","text":"Part 2"}]}}]})");

	ASSERT_TRUE(result.content.has_value());
	EXPECT_EQ(*result.content, "Part 1 Part 2");
}

TEST(AiClientTest, ParseChatResponseBodyError)
{
	auto result = ParseChatResponseBody(401,
		R"({"error":{"message":"Incorrect API key provided","type":"invalid_request_error"}})");

	EXPECT_FALSE(result.content.has_value());
	ASSERT_TRUE(result.error.has_value());
	EXPECT_NE(result.error->find("Incorrect API key provided"), std::string::npos);
}

TEST(AiClientTest, ParseChatResponseBodyPlainError)
{
	auto result = ParseChatResponseBody(500, "Internal Server Error");

	EXPECT_FALSE(result.content.has_value());
	ASSERT_TRUE(result.error.has_value());
	EXPECT_NE(result.error->find("HTTP 500"), std::string::npos);
	EXPECT_NE(result.error->find("Internal Server Error"), std::string::npos);
}

TEST(AiClientTest, ParseChatResponseBodyMalformed)
{
	auto result = ParseChatResponseBody(200, "not json");

	EXPECT_FALSE(result.content.has_value());
	ASSERT_TRUE(result.error.has_value());
	EXPECT_FALSE(result.error->empty());
}

TEST(AiClientTest, ParseChatResponseBodyMissingChoices)
{
	auto result = ParseChatResponseBody(200, R"({"id":"123"})");

	EXPECT_FALSE(result.content.has_value());
	ASSERT_TRUE(result.error.has_value());
}

TEST(AiClientTest, BuildEmbeddingsUrl)
{
	EXPECT_EQ(BuildEmbeddingsUrl(L"http://127.0.0.1:11434/v1/"),
		"http://127.0.0.1:11434/v1/embeddings");
	EXPECT_EQ(BuildEmbeddingsUrl(L""), "");
}

TEST(AiClientTest, ParseEmbedResponseBodyUsesIndex)
{
	auto result = ParseEmbedResponseBody(200,
		R"({"data":[{"index":1,"embedding":[3,4]},{"index":0,"embedding":[1,2]}]})", 2);

	ASSERT_FALSE(result.error.has_value());
	EXPECT_EQ(result.vectors, (std::vector<std::vector<float>>{ { 1, 2 }, { 3, 4 } }));
}

TEST(AiClientTest, ParseEmbedResponseBodyInvalid)
{
	// Too few vectors, too many vectors, vectors that differ in size, and a body that isn't JSON.
	EXPECT_TRUE(ParseEmbedResponseBody(200, R"({"data":[{"embedding":[1]}]})", 2).error);
	EXPECT_TRUE(
		ParseEmbedResponseBody(200, R"({"data":[{"embedding":[1]},{"embedding":[2]}]})", 1).error);
	EXPECT_TRUE(
		ParseEmbedResponseBody(200, R"({"data":[{"embedding":[1]},{"embedding":[1,2]}]})", 2)
			.error);
	EXPECT_TRUE(ParseEmbedResponseBody(200, "<html>", 1).error);
	EXPECT_EQ(ParseEmbedResponseBody(404, R"({"error":{"message":"model not found"}})", 1).error,
		"model not found");
}

TEST(AiClientTest, IsLocalUrl)
{
	EXPECT_TRUE(IsLocalUrl("http://127.0.0.1:11434/v1"));
	EXPECT_TRUE(IsLocalUrl("http://LocalHost/v1"));
	EXPECT_TRUE(IsLocalUrl("http://[::1]:8080"));
	EXPECT_FALSE(IsLocalUrl("https://api.example.com/v1"));
	EXPECT_FALSE(IsLocalUrl("http://localhost.example.com"));
	EXPECT_FALSE(IsLocalUrl("http://localhost@example.com"));
	EXPECT_FALSE(IsLocalUrl("http://example.com?@localhost"));
	EXPECT_FALSE(IsLocalUrl(""));
}

TEST(AiClientTest, IsSecureUrl)
{
	EXPECT_TRUE(IsSecureUrl("https://api.example.com/v1"));
	EXPECT_TRUE(IsSecureUrl("HTTPS://api.example.com/v1"));
	EXPECT_TRUE(IsSecureUrl("http://127.0.0.1:11434/v1"));
	EXPECT_FALSE(IsSecureUrl("http://api.example.com/v1"));
	EXPECT_FALSE(IsSecureUrl("http://192.168.1.10:11434/v1"));
	EXPECT_FALSE(IsSecureUrl("http://localhost@example.com"));
	EXPECT_FALSE(IsSecureUrl("ftp://example.com"));
	EXPECT_FALSE(IsSecureUrl(""));
}

TEST(AiClientTest, MissingScheme)
{
	EXPECT_EQ(BuildChatCompletionsUrl(L"api.example.com/v1"),
		"https://api.example.com/v1/chat/completions");
	EXPECT_EQ(BuildChatCompletionsUrl(L"localhost:11434/v1"),
		"http://localhost:11434/v1/chat/completions");
}

TEST(AiClientTest, ChatRejectsUnencryptedRemoteEndpoint)
{
	Config config;
	config.aiEndpoint = L"http://example.com/v1";
	config.aiModel = L"model";
	AiClient client(&config, nullptr);
	std::optional<std::string> error;
	client.Chat({ { "user", "text" } }, [&error](AiChatResult result) { error = result.error; });
	ASSERT_TRUE(error);
	EXPECT_TRUE(error->starts_with("Remote AI endpoints must use https."));
}

TEST(AiClientTest, IsLocalAi)
{
	EXPECT_TRUE(IsLocalAi(L"http://127.0.0.1:11434/v1", L"qwen3:8b"));
	EXPECT_FALSE(IsLocalAi(L"http://127.0.0.1:11434/v1", L"some-model:cloud"));
	EXPECT_FALSE(IsLocalAi(L"http://127.0.0.1:11434/v1", L"some-model:1214-cloud"));
	EXPECT_FALSE(IsLocalAi(L"https://api.example.com", L"qwen3:8b"));
}

TEST(AiClientTest, EmbedRejectsUnencryptedRemoteEndpoint)
{
	Config config;
	AiClient client(&config, nullptr);
	std::optional<std::string> error;
	client.Embed({ "text" }, L"http://example.com/v1", L"model",
		[&error](AiEmbedResult result) { error = result.error; });
	EXPECT_EQ(error, "Remote embedding endpoints must use https.");
}
