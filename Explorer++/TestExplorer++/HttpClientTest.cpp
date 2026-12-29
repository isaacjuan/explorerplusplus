// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "../Helper/HttpClient.h"
#include <gtest/gtest.h>
#include <chrono>
#include <format>
#include <thread>

#pragma comment(lib, "ws2_32.lib")

using namespace std::chrono_literals;

// A server on this machine that accepts connections, but never answers.
class HttpClientTest : public testing::Test
{
protected:
	void SetUp() override
	{
		WSADATA data;
		ASSERT_EQ(WSAStartup(MAKEWORD(2, 2), &data), 0);

		m_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		ASSERT_NE(m_socket, INVALID_SOCKET);

		sockaddr_in address = {};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		ASSERT_EQ(bind(m_socket, reinterpret_cast<sockaddr *>(&address), sizeof(address)), 0);
		ASSERT_EQ(listen(m_socket, 1), 0);

		int size = sizeof(address);
		ASSERT_EQ(getsockname(m_socket, reinterpret_cast<sockaddr *>(&address), &size), 0);
		m_url = std::format(L"http://127.0.0.1:{}/v1", ntohs(address.sin_port));
	}

	void TearDown() override
	{
		closesocket(m_socket);
		WSACleanup();
	}

	SOCKET m_socket = INVALID_SOCKET;
	std::wstring m_url;
};

TEST_F(HttpClientTest, CancelWhileWaiting)
{
	std::stop_source stopSource;
	std::jthread canceller(
		[&stopSource]
		{
			std::this_thread::sleep_for(500ms);
			stopSource.request_stop();
		});

	auto start = std::chrono::steady_clock::now();
	auto response = PostJson(m_url, "{}", {}, stopSource.get_token());
	auto duration = std::chrono::steady_clock::now() - start;

	EXPECT_EQ(response.error, "The request was cancelled.");
	EXPECT_GE(duration, 400ms);
	EXPECT_LT(duration, 10s);
}

TEST_F(HttpClientTest, CancelledBeforeStart)
{
	std::stop_source stopSource;
	stopSource.request_stop();
	EXPECT_EQ(PostJson(m_url, "{}", {}, stopSource.get_token()).error,
		"The request was cancelled.");
}
