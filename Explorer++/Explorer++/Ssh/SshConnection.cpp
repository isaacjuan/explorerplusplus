// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "SshConnection.h"
#include <libssh2.h>
#include <wil/resource.h>
#include <ws2tcpip.h>
#include <algorithm>
#include <mutex>
#include <string_view>
#include <vector>

#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")
#pragma comment(lib, "bcrypt.lib")

namespace Ssh
{

Secret::Secret(std::string value) : m_value(std::move(value))
{
	SecureZeroMemory(value.data(), value.capacity());
}

Secret::~Secret()
{
	Clear();
}

Secret::Secret(Secret &&other) noexcept : m_value(other.m_value)
{
	other.Clear();
}

Secret &Secret::operator=(Secret &&other) noexcept
{
	if (this != &other)
	{
		Clear();
		m_value = other.m_value;
		other.Clear();
	}

	return *this;
}

const std::string &Secret::Get() const
{
	return m_value;
}

void Secret::Clear()
{
	SecureZeroMemory(m_value.data(), m_value.capacity());
	m_value.clear();
}

ShellInput::ShellInput()
{
	m_event.create();
}

void ShellInput::Write(std::string_view data)
{
	std::scoped_lock lock(m_mutex);
	m_content.data += data;
	m_event.SetEvent();
}

void ShellInput::Resize(int columns, int rows)
{
	std::scoped_lock lock(m_mutex);
	m_content.size = { columns, rows };
	m_event.SetEvent();
}

void ShellInput::Stop()
{
	m_stopSource.request_stop();
	m_event.SetEvent();
}

ShellInput::Content ShellInput::Take()
{
	std::scoped_lock lock(m_mutex);
	return std::exchange(m_content, {});
}

std::stop_token ShellInput::GetStopToken() const
{
	return m_stopSource.get_token();
}

HANDLE ShellInput::GetEvent() const
{
	return m_event.get();
}

namespace
{

// Only algorithms without known weaknesses are offered. SHA-1, CBC, RC4, 3DES, MD5 and DSA are left
// out. libssh2 adds the extension that prevents packets from being removed during the key exchange.
constexpr char KEY_EXCHANGE_ALGORITHMS[] =
	"curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256,ecdh-sha2-nistp384,"
	"ecdh-sha2-nistp521,diffie-hellman-group-exchange-sha256,diffie-hellman-group16-sha512,"
	"diffie-hellman-group18-sha512,diffie-hellman-group14-sha256";
constexpr char CIPHERS[] =
	"aes256-gcm@openssh.com,aes128-gcm@openssh.com,aes256-ctr,aes192-ctr,aes128-ctr";
constexpr char MACS[] =
	"hmac-sha2-256-etm@openssh.com,hmac-sha2-512-etm@openssh.com,hmac-sha2-256,hmac-sha2-512";
const std::vector<std::string> HOST_KEY_ALGORITHMS = { "ssh-ed25519", "ecdsa-sha2-nistp256",
	"ecdsa-sha2-nistp384", "ecdsa-sha2-nistp521", "rsa-sha2-512", "rsa-sha2-256" };

constexpr std::chrono::milliseconds WAIT_STEP(50);

// Starts with the types of the keys that are already known for the server, as the server only shows
// one of its keys.
std::string BuildHostKeyPreference(const std::vector<std::string> &knownTypes)
{
	std::vector<std::string> algorithms;

	for (const auto &type : knownTypes)
	{
		// An RSA key is listed as "ssh-rsa", but that algorithm uses SHA-1.
		if (type == "ssh-rsa")
		{
			algorithms.insert(algorithms.end(), { "rsa-sha2-512", "rsa-sha2-256" });
		}
		else if (std::ranges::find(HOST_KEY_ALGORITHMS, type) != HOST_KEY_ALGORITHMS.end())
		{
			algorithms.push_back(type);
		}
	}

	for (const auto &algorithm : HOST_KEY_ALGORITHMS)
	{
		if (std::ranges::find(algorithms, algorithm) == algorithms.end())
		{
			algorithms.push_back(algorithm);
		}
	}

	std::string preference;

	for (const auto &algorithm : algorithms)
	{
		preference += preference.empty() ? algorithm : "," + algorithm;
	}

	return preference;
}

// The key starts with its type, which is preceded by its length.
std::optional<std::string> GetKeyType(std::string_view key)
{
	if (key.size() < 4)
	{
		return std::nullopt;
	}

	uint32_t length = 0;

	for (int i = 0; i < 4; i++)
	{
		length = (length << 8) | static_cast<uint8_t>(key[i]);
	}

	if (length == 0 || length > 64 || length > key.size() - 4)
	{
		return std::nullopt;
	}

	return std::string(key.substr(4, length));
}

bool ContainsItem(std::string_view list, std::string_view item)
{
	while (!list.empty())
	{
		auto separator = list.find(',');

		if (list.substr(0, separator) == item)
		{
			return true;
		}

		list.remove_prefix(separator == std::string_view::npos ? list.size() : separator + 1);
	}

	return false;
}

// Used to answer the questions of "keyboard-interactive" logins.
struct PromptContext
{
	const std::string *password = nullptr;
	bool answered = false;
};

LIBSSH2_USERAUTH_KBDINT_RESPONSE_FUNC(AnswerPrompt)
{
	UNREFERENCED_PARAMETER(name);
	UNREFERENCED_PARAMETER(name_len);
	UNREFERENCED_PARAMETER(instruction);
	UNREFERENCED_PARAMETER(instruction_len);

	auto *context = static_cast<PromptContext *>(*abstract);

	// Only a single question with a hidden answer is taken to be the question for the password. The
	// password is given once, so that a wrong one isn't tried repeatedly.
	if (num_prompts != 1 || prompts[0].echo || context->answered)
	{
		return;
	}

	context->answered = true;

	// libssh2 frees the text.
	responses[0].text = _strdup(context->password->c_str());
	responses[0].length =
		responses[0].text ? static_cast<unsigned int>(context->password->size()) : 0;
}

}

class Connection::Impl
{
public:
	Impl(std::chrono::milliseconds timeout, std::stop_token stopToken) :
		m_deadline(std::chrono::steady_clock::now() + timeout),
		m_stopToken(stopToken)
	{
		WSADATA data;
		m_winsockStarted = WSAStartup(MAKEWORD(2, 2), &data) == 0;
	}

	~Impl()
	{
		if (m_session)
		{
			// Telling the server must not take long.
			m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
			m_stopToken = {};

			if (m_handshakeDone)
			{
				Run([this] { return libssh2_session_disconnect(m_session, "Closing"); });
			}

			Run([this] { return libssh2_session_free(m_session); });
		}

		m_socket.reset();

		if (m_winsockStarted)
		{
			WSACleanup();
		}
	}

	std::optional<ConnectFailure> Open(const ConnectRequest &request,
		const HostKeyStore &hostKeyStore)
	{
		if (auto error = ConnectSocket(request.host, request.port))
		{
			return ConnectFailure{ *error };
		}

		if (auto error = Handshake(hostKeyStore.GetKnownKeyTypes(request.host, request.port)))
		{
			return ConnectFailure{ *error };
		}

		if (auto failure = CheckHostKey(request, hostKeyStore))
		{
			return failure;
		}

		if (auto error = SignIn(request))
		{
			return ConnectFailure{ *error };
		}

		return std::nullopt;
	}

	ShellEnd RunShell(ShellInput &input, const std::function<void(std::string_view data)> &onOutput)
	{
		// The same limit as for signing in applies to starting the shell.
		m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		m_stopToken = input.GetStopToken();

		LIBSSH2_CHANNEL *channel = nullptr;

		while (!(channel = libssh2_channel_open_session(m_session))
			&& libssh2_session_last_errno(m_session) == LIBSSH2_ERROR_EAGAIN)
		{
			if (!Wait())
			{
				break;
			}
		}

		if (!channel)
		{
			return ShellEnd::NotStarted;
		}

		auto freeChannel = wil::scope_exit(
			[this, channel]
			{
				// Closing must not take long, even if the server doesn't answer.
				m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
				m_stopToken = {};
				Run([channel] { return libssh2_channel_free(channel); });
			});

		auto size = input.Take().size.value_or(ShellInput::Size());
		constexpr std::string_view terminalType = "xterm-256color";

		if (Run(
				[&]
				{
					return libssh2_channel_request_pty_ex(channel, terminalType.data(),
						static_cast<unsigned int>(terminalType.size()), nullptr, 0, size.columns,
						size.rows, 0, 0);
				})
				!= 0
			|| Run(
				   [&]
				   {
					   return libssh2_channel_handle_extended_data2(channel,
						   LIBSSH2_CHANNEL_EXTENDED_DATA_MERGE);
				   })
				!= 0
			|| Run([&] { return libssh2_channel_shell(channel); }) != 0)
		{
			return ShellEnd::NotStarted;
		}

		m_deadline = (std::chrono::steady_clock::time_point::max)();
		return PumpShell(channel, input, onOutput);
	}

private:
	// Like Run, but only waits while a packet has been sent partially. libssh2 requires the same call
	// to be made again in that case.
	template <class Function>
	auto Complete(Function function) const
	{
		auto result = function();

		while (result == LIBSSH2_ERROR_EAGAIN
			&& (libssh2_session_block_directions(m_session) & LIBSSH2_SESSION_BLOCK_OUTBOUND)
			&& Wait())
		{
			result = function();
		}

		return result;
	}

	ShellEnd PumpShell(LIBSSH2_CHANNEL *channel, ShellInput &input,
		const std::function<void(std::string_view data)> &onOutput)
	{
		// A connection that's idle is kept open, and it's noticed when it has been lost.
		libssh2_keepalive_config(m_session, 1, 30);

		wil::unique_event_failfast socketEvent;
		socketEvent.create(wil::EventOptions::ManualReset);

		if (WSAEventSelect(m_socket.get(), socketEvent.get(), FD_READ | FD_WRITE | FD_CLOSE) != 0)
		{
			return ShellEnd::ConnectionLost;
		}

		std::string pendingData;
		std::optional<ShellInput::Size> pendingSize;
		std::vector<char> buffer(16 * 1024);

		while (!m_stopToken.stop_requested())
		{
			bool progressed = false;
			auto content = input.Take();
			pendingData += content.data;

			if (content.size)
			{
				pendingSize = content.size;
			}

			if (pendingSize)
			{
				int result = Complete(
					[&]
					{
						return libssh2_channel_request_pty_size_ex(channel, pendingSize->columns,
							pendingSize->rows, 0, 0);
					});

				if (result != LIBSSH2_ERROR_EAGAIN)
				{
					pendingSize.reset();
				}
			}

			if (!pendingData.empty())
			{
				// Nothing is written while the window of the server is full, so that its output is
				// still read.
				ssize_t written = Complete(
					[&]
					{
						return libssh2_channel_write(channel, pendingData.data(),
							(std::min)(pendingData.size(), buffer.size()));
					});

				if (written > 0)
				{
					pendingData.erase(0, written);
					progressed = true;
				}
				else if (written < 0 && written != LIBSSH2_ERROR_EAGAIN)
				{
					return ShellEnd::ConnectionLost;
				}
			}

			// Input is still handled while the server writes a lot of text.
			for (int i = 0; i < 16; i++)
			{
				ssize_t read = Complete(
					[&] { return libssh2_channel_read(channel, buffer.data(), buffer.size()); });

				if (read > 0)
				{
					onOutput({ buffer.data(), static_cast<size_t>(read) });
					progressed = true;
					continue;
				}

				if (read < 0 && read != LIBSSH2_ERROR_EAGAIN)
				{
					return ShellEnd::ConnectionLost;
				}

				break;
			}

			if (libssh2_channel_eof(channel))
			{
				return ShellEnd::Closed;
			}

			if (progressed)
			{
				continue;
			}

			int secondsToKeepAlive = 0;

			if (int result = Complete(
					[&] { return libssh2_keepalive_send(m_session, &secondsToKeepAlive); });
				result != 0 && result != LIBSSH2_ERROR_EAGAIN)
			{
				return ShellEnd::ConnectionLost;
			}

			HANDLE events[] = { socketEvent.get(), input.GetEvent() };
			WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE,
				(std::max)(secondsToKeepAlive, 1) * 1000);

			// Reset before reading, so that data that arrives from now on signals it again.
			socketEvent.ResetEvent();
		}

		return ShellEnd::Closed;
	}

	std::optional<ConnectError> ConnectSocket(const std::string &host, uint16_t port)
	{
		if (!m_winsockStarted)
		{
			return ConnectError::CannotConnect;
		}

		addrinfo hints = {};
		hints.ai_socktype = SOCK_STREAM;
		hints.ai_protocol = IPPROTO_TCP;
		addrinfo *result = nullptr;

		// A host name only contains ASCII characters (see Url).
		if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &result) != 0)
		{
			return ConnectError::HostNotFound;
		}

		auto freeResult = wil::scope_exit([result] { freeaddrinfo(result); });

		for (auto *address = result; address; address = address->ai_next)
		{
			wil::unique_socket candidate(
				socket(address->ai_family, address->ai_socktype, address->ai_protocol));
			u_long nonBlocking = 1;

			if (!candidate || ioctlsocket(candidate.get(), FIONBIO, &nonBlocking) != 0)
			{
				continue;
			}

			if (connect(candidate.get(), address->ai_addr, static_cast<int>(address->ai_addrlen))
					!= 0
				&& WSAGetLastError() != WSAEWOULDBLOCK)
			{
				continue;
			}

			while (true)
			{
				if (auto error = CheckInterrupted())
				{
					return error;
				}

				fd_set writeable;
				FD_ZERO(&writeable);
				FD_SET(candidate.get(), &writeable);
				fd_set failed = writeable;
				timeval step = { 0, static_cast<long>(WAIT_STEP.count() * 1000) };
				int ready = select(0, nullptr, &writeable, &failed, &step);

				if (ready == SOCKET_ERROR || FD_ISSET(candidate.get(), &failed))
				{
					break;
				}

				if (FD_ISSET(candidate.get(), &writeable))
				{
					m_socket = std::move(candidate);
					return std::nullopt;
				}
			}
		}

		return ConnectError::CannotConnect;
	}

	std::optional<ConnectError> Handshake(const std::vector<std::string> &knownKeyTypes)
	{
		static std::once_flag initialized;
		static int initializeResult = 0;
		std::call_once(initialized, [] { initializeResult = libssh2_init(0); });

		if (initializeResult != 0)
		{
			return ConnectError::HandshakeFailed;
		}

		m_session = libssh2_session_init_ex(nullptr, nullptr, nullptr, &m_promptContext);

		if (!m_session)
		{
			return ConnectError::HandshakeFailed;
		}

		libssh2_session_set_blocking(m_session, 0);

		auto setPreference = [this](int method, const char *preference)
		{ return libssh2_session_method_pref(m_session, method, preference) == 0; };
		auto hostKeys = BuildHostKeyPreference(knownKeyTypes);

		if (!setPreference(LIBSSH2_METHOD_KEX, KEY_EXCHANGE_ALGORITHMS)
			|| !setPreference(LIBSSH2_METHOD_HOSTKEY, hostKeys.c_str())
			|| !setPreference(LIBSSH2_METHOD_CRYPT_CS, CIPHERS)
			|| !setPreference(LIBSSH2_METHOD_CRYPT_SC, CIPHERS)
			|| !setPreference(LIBSSH2_METHOD_MAC_CS, MACS)
			|| !setPreference(LIBSSH2_METHOD_MAC_SC, MACS))
		{
			return ConnectError::HandshakeFailed;
		}

		int result =
			Run([this] { return libssh2_session_handshake(m_session, m_socket.get()); });

		if (result != 0)
		{
			return CheckInterrupted().value_or(ConnectError::HandshakeFailed);
		}

		m_handshakeDone = true;
		return std::nullopt;
	}

	std::optional<ConnectFailure> CheckHostKey(const ConnectRequest &request,
		const HostKeyStore &hostKeyStore) const
	{
		size_t length = 0;
		int type = 0;
		const char *key = libssh2_session_hostkey(m_session, &length, &type);
		const char *hash = libssh2_hostkey_hash(m_session, LIBSSH2_HOSTKEY_HASH_SHA256);
		auto keyType = key ? GetKeyType({ key, length }) : std::nullopt;

		if (!keyType || !hash)
		{
			return ConnectFailure{ ConnectError::HandshakeFailed };
		}

		ServerKey serverKey;
		serverKey.key.type = *keyType;
		serverKey.key.data = EncodeBase64(key, length);
		serverKey.fingerprint = "SHA256:" + EncodeBase64(hash, 32);
		serverKey.fingerprint.erase(serverKey.fingerprint.find_last_not_of('=') + 1);

		switch (hostKeyStore.Check(request.host, request.port, serverKey.key))
		{
		case HostKeyStatus::Trusted:
			return std::nullopt;

		case HostKeyStatus::Unknown:
			return ConnectFailure{ ConnectError::UnknownHostKey, serverKey };

		case HostKeyStatus::Changed:
			return ConnectFailure{ ConnectError::ChangedHostKey, serverKey };

		case HostKeyStatus::Revoked:
			return ConnectFailure{ ConnectError::RevokedHostKey, serverKey };

		case HostKeyStatus::Unavailable:
		default:
			return ConnectFailure{ ConnectError::KnownHostsUnavailable };
		}
	}

	std::optional<ConnectError> SignIn(const ConnectRequest &request)
	{
		const auto userLength = static_cast<unsigned int>(request.user.size());
		const char *methods = nullptr;

		while (!(methods = libssh2_userauth_list(m_session, request.user.c_str(), userLength))
			&& libssh2_session_last_errno(m_session) == LIBSSH2_ERROR_EAGAIN)
		{
			if (!Wait())
			{
				return CheckInterrupted().value_or(ConnectError::LoginFailed);
			}
		}

		if (!methods)
		{
			// The server may accept the user without any login.
			return libssh2_userauth_authenticated(m_session)
				? std::nullopt
				: std::optional(ConnectError::LoginFailed);
		}

		int result = 0;

		if (ContainsItem(methods, "password"))
		{
			const auto &password = request.password.Get();
			result = Run(
				[&]
				{
					return libssh2_userauth_password_ex(m_session, request.user.c_str(),
						userLength, password.c_str(), static_cast<unsigned int>(password.size()),
						nullptr);
				});
		}
		else if (ContainsItem(methods, "keyboard-interactive"))
		{
			m_promptContext.password = &request.password.Get();
			result = Run(
				[&]
				{
					return libssh2_userauth_keyboard_interactive_ex(m_session,
						request.user.c_str(), userLength, &AnswerPrompt);
				});
			m_promptContext.password = nullptr;
		}
		else
		{
			return ConnectError::NoSupportedLogin;
		}

		if (result != 0)
		{
			return CheckInterrupted().value_or(ConnectError::LoginFailed);
		}

		return std::nullopt;
	}

	std::optional<ConnectError> CheckInterrupted() const
	{
		if (m_stopToken.stop_requested())
		{
			return ConnectError::Cancelled;
		}

		if (std::chrono::steady_clock::now() >= m_deadline)
		{
			return ConnectError::Timeout;
		}

		return std::nullopt;
	}

	// Waits until the socket is ready for what libssh2 wants to do next.
	bool Wait() const
	{
		if (CheckInterrupted())
		{
			return false;
		}

		int directions = libssh2_session_block_directions(m_session);
		WSAPOLLFD descriptor = {};
		descriptor.fd = m_socket.get();

		if (directions & LIBSSH2_SESSION_BLOCK_INBOUND)
		{
			descriptor.events |= POLLRDNORM;
		}

		if (directions & LIBSSH2_SESSION_BLOCK_OUTBOUND)
		{
			descriptor.events |= POLLWRNORM;
		}

		if (descriptor.events == 0)
		{
			descriptor.events = POLLRDNORM;
		}

		return WSAPoll(&descriptor, 1, static_cast<INT>(WAIT_STEP.count())) != SOCKET_ERROR;
	}

	template <class Function>
	int Run(Function function) const
	{
		int result;

		while ((result = function()) == LIBSSH2_ERROR_EAGAIN)
		{
			if (!Wait())
			{
				break;
			}
		}

		return result;
	}

	std::chrono::steady_clock::time_point m_deadline;
	std::stop_token m_stopToken;
	bool m_winsockStarted = false;
	bool m_handshakeDone = false;
	wil::unique_socket m_socket;
	PromptContext m_promptContext;
	LIBSSH2_SESSION *m_session = nullptr;
};

std::variant<std::unique_ptr<Connection>, ConnectFailure> Connection::Open(
	const ConnectRequest &request, const HostKeyStore &hostKeyStore, std::stop_token stopToken)
{
	auto impl = std::make_unique<Impl>(request.timeout, stopToken);

	if (auto failure = impl->Open(request, hostKeyStore))
	{
		return *failure;
	}

	return std::unique_ptr<Connection>(new Connection(std::move(impl)));
}

Connection::Connection(std::unique_ptr<Impl> impl) : m_impl(std::move(impl))
{
}

Connection::~Connection() = default;

ShellEnd Connection::RunShell(ShellInput &input,
	const std::function<void(std::string_view data)> &onOutput)
{
	return m_impl->RunShell(input, onOutput);
}

}
