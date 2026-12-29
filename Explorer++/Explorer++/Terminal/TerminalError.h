// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <system_error>

// Errors are reported with std::system_error, with an HRESULT as the code.
namespace TerminalError
{

[[noreturn]] inline void Throw(HRESULT hr)
{
	throw std::system_error(hr, std::system_category());
}

inline void ThrowIfFailed(HRESULT hr)
{
	if (FAILED(hr))
	{
		Throw(hr);
	}
}

[[noreturn]] inline void ThrowLastError()
{
	DWORD error = GetLastError();
	Throw(error == ERROR_SUCCESS ? E_FAIL : HRESULT_FROM_WIN32(error));
}

// This takes the result of a function that sets the last error.
inline void ThrowLastErrorIfFalse(bool succeeded)
{
	if (!succeeded)
	{
		ThrowLastError();
	}
}

}
