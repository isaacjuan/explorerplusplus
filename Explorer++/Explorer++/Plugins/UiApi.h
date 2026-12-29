// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include <sol/sol.hpp>
#include <string>

class BrowserList;

namespace Plugins
{

// Exposes simple UI helpers through the ui.* Lua API.
class UiApi
{
public:
	explicit UiApi(BrowserList *browserList);

	// Shows a message in the details panel or, if that isn't visible, in a modal message box.
	void MessageBox(const std::string &text, sol::optional<std::string> title);

	// Shows text that can be scrolled, selected and copied, in the details panel or, if that isn't
	// visible, in a modal dialog. This is better suited to long text than MessageBox().
	void ShowText(const std::string &title, const std::string &text);

	// Shows text in the details panel, to be replaced by the result later. Does nothing if the panel
	// isn't visible, as a dialog would be in the way.
	void ShowProgress(const std::string &title, const std::string &text);

	// Shows a Yes/No question. Returns true if the user chose Yes. No is the default.
	bool Confirm(const std::string &text, sol::optional<std::string> title);

	// Asks for a line of text. Returns nil if the user cancelled.
	sol::optional<std::string> Prompt(const std::string &title, const std::string &label,
		sol::optional<std::string> initialText);

	// Shows a list of strings. Returns the (one-based) index of the chosen item, or nil if the user
	// cancelled.
	sol::optional<int> Select(const std::string &title, const std::string &label,
		sol::table items);

	// Shows a list of strings that can each be turned on or off. Returns an array with the
	// (one-based) indexes of the items that are on, or nil if the user cancelled.
	sol::object SelectMany(sol::this_state state, const std::string &title,
		const std::string &label, sol::table items, sol::optional<bool> initiallySelected);

private:
	bool ShowInPanel(const std::string &title, const std::string &text);

	BrowserList *const m_browserList;
};

}
