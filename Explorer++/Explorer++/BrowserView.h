// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "ViewBase.h"
#include <string>

class AddressBarView;
class MainToolbarView;

class BrowserView : public ViewBase
{
public:
	enum class FocusChangeDirection
	{
		Previous,
		Next
	};

	BrowserView(HWND hwnd) : ViewBase(hwnd, nullptr)
	{
	}

	virtual bool IsActive() const = 0;
	virtual void Activate() = 0;

	virtual MainToolbarView *GetMainToolbarView() const = 0;
	virtual AddressBarView *GetAddressBarView() const = 0;

	virtual void FocusNextWindow(FocusChangeDirection direction) = 0;

	// Shows a message in the details panel. Returns false if the panel isn't visible.
	virtual bool ShowMessageInPanel(const std::wstring &title, const std::wstring &text)
	{
		UNREFERENCED_PARAMETER(title);
		UNREFERENCED_PARAMETER(text);
		return false;
	}

	// Within the terminal, keys are handled by the terminal, rather than being used as shortcuts.
	virtual bool IsTerminalWindow(HWND hwnd) const
	{
		UNREFERENCED_PARAMETER(hwnd);
		return false;
	}
};
