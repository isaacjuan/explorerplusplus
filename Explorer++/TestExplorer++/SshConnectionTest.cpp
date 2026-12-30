// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "pch.h"
#include "Ssh/SshConnection.h"
#include "ScopedTestDir.h"
#include <gtest/gtest.h>
#include <fstream>
#include "Ssh/RemoteOperations.h"
#include <wil/resource.h>
#include <cstdlib>
#include <algorithm>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>

using namespace Ssh;
using namespace std::chrono_literals;

namespace
{

// A server on this computer that sends the given text and nothing else.
class FakeServer
{
public:
	explicit FakeServer(const std::string &greeting)
	{
		WSADATA data;
		WSAStartup(MAKEWORD(2, 2), &data);

		m_listener.reset(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
		sockaddr_in address = {};
		address.sin_family = AF_INET;
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		bind(m_listener.get(), reinterpret_cast<sockaddr *>(&address), sizeof(address));
		listen(m_listener.get(), 1);

		int length = sizeof(address);
		getsockname(m_listener.get(), reinterpret_cast<sockaddr *>(&address), &length);
		m_port = ntohs(address.sin_port);

		m_thread = std::jthread(
			[this, greeting]
			{
				m_client.reset(accept(m_listener.get(), nullptr, nullptr));

				if (m_client && !greeting.empty())
				{
					send(m_client.get(), greeting.data(), static_cast<int>(greeting.size()), 0);
					shutdown(m_client.get(), 1); // SD_SEND
				}
			});
	}

	~FakeServer()
	{
		// This ends a pending accept().
		m_listener.reset();
		m_thread.join();
		m_client.reset();
		WSACleanup();
	}

	uint16_t GetPort() const
	{
		return m_port;
	}

private:
	wil::unique_socket m_listener;
	wil::unique_socket m_client;
	uint16_t m_port = 0;
	std::jthread m_thread;
};

ConnectRequest MakeRequest(uint16_t port, std::chrono::milliseconds timeout = 10s)
{
	ConnectRequest request;
	request.user = "nobody";
	request.host = "127.0.0.1";
	request.port = port;
	request.password = Secret("not a real password");
	request.timeout = timeout;
	return request;
}

}

class SshConnectionTest : public testing::Test
{
protected:
	SshConnectionTest() :
		m_store(m_testDir.GetPath() / L"known_hosts", m_testDir.GetPath() / L"openssh")
	{
	}

	ConnectFailure Fail(const ConnectRequest &request, std::stop_token stopToken = {})
	{
		auto result = Connection::Open(request, m_store, stopToken);
		auto *failure = std::get_if<ConnectFailure>(&result);
		EXPECT_NE(failure, nullptr);
		return failure ? *failure : ConnectFailure{ ConnectError::Cancelled };
	}

	ScopedTestDir m_testDir;
	HostKeyStore m_store;
};

TEST_F(SshConnectionTest, NotAnSshServer)
{
	FakeServer server("HTTP/1.1 400 Bad Request\r\n\r\n");

	EXPECT_EQ(Fail(MakeRequest(server.GetPort())).error, ConnectError::HandshakeFailed);
}

TEST_F(SshConnectionTest, Timeout)
{
	FakeServer server("");

	EXPECT_EQ(Fail(MakeRequest(server.GetPort(), 300ms)).error, ConnectError::Timeout);
}

TEST_F(SshConnectionTest, Cancel)
{
	FakeServer server("");
	std::stop_source stopSource;
	std::jthread canceller(
		[&stopSource]
		{
			std::this_thread::sleep_for(200ms);
			stopSource.request_stop();
		});

	EXPECT_EQ(Fail(MakeRequest(server.GetPort()), stopSource.get_token()).error,
		ConnectError::Cancelled);
}

TEST_F(SshConnectionTest, HostNotFound)
{
	auto request = MakeRequest(22);
	request.host = "server.invalid";

	EXPECT_EQ(Fail(request).error, ConnectError::HostNotFound);
}

namespace
{

// Collects the output of a shell, which arrives on another thread.
class ShellOutput
{
public:
	void Add(std::string_view data)
	{
		std::scoped_lock lock(m_mutex);
		m_text += data;
		m_changed.notify_all();
	}

	bool WaitFor(const std::string &text)
	{
		std::unique_lock lock(m_mutex);
		return m_changed.wait_for(lock, 10s,
			[&] { return m_text.find(text) != std::string::npos; });
	}

private:
	std::mutex m_mutex;
	std::condition_variable m_changed;
	std::string m_text;
};

}

// Needs a server on 127.0.0.1 that accepts the user "tester" with the given password, and whose shell
// answers "size" with the size of the terminal, repeats other lines, and ends at "exit".
TEST_F(SshConnectionTest, Shell)
{
	size_t length = 0;
	char port[16] = {};
	char password[128] = {};

	if (getenv_s(&length, port, "EXPLORERPP_TEST_SHELL_PORT") != 0 || length == 0
		|| getenv_s(&length, password, "EXPLORERPP_TEST_SHELL_PASSWORD") != 0 || length == 0)
	{
		GTEST_SKIP() << "No test server.";
	}

	auto request = MakeRequest(static_cast<uint16_t>(std::atoi(port)));
	request.user = "tester";
	request.password = Secret(password);
	auto failure = Fail(request);
	ASSERT_EQ(failure.error, ConnectError::UnknownHostKey);
	ASSERT_TRUE(m_store.Add(request.host, request.port, failure.serverKey->key));

	auto connect = [&]
	{
		auto result = Connection::Open(request, m_store, {});
		auto *connection = std::get_if<std::unique_ptr<Connection>>(&result);
		return connection ? std::move(*connection) : nullptr;
	};

	// Output, input, a change of size and the end of the shell.
	{
		auto connection = connect();
		ASSERT_NE(connection, nullptr);
		ShellInput input;
		input.Resize(100, 40);
		ShellOutput output;
		ShellEnd end = ShellEnd::NotStarted;
		std::jthread shell(
			[&] { end = connection->RunShell(input, [&](auto data) { output.Add(data); }); });

		EXPECT_TRUE(output.WaitFor("ready$ "));
		input.Write("size\r");
		EXPECT_TRUE(output.WaitFor("100x40"));
		input.Resize(132, 50);
		input.Write("size\r");
		EXPECT_TRUE(output.WaitFor("132x50"));

		// More than fits in the window of the channel at once.
		input.Write(std::string(3 * 1024 * 1024, 'a') + "\r");
		input.Write("last line\r");
		EXPECT_TRUE(output.WaitFor("you typed: last line"));

		// A lot of output, which arrives completely.
		input.Write("flood\r");
		EXPECT_TRUE(output.WaitFor("flood done"));

		input.Write("exit\r");
		shell.join();
		EXPECT_EQ(end, ShellEnd::Closed);
	}

	// Stopping a shell that's waiting.
	{
		auto connection = connect();
		ASSERT_NE(connection, nullptr);
		ShellInput input;
		ShellOutput output;
		ShellEnd end = ShellEnd::NotStarted;
		std::jthread shell(
			[&] { end = connection->RunShell(input, [&](auto data) { output.Add(data); }); });

		EXPECT_TRUE(output.WaitFor("ready$ "));
		auto start = std::chrono::steady_clock::now();
		input.Stop();
		shell.join();
		EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
		EXPECT_EQ(end, ShellEnd::Closed);
	}
}

// Needs the same server as above, with the files "docs/notes.txt" (containing "hello\n") and
// "big.bin" (8 MB, every byte "b") in the home directory.
TEST_F(SshConnectionTest, Files)
{
	size_t length = 0;
	char port[16] = {};
	char password[128] = {};

	if (getenv_s(&length, port, "EXPLORERPP_TEST_SHELL_PORT") != 0 || length == 0
		|| getenv_s(&length, password, "EXPLORERPP_TEST_SHELL_PASSWORD") != 0 || length == 0)
	{
		GTEST_SKIP() << "No test server.";
	}

	auto request = MakeRequest(static_cast<uint16_t>(std::atoi(port)));
	request.user = "tester";
	request.password = Secret(password);
	auto failure = Fail(request);
	ASSERT_TRUE(failure.serverKey.has_value());
	ASSERT_TRUE(m_store.Add(request.host, request.port, failure.serverKey->key));
	auto result = Connection::Open(request, m_store, {});
	ASSERT_TRUE(std::holds_alternative<std::unique_ptr<Connection>>(result));
	auto connection = std::move(std::get<std::unique_ptr<Connection>>(result));

	ShellInput input;
	ShellOutput output;
	std::jthread shell(
		[&] { connection->RunShell(input, [&](auto data) { output.Add(data); }); });
	EXPECT_TRUE(output.WaitFor("ready$ "));

	// Runs a task on the thread of the connection and waits for it.
	auto run = [&input](std::function<void(RemoteFiles &)> task)
	{
		std::promise<bool> done;
		auto future = done.get_future();
		input.Post(
			[&](RemoteFiles *files)
			{
				if (files)
				{
					task(*files);
				}

				done.set_value(files != nullptr);
			});
		return future.wait_for(30s) == std::future_status::ready && future.get();
	};

	EXPECT_TRUE(run(
		[](RemoteFiles &files)
		{
			auto home = files.List("");
			ASSERT_TRUE(std::holds_alternative<RemoteListing>(home));
			const auto &listing = std::get<RemoteListing>(home);
			EXPECT_EQ(listing.path, "/");
			ASSERT_EQ(listing.files.size(), 2u);

			for (const auto &file : listing.files)
			{
				EXPECT_EQ(file.isDirectory, file.name == "docs") << file.name;
				EXPECT_GT(file.modified, 0);
			}

			auto docs = files.List("/docs");
			ASSERT_TRUE(std::holds_alternative<RemoteListing>(docs));
			ASSERT_EQ(std::get<RemoteListing>(docs).files.size(), 1u);
			EXPECT_EQ(std::get<RemoteListing>(docs).files[0].name, "notes.txt");
			EXPECT_EQ(std::get<RemoteListing>(docs).files[0].size, 6u);

			auto missing = files.List("/nothing");
			ASSERT_TRUE(std::holds_alternative<FileError>(missing));
			EXPECT_EQ(std::get<FileError>(missing), FileError::NotFound);

			std::string content;
			EXPECT_EQ(files.Download("/docs/notes.txt",
						  [&](const char *data, size_t size)
						  {
							  content.append(data, size);
							  return true;
						  }),
				std::nullopt);
			EXPECT_EQ(content, "hello\n");
			EXPECT_EQ(files.Download("/nothing", [](const char *, size_t) { return true; }),
				FileError::NotFound);
		}));

	// The shell keeps working during a download.
	input.Write("flood\r");
	EXPECT_TRUE(run(
		[&](RemoteFiles &files)
		{
			size_t total = 0;
			bool allCorrect = true;
			EXPECT_EQ(files.Download("/big.bin",
						  [&](const char *data, size_t size)
						  {
							  total += size;
							  allCorrect = allCorrect
								  && std::all_of(data, data + size, [](char c) { return c == 'b'; });
							  return true;
						  }),
				std::nullopt);
			EXPECT_EQ(total, 8u * 1024 * 1024);
			EXPECT_TRUE(allCorrect);
			EXPECT_EQ(files.Download("/big.bin", [](const char *, size_t) { return false; }),
				FileError::Cancelled);
		}));
	EXPECT_TRUE(output.WaitFor("flood done"));

	input.Write("exit\r");
	shell.join();

	// The connection has ended.
	EXPECT_FALSE(run([](RemoteFiles &) {}));
}

// Needs the same server as above. It works in a folder "work", which mustn't exist yet.
TEST_F(SshConnectionTest, FileOperations)
{
	size_t length = 0;
	char port[16] = {};
	char password[128] = {};

	if (getenv_s(&length, port, "EXPLORERPP_TEST_SHELL_PORT") != 0 || length == 0
		|| getenv_s(&length, password, "EXPLORERPP_TEST_SHELL_PASSWORD") != 0 || length == 0)
	{
		GTEST_SKIP() << "No test server.";
	}

	auto request = MakeRequest(static_cast<uint16_t>(std::atoi(port)));
	request.user = "tester";
	request.password = Secret(password);
	auto failure = Fail(request);
	ASSERT_TRUE(failure.serverKey.has_value());
	ASSERT_TRUE(m_store.Add(request.host, request.port, failure.serverKey->key));
	auto result = Connection::Open(request, m_store, {});
	ASSERT_TRUE(std::holds_alternative<std::unique_ptr<Connection>>(result));
	auto connection = std::move(std::get<std::unique_ptr<Connection>>(result));

	ScopedTestDir directory;
	auto source = directory.GetPath() / L"work";
	auto target = directory.GetPath() / L"down";
	std::filesystem::create_directories(source / L"inner it's \u00e9");
	std::filesystem::create_directories(target);
	const std::string large(3 * 1024 * 1024, 'q');
	std::ofstream(source / L"inner it's \u00e9" / L"large", std::ios::binary) << large;
	std::ofstream(source / L"empty", std::ios::binary);

	ShellInput input;
	ShellOutput output;
	std::jthread shell(
		[&] { connection->RunShell(input, [&](auto data) { output.Add(data); }); });
	EXPECT_TRUE(output.WaitFor("ready$ "));

	std::promise<void> done;
	input.Post(
		[&](RemoteFiles *files)
		{
			auto doneOnReturn = wil::scope_exit([&done] { done.set_value(); });
			ASSERT_NE(files, nullptr);
			EXPECT_FALSE(HasRemoteConflicts(*files, { source }, "/"));
			auto upload = UploadItems(*files, { source }, "/", false, {});
			EXPECT_EQ(upload.done, 2u);
			EXPECT_EQ(upload.failed, 0u);
			EXPECT_TRUE(HasRemoteConflicts(*files, { source }, "/"));
			EXPECT_EQ(UploadItems(*files, { source }, "/", false, {}).skipped, 2u);
			EXPECT_EQ(UploadItems(*files, { source }, "/", true, {}).done, 2u);

			// An upload that doesn't finish leaves the file as it was, and nothing else behind.
			auto count = std::get<RemoteListing>(files->List("/work")).files.size();
			int reads = 0;
			auto cancelAfterFirstBlock = [&reads](char *buffer, size_t) -> std::optional<size_t>
			{
				if (reads++ > 0)
				{
					return std::nullopt;
				}

				buffer[0] = 'x';
				return 1;
			};
			EXPECT_EQ(files->Upload("/work/empty", cancelAfterFirstBlock, true),
				FileError::Cancelled);
			auto kept = files->GetInfo("/work/empty");
			ASSERT_TRUE(std::holds_alternative<RemoteFile>(kept));
			EXPECT_EQ(std::get<RemoteFile>(kept).size, 0u);
			reads = 0;
			EXPECT_EQ(files->Upload("/work/never", cancelAfterFirstBlock, false),
				FileError::Cancelled);
			EXPECT_TRUE(std::holds_alternative<FileError>(files->GetInfo("/work/never")));
			EXPECT_EQ(std::get<RemoteListing>(files->List("/work")).files.size(), count);

			EXPECT_EQ(files->MakeFolder("/work/new"), std::nullopt);
			EXPECT_TRUE(files->MakeFolder("/work/new").has_value());
			EXPECT_EQ(files->Rename("/work/new", "/work/renamed"), std::nullopt);
			EXPECT_EQ(files->Rename("/work/empty", "/work/renamed"), FileError::AlreadyExists);

			auto info = files->GetInfo("/work");
			ASSERT_TRUE(std::holds_alternative<RemoteFile>(info));
			auto items = std::vector{ std::get<RemoteFile>(info) };
			auto download = DownloadItems(*files, "/", items, target, false, {});
			EXPECT_EQ(download.done, 2u);
			EXPECT_EQ(download.failed, 0u);

			auto deleted = DeleteItems(*files, "/", items, {});
			EXPECT_EQ(deleted.done, 5u);
			EXPECT_EQ(deleted.failed, 0u);
			EXPECT_TRUE(std::holds_alternative<FileError>(files->GetInfo("/work")));
		});
	EXPECT_EQ(done.get_future().wait_for(60s), std::future_status::ready);

	std::ifstream downloaded(target / L"work" / L"inner it's \u00e9" / L"large", std::ios::binary);
	EXPECT_EQ(std::string(std::istreambuf_iterator<char>(downloaded), {}), large);

	input.Stop();
}

// Uses a real SSH server, which has to be started separately and listen on 127.0.0.1. Nothing can be
// signed in to with the password that's used.
TEST_F(SshConnectionTest, RealServer)
{
	size_t length = 0;
	char port[16] = {};

	if (getenv_s(&length, port, "EXPLORERPP_TEST_SSH_PORT") != 0 || length == 0)
	{
		GTEST_SKIP() << "No test server.";
	}

	auto request = MakeRequest(static_cast<uint16_t>(std::atoi(port)));

	// The key is unknown, so no login is attempted.
	auto failure = Fail(request);
	ASSERT_EQ(failure.error, ConnectError::UnknownHostKey);
	ASSERT_TRUE(failure.serverKey.has_value());
	printf("%s %s\n", failure.serverKey->key.type.c_str(),
		failure.serverKey->fingerprint.c_str());

	// Once the key is confirmed, the login is attempted and refused.
	ASSERT_TRUE(m_store.Add(request.host, request.port, failure.serverKey->key));
	auto error = Fail(request).error;
	EXPECT_TRUE(error == ConnectError::LoginFailed || error == ConnectError::NoSupportedLogin)
		<< static_cast<int>(error);

	// Another key for the same server is refused.
	HostKeyStore changedStore(m_testDir.GetPath() / L"changed", m_testDir.GetPath() / L"openssh");
	ASSERT_TRUE(changedStore.Add(request.host, request.port,
		{ failure.serverKey->key.type, "AAAAAnotherKey" }));
	auto result = Connection::Open(request, changedStore, {});
	ASSERT_TRUE(std::holds_alternative<ConnectFailure>(result));
	EXPECT_EQ(std::get<ConnectFailure>(result).error, ConnectError::ChangedHostKey);
}
