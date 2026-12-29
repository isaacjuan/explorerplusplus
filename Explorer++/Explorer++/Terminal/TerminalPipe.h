// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <boost/core/noncopyable.hpp>
#include <wil/resource.h>
#include <atomic>
#include <memory>
#include <string>

namespace TerminalPipe
{

// These work with handles that were opened with or without FILE_FLAG_OVERLAPPED. Reading returns 0
// once the pipe has been closed.
DWORD Read(HANDLE pipe, void *buffer, DWORD size);
bool Write(HANDLE pipe, const void *buffer, DWORD size);

}

// Writes data to a pipe in the background, so that a program that doesn't read its input can't block
// the application.
class TerminalPipeWriter : private boost::noncopyable
{
public:
	TerminalPipeWriter();
	~TerminalPipeWriter();

	// Data can be written before the pipe is available.
	void Start(wil::unique_hfile pipe);
	void Write(std::string data);

	// Closes the pipe. Data that hasn't been written yet is discarded.
	void Close();

private:
	struct State;

	const std::shared_ptr<State> m_state;
};
