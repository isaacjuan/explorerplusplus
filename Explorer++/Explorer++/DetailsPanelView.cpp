// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "DetailsPanelView.h"
#include "FontHelper.h"
#include "Git/ChangesRenderer.h"
#include "HexDump.h"
#include "MarkdownRenderer.h"
#include "Plugins/TextExtractor.h"
#include "Runtime.h"
#include "RuntimeHelper.h"
#include "ThemeManager.h"
#include "ZipListing.h"
#include "../Helper/BulkClipboardWriter.h"
#include "../Helper/DpiCompatibility.h"
#include "../Helper/StringHelper.h"
#include "../Helper/SystemClipboardStore.h"
#include "../Helper/WindowHelper.h"
#include "../Helper/WindowSubclass.h"
#include <wil/com.h>
#include <richedit.h>
#include <windowsx.h>
#include <algorithm>

#pragma comment(lib, "msimg32.lib")

namespace
{

constexpr size_t MAX_TEXT_SIZE = 4000;
constexpr size_t MAX_MARKDOWN_SIZE = 32 * 1024;
constexpr DWORD MAX_BINARY_SIZE = 4 * 1024;

// Returns the start of a file, or nothing if it can't be read.
std::string ReadStartOfFile(const std::wstring &path)
{
	wil::unique_hfile file(CreateFile(path.c_str(), GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL, nullptr));

	if (!file || GetFileType(file.get()) != FILE_TYPE_DISK)
	{
		return {};
	}

	std::string data(MAX_BINARY_SIZE, '\0');
	DWORD read = 0;

	if (!ReadFile(file.get(), data.data(), MAX_BINARY_SIZE, &read, nullptr))
	{
		return {};
	}

	data.resize(read);
	return data;
}

std::optional<std::wstring> ReadLocalZipListing(const std::wstring &path)
{
	wil::unique_hfile file(CreateFile(path.c_str(), GENERIC_READ,
		FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
		FILE_ATTRIBUTE_NORMAL, nullptr));
	LARGE_INTEGER fileSize = {};

	if (!file || GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileSizeEx(file.get(), &fileSize))
	{
		return std::nullopt;
	}

	return ReadZipListing(fileSize.QuadPart,
		[&](uint64_t offset, size_t size) -> std::optional<std::string>
		{
			LARGE_INTEGER position = {};
			position.QuadPart = offset;
			std::string data(size, '\0');
			DWORD read = 0;

			if (!SetFilePointerEx(file.get(), position, nullptr, FILE_BEGIN)
				|| !ReadFile(file.get(), data.data(), static_cast<DWORD>(size), &read, nullptr))
			{
				return std::nullopt;
			}

			data.resize(read);
			return data;
		});
}

// The listing of an archive on a server is saved in a file with this extension.
bool IsSavedListing(const std::wstring &path)
{
	return path.ends_with(L".epplisting");
}

bool IsMarkdownFile(const std::wstring &path)
{
	const wchar_t *extension = PathFindExtension(path.c_str());
	return lstrcmpi(extension, L".md") == 0 || lstrcmpi(extension, L".markdown") == 0;
}

}

DetailsPanelView::DetailsPanelView(HWND parent, const Runtime *runtime,
	const ThemeManager *themeManager) :
	ViewBase(CreatePanel(parent), nullptr),
	m_runtime(runtime),
	m_themeManager(themeManager),
	m_previewControl(CreateTextControl()),
	m_messageControl(CreateTextControl()),
	m_copyButton(CreateButton(COPY_BUTTON_ID, L"Copy")),
	m_closeButton(CreateButton(CLOSE_BUTTON_ID, L"\u2715"))
{
	AddSubclass(std::make_unique<WindowSubclass>(GetHWND(),
		std::bind_front(&DetailsPanelView::WndProc, this)));
}

HWND DetailsPanelView::CreatePanel(HWND parent)
{
	static bool classRegistered = false;

	if (!classRegistered)
	{
		WNDCLASS windowClass = {};
		windowClass.lpfnWndProc = DefWindowProc;
		windowClass.hInstance = GetModuleHandle(nullptr);
		windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
		windowClass.lpszClassName = CLASS_NAME;
		auto res = RegisterClass(&windowClass);
		CHECK(res);

		classRegistered = true;
	}

	HWND hwnd = CreateWindowEx(WS_EX_CONTROLPARENT, CLASS_NAME, L"", WS_CHILD | WS_CLIPCHILDREN, 0,
		0, 0, 0, parent, nullptr, GetModuleHandle(nullptr), nullptr);
	CHECK(hwnd);
	return hwnd;
}

HWND DetailsPanelView::CreateTextControl()
{
	// The colors of a rich edit control are set by the WindowThemeManager.
	HWND hwnd = CreateWindow(MSFTEDIT_CLASS, L"",
		WS_CHILD | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 0, 0, 0,
		GetHWND(), nullptr, GetModuleHandle(nullptr), nullptr);
	CHECK(hwnd);

	// The default limit is 32767 characters.
	SendMessage(hwnd, EM_EXLIMITTEXT, 0, 4 * 1024 * 1024);
	return hwnd;
}

HWND DetailsPanelView::CreateButton(WORD id, const wchar_t *text)
{
	HWND hwnd = CreateWindow(WC_BUTTON, text, WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON, 0, 0, 0, 0,
		GetHWND(), reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), GetModuleHandle(nullptr),
		nullptr);
	CHECK(hwnd);
	return hwnd;
}

LRESULT DetailsPanelView::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	switch (msg)
	{
	case WM_SIZE:
		// The width of a table is fixed.
		if ((m_preview.isMarkdown || !m_preview.binary.empty()) && LOWORD(lParam) > 0 && LOWORD(lParam) != m_previewTextWidth)
		{
			ShowPreviewText();
		}

		UpdateLayout();
		break;

	case WM_DPICHANGED_AFTERPARENT:
		UpdateFonts();
		break;

	case WM_ERASEBKGND:
		return 1;

	case WM_PAINT:
		OnPaint();
		return 0;

	case WM_TIMER:
		if (wParam == PREVIEW_TIMER_ID)
		{
			KillTimer(hwnd, PREVIEW_TIMER_ID);
			LoadPreview();
			return 0;
		}
		break;

	case WM_COMMAND:
		if (HIWORD(wParam) == BN_CLICKED && lParam != 0)
		{
			OnCommand(LOWORD(wParam));
			return 0;
		}
		break;

	case WM_SETCURSOR:
	case WM_LBUTTONUP:
	{
		POINT point;
		GetCursorPos(&point);
		ScreenToClient(hwnd, &point);
		RECT bitmapRect = GetPreviewBitmapRect();

		if (m_preview.bitmap && PtInRect(&bitmapRect, point))
		{
			if (msg == WM_SETCURSOR)
			{
				SetCursor(LoadCursor(nullptr, IDC_HAND));
				return TRUE;
			}

			if (m_previewClickedCallback)
			{
				m_previewClickedCallback(m_previewPath);
			}
		}
	}
	break;
	}

	return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void DetailsPanelView::OnCommand(WORD id)
{
	if (id == COPY_BUTTON_ID && !m_changes.empty())
	{
		SystemClipboardStore clipboardStore;
		BulkClipboardWriter clipboardWriter(&clipboardStore);
		clipboardWriter.WriteText(Git::GetChangesAsText(m_changes));
	}
	else if (id == COPY_BUTTON_ID)
	{
		CHARRANGE all = { 0, -1 };
		SendMessage(m_messageControl, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&all));
		SendMessage(m_messageControl, WM_COPY, 0, 0);
	}
	else if (id == CLOSE_BUTTON_ID)
	{
		m_hasMessage = false;
		m_changes.clear();
		UpdateLayout();
	}
}

int DetailsPanelView::Scale(int value) const
{
	return DpiCompatibility::GetInstance().ScaleValue(GetHWND(), value);
}

void DetailsPanelView::SetFont(const LOGFONT &font, const std::wstring &codeFontName)
{
	m_codeFontName = codeFontName;
	m_unscaledFont = font;
	UpdateFonts();
}

void DetailsPanelView::UpdateFonts()
{
	LOGFONT font = m_unscaledFont;

	font.lfHeight = Scale(font.lfHeight);

	LOGFONT titleFont = font;
	titleFont.lfWeight = FW_BOLD;
	m_font.reset(CreateFontIndirect(&font));
	m_titleFont.reset(CreateFontIndirect(&titleFont));

	for (HWND control : { m_previewControl, m_messageControl, m_copyButton, m_closeButton })
	{
		SetWindowFont(control, m_font.get(), TRUE);
	}

	ResetTextColor(m_previewControl);
	ResetTextColor(m_messageControl);

	// Changing the font of the control also removes the formatting.
	ShowFormattedText();
	UpdateLayout();
}

void DetailsPanelView::OnThemeChanged()
{
	ShowFormattedText();
}

void DetailsPanelView::ShowFormattedText()
{
	if (m_preview.isMarkdown || !m_preview.binary.empty() || !m_preview.listing.empty())
	{
		ShowPreviewText();
	}

	if (!m_changes.empty())
	{
		ShowChangesText();
	}
}

void DetailsPanelView::SetPreviewClickedCallback(
	std::function<void(const std::wstring &path)> callback)
{
	m_previewClickedCallback = std::move(callback);
}

void DetailsPanelView::SetControlText(HWND control, const std::wstring &text)
{
	SetWindowText(control, text.c_str());
	ResetTextColor(control);
}

// Changing the text or font of a control resets the color of the text.
void DetailsPanelView::ResetTextColor(HWND control)
{
	CHARFORMAT format = {};
	format.cbSize = sizeof(format);
	format.dwMask = CFM_COLOR;
	format.crTextColor = m_themeManager->GetCurrentColorProvider()->GetTextColor();
	SendMessage(control, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&format));
}

void DetailsPanelView::SetDetails(const std::vector<std::wstring> &lines)
{
	m_details = lines;
	UpdateLayout();
}

void DetailsPanelView::ShowMessage(const std::wstring &title, const std::wstring &text)
{
	m_messageTitle = title;
	m_hasMessage = true;
	m_changes.clear();
	SetRtf(m_messageControl, "");
	SetControlText(m_messageControl, text);
	UpdateLayout();
}

void DetailsPanelView::ShowChanges(const std::wstring &title,
	const std::vector<Git::ChangedLine> &changes)
{
	m_messageTitle = title;
	m_hasMessage = true;
	m_changes = changes;
	ShowChangesText();
	UpdateLayout();
}

void DetailsPanelView::ShowChangesText()
{
	constexpr int TWIPS_PER_INCH = 1440;
	int fontSize = GetFontSize(m_messageControl);
	int dpi = static_cast<int>(DpiCompatibility::GetInstance().GetDpiForWindow(GetHWND()));
	LOGFONT measuredFont = {};
	measuredFont.lfHeight = -MulDiv(fontSize, dpi, TWIPS_PER_INCH);
	measuredFont.lfCharSet = DEFAULT_CHARSET;
	StringCchCopy(measuredFont.lfFaceName, std::size(measuredFont.lfFaceName),
		m_codeFontName.c_str());
	wil::unique_hfont font(CreateFontIndirect(&measuredFont));
	wil::unique_hdc_window hdc = wil::GetDC(GetHWND());
	auto selectFont = wil::SelectObject(hdc.get(), font.get());
	SIZE characterSize = {};
	GetTextExtentPoint32(hdc.get(), L"0", 1, &characterSize);

	bool isDark = IsDark();
	SetRtf(m_messageControl,
		Git::RenderChangesAsRtf(m_changes,
			{ .fontName = m_codeFontName,
				.fontSize = fontSize,
				.characterWidth = MulDiv(characterSize.cx, TWIPS_PER_INCH, dpi),
				.textColor = m_themeManager->GetCurrentColorProvider()->GetTextColor(),
				.addedColor = isDark ? RGB(110, 205, 120) : RGB(20, 115, 45),
				.deletedColor = isDark ? RGB(255, 125, 115) : RGB(200, 30, 40),
				.sectionColor = isDark ? RGB(100, 180, 255) : RGB(0, 95, 184),
				.lineNumberColor = isDark ? RGB(150, 150, 150) : RGB(110, 110, 110) }));
}

// Replaces the text of a control. If there's no RTF, the control is empty afterwards and has its default
// formatting. Otherwise, the formatting of the previous text would be applied to new text.
void DetailsPanelView::SetRtf(HWND control, const std::string &rtf)
{
	SETTEXTEX options = { ST_DEFAULT, CP_ACP };
	SendMessage(control, EM_SETTEXTEX, reinterpret_cast<WPARAM>(&options),
		reinterpret_cast<LPARAM>(rtf.empty() ? "{\\rtf1\\pard\\plain}" : rtf.c_str()));

	if (rtf.empty())
	{
		SetWindowFont(control, m_font.get(), FALSE);
	}
}

// Returns the size in twips.
int DetailsPanelView::GetFontSize(HWND control) const
{
	CHARFORMAT2 format = {};
	format.cbSize = sizeof(format);
	SendMessage(control, EM_GETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));
	return format.yHeight;
}

bool DetailsPanelView::IsDark() const
{
	return GetGValue(m_themeManager->GetCurrentColorProvider()->GetTextColor()) > 128;
}

void DetailsPanelView::SetPreviewFile(const std::wstring &path)
{
	if (path == m_previewPath)
	{
		return;
	}

	ClearPreview();
	m_previewPath = path;

	if (path.empty())
	{
		KillTimer(GetHWND(), PREVIEW_TIMER_ID);
	}
	else
	{
		SetTimer(GetHWND(), PREVIEW_TIMER_ID, PREVIEW_DELAY, nullptr);
	}
}

void DetailsPanelView::ClearPreview()
{
	// A preview that's still being loaded is ignored once it arrives.
	m_previewId++;
	m_preview = {};
	UpdateLayout();
}

void DetailsPanelView::LoadPreview()
{
	RECT rect;
	GetClientRect(GetHWND(), &rect);

	int height = IsRectEmpty(&m_layout.header) ? GetRectHeight(&rect)
											   : GetRectHeight(&rect) - m_layout.header.bottom;
	SIZE size = { (std::max)(GetRectWidth(&rect), 64), (std::max)(height, 64) };
	LoadPreviewAsync(m_weakPtrFactory.GetWeakPtr(), m_runtime, m_previewPath, size, m_previewId);
}

concurrencpp::null_result DetailsPanelView::LoadPreviewAsync(WeakPtr<DetailsPanelView> weakSelf,
	const Runtime *runtime, std::wstring path, SIZE size, int previewId)
{
	co_await ResumeOnComStaThread(runtime);
	auto preview = ReadPreview(path, size);
	co_await ResumeOnUiThread(runtime);

	if (!weakSelf || weakSelf->m_previewId != previewId)
	{
		co_return;
	}

	weakSelf->m_preview = std::move(preview);
	weakSelf->ShowPreviewText();
	weakSelf->UpdateLayout();
}

void DetailsPanelView::ShowPreviewText()
{
	SetRtf(m_previewControl, "");

	if (!m_preview.listing.empty())
	{
		SetPreviewCodeText(m_preview.listing);
		return;
	}

	if (!m_preview.binary.empty())
	{
		ShowBinaryPreview();
		return;
	}

	if (!m_preview.isMarkdown)
	{
		SetControlText(m_previewControl, m_preview.text);
		return;
	}

	CHARFORMAT2 format = {};
	format.cbSize = sizeof(format);
	SendMessage(m_previewControl, EM_GETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));

	RECT client;
	GetClientRect(GetHWND(), &client);
	m_previewTextWidth = GetRectWidth(&client);
	int width = m_previewTextWidth - Scale(20) - GetSystemMetrics(SM_CXVSCROLL) - Scale(4);

	// A link has to be readable on a light as well as on a dark background.
	auto rtf = RenderMarkdownAsRtf(WideToUtf8(m_preview.text),
		{ .fontName = format.szFaceName,
			.codeFontName = m_codeFontName,
			.fontSize = format.yHeight,
			.textColor = m_themeManager->GetCurrentColorProvider()->GetTextColor(),
			.linkColor = IsDark() ? RGB(100, 180, 255) : RGB(0, 95, 184),
			.width = MulDiv(width, 1440,
				DpiCompatibility::GetInstance().GetDpiForWindow(GetHWND())) });
	SetRtf(m_previewControl, rtf);
}

// Shows the bytes of a file in a font in which they line up.
void DetailsPanelView::ShowBinaryPreview()
{
	CHARFORMAT2 format = {};
	format.cbSize = sizeof(format);
	SendMessage(m_previewControl, EM_GETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&format));

	int dpi = static_cast<int>(DpiCompatibility::GetInstance().GetDpiForWindow(GetHWND()));
	LOGFONT measuredFont = {};
	measuredFont.lfHeight = -MulDiv(format.yHeight, dpi, 1440);
	measuredFont.lfCharSet = DEFAULT_CHARSET;
	StringCchCopy(measuredFont.lfFaceName, std::size(measuredFont.lfFaceName),
		m_codeFontName.c_str());
	wil::unique_hfont font(CreateFontIndirect(&measuredFont));
	wil::unique_hdc_window hdc = wil::GetDC(GetHWND());
	auto selectFont = wil::SelectObject(hdc.get(), font.get());
	SIZE characterSize = {};
	GetTextExtentPoint32(hdc.get(), L"0", 1, &characterSize);

	RECT client;
	GetClientRect(GetHWND(), &client);
	m_previewTextWidth = GetRectWidth(&client);
	int width = m_previewTextWidth - Scale(20) - GetSystemMetrics(SM_CXVSCROLL) - Scale(4);
	auto text = FormatHexDump(m_preview.binary,
		GetHexBytesPerLine(width / (std::max)(static_cast<int>(characterSize.cx), 1)));

	if (m_preview.binary.size() == MAX_BINARY_SIZE)
	{
		text += L"\u2026";
	}

	SetPreviewCodeText(text);
}

// Shows text in a font in which columns line up.
void DetailsPanelView::SetPreviewCodeText(const std::wstring &text)
{
	SetWindowText(m_previewControl, text.c_str());

	CHARFORMAT2 codeFormat = {};
	codeFormat.cbSize = sizeof(codeFormat);
	codeFormat.dwMask = CFM_FACE;
	StringCchCopy(codeFormat.szFaceName, std::size(codeFormat.szFaceName), m_codeFontName.c_str());
	SendMessage(m_previewControl, EM_SETCHARFORMAT, SCF_ALL,
		reinterpret_cast<LPARAM>(&codeFormat));
	ResetTextColor(m_previewControl);
}

DetailsPanelView::Preview DetailsPanelView::ReadPreview(const std::wstring &path, SIZE size)
{
	Preview preview;

	// Opening a cloud file that isn't on this machine would download it.
	auto attributes = GetFileAttributes(path.c_str());
	bool isOffline = attributes != INVALID_FILE_ATTRIBUTES
		&& WI_IsAnyFlagSet(attributes,
			FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_OPEN
				| FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS);

	wil::com_ptr_nothrow<IShellItemImageFactory> imageFactory;

	if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&imageFactory)))
		&& SUCCEEDED(imageFactory->GetImage(size,
			SIIGBF_THUMBNAILONLY | (isOffline ? SIIGBF_INCACHEONLY : SIIGBF_RESIZETOFIT),
			&preview.bitmap)))
	{
		return preview;
	}

	if (!isOffline)
	{
		if (IsZipName(path))
		{
			if (auto listing = ReadLocalZipListing(path))
			{
				preview.listing = std::move(*listing);
				return preview;
			}
		}

		if (IsSavedListing(path))
		{
			preview.listing = Utf8ToWide(Plugins::ExtractText(path,
				{ .maxBytes = 256 * 1024, .documents = false, .ocr = false }, {})
											 .text);
			return preview;
		}

		if (auto start = ReadStartOfFile(path); IsBinaryData(start))
		{
			preview.binary = std::move(start);
			return preview;
		}

		preview.isMarkdown = IsMarkdownFile(path);
		preview.text = Utf8ToWide(Plugins::ExtractText(path,
			{ .maxBytes = preview.isMarkdown ? MAX_MARKDOWN_SIZE : MAX_TEXT_SIZE,
				.documents = false,
				.ocr = false },
			{})
									  .text);
	}

	return preview;
}

void DetailsPanelView::UpdateLayout()
{
	RECT client;
	GetClientRect(GetHWND(), &client);

	int margin = Scale(10);
	RECT remaining = client;
	InflateRect(&remaining, -margin, 0);
	m_layout = {};

	// The description is at the top and only takes the height it needs.
	{
		wil::unique_hdc_window hdc = wil::GetDC(GetHWND());
		RECT bounds = remaining;
		bounds.top += Scale(6);
		int height = 0;
		DrawDetails(hdc.get(), bounds, DT_CALCRECT, &height);

		if (height > 0)
		{
			m_layout.details = bounds;
			m_layout.details.bottom =
				bounds.top + (std::min)(height, GetRectHeight(&client) / 2);
			m_layout.header = { client.left, client.top, client.right,
				m_layout.details.bottom + Scale(6) };
			remaining.top = m_layout.header.bottom;
		}
	}

	remaining.top += Scale(6);
	remaining.bottom -= Scale(6);

	// The preview fills the space that's left. A message below it gets the larger part.
	bool showPreviewText =
		!m_preview.text.empty() || !m_preview.binary.empty() || !m_preview.listing.empty();

	if ((m_preview.bitmap || showPreviewText) && remaining.bottom > remaining.top)
	{
		m_layout.preview = remaining;

		if (m_hasMessage)
		{
			m_layout.preview.bottom = remaining.top + GetRectHeight(&remaining) * 2 / 5;
		}

		remaining.top = m_layout.preview.bottom + margin;
	}

	remaining.bottom = client.bottom - margin;

	// Without a minimum height, the text of the message couldn't be read.
	bool showMessage = m_hasMessage && GetRectWidth(&remaining) > 0;

	if (showMessage)
	{
		int minMessageHeight = Scale(120);
		remaining.top = (std::max)(client.top + margin,
			(std::min)(remaining.top, remaining.bottom - minMessageHeight));

		m_layout.preview.bottom = (std::min)(m_layout.preview.bottom, remaining.top);
		m_layout.separator = { client.left, remaining.top, client.right, remaining.top + 1 };
		remaining.top += margin;

		int buttonHeight = (std::max)(Scale(24), GetFontHeight(m_titleFont.get()) + Scale(4));
		RECT row = remaining;
		row.bottom = row.top + buttonHeight;

		m_layout.closeButton = row;
		m_layout.closeButton.left = row.right - buttonHeight;
		m_layout.messageTitle = row;
		m_layout.messageTitle.right = m_layout.closeButton.left - Scale(4);

		m_layout.copyButton = remaining;
		m_layout.copyButton.top = remaining.bottom - buttonHeight;
		m_layout.copyButton.right = remaining.left + buttonHeight * 5 / 2;

		m_layout.message = remaining;
		m_layout.message.top = row.bottom + Scale(6);
		m_layout.message.bottom =
			(std::max)(m_layout.message.top, m_layout.copyButton.top - Scale(6));
	}

	auto place = [](HWND control, const RECT &rect, bool show)
	{
		if (!show)
		{
			// The size is kept, as a rich edit control that's resized to nothing and back can keep
			// showing its text the way it was laid out for the previous size.
			ShowWindow(control, SW_HIDE);
			return;
		}

		SetWindowPos(control, nullptr, rect.left, rect.top, GetRectWidth(&rect),
			GetRectHeight(&rect),
			SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		InvalidateRect(control, nullptr, TRUE);
	};
	place(m_previewControl, m_layout.preview, showPreviewText);
	place(m_messageControl, m_layout.message, showMessage);
	place(m_copyButton, m_layout.copyButton, showMessage);
	place(m_closeButton, m_layout.closeButton, showMessage);

	InvalidateRect(GetHWND(), nullptr, FALSE);
}

void DetailsPanelView::OnPaint()
{
	PAINTSTRUCT ps;
	HDC paintDc = BeginPaint(GetHWND(), &ps);

	RECT client;
	GetClientRect(GetHWND(), &client);

	{
		// Drawing to the window directly would cause it to flicker.
		wil::unique_hdc hdc(CreateCompatibleDC(paintDc));
		wil::unique_hbitmap buffer(
			CreateCompatibleBitmap(paintDc, client.right, (std::max)(client.bottom, 1L)));
		auto selectBuffer = wil::SelectObject(hdc.get(), buffer.get());
		const auto *colors = m_themeManager->GetCurrentColorProvider();

		FillRect(hdc.get(), &client, colors->GetBackgroundBrush());
		SetBkMode(hdc.get(), TRANSPARENT);
		SetTextColor(hdc.get(), colors->GetTextColor());

		// The description has another background, so that it's apart from the preview.
		if (!IsRectEmpty(&m_layout.header))
		{
			LOGBRUSH background = {};
			GetObject(colors->GetBackgroundBrush(), sizeof(background), &background);
			int change = IsDark() ? 18 : -18;
			auto shade = [change](int value) { return std::clamp(value + change, 0, 255); };
			wil::unique_hbrush headerBrush(CreateSolidBrush(RGB(shade(GetRValue(background.lbColor)),
				shade(GetGValue(background.lbColor)), shade(GetBValue(background.lbColor)))));
			FillRect(hdc.get(), &m_layout.header, headerBrush.get());
		}

		if (m_preview.bitmap)
		{
			DrawPreviewBitmap(hdc.get());
		}

		DrawDetails(hdc.get(), m_layout.details, 0, nullptr);

		if (!IsRectEmpty(&m_layout.messageTitle))
		{
			FillRect(hdc.get(), &m_layout.separator, colors->GetBorderBrush());

			auto selectFont = wil::SelectObject(hdc.get(), m_titleFont.get());
			DrawText(hdc.get(), m_messageTitle.c_str(), -1, &m_layout.messageTitle,
				DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
		}

		BitBlt(paintDc, 0, 0, client.right, client.bottom, hdc.get(), 0, 0, SRCCOPY);
	}

	EndPaint(GetHWND(), &ps);
}

// Draws the details or, if additionalFormat contains DT_CALCRECT, only determines their height. The
// first line is the title; the others are joined, so that they take as little room as possible.
void DetailsPanelView::DrawDetails(HDC hdc, RECT rect, UINT additionalFormat, int *height) const
{
	std::wstring title;
	std::wstring others;

	for (size_t i = 0; i < m_details.size(); i++)
	{
		if (i == 0)
		{
			title = m_details[i];
		}
		else if (!m_details[i].empty())
		{
			// A line is only broken between the items, not within one.
			auto item = m_details[i];
			std::ranges::replace(item, L' ', L'\u00a0');
			others += (others.empty() ? L"" : L"  \u00b7  ") + item;
		}
	}

	int top = rect.top;

	for (const auto &[text, font] :
		{ std::pair{ &title, m_titleFont.get() }, std::pair{ &others, m_font.get() } })
	{
		if (text->empty())
		{
			continue;
		}

		auto selectFont = wil::SelectObject(hdc, font);
		constexpr UINT format = DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX;

		RECT lineRect = { rect.left, top, rect.right, rect.bottom };
		RECT measuredRect = lineRect;
		DrawText(hdc, text->c_str(), -1, &measuredRect, format | DT_CALCRECT);

		if (WI_IsFlagClear(additionalFormat, DT_CALCRECT))
		{
			DrawText(hdc, text->c_str(), -1, &lineRect, format);
		}

		top = measuredRect.bottom + Scale(2);
	}

	if (height)
	{
		*height = top - rect.top;
	}
}

// Returns the area of the image: as large as possible, but not larger than the image itself.
RECT DetailsPanelView::GetPreviewBitmapRect() const
{
	BITMAP info;

	if (!m_preview.bitmap || !GetObject(m_preview.bitmap.get(), sizeof(info), &info))
	{
		return {};
	}

	const RECT &area = m_layout.preview;
	int maxWidth = (std::max)(1, static_cast<int>(GetRectWidth(&area)));
	int maxHeight = (std::max)(1, static_cast<int>(GetRectHeight(&area)));

	double scale = (std::min)({ 1.0, static_cast<double>(maxWidth) / info.bmWidth,
		static_cast<double>(maxHeight) / info.bmHeight });
	int width = (std::max)(1, static_cast<int>(info.bmWidth * scale));
	int height = (std::max)(1, static_cast<int>(info.bmHeight * scale));
	int left = area.left + (maxWidth - width) / 2;
	int top = area.top + (maxHeight - height) / 2;
	return { left, top, left + width, top + height };
}

void DetailsPanelView::DrawPreviewBitmap(HDC hdc) const
{
	BITMAP info;
	RECT rect = GetPreviewBitmapRect();

	if (IsRectEmpty(&rect) || !GetObject(m_preview.bitmap.get(), sizeof(info), &info))
	{
		return;
	}

	wil::unique_hdc source(CreateCompatibleDC(hdc));
	auto selectBitmap = wil::SelectObject(source.get(), m_preview.bitmap.get());

	// The bitmaps the shell returns have an alpha channel (which is fully opaque for a photo).
	SetStretchBltMode(hdc, HALFTONE);
	BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

	if (info.bmBitsPixel != 32
		|| !AlphaBlend(hdc, rect.left, rect.top, GetRectWidth(&rect), GetRectHeight(&rect),
			source.get(), 0, 0, info.bmWidth, info.bmHeight, blend))
	{
		StretchBlt(hdc, rect.left, rect.top, GetRectWidth(&rect), GetRectHeight(&rect),
			source.get(), 0, 0, info.bmWidth, info.bmHeight, SRCCOPY);
	}
}
