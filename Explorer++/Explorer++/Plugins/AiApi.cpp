// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/AiApi.h"
#include "AiClient.h"
#include "../Helper/StringHelper.h"
#include <sol/sol.hpp>
#include <stdexcept>

Plugins::AiApi::AiApi(AiClient *aiClient) : m_aiClient(aiClient)
{
}

int Plugins::AiApi::Chat(sol::table messages, sol::optional<sol::protected_function> callback)
{
	std::vector<AiMessage> aiMessages;

	for (size_t i = 1;; i++)
	{
		sol::optional<sol::object> entry = messages[i];

		if (!entry || entry->get_type() == sol::type::nil)
		{
			break;
		}

		if (entry->get_type() != sol::type::table)
		{
			throw std::runtime_error(
				"ai.chat: messages must be an array of tables with 'role' and 'content' string "
				"fields");
		}

		sol::table message = entry->as<sol::table>();
		sol::optional<std::string> role = message["role"];
		sol::optional<std::string> content = message["content"];

		if (!role || !content)
		{
			throw std::runtime_error(
				"ai.chat: each message must have string 'role' and 'content' fields");
		}

		aiMessages.push_back(AiMessage{ *role, *content });
	}

	if (aiMessages.empty())
	{
		throw std::runtime_error("ai.chat: at least one message is required");
	}

	return Send(std::move(aiMessages), callback);
}

int Plugins::AiApi::Ask(std::string prompt, sol::optional<sol::protected_function> callback)
{
	std::vector<AiMessage> messages;
	messages.push_back(AiMessage{ "user", std::move(prompt) });
	return Send(std::move(messages), callback);
}

int Plugins::AiApi::Embed(sol::table texts, sol::table options, sol::protected_function callback)
{
	std::vector<std::string> textList;

	for (size_t i = 1; i <= texts.size(); i++)
	{
		sol::optional<std::string> text = texts[i];

		if (!text)
		{
			throw std::runtime_error("ai.embed: texts must be an array of strings");
		}

		textList.push_back(std::move(*text));
	}

	std::string endpoint = options.get_or("endpoint", std::string());
	std::string model = options.get_or("model", std::string());

	int requestId = m_nextRequestId++;
	m_callbacks.insert_or_assign(requestId, std::move(callback));

	m_aiClient->Embed(std::move(textList), Utf8ToWide(endpoint), Utf8ToWide(model),
		[weak = weak_from_this(), requestId](AiEmbedResult result)
		{
			if (auto self = weak.lock())
			{
				self->InvokeEmbedCallback(requestId, std::move(result));
			}
		});

	return requestId;
}

sol::table Plugins::AiApi::GetInfo(sol::this_state state)
{
	auto endpoint = m_aiClient->GetEndpoint();
	auto model = m_aiClient->GetModel();

	return sol::state_view(state).create_table_with("endpoint", WideToUtf8(endpoint), "model",
		WideToUtf8(model), "isLocal", IsLocalAi(endpoint, model));
}

int Plugins::AiApi::Send(std::vector<AiMessage> messages,
	sol::optional<sol::protected_function> callback)
{
	if (!m_aiClient)
	{
		throw std::runtime_error("ai: AI support is not available");
	}

	int requestId = m_nextRequestId++;

	if (callback)
	{
		m_callbacks.insert_or_assign(requestId, *callback);
	}

	std::weak_ptr<AiApi> weak = weak_from_this();

	m_aiClient->Chat(std::move(messages),
		[weak, requestId](AiChatResult result)
		{
			auto self = weak.lock();

			if (self)
			{
				self->InvokeCallback(requestId, std::move(result));
			}
		});

	return requestId;
}

void Plugins::AiApi::InvokeCallback(int requestId, AiChatResult result)
{
	auto itr = m_callbacks.find(requestId);

	if (itr == m_callbacks.end())
	{
		return;
	}

	sol::protected_function callback = itr->second;
	m_callbacks.erase(itr);

	if (!callback.valid())
	{
		return;
	}

	sol::protected_function_result callbackResult =
		result.error ? callback(sol::nil, *result.error) : callback(*result.content);

	if (!callbackResult.valid())
	{
		sol::error error = callbackResult;
		LOG(WARNING) << "AI callback failed: " << error.what();
	}
}

void Plugins::AiApi::InvokeEmbedCallback(int requestId, AiEmbedResult result)
{
	auto node = m_callbacks.extract(requestId);

	if (node.empty())
	{
		return;
	}

	auto &callback = node.mapped();
	sol::protected_function_result callbackResult;

	if (result.error)
	{
		callbackResult = callback(sol::nil, *result.error);
	}
	else
	{
		sol::state_view lua(callback.lua_state());
		auto vectors = lua.create_table(static_cast<int>(result.vectors.size()), 0);

		for (size_t i = 0; i < result.vectors.size(); i++)
		{
			const auto &source = result.vectors[i];
			auto vector = lua.create_table(static_cast<int>(source.size()), 0);

			for (size_t j = 0; j < source.size(); j++)
			{
				vector.raw_set(j + 1, source[j]);
			}

			vectors.raw_set(i + 1, vector);
		}

		callbackResult = callback(vectors);
	}

	if (!callbackResult.valid())
	{
		sol::error error = callbackResult;
		LOG(WARNING) << "AI callback failed: " << error.what();
	}
}
