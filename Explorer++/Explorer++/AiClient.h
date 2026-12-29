// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <concurrencpp/concurrencpp.h>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

struct Config;
class Runtime;

// A single chat message. Both fields are UTF-8.
struct AiMessage
{
	std::string role;
	std::string content;
};

struct AiChatResult
{
	std::optional<std::string> content;
	std::optional<std::string> error;
};

// Builds the chat completions URL from an OpenAI-compatible base URL (e.g.
// "http://127.0.0.1:8080/v1" -> "http://127.0.0.1:8080/v1/chat/completions"). Returns an empty string
// if the base URL is empty. A missing scheme is assumed to be "http" for this machine and "https" for
// any other.
std::string BuildChatCompletionsUrl(const std::wstring &baseUrl);

// Serialises a chat completions request body (model, messages, stream = false).
std::string BuildChatRequestBody(const std::string &model, const std::vector<AiMessage> &messages);

// Parses the response body of a chat completions request. On a 2xx status code, the assistant's
// message content is returned. Otherwise, an error description is returned.
AiChatResult ParseChatResponseBody(long statusCode, const std::string &body);

struct AiEmbedResult
{
	// One vector for each input text, in the same order.
	std::vector<std::vector<float>> vectors;
	std::optional<std::string> error;
};

// Builds the embeddings URL from an OpenAI-compatible base URL (e.g. "http://127.0.0.1:11434/v1" ->
// "http://127.0.0.1:11434/v1/embeddings"). Returns an empty string if the base URL is empty.
std::string BuildEmbeddingsUrl(const std::wstring &baseUrl);

std::string BuildEmbedRequestBody(const std::string &model, const std::vector<std::string> &texts);

// Parses the response body of an embeddings request. It's an error for the response to contain a
// different number of vectors than expectedCount.
AiEmbedResult ParseEmbedResponseBody(long statusCode, const std::string &body,
	size_t expectedCount);

// Returns true if the host in the URL is this machine.
bool IsLocalUrl(const std::string &url);

// Returns true if requests can be sent to this URL. They hold the API key and the content of files, so
// they have to be encrypted (https), unless they don't leave this machine.
bool IsSecureUrl(const std::string &url);

// Returns true if text sent to this endpoint and model stays on this machine. Note that Ollama
// forwards requests for its "cloud" models to a remote server, even though the endpoint is local.
bool IsLocalAi(const std::wstring &baseUrl, const std::wstring &model);

class AiClient
{
public:
	AiClient(const Config *config, const Runtime *runtime);

	// Cancels the requests that are still running. The application would otherwise wait for them when
	// it's closed. The callbacks of those requests aren't called.
	~AiClient();

	using ChatCallback = std::function<void(AiChatResult)>;

	// Sends a chat completion request. This function must be called on the UI thread. If the
	// configuration is invalid, the callback is invoked synchronously with an error. Otherwise, the
	// request is performed on a background thread and the callback is invoked on the UI thread once
	// the request has completed.
	void Chat(std::vector<AiMessage> messages, ChatCallback callback);

	using EmbedCallback = std::function<void(AiEmbedResult)>;

	// Requests an embedding vector for each of the texts. The callback is invoked in the same way as
	// for Chat(). If endpoint is empty, the configured endpoint and API key are used. The API key is
	// never sent to an explicitly provided endpoint, since it wasn't issued for that endpoint.
	// Unencrypted requests are only allowed to this machine.
	void Embed(std::vector<std::string> texts, const std::wstring &endpoint,
		const std::wstring &model, EmbedCallback callback);

	std::wstring GetEndpoint() const;
	std::wstring GetModel() const;

private:
	// These are static, since they can still be running when this object is destroyed.
	static concurrencpp::null_result ChatAsync(const Runtime *runtime, std::stop_token stopToken,
		std::wstring url, std::wstring apiKey, std::string body, ChatCallback callback);
	static concurrencpp::null_result EmbedAsync(const Runtime *runtime, std::stop_token stopToken,
		std::wstring url, std::wstring apiKey, std::string body, size_t expectedCount,
		EmbedCallback callback);

	const Config *const m_config;
	const Runtime *const m_runtime;
	std::stop_source m_stopSource;
};
