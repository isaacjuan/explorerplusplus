// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "ElevatedTerminalSession.h"
#include "TerminalError.h"
#include "CommandLine.h"
#include "PseudoConsoleSession.h"
#include "../../Helper/ProcessHelper.h"
#include "../../Helper/StringHelper.h"
#include <wil/result.h>
#include <sddl.h>
#include <atomic>
#include <format>
#include <thread>

#pragma comment(lib, "advapi32.lib")

namespace
{

// Everything that's sent to the instance that runs the shell is preceded by this. The output of the
// shell is sent back as is.
#pragma pack(push, 1)
struct MessageHeader
{
	enum class Type : uint8_t
	{
		Start = 1,
		Input = 2,
		Resize = 3
	};

	Type type;
	uint32_t size;
};

struct StartMessage
{
	TerminalSize size;
	wchar_t markerId[33];

	// This is followed by the directory.
};
#pragma pack(pop)

constexpr uint32_t MAX_MESSAGE_SIZE = 64 * 1024 * 1024;

std::string BuildMessage(MessageHeader::Type type, std::string_view content)
{
	MessageHeader header = { type, static_cast<uint32_t>(content.size()) };
	std::string message(reinterpret_cast<const char *>(&header), sizeof(header));
	return message.append(content);
}

std::string BuildResizeMessage(TerminalSize size)
{
	return BuildMessage(MessageHeader::Type::Resize,
		{ reinterpret_cast<const char *>(&size), sizeof(size) });
}

std::string BuildStartMessage(const TerminalSession::StartInfo &startInfo)
{
	StartMessage message = { startInfo.size };
	wcscpy_s(message.markerId, startInfo.markerId.c_str());

	std::string content(reinterpret_cast<const char *>(&message), sizeof(message));
	content.append(reinterpret_cast<const char *>(startInfo.directory.data()),
		startInfo.directory.size() * sizeof(wchar_t));
	return BuildMessage(MessageHeader::Type::Start, content);
}

std::wstring GetInputPipeName(const std::wstring &pipeId)
{
	return L"\\\\.\\pipe\\Explorer++Terminal-" + pipeId + L"-input";
}

std::wstring GetOutputPipeName(const std::wstring &pipeId)
{
	return L"\\\\.\\pipe\\Explorer++Terminal-" + pipeId + L"-output";
}

wil::unique_hfile CreateServerPipe(const std::wstring &name, DWORD direction)
{
	// Only this user and administrators have access. The latter is needed if another user's password
	// was entered.
	wil::unique_handle token;
	TerminalError::ThrowLastErrorIfFalse(
		OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
	alignas(TOKEN_USER) BYTE buffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
	DWORD size = 0;
	TerminalError::ThrowLastErrorIfFalse(
		GetTokenInformation(token.get(), TokenUser, buffer, sizeof(buffer), &size));
	auto *user = reinterpret_cast<TOKEN_USER *>(buffer);

	wil::unique_hlocal_string sid;
	TerminalError::ThrowLastErrorIfFalse(ConvertSidToStringSid(user->User.Sid, &sid));

	wil::unique_hlocal_security_descriptor descriptor;
	TerminalError::ThrowLastErrorIfFalse(ConvertStringSecurityDescriptorToSecurityDescriptor(
		std::format(L"D:P(A;;GA;;;{})(A;;GA;;;BA)", sid.get()).c_str(), SDDL_REVISION_1,
		&descriptor, nullptr));
	SECURITY_ATTRIBUTES attributes = { sizeof(attributes), descriptor.get(), FALSE };

	wil::unique_hfile pipe(CreateNamedPipe(name.c_str(),
		direction | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
		PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1, 64 * 1024,
		64 * 1024, 0, &attributes));
	TerminalError::ThrowLastErrorIfFalse(!!pipe);
	return pipe;
}

// Waits until the given process has connected to the pipe.
void WaitForClient(HANDLE pipe, HANDLE process)
{
	wil::unique_event_nothrow event;
	TerminalError::ThrowIfFailed(event.create(wil::EventOptions::ManualReset));

	OVERLAPPED overlapped = {};
	overlapped.hEvent = event.get();

	if (!ConnectNamedPipe(pipe, &overlapped))
	{
		DWORD error = GetLastError();

		if (error == ERROR_IO_PENDING)
		{
			HANDLE handles[] = { event.get(), process };
			DWORD transferred;

			if (WaitForMultipleObjects(2, handles, FALSE, 30000) != WAIT_OBJECT_0)
			{
				CancelIoEx(pipe, &overlapped);
				GetOverlappedResult(pipe, &overlapped, &transferred, TRUE);
				TerminalError::Throw(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
			}

			TerminalError::ThrowLastErrorIfFalse(GetOverlappedResult(pipe, &overlapped, &transferred, FALSE));
		}
		else if (error != ERROR_PIPE_CONNECTED)
		{
			TerminalError::Throw(HRESULT_FROM_WIN32(error));
		}
	}

	ULONG clientProcessId;
	TerminalError::ThrowLastErrorIfFalse(GetNamedPipeClientProcessId(pipe, &clientProcessId));

	if (clientProcessId != GetProcessId(process))
	{
		TerminalError::Throw(E_ACCESSDENIED);
	}
}

wil::unique_process_handle StartHost(HWND owner, const std::wstring &pipeId)
{
	auto path = GetCurrentProcessPath();
	auto parameters = std::wstring(CommandLine::TERMINAL_HOST_ARGUMENT) + L" " + pipeId;

	SHELLEXECUTEINFO info = {};
	info.cbSize = sizeof(info);
	info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
	info.hwnd = owner;
	info.lpVerb = L"runas";
	info.lpFile = path.c_str();
	info.lpParameters = parameters.c_str();
	info.nShow = SW_HIDE;
	TerminalError::ThrowLastErrorIfFalse(ShellExecuteEx(&info));

	if (!info.hProcess)
	{
		TerminalError::Throw(E_FAIL);
	}

	return wil::unique_process_handle(info.hProcess);
}

}

struct ElevatedTerminalSession::State
{
	TerminalPipeWriter writer;
	std::atomic<bool> destroyed = false;

	void Run(HWND owner, const StartInfo &startInfo, const Callbacks &callbacks)
	{
		// This is only a random value, it's not related to the marker of the shell.
		auto pipeId = TerminalShellHelper::CreateMarkerId();
		auto input = CreateServerPipe(GetInputPipeName(pipeId), PIPE_ACCESS_OUTBOUND);
		auto output = CreateServerPipe(GetOutputPipeName(pipeId), PIPE_ACCESS_INBOUND);

		auto process = StartHost(owner, pipeId);
		WaitForClient(input.get(), process.get());
		WaitForClient(output.get(), process.get());

		auto message = BuildStartMessage(startInfo);

		if (!TerminalPipe::Write(input.get(), message.data(), static_cast<DWORD>(message.size())))
		{
			return;
		}

		// Everything that was typed in the meantime is sent now.
		writer.Start(std::move(input));

		std::vector<char> buffer(32 * 1024);

		while (DWORD size = TerminalPipe::Read(output.get(), buffer.data(),
				   static_cast<DWORD>(buffer.size())))
		{
			if (destroyed)
			{
				return;
			}

			callbacks.onOutput({ buffer.data(), size });
		}
	}
};

ElevatedTerminalSession::ElevatedTerminalSession(HWND owner, const StartInfo &startInfo,
	const Callbacks &callbacks) :
	m_state(std::make_shared<State>())
{
	std::thread(
		[state = m_state, owner, startInfo, callbacks]
		{
			std::wstring message;

			try
			{
				auto comCleanup = wil::CoInitializeEx_failfast(
					COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
				state->Run(owner, startInfo, callbacks);
			}
			catch (const std::system_error &e)
			{
				message = e.code().value() == HRESULT_FROM_WIN32(ERROR_CANCELLED)
					? L"Windows didn't get permission to start it as an administrator."
					: std::format(L"It couldn't be started as an administrator (error 0x{:08x}).",
						  static_cast<uint32_t>(e.code().value()));
			}

			if (!state->destroyed)
			{
				callbacks.onExit(message);
			}
		})
		.detach();
}

ElevatedTerminalSession::~ElevatedTerminalSession()
{
	m_state->destroyed = true;

	// Once this pipe is closed, the other instance closes the shell and exits. That in turn ends the
	// output, and with that the thread that reads it.
	m_state->writer.Close();
}

void ElevatedTerminalSession::Write(const std::string &data)
{
	m_state->writer.Write(BuildMessage(MessageHeader::Type::Input, data));
}

void ElevatedTerminalSession::Resize(TerminalSize size)
{
	m_state->writer.Write(BuildResizeMessage(size));
}

namespace ElevatedTerminalHost
{

namespace
{

std::wstring GetProcessPath(HANDLE process)
{
	std::wstring path(32768, '\0');
	auto size = static_cast<DWORD>(path.size());
	TerminalError::ThrowLastErrorIfFalse(
		QueryFullProcessImageName(process, 0, path.data(), &size));
	path.resize(size);
	return path;
}

wil::unique_hfile OpenPipe(const std::wstring &name, DWORD access)
{
	// The process at the other end has fewer rights than this one, so it shouldn't be able to act as
	// this process, which is possible by default.
	wil::unique_hfile pipe(CreateFile(name.c_str(), access, 0, nullptr, OPEN_EXISTING,
		SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
	TerminalError::ThrowLastErrorIfFalse(!!pipe);

	ULONG processId;
	TerminalError::ThrowLastErrorIfFalse(GetNamedPipeServerProcessId(pipe.get(), &processId));
	wil::unique_process_handle process(
		OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId));
	TerminalError::ThrowLastErrorIfFalse(!!process);

	if (_wcsicmp(GetProcessPath(process.get()).c_str(), GetProcessPath(GetCurrentProcess()).c_str())
		!= 0)
	{
		TerminalError::Throw(E_ACCESSDENIED);
	}

	return pipe;
}

bool ReadExactly(HANDLE pipe, void *buffer, DWORD size)
{
	auto *data = static_cast<char *>(buffer);

	while (size > 0)
	{
		DWORD read = TerminalPipe::Read(pipe, data, size);

		if (read == 0)
		{
			return false;
		}

		data += read;
		size -= read;
	}

	return true;
}

bool ReadMessage(HANDLE pipe, MessageHeader::Type &type, std::string &content)
{
	MessageHeader header;

	if (!ReadExactly(pipe, &header, sizeof(header)) || header.size > MAX_MESSAGE_SIZE)
	{
		return false;
	}

	type = header.type;
	content.resize(header.size);
	return ReadExactly(pipe, content.data(), header.size);
}

std::optional<TerminalSession::StartInfo> ReadStartInfo(HANDLE pipe)
{
	MessageHeader::Type type;
	std::string content;
	StartMessage message;

	if (!ReadMessage(pipe, type, content) || type != MessageHeader::Type::Start
		|| content.size() < sizeof(message))
	{
		return std::nullopt;
	}

	memcpy(&message, content.data(), sizeof(message));
	message.markerId[std::size(message.markerId) - 1] = '\0';

	// The shell is always the same one. The ID ends up in its command line.
	TerminalSession::StartInfo startInfo = { TerminalShell::PowerShellAdministrator,
		message.markerId, L"", message.size };

	if (!TerminalShellHelper::IsValidMarkerId(startInfo.markerId))
	{
		return std::nullopt;
	}

	startInfo.directory.resize((content.size() - sizeof(message)) / sizeof(wchar_t));
	memcpy(startInfo.directory.data(), content.data() + sizeof(message),
		startInfo.directory.size() * sizeof(wchar_t));
	return startInfo;
}

}

bool Run(const std::wstring &pipeId)
try
{
	// Anything other than an ID could refer to a different pipe.
	if (!TerminalShellHelper::IsValidMarkerId(pipeId))
	{
		return false;
	}

	auto input = OpenPipe(GetInputPipeName(pipeId), GENERIC_READ);
	auto output =
		std::make_shared<wil::unique_hfile>(OpenPipe(GetOutputPipeName(pipeId), GENERIC_WRITE));
	auto startInfo = ReadStartInfo(input.get());

	if (!startInfo)
	{
		return false;
	}

	HANDLE inputHandle = input.get();
	auto exited = std::make_shared<wil::unique_event_nothrow>();
	TerminalError::ThrowIfFailed(exited->create(wil::EventOptions::ManualReset));

	PseudoConsoleSession session(*startInfo,
		{ .onOutput =
				[output](std::string_view data) {
					TerminalPipe::Write(output->get(), data.data(),
						static_cast<DWORD>(data.size()));
				},
			.onExit =
				[output, exited](const std::wstring &)
			{
				// Closing the pipe right away would discard output that hasn't been read yet.
				FlushFileBuffers(output->get());
				exited->SetEvent();
			} });

	std::thread(
		[inputHandle, exited, &session]
		{
			MessageHeader::Type type;
			std::string content;

			while (ReadMessage(inputHandle, type, content))
			{
				if (type == MessageHeader::Type::Input)
				{
					session.Write(content);
				}
				else if (type == MessageHeader::Type::Resize
					&& content.size() == sizeof(TerminalSize))
				{
					TerminalSize size;
					memcpy(&size, content.data(), sizeof(size));
					session.Resize(size);
				}
			}

			exited->SetEvent();
		})
		.detach();

	exited->wait();

	// The process ends here. That closes the console and with it the shell and the programs that were
	// started in it. The thread above can't be stopped any earlier, as it may still be reading.
	ExitProcess(0);
}
catch (const std::system_error &)
{
	return false;
}

}
