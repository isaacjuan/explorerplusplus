// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#pragma once

#include "OptionsPage.h"

class AiOptionsPage : public OptionsPage
{
public:
	AiOptionsPage(HWND parent, const ResourceLoader *resourceLoader, Config *config,
		SettingChangedCallback settingChangedCallback, HWND tooltipWindow);

	void SaveSettings() override;

private:
	std::unique_ptr<ResizableDialogHelper> InitializeResizeDialogHelper() override;
	void InitializeControls() override;

	void OnCommand(WPARAM wParam, LPARAM lParam) override;

	void UpdatePresetFromFields();
	void OnPresetChanged();

	// Values entered by the user while the "Custom" preset is selected. These are restored when the
	// user switches back to "Custom" from one of the predefined presets.
	std::wstring m_customEndpoint;
	std::wstring m_customModel;

	int m_currentPresetIndex = 0;
	bool m_initializing = false;
};
