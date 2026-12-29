// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "HttpClient.h"
#include "StringHelper.h"
#include <winhttp.h>
#include <atomic>
#include <format>

#pragma comment(lib, "winhttp.lib")

#ifndef WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY
#define WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY 4
#endif

namespace
{

constexpr size_t MAX_RESPONSE_SIZE = 16 * 1024 * 1024;

class WinHttpHandle
{
public:
	WinHttpHandle() = default;

	explicit WinHttpHandle(HINTERNET handle) : m_handle(handle)
	{
	}

	~WinHttpHandle()
	{
		reset(nullptr);
	}

	WinHttpHandle(const WinHttpHandle &) = delete;
	WinHttpHandle &operator=(const WinHttpHandle &) = delete;

	HINTERNET get() const
	{
		return m_handle;
	}

	explicit operator bool() const
	{
		return m_handle != nullptr;
	}

	// This can be called from another thread, in which case each handle is still only closed once.
	void reset(HINTERNET handle)
	{
		if (HINTERNET previousHandle = m_handle.exchange(handle))
		{
			WinHttpCloseHandle(previousHandle);
		}
	}

private:
	std::atomic<HINTERNET> m_handle = nullptr;
};

std::string FormatError(const wchar_t *operation, DWORD error)
{
	wchar_t *messageBuffer = nullptr;
	DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM
			| FORMAT_MESSAGE_IGNORE_INSERTS,
		nullptr, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
		reinterpret_cast<wchar_t *>(&messageBuffer), 0, nullptr);

	std::wstring message;

	if (length > 0 && messageBuffer)
	{
		message.assign(messageBuffer, length);
	}

	if (messageBuffer)
	{
		LocalFree(messageBuffer);
	}

	while (!message.empty()
		&& (message.back() == L'\r' || message.back() == L'\n' || message.back() == L' '))
	{
		message.pop_back();
	}

	return WideToUtf8(std::format(L"{} failed (error {}): {}", operation, error, message));
}

HttpResponse SendJson(const std::wstring &url, const std::string &jsonBody,
	const std::vector<std::pair<std::wstring, std::wstring>> &headers, std::stop_token stopToken)
{
	HttpResponse response;

	WinHttpHandle session(WinHttpOpen(L"Explorer++/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
		WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));

	if (!session)
	{
		// Automatic proxy resolution isn't supported on every system, so fall back to the default
		// proxy configuration.
		session.reset(WinHttpOpen(L"Explorer++/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
			WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	}

	if (!session)
	{
		response.error = FormatError(L"WinHttpOpen", GetLastError());
		return response;
	}

	// The receive timeout is deliberately generous: a local model served by Ollama may need several
	// minutes to load and process a prompt before it starts sending the response. Cloud endpoints
	// respond much faster, so the longer timeout doesn't affect them.
	WinHttpSetTimeouts(session.get(), 10000, 10000, 30000, 30 * 60 * 1000);

	wchar_t hostName[256] = {};
	wchar_t urlPath[2048] = {};
	wchar_t extraInfo[1024] = {};

	URL_COMPONENTS components = {};
	components.dwStructSize = sizeof(components);
	components.lpszHostName = hostName;
	components.dwHostNameLength = std::size(hostName);
	components.lpszUrlPath = urlPath;
	components.dwUrlPathLength = std::size(urlPath);
	components.lpszExtraInfo = extraInfo;
	components.dwExtraInfoLength = std::size(extraInfo);

	if (!WinHttpCrackUrl(url.c_str(), static_cast<DWORD>(url.size()), 0, &components))
	{
		response.error = FormatError(L"WinHttpCrackUrl", GetLastError());
		return response;
	}

	WinHttpHandle connection(WinHttpConnect(session.get(), hostName, components.nPort, 0));

	if (!connection)
	{
		response.error = FormatError(L"WinHttpConnect", GetLastError());
		return response;
	}

	std::wstring requestPath(urlPath, components.dwUrlPathLength);

	if (components.dwExtraInfoLength > 0)
	{
		requestPath.append(extraInfo, components.dwExtraInfoLength);
	}

	if (requestPath.empty())
	{
		requestPath = L"/";
	}

	DWORD requestFlags =
		(components.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;

#ifndef WINHTTP_DEFAULT_ACCEPT_TYPES
#define WINHTTP_DEFAULT_ACCEPT_TYPES ((LPCWSTR *) -1)
#endif

	WinHttpHandle request(WinHttpOpenRequest(connection.get(), L"POST", requestPath.c_str(),
		nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, requestFlags));

	if (!request)
	{
		response.error = FormatError(L"WinHttpOpenRequest", GetLastError());
		return response;
	}

	// Closing the handle is the documented way to end a request that another thread is waiting for.
	// The functions below then fail.
	std::stop_callback cancelRequest(stopToken, [&request] { request.reset(nullptr); });

	std::wstring headerText =
		L"Content-Type: application/json; charset=utf-8\r\nAccept: application/json\r\n";

	for (const auto &[name, value] : headers)
	{
		headerText += name;
		headerText += L": ";
		headerText += value;
		headerText += L"\r\n";
	}

	if (!WinHttpAddRequestHeaders(request.get(), headerText.c_str(),
			static_cast<DWORD>(headerText.size()),
			WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE))
	{
		response.error = FormatError(L"WinHttpAddRequestHeaders", GetLastError());
		return response;
	}

	DWORD bodySize = static_cast<DWORD>(jsonBody.size());

	if (!WinHttpSendRequest(request.get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0,
			const_cast<char *>(jsonBody.data()), bodySize, bodySize, 0))
	{
		response.error = FormatError(L"WinHttpSendRequest", GetLastError());
		return response;
	}

	if (!WinHttpReceiveResponse(request.get(), nullptr))
	{
		response.error = FormatError(L"WinHttpReceiveResponse", GetLastError());
		return response;
	}

	DWORD statusCode = 0;
	DWORD statusCodeSize = sizeof(statusCode);

	if (!WinHttpQueryHeaders(request.get(),
			WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
			&statusCode, &statusCodeSize, WINHTTP_NO_HEADER_INDEX))
	{
		response.error = FormatError(L"WinHttpQueryHeaders", GetLastError());
		return response;
	}

	response.statusCode = statusCode;

	char buffer[8192];
	DWORD bytesRead = 0;

	do
	{
		if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &bytesRead))
		{
			response.error = FormatError(L"WinHttpReadData", GetLastError());
			return response;
		}

		if (bytesRead == 0)
		{
			break;
		}

		if (response.body.size() + bytesRead > MAX_RESPONSE_SIZE)
		{
			response.error = "Response size limit exceeded.";
			return response;
		}

		response.body.append(buffer, bytesRead);
	} while (bytesRead > 0);

	return response;
}

}

HttpResponse PostJson(const std::wstring &url, const std::string &jsonBody,
	const std::vector<std::pair<std::wstring, std::wstring>> &headers, std::stop_token stopToken)
{
	HttpResponse response;

	if (!stopToken.stop_requested())
	{
		response = SendJson(url, jsonBody, headers, stopToken);
	}

	if (stopToken.stop_requested())
	{
		response = {};
		response.error = "The request was cancelled.";
	}

	return response;
}
