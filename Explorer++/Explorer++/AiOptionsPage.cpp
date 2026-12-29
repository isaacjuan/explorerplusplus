// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "AiOptionsPage.h"
#include "Config.h"
#include "MainResource.h"
#include "ResourceLoader.h"
#include "../Helper/ResizableDialogHelper.h"
#include "../Helper/WindowHelper.h"
#include <array>
#include <cwctype>
#include <string_view>

namespace
{

constexpr size_t CUSTOM_PRESET_INDEX = 0;

struct AiPreset
{
	UINT nameResourceId;

	// A null endpoint/model marks the "Custom" entry, which doesn't change the fields by itself.
	const wchar_t *endpoint;
	const wchar_t *model;
};

constexpr std::array<AiPreset, 3> AI_PRESETS = { {
	{ IDS_OPTIONS_AI_PRESET_CUSTOM, nullptr, nullptr },
	{ IDS_OPTIONS_AI_PRESET_DEEPSEEK, L"https://api.deepseek.com", L"deepseek-chat" },
	{ IDS_OPTIONS_AI_PRESET_OLLAMA, L"http://127.0.0.1:11434/v1", L"qwen4:35b-a3b" },
} };

std::wstring NormalizeEndpoint(std::wstring_view input)
{
	size_t start = 0;
	size_t end = input.size();

	while (start < end && std::iswspace(input[start]))
	{
		start++;
	}

	while (end > start && std::iswspace(input[end - 1]))
	{
		end--;
	}

	std::wstring result(input.substr(start, end - start));

	while (!result.empty() && result.back() == L'/')
	{
		result.pop_back();
	}

	for (auto &character : result)
	{
		character = static_cast<wchar_t>(std::towlower(character));
	}

	return result;
}

// Returns the index of the preset matching the supplied endpoint, or CUSTOM_PRESET_INDEX if none
// match. Presets are matched on the endpoint only, so that the model can still be changed (e.g. to
// deepseek-reasoner) without losing the preset selection.
int FindPresetIndexForEndpoint(const std::wstring &endpoint)
{
	auto normalized = NormalizeEndpoint(endpoint);

	if (normalized == L"https://api.deepseek.com" || normalized == L"https://api.deepseek.com/v1")
	{
		return 1;
	}

	if (normalized == L"http://127.0.0.1:11434/v1" || normalized == L"http://localhost:11434/v1")
	{
		return 2;
	}

	return static_cast<int>(CUSTOM_PRESET_INDEX);
}

}

AiOptionsPage::AiOptionsPage(HWND parent, const ResourceLoader *resourceLoader, Config *config,
	SettingChangedCallback settingChangedCallback, HWND tooltipWindow) :
	OptionsPage(IDD_OPTIONS_AI, IDS_OPTIONS_AI_TITLE, parent, resourceLoader, config,
		settingChangedCallback, tooltipWindow)
{
}

std::unique_ptr<ResizableDialogHelper> AiOptionsPage::InitializeResizeDialogHelper()
{
	std::vector<ResizableDialogControl> controls;
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_STATIC_AI_PRESET), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_COMBO_AI_PRESET), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_STATIC_AI_ENDPOINT), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_EDIT_AI_ENDPOINT), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_STATIC_AI_MODEL), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_EDIT_AI_MODEL), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_STATIC_AI_APIKEY), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_EDIT_AI_APIKEY), MovingType::None,
		SizingType::Horizontal);
	controls.emplace_back(GetDlgItem(GetDialog(), IDC_STATIC_AI_NOTE), MovingType::None,
		SizingType::Horizontal);
	return std::make_unique<ResizableDialogHelper>(GetDialog(), controls);
}

void AiOptionsPage::InitializeControls()
{
	m_initializing = true;

	SetDlgItemText(GetDialog(), IDC_STATIC_AI_PRESET,
		m_resourceLoader->LoadString(IDS_OPTIONS_AI_PRESET_LABEL).c_str());
	SetDlgItemText(GetDialog(), IDC_STATIC_AI_ENDPOINT,
		m_resourceLoader->LoadString(IDS_OPTIONS_AI_ENDPOINT_LABEL).c_str());
	SetDlgItemText(GetDialog(), IDC_STATIC_AI_MODEL,
		m_resourceLoader->LoadString(IDS_OPTIONS_AI_MODEL_LABEL).c_str());
	SetDlgItemText(GetDialog(), IDC_STATIC_AI_APIKEY,
		m_resourceLoader->LoadString(IDS_OPTIONS_AI_APIKEY_LABEL).c_str());
	SetDlgItemText(GetDialog(), IDC_STATIC_AI_NOTE,
		m_resourceLoader->LoadString(IDS_OPTIONS_AI_NOTE).c_str());

	HWND presetCombo = GetDlgItem(GetDialog(), IDC_COMBO_AI_PRESET);

	for (const auto &preset : AI_PRESETS)
	{
		auto name = m_resourceLoader->LoadString(preset.nameResourceId);
		SendMessage(presetCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
	}

	SetDlgItemText(GetDialog(), IDC_EDIT_AI_ENDPOINT, m_config->aiEndpoint.c_str());
	SetDlgItemText(GetDialog(), IDC_EDIT_AI_MODEL, m_config->aiModel.c_str());
	SetDlgItemText(GetDialog(), IDC_EDIT_AI_APIKEY, m_config->aiApiKey.c_str());

	m_currentPresetIndex = FindPresetIndexForEndpoint(m_config->aiEndpoint);
	SendMessage(presetCombo, CB_SETCURSEL, m_currentPresetIndex, 0);

	// Initial values for the "Custom" preset: if the current settings don't match a predefined
	// preset, these are what the user configured. Otherwise they act as a sensible starting point.
	m_customEndpoint = m_config->aiEndpoint;
	m_customModel = m_config->aiModel;

	m_initializing = false;
}

void AiOptionsPage::OnCommand(WPARAM wParam, LPARAM lParam)
{
	UNREFERENCED_PARAMETER(lParam);

	if (m_initializing)
	{
		return;
	}

	switch (HIWORD(wParam))
	{
	case CBN_SELCHANGE:
		if (LOWORD(wParam) == IDC_COMBO_AI_PRESET)
		{
			OnPresetChanged();
		}
		break;

	case EN_CHANGE:
		switch (LOWORD(wParam))
		{
		case IDC_EDIT_AI_ENDPOINT:
		case IDC_EDIT_AI_MODEL:
			UpdatePresetFromFields();
			m_settingChangedCallback();
			break;

		case IDC_EDIT_AI_APIKEY:
			m_settingChangedCallback();
			break;
		}
		break;
	}
}

void AiOptionsPage::UpdatePresetFromFields()
{
	std::wstring endpoint = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_ENDPOINT));
	std::wstring model = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_MODEL));

	int index = FindPresetIndexForEndpoint(endpoint);

	if (m_currentPresetIndex == static_cast<int>(CUSTOM_PRESET_INDEX)
		|| index == static_cast<int>(CUSTOM_PRESET_INDEX))
	{
		m_customEndpoint = endpoint;
		m_customModel = model;
	}

	if (index != m_currentPresetIndex)
	{
		m_currentPresetIndex = index;
		SendMessage(GetDlgItem(GetDialog(), IDC_COMBO_AI_PRESET), CB_SETCURSEL, index, 0);
	}
}

void AiOptionsPage::OnPresetChanged()
{
	HWND presetCombo = GetDlgItem(GetDialog(), IDC_COMBO_AI_PRESET);
	int index = static_cast<int>(SendMessage(presetCombo, CB_GETCURSEL, 0, 0));

	if (index < 0 || index >= static_cast<int>(AI_PRESETS.size()))
	{
		return;
	}

	if (index == m_currentPresetIndex)
	{
		return;
	}

	if (m_currentPresetIndex == static_cast<int>(CUSTOM_PRESET_INDEX))
	{
		// Remember the custom values, so that they can be restored when "Custom" is selected again.
		m_customEndpoint = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_ENDPOINT));
		m_customModel = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_MODEL));
	}

	m_currentPresetIndex = index;

	const auto &preset = AI_PRESETS[index];
	std::wstring endpoint = preset.endpoint ? preset.endpoint : m_customEndpoint;
	std::wstring model = preset.model ? preset.model : m_customModel;

	// The API key is left untouched: the Ollama preset doesn't need one, while the DeepSeek key can
	// stay saved when switching between presets.
	SetDlgItemText(GetDialog(), IDC_EDIT_AI_ENDPOINT, endpoint.c_str());
	SetDlgItemText(GetDialog(), IDC_EDIT_AI_MODEL, model.c_str());

	m_settingChangedCallback();
}

void AiOptionsPage::SaveSettings()
{
	m_config->aiEndpoint = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_ENDPOINT));
	m_config->aiModel = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_MODEL));
	m_config->aiApiKey = GetWindowString(GetDlgItem(GetDialog(), IDC_EDIT_AI_APIKEY));
}
