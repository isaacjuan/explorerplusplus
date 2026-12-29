// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <windows.h>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

struct HttpResponse
{
	DWORD statusCode = 0;
	std::string body;
	std::string error;
};

// Synchronously performs an HTTP POST with a JSON body using WinHTTP. This function blocks until the
// request completes (or fails), so it should not be called from the UI thread. On success,
// response.error is empty and response.statusCode/body hold the result. On failure (transport
// error), response.error contains a UTF-8 description of the error. If a stop is requested, the
// function returns early with an error, even if it's waiting for the server.
HttpResponse PostJson(const std::wstring &url, const std::string &jsonBody,
	const std::vector<std::pair<std::wstring, std::wstring>> &headers, std::stop_token stopToken = {});
