// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "FontHelper.h"
#include "Config.h"
#include "../Helper/DpiCompatibility.h"

bool operator==(const LOGFONT &first, const LOGFONT &second)
{
	return first.lfHeight == second.lfHeight && first.lfWidth == second.lfWidth
		&& first.lfEscapement == second.lfEscapement && first.lfOrientation == second.lfOrientation
		&& first.lfWeight == second.lfWeight && first.lfItalic == second.lfItalic
		&& first.lfUnderline == second.lfUnderline && first.lfStrikeOut == second.lfStrikeOut
		&& first.lfCharSet == second.lfCharSet && first.lfOutPrecision == second.lfOutPrecision
		&& first.lfClipPrecision == second.lfClipPrecision && first.lfQuality == second.lfQuality
		&& first.lfPitchAndFamily == second.lfPitchAndFamily
		&& lstrcmp(first.lfFaceName, second.lfFaceName) == 0;
}

wil::unique_hfont CreateFontFromNameAndSize(const std::wstring &name, int size, HWND hwnd)
{
	LOGFONT logFont = {};
	logFont.lfHeight = -DpiCompatibility::GetInstance().PointsToPixels(hwnd, size);
	logFont.lfWeight = FW_NORMAL;
	logFont.lfCharSet = DEFAULT_CHARSET;
	logFont.lfOutPrecision = OUT_DEFAULT_PRECIS;
	logFont.lfClipPrecision = CLIP_DEFAULT_PRECIS;
	logFont.lfQuality = DEFAULT_QUALITY;
	logFont.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
	StringCchCopy(logFont.lfFaceName, std::size(logFont.lfFaceName), name.c_str());
	return wil::unique_hfont(CreateFontIndirect(&logFont));
}

wil::unique_hfont CreateMainFont(const Config *config, HWND hwnd)
{
	if (const auto &mainFont = config->mainFont.get())
	{
		return CreateFontFromNameAndSize(mainFont->GetName(), mainFont->GetSize(), hwnd);
	}

	NONCLIENTMETRICS metrics = {};
	metrics.cbSize = sizeof(metrics);
	auto &dpiCompatibility = DpiCompatibility::GetInstance();
	dpiCompatibility.SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics,
		0, dpiCompatibility.GetDpiForWindow(hwnd));
	return wil::unique_hfont(CreateFontIndirect(&metrics.lfMessageFont));
}

std::wstring GetMonospaceFontName(const Config *config, const std::wstring &defaultName)
{
	const auto &mainFont = config->mainFont.get();
	return mainFont && IsMonospaceFont(mainFont->GetName()) ? mainFont->GetName() : defaultName;
}

bool IsMonospaceFont(const std::wstring &name)
{
	LOGFONT font = {};
	font.lfCharSet = DEFAULT_CHARSET;

	if (FAILED(StringCchCopy(font.lfFaceName, std::size(font.lfFaceName), name.c_str())))
	{
		return false;
	}

	bool isMonospace = false;
	auto hdc = wil::GetDC(nullptr);
	EnumFontFamiliesEx(hdc.get(), &font,
		[](const LOGFONT *, const TEXTMETRIC *metrics, DWORD, LPARAM data)
		{
			// Despite its name, this flag is set if the characters have different widths.
			*reinterpret_cast<bool *>(data) =
				WI_IsFlagClear(metrics->tmPitchAndFamily, TMPF_FIXED_PITCH);
			return 0;
		},
		reinterpret_cast<LPARAM>(&isMonospace), 0);
	return isMonospace;
}

int GetFontHeight(HFONT font)
{
	auto hdc = wil::GetDC(nullptr);
	auto selectFont = wil::SelectObject(hdc.get(), font);
	TEXTMETRIC metrics = {};
	GetTextMetrics(hdc.get(), &metrics);
	return metrics.tmHeight;
}
