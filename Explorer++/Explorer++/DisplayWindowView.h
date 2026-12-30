// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "DetailsPanelView.h"
#include "ViewBase.h"
#include <boost/signals2.hpp>
#include <wil/com.h>
#include <wil/resource.h>
#include <gdiplus.h>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

struct Config;
class DisplayWindowViewDelegate;

class DisplayWindowView : public ViewBase
{
public:
	enum class ResizeDimension
	{
		Width,
		Height
	};

	using ResizeRequestedCallback = std::function<void(ResizeDimension dimension, int updatedSize)>;

	// runtime and themeManager are needed for the details panel. Without them, the window looks the same
	// in every position.
	DisplayWindowView(HWND parent, const Config *config, const Runtime *runtime = nullptr,
		const ThemeManager *themeManager = nullptr);
	~DisplayWindowView();

	bool IsDetailsPanelVisible() const;

	// Shows details of something that isn't selected in the file list, e.g. a file of a server, until
	// ShowLocalDetails is called.
	void ShowOtherDetails(const std::vector<std::wstring> &lines, const std::wstring &previewFile);
	void ShowLocalDetails();

	void SetDelegate(DisplayWindowViewDelegate *delegate);

	void SetFolderIconIndex(int iconIndex);
	void BufferText(const std::wstring &text);
	void ClearBuffer();
	void SetThumbnail(const std::wstring &filePath);
	void ClearThumbnail();

	// Shows a message in the details panel. Returns false if the panel isn't visible, which is the case
	// when the display window is hidden, or docked to the bottom.
	bool ShowMessage(const std::wstring &title, const std::wstring &text);
	bool ShowChanges(const std::wstring &title, const std::vector<Git::ChangedLine> &changes);

	void OnThemeChanged();

	void SetResizeRequestedCallback(ResizeRequestedCallback callback);

private:
	static inline const Gdiplus::Color BORDER_COLOUR{ 128, 128, 128 };

	static constexpr wchar_t CLASS_NAME[] = L"Explorer++DisplayWindowClass";

	struct ThumbnailEntry
	{
		void *pdw;
		BOOL bCancelled;
	};

	static HWND CreateDisplayWindow(HWND parent);
	static ATOM RegisterDisplayWindowClass();

	LRESULT CALLBACK WndProc(HWND displayWindow, UINT msg, WPARAM wParam, LPARAM lParam);

	LONG OnMouseMove(LPARAM lParam);
	void OnLButtonDown(LPARAM lParam);
	void OnShowContextMenu(const POINT &ptScreen);
	void PaintText(HDC, unsigned int);
	void TransparentTextOut(HDC hdc, const TCHAR *text, RECT *prcText);
	void DrawThumbnail(HDC hdcMem);

	void Draw(HDC hdc, RECT *rc, RECT *updateRect);
	void DrawBackground(HDC hdcMem, RECT *rc);

	void ExtractThumbnailImage();
	static DWORD WINAPI ThreadExtractThumbnailImage(LPVOID lpParameter);
	void ExtractThumbnailImageInternal(ThumbnailEntry *pte);
	void CancelThumbnailExtraction();

	void UpdateDetailsPanel();
	void UpdateDetailsPanelFont();
	void InvalidateWindow();
	void OnFontConfigChanged();

	DisplayWindowViewDelegate *m_delegate = nullptr;
	const Config *const m_config;
	const ThemeManager *const m_themeManager;

	std::vector<boost::signals2::scoped_connection> m_connections;

	// Fills the window when it's docked to the right, apart from the edge that's used to resize it.
	std::unique_ptr<DetailsPanelView> m_detailsPanel;

	// While set, the details panel shows something else than the local selection.
	bool m_showingOtherDetails = false;
	std::wstring m_localPreviewFile;

	wil::com_ptr_nothrow<IImageList> m_systemImageList;
	int m_folderIconWidth;
	int m_folderIconHeight;
	std::optional<int> m_folderIconIndex;
	int m_defaultFolderIconIndex;

	wil::unique_hfont m_font;

	/* Text drawing attributes. */
	unsigned int m_LineSpacing;
	unsigned int m_LeftIndent;

	/* Text buffers (for internal redrawing operations). */
	std::vector<std::wstring> m_lines;
	std::wstring m_thumbnailImageFile;
	BOOL m_bSizing;

	int m_iImageWidth;
	int m_iImageHeight;

	/* Thumbnails. */
	CRITICAL_SECTION m_csDWThumbnails;
	HBITMAP m_hbmThumbnail;
	BOOL m_bShowThumbnail;
	BOOL m_bThumbnailExtracted;
	BOOL m_bThumbnailExtractionFailed;
	std::vector<ThumbnailEntry> m_thumbnailEntries;

	int m_xColumnFinal;

	ResizeRequestedCallback m_resizeRequestedCallback;
};
