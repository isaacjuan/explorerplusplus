// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalPipe.h"
#include <condition_variable>
#include <mutex>
#include <thread>

namespace TerminalPipe
{

namespace
{

DWORD Complete(HANDLE pipe, BOOL result, OVERLAPPED *overlapped)
{
	if (!result && GetLastError() != ERROR_IO_PENDING)
	{
		return 0;
	}

	DWORD transferred = 0;
	return GetOverlappedResult(pipe, overlapped, &transferred, TRUE) ? transferred : 0;
}

}

DWORD Read(HANDLE pipe, void *buffer, DWORD size)
{
	wil::unique_event_nothrow event;
	if (FAILED(event.create(wil::EventOptions::ManualReset)))
	{
		return 0;
	}

	OVERLAPPED overlapped = {};
	overlapped.hEvent = event.get();
	return Complete(pipe, ReadFile(pipe, buffer, size, nullptr, &overlapped), &overlapped);
}

bool Write(HANDLE pipe, const void *buffer, DWORD size)
{
	auto *data = static_cast<const char *>(buffer);

	while (size > 0)
	{
		wil::unique_event_nothrow event;
		if (FAILED(event.create(wil::EventOptions::ManualReset)))
		{
			return false;
		}

		OVERLAPPED overlapped = {};
		overlapped.hEvent = event.get();
		DWORD written =
			Complete(pipe, WriteFile(pipe, data, size, nullptr, &overlapped), &overlapped);

		if (written == 0)
		{
			return false;
		}

		data += written;
		size -= written;
	}

	return true;
}

}

struct TerminalPipeWriter::State
{
	std::mutex mutex;
	std::condition_variable changed;
	std::string data;
	bool closed = false;
};

TerminalPipeWriter::TerminalPipeWriter() : m_state(std::make_shared<State>())
{
}

TerminalPipeWriter::~TerminalPipeWriter()
{
	Close();
}

void TerminalPipeWriter::Close()
{
	std::scoped_lock lock(m_state->mutex);
	m_state->closed = true;
	m_state->changed.notify_all();
}

void TerminalPipeWriter::Start(wil::unique_hfile pipe)
{
	// The thread isn't waited for, as a write can take until the other side closes the pipe.
	std::thread(
		[state = m_state, pipe = std::move(pipe)]
		{
			while (true)
			{
				std::string data;

				{
					std::unique_lock lock(state->mutex);
					state->changed.wait(lock,
						[&state] { return state->closed || !state->data.empty(); });

					if (state->closed)
					{
						return;
					}

					data.swap(state->data);
				}

				if (!TerminalPipe::Write(pipe.get(), data.data(), static_cast<DWORD>(data.size())))
				{
					return;
				}
			}
		})
		.detach();
}

void TerminalPipeWriter::Write(std::string data)
{
	std::scoped_lock lock(m_state->mutex);
	m_state->data += data;
	m_state->changed.notify_all();
}
