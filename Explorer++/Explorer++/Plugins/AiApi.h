// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "AiClient.h"
#include <sol/sol.hpp>
#include <functional>
#include <memory>
#include <set>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

class AiClient;

namespace Plugins
{

// Exposes the ai.* Lua API. Requests are performed asynchronously; results are delivered to the
// callback on the UI thread.
//
// Nothing is sent to a remote AI without the user's agreement. That's enforced here, rather than in
// each plugin, so that a plugin can't forget to ask.
class AiApi : public std::enable_shared_from_this<AiApi>
{
public:
	// Shows a Yes/No question. Returns true if the user chose Yes.
	using ConfirmCallback =
		std::function<bool(const std::string &text, const std::string &title)>;

	AiApi(AiClient *aiClient, ConfirmCallback confirmCallback);

	// Asks the user whether the plugin can send the content that's described to the configured chat
	// model. Returns true without asking if the AI is on this machine. The answer applies to the next
	// request and the ones that follow directly from it (i.e. that are made in its callback, or while
	// it's running). A plugin that doesn't call this function still has its request held back by a
	// general question.
	bool ConfirmSend(const std::string &description, sol::optional<std::string> title);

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
	using Destination = std::pair<std::wstring, std::wstring>;

	Destination GetChatDestination() const;
	bool AskToSend(const Destination &destination, const std::string &description,
		const std::string &title);
	void OnChatRequestFinished();

	int Send(std::vector<AiMessage> messages,
		sol::optional<sol::protected_function> callback);
	void InvokeCallback(int requestId, AiChatResult result);
	void InvokeEmbedCallback(int requestId, AiEmbedResult result);

	AiClient *const m_aiClient;
	const ConfirmCallback m_confirmCallback;

	// The remote endpoint and model the user has agreed to for the current series of chat requests.
	std::optional<Destination> m_chatConsent;
	int m_numChatRequests = 0;

	// An index is made with a large number of separate requests, and each search needs one as well.
	// So, for embeddings, the user is asked once per destination until the application is closed.
	std::set<Destination> m_embedConsents;

	int m_nextRequestId = 1;
	std::unordered_map<int, sol::protected_function> m_callbacks;
};

}
