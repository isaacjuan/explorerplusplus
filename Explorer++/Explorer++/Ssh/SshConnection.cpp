// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "SshConnection.h"
#include <libssh2.h>
#include <libssh2_sftp.h>
#include <random>
#include <format>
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

void ShellInput::Post(FileTask task)
{
	{
		std::scoped_lock lock(m_mutex);

		if (!m_closed)
		{
			m_tasks.push_back(std::move(task));
			m_event.SetEvent();
			return;
		}
	}

	task(nullptr);
}

std::optional<FileTask> ShellInput::TakeTask()
{
	std::scoped_lock lock(m_mutex);

	if (m_tasks.empty())
	{
		return std::nullopt;
	}

	auto task = std::move(m_tasks.front());
	m_tasks.pop_front();
	return task;
}

void ShellInput::Close()
{
	std::deque<FileTask> tasks;

	{
		std::scoped_lock lock(m_mutex);
		m_closed = true;
		tasks.swap(m_tasks);
	}

	for (const auto &task : tasks)
	{
		task(nullptr);
	}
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

class Connection::Impl : public RemoteFiles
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

	std::variant<RemoteListing, FileError> List(const std::string &path) override
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		RemoteListing listing;
		std::vector<char> buffer(4096);
		const std::string requestedPath = path.empty() ? "." : path;
		int length = RunFiles(
			[&]
			{
				return libssh2_sftp_symlink_ex(m_sftp, requestedPath.c_str(),
					static_cast<unsigned int>(requestedPath.size()), buffer.data(),
					static_cast<unsigned int>(buffer.size()), LIBSSH2_SFTP_REALPATH);
			});

		if (length <= 0)
		{
			return GetFileError();
		}

		listing.path.assign(buffer.data(), length);
		auto *directory = OpenHandle(listing.path, LIBSSH2_SFTP_OPENDIR, 0);

		if (!directory)
		{
			return GetFileError();
		}

		auto closeDirectory = wil::scope_exit(
			[this, directory] { RunFiles([directory] { return libssh2_sftp_close(directory); }); });

		while (true)
		{
			LIBSSH2_SFTP_ATTRIBUTES attributes = {};
			int nameLength = RunFiles(
				[&]
				{
					return libssh2_sftp_readdir(directory, buffer.data(), buffer.size(),
						&attributes);
				});

			if (nameLength == 0)
			{
				return listing;
			}

			if (nameLength < 0)
			{
				return GetFileError();
			}

			std::string name(buffer.data(), nameLength);

			// A name with a slash would lead outside of the folder, e.g. when it's deleted.
			if (name == "." || name == ".." || name.find('/') != std::string::npos)
			{
				continue;
			}

			if (listing.files.size() == MAX_FILES)
			{
				listing.truncated = true;
				return listing;
			}

			listing.files.push_back(MakeFile(listing.path, std::move(name), attributes));
		}
	}

	std::optional<FileError> Download(const std::string &path, const DataCallback &onData) override
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		auto *file = OpenHandle(path, LIBSSH2_SFTP_OPENFILE, LIBSSH2_FXF_READ);

		if (!file)
		{
			return GetFileError();
		}

		auto closeFile = wil::scope_exit(
			[this, file] { RunFiles([file] { return libssh2_sftp_close(file); }); });
		std::vector<char> buffer(256 * 1024);

		while (true)
		{
			ssize_t read = RunFiles(
				[&] { return libssh2_sftp_read(file, buffer.data(), buffer.size()); });

			if (read == 0)
			{
				return std::nullopt;
			}

			if (read < 0)
			{
				return GetFileError();
			}

			if (!onData(buffer.data(), static_cast<size_t>(read)))
			{
				return FileError::Cancelled;
			}

			// The shell stays usable during a long download.
			if (m_stopToken.stop_requested() || !ServiceShell())
			{
				return FileError::Failed;
			}
		}
	}

	std::variant<std::string, FileError> ReadRange(const std::string &path, uint64_t offset,
		size_t size) override
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		auto *file = OpenHandle(path, LIBSSH2_SFTP_OPENFILE, LIBSSH2_FXF_READ);

		if (!file)
		{
			return GetFileError();
		}

		auto closeFile = wil::scope_exit(
			[this, file] { RunFiles([file] { return libssh2_sftp_close(file); }); });
		libssh2_sftp_seek64(file, offset);
		std::string data(size, '\0');
		size_t length = 0;

		while (length < size)
		{
			ssize_t read = RunFiles(
				[&] { return libssh2_sftp_read(file, data.data() + length, size - length); });

			if (read == 0)
			{
				break;
			}

			if (read < 0)
			{
				return GetFileError();
			}

			length += read;

			if (m_stopToken.stop_requested() || !ServiceShell())
			{
				return FileError::Failed;
			}
		}

		data.resize(length);
		return data;
	}

	// The content is written to another file, which only gets the name once all of it has arrived.
	// A file that's replaced is therefore never left incomplete.
	std::optional<FileError> Upload(const std::string &path, const ReadCallback &read,
		bool replace) override
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		std::string destination = path;
		auto info = GetInfo(path);
		bool exists = std::holds_alternative<RemoteFile>(info);

		if (!exists && std::get<FileError>(info) != FileError::NotFound)
		{
			return std::get<FileError>(info);
		}

		if (exists && !replace)
		{
			return FileError::AlreadyExists;
		}

		LIBSSH2_SFTP_ATTRIBUTES existing = {};

		if (exists)
		{
			// The file a link points to is replaced, so that the link stays.
			if (std::get<RemoteFile>(info).isLink)
			{
				auto target = GetRealPath(path);

				if (!target)
				{
					return GetFileError();
				}

				destination = *target;
			}

			if (RunFiles(
					[&]
					{
						return libssh2_sftp_stat_ex(m_sftp, destination.c_str(),
							static_cast<unsigned int>(destination.size()), LIBSSH2_SFTP_STAT,
							&existing);
					})
				!= 0)
			{
				return GetFileError();
			}

			if (LIBSSH2_SFTP_S_ISDIR(existing.permissions))
			{
				return FileError::AlreadyExists;
			}
		}

		auto partialPath = destination.substr(0, destination.find_last_of('/') + 1)
			+ GetPartialName();
		long mode = (existing.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS)
			? static_cast<long>(existing.permissions & 07777)
			: LIBSSH2_SFTP_S_IRUSR | LIBSSH2_SFTP_S_IWUSR | LIBSSH2_SFTP_S_IRGRP
				| LIBSSH2_SFTP_S_IROTH;
		auto *file = OpenHandle(partialPath, LIBSSH2_SFTP_OPENFILE,
			LIBSSH2_FXF_WRITE | LIBSSH2_FXF_CREAT | LIBSSH2_FXF_EXCL, mode);

		if (!file)
		{
			return GetFileError();
		}

		auto error = WriteContent(file, read);

		if (!error && exists)
		{
			CopyOwnership(file, existing);
		}

		// Data that couldn't be stored may only be reported when the file is closed.
		if (RunFiles([file] { return libssh2_sftp_close(file); }) != 0 && !error)
		{
			error = FileError::Failed;
		}

		if (!error)
		{
			error = exists ? ReplaceFile(partialPath, destination)
						   : Rename(partialPath, destination);
		}

		if (error)
		{
			DeleteSingleFile(partialPath);
		}

		return error;
	}

	std::variant<RemoteFile, FileError> GetInfo(const std::string &path) override
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		LIBSSH2_SFTP_ATTRIBUTES attributes = {};

		if (RunFiles(
				[&]
				{
					return libssh2_sftp_stat_ex(m_sftp, path.c_str(),
						static_cast<unsigned int>(path.size()), LIBSSH2_SFTP_LSTAT, &attributes);
				})
			!= 0)
		{
			return GetFileError();
		}

		RemoteFile file;
		file.name = path.substr(path.find_last_of('/') + 1);
		ApplyAttributes(file, attributes);
		file.isLink = LIBSSH2_SFTP_S_ISLNK(file.permissions);
		return file;
	}

	std::optional<FileError> MakeFolder(const std::string &path) override
	{
		return RunOperation(
			[&]
			{
				return libssh2_sftp_mkdir_ex(m_sftp, path.c_str(),
					static_cast<unsigned int>(path.size()),
					LIBSSH2_SFTP_S_IRWXU | LIBSSH2_SFTP_S_IRGRP | LIBSSH2_SFTP_S_IXGRP
						| LIBSSH2_SFTP_S_IROTH | LIBSSH2_SFTP_S_IXOTH);
			});
	}

	std::optional<FileError> DeleteSingleFile(const std::string &path) override
	{
		return RunOperation(
			[&]
			{
				return libssh2_sftp_unlink_ex(m_sftp, path.c_str(),
					static_cast<unsigned int>(path.size()));
			});
	}

	std::optional<FileError> DeleteEmptyFolder(const std::string &path) override
	{
		return RunOperation(
			[&]
			{
				return libssh2_sftp_rmdir_ex(m_sftp, path.c_str(),
					static_cast<unsigned int>(path.size()));
			});
	}

	std::optional<FileError> Rename(const std::string &from, const std::string &to) override
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		if (std::holds_alternative<RemoteFile>(GetInfo(to)))
		{
			return FileError::AlreadyExists;
		}

		return RunOperation(
			[&]
			{
				return libssh2_sftp_rename_ex(m_sftp, from.c_str(),
					static_cast<unsigned int>(from.size()), to.c_str(),
					static_cast<unsigned int>(to.size()), LIBSSH2_SFTP_RENAME_NATIVE);
			});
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

	ShellEnd RunShell(ShellInput &input, const std::function<void(std::string_view data)> &onOutput,
		const ShellSetupProvider &getSetup)
	{
		// The same limit as for signing in applies to starting the shell.
		m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		m_stopToken = input.GetStopToken();
		auto closeInput = wil::scope_exit([&input] { input.Close(); });

		if (getSetup)
		{
			m_setup = getSetup(GetLoginShell());
			m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
		}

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

				if (m_sftp)
				{
					Run([this] { return libssh2_sftp_shutdown(m_sftp); });
					m_sftp = nullptr;
				}

				Run([channel] { return libssh2_channel_free(channel); });
				m_channel = nullptr;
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
		m_channel = channel;
		m_input = &input;
		m_onOutput = &onOutput;
		return Pump();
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

	ShellEnd Pump()
	{
		// A connection that's idle is kept open, and it's noticed when it has been lost.
		libssh2_keepalive_config(m_session, 1, 30);

		m_socketEvent.create(wil::EventOptions::ManualReset);

		if (WSAEventSelect(m_socket.get(), m_socketEvent.get(), FD_READ | FD_WRITE | FD_CLOSE) != 0)
		{
			return ShellEnd::ConnectionLost;
		}

		while (!m_stopToken.stop_requested())
		{
			m_progressed = false;

			if (!ServiceShell())
			{
				return ShellEnd::ConnectionLost;
			}

			if (libssh2_channel_eof(m_channel))
			{
				return ShellEnd::Closed;
			}

			if (auto task = m_input->TakeTask())
			{
				(*task)(this);
				continue;
			}

			if (m_progressed)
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

			UpdateSetup();

			// While the shell is being set up, time matters.
			WaitForActivity(m_setup ? 100 : (std::max)(secondsToKeepAlive, 1) * 1000);
		}

		return ShellEnd::Closed;
	}

	void WaitForActivity(DWORD milliseconds)
	{
		HANDLE events[] = { m_socketEvent.get(), m_input->GetEvent() };
		WaitForMultipleObjects(static_cast<DWORD>(std::size(events)), events, FALSE, milliseconds);

		// Reset before reading, so that data that arrives from now on signals it again.
		m_socketEvent.ResetEvent();
	}

	// Sends what the user typed and passes on what the server wrote. Returns false if the
	// connection is lost.
	bool ServiceShell()
	{
		auto content = m_input->Take();

		// The command isn't typed into something the user is already typing.
		if (!content.data.empty() && !m_setupSent)
		{
			m_setup.reset();
		}

		m_pendingData += content.data;

		if (content.size)
		{
			m_pendingSize = content.size;
		}

		if (m_pendingSize)
		{
			int result = Complete(
				[&]
				{
					return libssh2_channel_request_pty_size_ex(m_channel, m_pendingSize->columns,
						m_pendingSize->rows, 0, 0);
				});

			if (result != LIBSSH2_ERROR_EAGAIN)
			{
				m_pendingSize.reset();
			}
		}

		if (!m_pendingData.empty())
		{
			// Nothing is written while the window of the server is full, so that its output is
			// still read.
			ssize_t written = Complete(
				[&]
				{
					return libssh2_channel_write(m_channel, m_pendingData.data(),
						(std::min)(m_pendingData.size(), m_shellBuffer.size()));
				});

			if (written > 0)
			{
				m_pendingData.erase(0, written);
				m_progressed = true;
			}
			else if (written < 0 && written != LIBSSH2_ERROR_EAGAIN)
			{
				return false;
			}
		}

		// Input is still handled while the server writes a lot of text.
		for (int i = 0; i < 16; i++)
		{
			ssize_t read = Complete(
				[&]
				{
					return libssh2_channel_read(m_channel, m_shellBuffer.data(),
						m_shellBuffer.size());
				});

			if (read > 0)
			{
				OnShellData({ m_shellBuffer.data(), static_cast<size_t>(read) });
				m_progressed = true;
				continue;
			}

			return read >= 0 || read == LIBSSH2_ERROR_EAGAIN;
		}

		return true;
	}

	// Returns what the login shell of the user is, or an empty string if that's not known.
	std::string GetLoginShell()
	{
		LIBSSH2_CHANNEL *channel = nullptr;
		m_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);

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
			return {};
		}

		auto freeChannel = wil::scope_exit(
			[this, channel] { Run([channel] { return libssh2_channel_free(channel); }); });
		constexpr std::string_view command = "echo \"$SHELL\"";

		if (Run(
				[&]
				{
					return libssh2_channel_process_startup(channel, "exec", 4, command.data(),
						static_cast<unsigned int>(command.size()));
				})
			!= 0)
		{
			return {};
		}

		std::string output;
		char buffer[256];

		while (output.size() < 1024)
		{
			int read = Run(
				[&]
				{
					return static_cast<int>(
						libssh2_channel_read(channel, buffer, sizeof(buffer)));
				});

			if (read <= 0)
			{
				break;
			}

			output.append(buffer, read);
		}

		while (output.ends_with('\n') || output.ends_with('\r'))
		{
			output.pop_back();
		}

		return output;
	}

	// The command is typed once the shell has written something and has then been quiet, which
	// normally means it's showing its first prompt.
	void UpdateSetup()
	{
		if (!m_setup)
		{
			return;
		}

		auto now = std::chrono::steady_clock::now();

		if (!m_setupSent)
		{
			if (m_lastOutput && now - *m_lastOutput >= std::chrono::milliseconds(700))
			{
				m_pendingData += m_setup->command;
				m_setupSent = true;
				m_setupDeadline = now + std::chrono::seconds(3);
				m_progressed = true;
			}
		}
		else if (now >= m_setupDeadline)
		{
			// The command didn't run as expected, so everything is shown.
			FinishSetup(0);
		}
	}

	void OnShellData(std::string_view data)
	{
		if (!m_setup || !m_setupSent)
		{
			m_lastOutput = std::chrono::steady_clock::now();
			(*m_onOutput)(data);
			return;
		}

		m_heldOutput += data;

		if (size_t position = m_heldOutput.find(m_setup->marker); position != std::string::npos)
		{
			// The line with the old prompt and the start of the command is replaced.
			(*m_onOutput)("\r\x1b[2K");
			FinishSetup(position);
		}
		else if (m_heldOutput.size() > 64 * 1024)
		{
			FinishSetup(0);
		}
	}

	void FinishSetup(size_t position)
	{
		if (position < m_heldOutput.size())
		{
			(*m_onOutput)(std::string_view(m_heldOutput).substr(position));
		}

		m_heldOutput.clear();
		m_setup.reset();
	}

	// Like Run, for the files. The shell is handled while waiting for the server.
	template <class Function>
	auto RunFiles(Function function)
	{
		while (true)
		{
			auto result = Complete(function);

			if (result != LIBSSH2_ERROR_EAGAIN || m_stopToken.stop_requested() || !ServiceShell())
			{
				return result;
			}

			// Handling the shell may have received the answer.
			result = Complete(function);

			if (result != LIBSSH2_ERROR_EAGAIN)
			{
				return result;
			}

			WaitForActivity(50);
		}
	}

	bool StartSftp()
	{
		while (!m_sftp && !(m_sftp = libssh2_sftp_init(m_session))
			&& libssh2_session_last_errno(m_session) == LIBSSH2_ERROR_EAGAIN)
		{
			if (m_stopToken.stop_requested() || !ServiceShell())
			{
				break;
			}

			WaitForActivity(50);
		}

		return m_sftp != nullptr;
	}

	std::optional<FileError> WriteContent(LIBSSH2_SFTP_HANDLE *file, const ReadCallback &read)
	{
		std::vector<char> buffer(128 * 1024);

		while (true)
		{
			auto size = read(buffer.data(), buffer.size());

			if (!size)
			{
				return FileError::Cancelled;
			}

			if (*size == 0)
			{
				return std::nullopt;
			}

			for (size_t offset = 0; offset < *size;)
			{
				ssize_t written = RunFiles(
					[&]
					{
						return libssh2_sftp_write(file, buffer.data() + offset, *size - offset);
					});

				if (written < 0)
				{
					return GetFileError();
				}

				offset += written;

				// The shell stays usable during a long upload.
				if (m_stopToken.stop_requested() || !ServiceShell())
				{
					return FileError::Failed;
				}
			}
		}
	}

	// Gives a new file the owner and permissions of the one it replaces, as far as the server
	// allows that.
	void CopyOwnership(LIBSSH2_SFTP_HANDLE *file, const LIBSSH2_SFTP_ATTRIBUTES &existing)
	{
		for (unsigned long flag : { LIBSSH2_SFTP_ATTR_UIDGID, LIBSSH2_SFTP_ATTR_PERMISSIONS })
		{
			if (existing.flags & flag)
			{
				auto attributes = existing;
				attributes.flags = flag;
				RunFiles([&] { return libssh2_sftp_fsetstat(file, &attributes); });
			}
		}
	}

	std::optional<FileError> ReplaceFile(const std::string &from, const std::string &to)
	{
		// Servers based on OpenSSH can replace a file in a single step.
		if (RunFiles(
				[&]
				{
					return libssh2_sftp_posix_rename_ex(m_sftp, from.c_str(), from.size(),
						to.c_str(), to.size());
				})
			== 0)
		{
			return std::nullopt;
		}

		// Otherwise, the old file is moved out of the way and only deleted once the new one is in
		// place.
		auto backup = to.substr(0, to.find_last_of('/') + 1) + GetPartialName();

		if (auto error = Rename(to, backup))
		{
			return error;
		}

		if (auto error = Rename(from, to))
		{
			Rename(backup, to);
			return error;
		}

		DeleteSingleFile(backup);
		return std::nullopt;
	}

	static std::string GetPartialName()
	{
		std::random_device random;
		return std::format(".eppupload-{:08x}{:08x}.part", random(), random());
	}

	std::optional<std::string> GetRealPath(const std::string &path)
	{
		std::vector<char> buffer(4096);
		int length = RunFiles(
			[&]
			{
				return libssh2_sftp_symlink_ex(m_sftp, path.c_str(),
					static_cast<unsigned int>(path.size()), buffer.data(),
					static_cast<unsigned int>(buffer.size()), LIBSSH2_SFTP_REALPATH);
			});

		if (length <= 0)
		{
			return std::nullopt;
		}

		return std::string(buffer.data(), length);
	}

	template <class Function>
	std::optional<FileError> RunOperation(Function function)
	{
		if (!StartSftp())
		{
			return FileError::Failed;
		}

		if (RunFiles(function) != 0)
		{
			return GetFileError();
		}

		return std::nullopt;
	}

	LIBSSH2_SFTP_HANDLE *OpenHandle(const std::string &path, int type, unsigned long flags,
		long mode = 0)
	{
		while (true)
		{
			auto *handle = libssh2_sftp_open_ex(m_sftp, path.c_str(),
				static_cast<unsigned int>(path.size()), flags, mode, type);

			if (handle || libssh2_session_last_errno(m_session) != LIBSSH2_ERROR_EAGAIN
				|| m_stopToken.stop_requested() || !ServiceShell())
			{
				return handle;
			}

			WaitForActivity(20);
		}
	}

	RemoteFile MakeFile(const std::string &directory, std::string name,
		const LIBSSH2_SFTP_ATTRIBUTES &attributes)
	{
		RemoteFile file;
		file.name = std::move(name);

		ApplyAttributes(file, attributes);

		if (LIBSSH2_SFTP_S_ISLNK(file.permissions))
		{
			file.isLink = true;

			// Whether the link points to a directory is only known from its target.
			auto path = directory + (directory.ends_with('/') ? "" : "/") + file.name;
			LIBSSH2_SFTP_ATTRIBUTES target = {};

			if (RunFiles(
					[&]
					{
						return libssh2_sftp_stat_ex(m_sftp, path.c_str(),
							static_cast<unsigned int>(path.size()), LIBSSH2_SFTP_STAT, &target);
					})
				== 0)
			{
				ApplyAttributes(file, target);
			}
		}

		return file;
	}

	static void ApplyAttributes(RemoteFile &file, const LIBSSH2_SFTP_ATTRIBUTES &attributes)
	{
		if (attributes.flags & LIBSSH2_SFTP_ATTR_PERMISSIONS)
		{
			file.permissions = attributes.permissions;
			file.isDirectory = LIBSSH2_SFTP_S_ISDIR(attributes.permissions);
		}

		if (attributes.flags & LIBSSH2_SFTP_ATTR_SIZE)
		{
			file.size = attributes.filesize;
		}

		if (attributes.flags & LIBSSH2_SFTP_ATTR_ACMODTIME)
		{
			file.modified = attributes.mtime;
		}
	}

	FileError GetFileError() const
	{
		if (libssh2_session_last_errno(m_session) != LIBSSH2_ERROR_SFTP_PROTOCOL)
		{
			return FileError::Failed;
		}

		switch (libssh2_sftp_last_error(m_sftp))
		{
		case LIBSSH2_FX_NO_SUCH_FILE:
		case LIBSSH2_FX_NO_SUCH_PATH:
			return FileError::NotFound;

		case LIBSSH2_FX_PERMISSION_DENIED:
			return FileError::AccessDenied;

		case LIBSSH2_FX_FILE_ALREADY_EXISTS:
			return FileError::AlreadyExists;

		default:
			return FileError::Failed;
		}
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

	static constexpr size_t MAX_FILES = 100000;

	// Set while the shell is running.
	LIBSSH2_CHANNEL *m_channel = nullptr;
	ShellInput *m_input = nullptr;
	const std::function<void(std::string_view data)> *m_onOutput = nullptr;
	std::string m_pendingData;
	std::optional<ShellInput::Size> m_pendingSize;
	std::vector<char> m_shellBuffer = std::vector<char>(16 * 1024);
	bool m_progressed = false;
	wil::unique_event_failfast m_socketEvent;
	LIBSSH2_SFTP *m_sftp = nullptr;
	std::optional<ShellSetup> m_setup;
	bool m_setupSent = false;
	std::optional<std::chrono::steady_clock::time_point> m_lastOutput;
	std::chrono::steady_clock::time_point m_setupDeadline;
	std::string m_heldOutput;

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
	const std::function<void(std::string_view data)> &onOutput, const ShellSetupProvider &getSetup)
{
	return m_impl->RunShell(input, onOutput, getSetup);
}

}
