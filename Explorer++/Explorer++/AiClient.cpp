// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "AiClient.h"
#include "Config.h"
#include "Runtime.h"
#include "RuntimeHelper.h"
#include "../Helper/HttpClient.h"
#include "../Helper/StringHelper.h"
#include <boost/algorithm/string/predicate.hpp>
#include <cwctype>
#include <nlohmann/json.hpp>
#include <string_view>

namespace
{

constexpr size_t MAX_ERROR_BODY_LENGTH = 300;

std::wstring TrimWhitespace(std::wstring_view input)
{
	size_t start = 0;
	size_t end = input.size();

	while (start < end && std::iswspace(input[start]))
	{
		start++;
	}

	while (end > start && std::iswspace(input[end - 1]))
	{
		end--;
	}

	return std::wstring(input.substr(start, end - start));
}

std::string Truncate(const std::string &text, size_t maxLength)
{
	if (text.size() <= maxLength)
	{
		return text;
	}

	return text.substr(0, maxLength) + "...";
}

AiChatResult MakeError(std::string error)
{
	AiChatResult result;
	result.error = std::move(error);
	return result;
}

std::optional<std::string> ExtractContent(const nlohmann::json &message)
{
	if (!message.is_object() || !message.contains("content"))
	{
		return std::nullopt;
	}

	const auto &content = message.at("content");

	if (content.is_string())
	{
		return content.get<std::string>();
	}

	// Some OpenAI-compatible servers return the content as an array of parts (the multimodal format
	// used by newer OpenAI APIs).
	if (content.is_array())
	{
		std::string text;

		for (const auto &part : content)
		{
			if (part.is_object() && part.contains("text") && part.at("text").is_string())
			{
				text += part.at("text").get<std::string>();
			}
		}

		return text;
	}

	return std::nullopt;
}

std::string ExtractErrorMessage(const nlohmann::json &json)
{
	if (json.contains("error"))
	{
		const auto &error = json.at("error");

		if (error.is_object() && error.contains("message") && error.at("message").is_string())
		{
			return error.at("message").get<std::string>();
		}

		if (error.is_string())
		{
			return error.get<std::string>();
		}
	}

	if (json.contains("message") && json.at("message").is_string())
	{
		return json.at("message").get<std::string>();
	}

	return {};
}

}

namespace
{

std::string BuildUrl(const std::wstring &baseUrl, const std::wstring &suffix)
{
	std::wstring url = TrimWhitespace(baseUrl);

	if (url.empty())
	{
		return {};
	}

	while (!url.empty() && url.back() == L'/')
	{
		url.pop_back();
	}

	if (!boost::algorithm::istarts_with(url, L"http://")
		&& !boost::algorithm::istarts_with(url, L"https://"))
	{
		url = (IsLocalUrl("http://" + WideToUtf8(url)) ? L"http://" : L"https://") + url;
	}

	if (!boost::algorithm::iends_with(url, suffix))
	{
		url += suffix;
	}

	return WideToUtf8(url);
}

std::string BuildResponseError(long statusCode, const std::string &body, const nlohmann::json &json)
{
	if (json.is_object())
	{
		std::string error = ExtractErrorMessage(json);

		if (!error.empty())
		{
			return error;
		}
	}

	std::string error = "HTTP " + std::to_string(statusCode);

	if (!body.empty())
	{
		error += ": " + Truncate(body, MAX_ERROR_BODY_LENGTH);
	}

	return error;
}

}

std::string BuildChatCompletionsUrl(const std::wstring &baseUrl)
{
	return BuildUrl(baseUrl, L"/chat/completions");
}

std::string BuildEmbeddingsUrl(const std::wstring &baseUrl)
{
	return BuildUrl(baseUrl, L"/embeddings");
}

std::string BuildChatRequestBody(const std::string &model, const std::vector<AiMessage> &messages)
{
	nlohmann::json request;
	request["model"] = model;
	request["messages"] = nlohmann::json::array();

	for (const auto &message : messages)
	{
		request["messages"].push_back({ { "role", message.role }, { "content", message.content } });
	}

	request["stream"] = false;

	// Replace invalid UTF-8 sequences instead of throwing, since file contents read by a plugin may
	// not be valid UTF-8.
	return request.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

AiChatResult ParseChatResponseBody(long statusCode, const std::string &body)
{
	nlohmann::json json = nlohmann::json::parse(body, nullptr, false);
	bool validJson = !json.is_discarded();

	if (statusCode >= 200 && statusCode < 300)
	{
		if (!validJson || !json.is_object())
		{
			return MakeError("Invalid response: body is not a valid JSON object.");
		}

		auto choicesItr = json.find("choices");

		if (choicesItr == json.end() || !choicesItr->is_array() || choicesItr->empty())
		{
			return MakeError("Invalid response: no choices were returned.");
		}

		const auto &choice = choicesItr->at(0);

		if (!choice.is_object() || !choice.contains("message"))
		{
			return MakeError("Invalid response: choice doesn't contain a message.");
		}

		auto content = ExtractContent(choice.at("message"));

		if (!content)
		{
			return MakeError("Invalid response: message doesn't contain text content.");
		}

		AiChatResult result;
		result.content = std::move(content);
		return result;
	}

	return MakeError(BuildResponseError(statusCode, body, json));
}

std::string BuildEmbedRequestBody(const std::string &model, const std::vector<std::string> &texts)
{
	nlohmann::json request;
	request["model"] = model;
	request["input"] = texts;
	return request.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace);
}

AiEmbedResult ParseEmbedResponseBody(long statusCode, const std::string &body,
	size_t expectedCount)
{
	nlohmann::json json = nlohmann::json::parse(body, nullptr, false);
	AiEmbedResult result;

	if (statusCode < 200 || statusCode >= 300)
	{
		result.error = BuildResponseError(statusCode, body, json);
		return result;
	}

	try
	{
		const auto &data = json.at("data");
		std::vector<std::vector<float>> vectors(expectedCount);

		for (size_t i = 0; i < data.size(); i++)
		{
			// The index is what ties a vector to its input. The order of the array isn't guaranteed.
			auto index = data.at(i).value("index", i);
			vectors.at(index) = data.at(i).at("embedding").get<std::vector<float>>();
		}

		for (const auto &vector : vectors)
		{
			if (vector.empty() || vector.size() != vectors[0].size())
			{
				result.error = "Invalid response: embeddings are missing or differ in size.";
				return result;
			}
		}

		result.vectors = std::move(vectors);
	}
	catch (const std::exception &)
	{
		result.error = "Invalid response: embeddings couldn't be read.";
	}

	return result;
}

bool IsLocalUrl(const std::string &url)
{
	size_t schemeEnd = url.find("://");

	if (schemeEnd == std::string::npos)
	{
		return false;
	}

	size_t hostStart = schemeEnd + 3;
	std::string authority = url.substr(hostStart, url.find_first_of("/\\?#", hostStart) - hostStart);

	// In "http://localhost@example.com", the host is example.com.
	if (authority.find('@') != std::string::npos)
	{
		return false;
	}

	std::string host = authority.starts_with('[') ? authority.substr(0, authority.find(']') + 1)
												  : authority.substr(0, authority.find(':'));

	return host == "127.0.0.1" || host == "[::1]"
		|| boost::algorithm::iequals(host, "localhost");
}

bool IsSecureUrl(const std::string &url)
{
	return boost::algorithm::istarts_with(url, "https://") || IsLocalUrl(url);
}

bool IsLocalAi(const std::wstring &baseUrl, const std::wstring &model)
{
	return IsLocalUrl(BuildChatCompletionsUrl(baseUrl))
		&& !boost::algorithm::iends_with(TrimWhitespace(model), L"cloud");
}

AiClient::AiClient(const Config *config, const Runtime *runtime) :
	m_config(config), m_runtime(runtime)
{
}

AiClient::~AiClient()
{
	m_stopSource.request_stop();
}

void AiClient::Chat(std::vector<AiMessage> messages, ChatCallback callback)
{
	std::wstring endpoint = TrimWhitespace(m_config->aiEndpoint);
	std::wstring model = TrimWhitespace(m_config->aiModel);
	std::wstring apiKey = TrimWhitespace(m_config->aiApiKey);

	if (endpoint.empty())
	{
		if (callback)
		{
			callback(MakeError("AI endpoint is not configured. Set it in Tools -> Options -> AI."));
		}

		return;
	}

	if (model.empty())
	{
		if (callback)
		{
			callback(MakeError("AI model is not configured. Set it in Tools -> Options -> AI."));
		}

		return;
	}

	if (messages.empty())
	{
		if (callback)
		{
			callback(MakeError("No messages were provided."));
		}

		return;
	}

	std::string url = BuildChatCompletionsUrl(endpoint);

	if (url.empty())
	{
		if (callback)
		{
			callback(MakeError("AI endpoint is not a valid URL."));
		}

		return;
	}

	if (!IsSecureUrl(url))
	{
		if (callback)
		{
			callback(MakeError("Remote AI endpoints must use https. Change the endpoint in Tools -> "
							   "Options -> AI."));
		}

		return;
	}

	std::string body;

	try
	{
		body = BuildChatRequestBody(WideToUtf8(model), messages);
	}
	catch (const std::exception &e)
	{
		if (callback)
		{
			callback(MakeError(std::string("Failed to build AI request: ") + e.what()));
		}

		return;
	}

	ChatAsync(m_runtime, m_stopSource.get_token(), Utf8ToWide(url), apiKey, std::move(body),
		std::move(callback));
}

concurrencpp::null_result AiClient::ChatAsync(const Runtime *runtime,
	std::stop_token stopToken, std::wstring url, std::wstring apiKey, std::string body,
	ChatCallback callback)
{
	std::vector<std::pair<std::wstring, std::wstring>> headers;

	if (!apiKey.empty())
	{
		headers.emplace_back(L"Authorization", L"Bearer " + apiKey);
	}

	// The request is blocking, so it's run on a background thread. The callback is invoked back on
	// the UI thread.
	co_await ResumeOnComStaThread(runtime);

	HttpResponse response = PostJson(url, body, headers, stopToken);

	AiChatResult result;

	if (!response.error.empty())
	{
		result.error = response.error;
	}
	else
	{
		result = ParseChatResponseBody(static_cast<long>(response.statusCode), response.body);
	}

	co_await ResumeOnUiThread(runtime);

	if (stopToken.stop_requested())
	{
		co_return;
	}

	if (callback)
	{
		callback(std::move(result));
	}
}

void AiClient::Embed(std::vector<std::string> texts, const std::wstring &endpoint,
	const std::wstring &model, EmbedCallback callback)
{
	std::wstring finalEndpoint = TrimWhitespace(endpoint);
	std::wstring apiKey;

	if (finalEndpoint.empty())
	{
		finalEndpoint = GetEndpoint();
		apiKey = TrimWhitespace(m_config->aiApiKey);
	}

	std::string url = BuildEmbeddingsUrl(finalEndpoint);
	std::string error;

	if (url.empty())
	{
		error = "AI endpoint is not configured. Set it in Tools -> Options -> AI.";
	}
	else if (!IsSecureUrl(url))
	{
		error = "Remote embedding endpoints must use https.";
	}
	else if (TrimWhitespace(model).empty())
	{
		error = "No embedding model was provided.";
	}
	else if (texts.empty())
	{
		error = "No texts were provided.";
	}

	if (!error.empty())
	{
		AiEmbedResult result;
		result.error = std::move(error);
		callback(std::move(result));
		return;
	}

	EmbedAsync(m_runtime, m_stopSource.get_token(), Utf8ToWide(url), apiKey,
		BuildEmbedRequestBody(WideToUtf8(TrimWhitespace(model)), texts), texts.size(),
		std::move(callback));
}

concurrencpp::null_result AiClient::EmbedAsync(const Runtime *runtime,
	std::stop_token stopToken, std::wstring url, std::wstring apiKey, std::string body,
	size_t expectedCount, EmbedCallback callback)
{
	std::vector<std::pair<std::wstring, std::wstring>> headers;

	if (!apiKey.empty())
	{
		headers.emplace_back(L"Authorization", L"Bearer " + apiKey);
	}

	co_await ResumeOnComStaThread(runtime);

	HttpResponse response = PostJson(url, body, headers, stopToken);
	AiEmbedResult result;

	if (!response.error.empty())
	{
		result.error = response.error;
	}
	else
	{
		result = ParseEmbedResponseBody(static_cast<long>(response.statusCode), response.body,
			expectedCount);
	}

	co_await ResumeOnUiThread(runtime);

	if (stopToken.stop_requested())
	{
		co_return;
	}

	callback(std::move(result));
}

std::wstring AiClient::GetEndpoint() const
{
	return TrimWhitespace(m_config->aiEndpoint);
}

std::wstring AiClient::GetModel() const
{
	return TrimWhitespace(m_config->aiModel);
}
