// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "HostKeyStore.h"
#include <boost/core/noncopyable.hpp>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <wil/resource.h>

namespace Ssh
{

// Text that's cleared from memory when it's no longer needed.
class Secret
{
public:
	Secret() = default;
	explicit Secret(std::string value);
	~Secret();

	Secret(const Secret &) = delete;
	Secret &operator=(const Secret &) = delete;
	Secret(Secret &&other) noexcept;
	Secret &operator=(Secret &&other) noexcept;

	const std::string &Get() const;

private:
	void Clear();

	std::string m_value;
};

// All text is UTF-8.
struct ConnectRequest
{
	std::string user;
	std::string host;
	uint16_t port = 22;
	Secret password;

	// Applies to the whole connection attempt.
	std::chrono::milliseconds timeout = std::chrono::seconds(20);
};

enum class ConnectError
{
	HostNotFound,
	CannotConnect,
	Timeout,
	Cancelled,

	// No SSH server, or one that only offers algorithms that aren't accepted.
	HandshakeFailed,

	// The key of the server has to be confirmed. Nothing has been sent to the server yet.
	UnknownHostKey,

	ChangedHostKey,
	RevokedHostKey,
	KnownHostsUnavailable,
	NoSupportedLogin,
	LoginFailed
};

struct ServerKey
{
	HostKey key;

	// "SHA256:...", as shown by OpenSSH.
	std::string fingerprint;
};

struct ConnectFailure
{
	ConnectError error;

	// Set if the error is about the key of the server.
	std::optional<ServerKey> serverKey;
};

// What the user sends to a shell. This can be used from any thread.
class ShellInput : private boost::noncopyable
{
public:
	struct Size
	{
		int columns = 80;
		int rows = 25;
	};

	struct Content
	{
		std::string data;
		std::optional<Size> size;
	};

	ShellInput();

	void Write(std::string_view data);
	void Resize(int columns, int rows);

	// Ends the shell.
	void Stop();

	// Returns what was added since the last call.
	Content Take();

	std::stop_token GetStopToken() const;

	// Signaled when there's something new.
	HANDLE GetEvent() const;

private:
	std::mutex m_mutex;
	Content m_content;
	std::stop_source m_stopSource;
	wil::unique_event_failfast m_event;
};

enum class ShellEnd
{
	// The server ended the shell, or the user did.
	Closed,

	NotStarted,
	ConnectionLost
};

// A connection to a server on which the user is signed in. This is the only class that uses libssh2.
// A connection must only be used by one thread at a time.
class Connection : private boost::noncopyable
{
public:
	// Blocks until the connection is established, so this mustn't be called on the UI thread. The
	// password is only sent if the key of the server is known.
	static std::variant<std::unique_ptr<Connection>, ConnectFailure> Open(
		const ConnectRequest &request, const HostKeyStore &hostKeyStore,
		std::stop_token stopToken);

	~Connection();

	// Runs a shell on the server until it ends or the input is stopped. The output is passed on from
	// the thread that calls this.
	ShellEnd RunShell(ShellInput &input,
		const std::function<void(std::string_view data)> &onOutput);

private:
	class Impl;

	explicit Connection(std::unique_ptr<Impl> impl);

	std::unique_ptr<Impl> m_impl;
};

}
