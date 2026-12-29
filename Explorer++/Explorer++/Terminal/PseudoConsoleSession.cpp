// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "PseudoConsoleSession.h"
#include "TerminalError.h"
#include <wil/result.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

namespace
{

// The application supports older versions of Windows, on which these functions don't exist.
using PseudoConsole = void *;
using CreatePseudoConsoleFunction = HRESULT(WINAPI *)(COORD size, HANDLE input, HANDLE output,
	DWORD flags, PseudoConsole *console);
using ResizePseudoConsoleFunction = HRESULT(WINAPI *)(PseudoConsole console, COORD size);
using ClosePseudoConsoleFunction = void(WINAPI *)(PseudoConsole console);

constexpr DWORD_PTR ATTRIBUTE_PSEUDOCONSOLE = 0x00020016;

struct PseudoConsoleApi
{
	CreatePseudoConsoleFunction create;
	ResizePseudoConsoleFunction resize;
	ClosePseudoConsoleFunction close;

	static const PseudoConsoleApi &Get()
	{
		static const auto api = []
		{
			auto *kernel32 = GetModuleHandle(L"kernel32.dll");
			return PseudoConsoleApi{ reinterpret_cast<CreatePseudoConsoleFunction>(
										 GetProcAddress(kernel32, "CreatePseudoConsole")),
				reinterpret_cast<ResizePseudoConsoleFunction>(
					GetProcAddress(kernel32, "ResizePseudoConsole")),
				reinterpret_cast<ClosePseudoConsoleFunction>(
					GetProcAddress(kernel32, "ClosePseudoConsole")) };
		}();
		return api;
	}
};

COORD ToCoord(TerminalSize size)
{
	return { (std::max<short>)(size.columns, 2), (std::max<short>)(size.rows, 2) };
}

// Returns the environment of this process, with some of the variables replaced.
std::wstring BuildEnvironment(const std::vector<std::pair<std::wstring, std::wstring>> &variables)
{
	std::wstring environment;
	wil::unique_environstrings_ptr current(GetEnvironmentStrings());

	for (const wchar_t *entry = current.get(); *entry; entry += wcslen(entry) + 1)
	{
		std::wstring_view text(entry);
		bool replaced = std::ranges::any_of(variables,
			[text](const auto &variable)
			{
				return text.size() > variable.first.size() && text[variable.first.size()] == '='
					&& _wcsnicmp(text.data(), variable.first.c_str(), variable.first.size()) == 0;
			});

		if (!replaced)
		{
			environment.append(text).push_back('\0');
		}
	}

	for (const auto &[name, value] : variables)
	{
		environment.append(name + L"=" + value).push_back('\0');
	}

	environment.push_back('\0');
	return environment;
}

HRESULT StartProcess(const TerminalShellHelper::Command &command, const std::wstring &directory,
	PseudoConsole console, wil::unique_process_information &processInfo)
{
	SIZE_T size = 0;
	InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
	std::vector<std::byte> buffer(size);
	auto *attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
	RETURN_IF_WIN32_BOOL_FALSE(InitializeProcThreadAttributeList(attributes, 1, 0, &size));
	auto cleanup = wil::scope_exit([attributes] { DeleteProcThreadAttributeList(attributes); });
	RETURN_IF_WIN32_BOOL_FALSE(UpdateProcThreadAttribute(attributes, 0, ATTRIBUTE_PSEUDOCONSOLE,
		console, sizeof(console), nullptr, nullptr));

	STARTUPINFOEX startupInfo = {};
	startupInfo.StartupInfo.cb = sizeof(startupInfo);

	// Without this, the shell would use the output of this process if that's redirected.
	startupInfo.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
	startupInfo.lpAttributeList = attributes;

	// A process can be set to ignore Ctrl+C, depending on how it was started. The shell and the programs
	// in it would inherit that, so it wouldn't be possible to stop them.
	SetConsoleCtrlHandler(nullptr, FALSE);

	auto commandLine = command.commandLine;
	auto environment = BuildEnvironment(command.environment);

	RETURN_IF_WIN32_BOOL_FALSE(CreateProcess(command.application.c_str(), commandLine.data(),
		nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT,
		environment.data(), directory.empty() ? nullptr : directory.c_str(),
		&startupInfo.StartupInfo, &processInfo));
	return S_OK;
}

}

struct PseudoConsoleSession::State
{
	std::mutex mutex;
	PseudoConsole console = nullptr;
	std::atomic<bool> destroyed = false;

	// This closes the shell. It can take until all of the output has been read.
	void CloseConsole()
	{
		PseudoConsole consoleToClose = nullptr;

		{
			std::scoped_lock lock(mutex);
			std::swap(consoleToClose, console);
		}

		if (consoleToClose)
		{
			PseudoConsoleApi::Get().close(consoleToClose);
		}
	}
};

bool PseudoConsoleSession::IsSupported()
{
	const auto &api = PseudoConsoleApi::Get();
	return api.create && api.resize && api.close;
}

PseudoConsoleSession::PseudoConsoleSession(const StartInfo &startInfo, const Callbacks &callbacks) :
	m_state(std::make_shared<State>())
{
	if (!IsSupported())
	{
		TerminalError::Throw(E_NOTIMPL);
	}

	wil::unique_hfile consoleInput;
	wil::unique_hfile input;
	wil::unique_hfile output;
	wil::unique_hfile consoleOutput;
	TerminalError::ThrowLastErrorIfFalse(CreatePipe(&consoleInput, &input, nullptr, 0));
	TerminalError::ThrowLastErrorIfFalse(CreatePipe(&output, &consoleOutput, nullptr, 0));

	TerminalError::ThrowIfFailed(PseudoConsoleApi::Get().create(ToCoord(startInfo.size), consoleInput.get(),
		consoleOutput.get(), 0, &m_state->console));
	auto closeConsole = wil::scope_exit(
		[this, &output]
		{
			output.reset();
			m_state->CloseConsole();
		});

	// The console has its own handles for these. The output only ends once these are closed.
	consoleInput.reset();
	consoleOutput.reset();

	wil::unique_process_information processInfo;
	HRESULT hr = E_FAIL;

	for (const auto &command :
		TerminalShellHelper::BuildCommands(startInfo.shell, startInfo.markerId))
	{
		hr = StartProcess(command, startInfo.directory, m_state->console, processInfo);

		if (FAILED(hr))
		{
			// The directory may not be accessible.
			auto profile = TerminalShellHelper::GetEnvironmentValue(L"USERPROFILE");
			hr = StartProcess(command, profile, m_state->console, processInfo);
		}

		if (SUCCEEDED(hr))
		{
			break;
		}
	}

	TerminalError::ThrowIfFailed(hr);
	closeConsole.release();

	m_writer.Start(std::move(input));

	std::thread(
		[state = m_state, callbacks, output = std::move(output)]
		{
			std::vector<char> buffer(32 * 1024);

			while (DWORD size = TerminalPipe::Read(output.get(), buffer.data(),
					   static_cast<DWORD>(buffer.size())))
			{
				// The remaining output still has to be read after the session has been destroyed, as
				// closing the console can wait for that.
				if (!state->destroyed)
				{
					callbacks.onOutput({ buffer.data(), size });
				}
			}

			if (!state->destroyed)
			{
				callbacks.onExit(L"");
			}
		})
		.detach();

	std::thread(
		[state = m_state, process = wil::unique_handle(std::exchange(processInfo.hProcess, nullptr))]
		{
			WaitForSingleObject(process.get(), INFINITE);
			state->CloseConsole();
		})
		.detach();
}

PseudoConsoleSession::~PseudoConsoleSession()
{
	m_state->destroyed = true;
	std::thread([state = m_state] { state->CloseConsole(); }).detach();
}

void PseudoConsoleSession::Write(const std::string &data)
{
	m_writer.Write(data);
}

void PseudoConsoleSession::Resize(TerminalSize size)
{
	std::scoped_lock lock(m_state->mutex);

	if (m_state->console)
	{
		PseudoConsoleApi::Get().resize(m_state->console, ToCoord(size));
	}
}
