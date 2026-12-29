// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/AiApi.h"
#include "AiClient.h"
#include "../Helper/StringHelper.h"
#include <sol/sol.hpp>
#include <format>
#include <stdexcept>

namespace
{

constexpr char DEFAULT_TITLE[] = "AI";
constexpr char DECLINED_MESSAGE[] =
	"Nothing was sent, as you didn't agree to send it to a remote AI.";

// Used when a plugin hasn't described what it sends.
std::string DescribeTexts(size_t totalSize, const std::string &sample)
{
	constexpr size_t MAX_SAMPLE_LENGTH = 300;

	auto wideSample = Utf8ToWide(sample);

	if (wideSample.size() > MAX_SAMPLE_LENGTH)
	{
		wideSample = wideSample.substr(0, MAX_SAMPLE_LENGTH) + L"...";
	}

	return std::format("A plugin wants to send {} bytes of text, including:\n\n{}", totalSize,
		WideToUtf8(wideSample));
}

}

Plugins::AiApi::AiApi(AiClient *aiClient, ConfirmCallback confirmCallback) :
	m_aiClient(aiClient),
	m_confirmCallback(std::move(confirmCallback))
{
}

bool Plugins::AiApi::ConfirmSend(const std::string &description, sol::optional<std::string> title)
{
	auto destination = GetChatDestination();
	m_chatConsent.reset();

	if (IsLocalAi(destination.first, destination.second))
	{
		return true;
	}

	if (!AskToSend(destination, description, title.value_or(DEFAULT_TITLE)))
	{
		return false;
	}

	m_chatConsent = destination;
	return true;
}

Plugins::AiApi::Destination Plugins::AiApi::GetChatDestination() const
{
	return { m_aiClient->GetEndpoint(), m_aiClient->GetModel() };
}

bool Plugins::AiApi::AskToSend(const Destination &destination, const std::string &description,
	const std::string &title)
{
	return m_confirmCallback(std::format("{}\n\nThis will be sent to a remote AI:\n{} ({})\n\n"
										 "Continue?",
								 description, WideToUtf8(destination.first),
								 WideToUtf8(destination.second)),
		title);
}

void Plugins::AiApi::OnChatRequestFinished()
{
	// Any request that follows from this one was made in its callback, so has already been counted.
	if (--m_numChatRequests == 0)
	{
		m_chatConsent.reset();
	}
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

	Destination destination(endpoint.empty() ? m_aiClient->GetEndpoint() : Utf8ToWide(endpoint),
		Utf8ToWide(model));

	if (!textList.empty() && !IsLocalAi(destination.first, destination.second)
		&& !m_embedConsents.contains(destination))
	{
		size_t totalSize = 0;

		for (const auto &text : textList)
		{
			totalSize += text.size();
		}

		auto description = DescribeTexts(totalSize, textList[0])
			+ "\n\nYou won't be asked again for this plugin and AI until Explorer++ is restarted. "
			  "The plugin can send more text, such as the content of the files in a folder.";

		if (!AskToSend(destination, description, DEFAULT_TITLE))
		{
			callback(sol::nil, DECLINED_MESSAGE);
			return m_nextRequestId++;
		}

		m_embedConsents.insert(destination);
	}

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

	auto destination = GetChatDestination();

	if (!IsLocalAi(destination.first, destination.second) && m_chatConsent != destination)
	{
		size_t totalSize = 0;

		for (const auto &message : messages)
		{
			totalSize += message.content.size();
		}

		if (!AskToSend(destination, DescribeTexts(totalSize, messages.back().content),
				DEFAULT_TITLE))
		{
			InvokeCallback(requestId, { std::nullopt, DECLINED_MESSAGE });
			return requestId;
		}

		m_chatConsent = destination;
	}

	m_numChatRequests++;

	std::weak_ptr<AiApi> weak = weak_from_this();

	m_aiClient->Chat(std::move(messages),
		[weak, requestId](AiChatResult result)
		{
			auto self = weak.lock();

			if (self)
			{
				self->InvokeCallback(requestId, std::move(result));
				self->OnChatRequestFinished();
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
