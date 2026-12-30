// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "HostKeyStore.h"
#include <boost/core/noncopyable.hpp>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <variant>
#include <vector>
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

struct RemoteFile
{
	// The bytes the server uses, normally UTF-8.
	std::string name;

	// Also set for a link to a directory.
	bool isDirectory = false;

	bool isLink = false;
	uint64_t size = 0;

	// Seconds since 1970, 0 if unknown.
	int64_t modified = 0;

	uint32_t permissions = 0;
};

struct RemoteListing
{
	// The absolute path of the directory.
	std::string path;

	std::vector<RemoteFile> files;

	// Set if the directory has more files than are returned.
	bool truncated = false;
};

enum class FileError
{
	NotFound,
	AccessDenied,
	Failed,
	Cancelled,
	AlreadyExists
};

// The files of a server. This can only be used by the thread of the connection.
class RemoteFiles
{
public:
	// The data is returned in blocks. Returning false ends the download.
	using DataCallback = std::function<bool(const char *data, size_t size)>;

	virtual ~RemoteFiles() = default;

	// An empty path lists the home directory of the user.
	virtual std::variant<RemoteListing, FileError> List(const std::string &path) = 0;

	virtual std::optional<FileError> Download(const std::string &path,
		const DataCallback &onData) = 0;

	// Returns the part of a file that starts at the offset. It's shorter at the end of the file.
	virtual std::variant<std::string, FileError> ReadRange(const std::string &path, uint64_t offset,
		size_t size) = 0;

	// Returns the number of bytes put in the buffer, 0 at the end, or nothing to end the upload.
	using ReadCallback = std::function<std::optional<size_t>(char *buffer, size_t size)>;

	// Unless replace is set, a file that exists is left alone.
	virtual std::optional<FileError> Upload(const std::string &path, const ReadCallback &read,
		bool replace) = 0;

	// Describes the item itself, so a link isn't followed.
	virtual std::variant<RemoteFile, FileError> GetInfo(const std::string &path) = 0;

	virtual std::optional<FileError> MakeFolder(const std::string &path) = 0;

	// For anything but a folder. A link is removed, not what it points to.
	virtual std::optional<FileError> DeleteSingleFile(const std::string &path) = 0;

	virtual std::optional<FileError> DeleteEmptyFolder(const std::string &path) = 0;

	// Fails if there's already something with the new name.
	virtual std::optional<FileError> Rename(const std::string &from, const std::string &to) = 0;
};

// Something to do with the files of a server. It's called with null if the connection is closed.
using FileTask = std::function<void(RemoteFiles *files)>;

// What the user sends to a connection that's running. This can be used from any thread.
// A command that's typed into a new shell, so that it reports its directory.
struct ShellSetup
{
	std::string command;

	// What the shell writes once the command has run. The echo of the command isn't shown.
	std::string marker;
};

// Given the login shell of the user (e.g. "/bin/bash"), returns how to set it up, if that's possible.
using ShellSetupProvider = std::function<std::optional<ShellSetup>(const std::string &loginShell)>;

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

	// Runs a task on the thread of the connection, between the handling of the shell.
	void Post(FileTask task);

	std::optional<FileTask> TakeTask();

	// Called when the connection no longer runs. Tasks that are waiting are called with null.
	void Close();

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
	std::deque<FileTask> m_tasks;
	bool m_closed = false;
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
		const std::function<void(std::string_view data)> &onOutput,
		const ShellSetupProvider &getSetup = {});

private:
	class Impl;

	explicit Connection(std::unique_ptr<Impl> impl);

	std::unique_ptr<Impl> m_impl;
};

}
