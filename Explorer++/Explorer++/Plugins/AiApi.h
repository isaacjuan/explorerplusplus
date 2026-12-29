// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "AiClient.h"
#include <sol/sol.hpp>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class AiClient;

namespace Plugins
{

// Exposes the ai.* Lua API. Requests are performed asynchronously; results are delivered to the
// callback on the UI thread.
class AiApi : public std::enable_shared_from_this<AiApi>
{
public:
	explicit AiApi(AiClient *aiClient);

	// messages: Lua array of { role = "...", content = "..." } tables. callback, if provided, is
	// called as callback(content) on success or callback(nil, error) on failure. Returns a request
	// id.
	int Chat(sol::table messages, sol::optional<sol::protected_function> callback);

	// Sends a single user message. Returns a request id.
	int Ask(std::string prompt, sol::optional<sol::protected_function> callback);

	// texts: Lua array of strings. options: { model = "...", endpoint = "..." }, where endpoint is
	// optional and defaults to the configured endpoint. callback is called as callback(vectors),
	// where vectors is an array of number arrays, or callback(nil, error). Returns a request id.
	int Embed(sol::table texts, sol::table options, sol::protected_function callback);

	// Returns { endpoint, model, isLocal } for the configured chat model, so that a plugin can tell
	// the user where content will be sent. The API key is never exposed.
	sol::table GetInfo(sol::this_state state);

private:
	int Send(std::vector<AiMessage> messages,
		sol::optional<sol::protected_function> callback);
	void InvokeCallback(int requestId, AiChatResult result);
	void InvokeEmbedCallback(int requestId, AiEmbedResult result);

	AiClient *const m_aiClient;
	int m_nextRequestId = 1;
	std::unordered_map<int, sol::protected_function> m_callbacks;
};

}
