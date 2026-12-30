// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "Git/GitRepository.h"
#include "ViewBase.h"
#include "../Helper/WeakPtr.h"
#include "../Helper/WeakPtrFactory.h"
#include <concurrencpp/concurrencpp.h>
#include <wil/resource.h>
#include <functional>
#include <string>
#include <vector>

class Runtime;
class ThemeManager;

// Shows a preview of a file, details about it and, below that, a message (e.g. the answer of an AI
// plugin). The message stays until it's closed or replaced, so that files can be browsed while
// reading it. This fills the display window when that's docked to the right.
class DetailsPanelView : public ViewBase
{
public:
	DetailsPanelView(HWND parent, const Runtime *runtime, const ThemeManager *themeManager);

	// The first line is shown as a title.
	void SetDetails(const std::vector<std::wstring> &lines);

	// Shows a thumbnail of the file or, if it doesn't have one, the start of its text or of its bytes. An empty path
	// removes the preview.
	void SetPreviewFile(const std::wstring &path);

	void ShowMessage(const std::wstring &title, const std::wstring &text);

	// Shows the changes in a file in the same place as a message.
	void ShowChanges(const std::wstring &title, const std::vector<Git::ChangedLine> &changes);

	// Should be called once the colors of the controls have been updated.
	void OnThemeChanged();

	// The size of the font should be the one for a display without scaling. codeFontName is used for code
	// and changes.
	void SetFont(const LOGFONT &font, const std::wstring &codeFontName);
	void SetPreviewClickedCallback(std::function<void(const std::wstring &path)> callback);

private:
	struct Preview
	{
		wil::unique_hbitmap bitmap;
		std::wstring text;
		bool isMarkdown = false;

		// The start of a file that isn't text.
		std::string binary;

		// The contents of an archive.
		std::wstring listing;
	};

	struct Layout
	{
		RECT header = {};
		RECT details = {};
		RECT preview = {};
		RECT separator = {};
		RECT messageTitle = {};
		RECT copyButton = {};
		RECT closeButton = {};
		RECT message = {};
	};

	static constexpr wchar_t CLASS_NAME[] = L"Explorer++DetailsPanelClass";

	static constexpr UINT_PTR PREVIEW_TIMER_ID = 1;

	// Moving quickly through a list of files shouldn't load a preview for each of them.
	static constexpr UINT PREVIEW_DELAY = 150;

	static constexpr WORD COPY_BUTTON_ID = 1;
	static constexpr WORD CLOSE_BUTTON_ID = 2;

	static HWND CreatePanel(HWND parent);
	HWND CreateTextControl();
	HWND CreateButton(WORD id, const wchar_t *text);

	LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
	void OnPaint();
	void DrawDetails(HDC hdc, RECT rect, UINT additionalFormat, int *height) const;
	void DrawPreviewBitmap(HDC hdc) const;
	RECT GetPreviewBitmapRect() const;
	void OnCommand(WORD id);

	int Scale(int value) const;
	void UpdateFonts();
	void SetControlText(HWND control, const std::wstring &text);
	void ResetTextColor(HWND control);
	void UpdateLayout();

	void LoadPreview();
	static concurrencpp::null_result LoadPreviewAsync(WeakPtr<DetailsPanelView> weakSelf,
		const Runtime *runtime, std::wstring path, SIZE size, int previewId);
	static Preview ReadPreview(const std::wstring &path, SIZE size);
	void ClearPreview();
	void ShowPreviewText();
	void ShowBinaryPreview();
	void SetPreviewCodeText(const std::wstring &text);
	void ShowChangesText();
	void ShowFormattedText();
	void SetRtf(HWND control, const std::string &rtf);
	int GetFontSize(HWND control) const;
	bool IsDark() const;

	const Runtime *const m_runtime;
	const ThemeManager *const m_themeManager;
	std::function<void(const std::wstring &path)> m_previewClickedCallback;

	LOGFONT m_unscaledFont = {};
	std::wstring m_codeFontName;
	wil::unique_hfont m_font;
	wil::unique_hfont m_titleFont;

	std::vector<std::wstring> m_details;

	std::wstring m_previewPath;
	int m_previewId = 0;
	int m_previewTextWidth = 0;
	Preview m_preview;
	HWND m_previewControl;

	std::wstring m_messageTitle;
	bool m_hasMessage = false;

	// Empty if the message is only text.
	std::vector<Git::ChangedLine> m_changes;
	HWND m_messageControl;
	HWND m_copyButton;
	HWND m_closeButton;

	Layout m_layout;

	WeakPtrFactory<DetailsPanelView> m_weakPtrFactory{ this };
};
