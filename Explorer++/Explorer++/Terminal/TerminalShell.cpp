// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalShell.h"
#include "TerminalError.h"
#include "../../Helper/StringHelper.h"
#include <wil/resource.h>
#include <wil/stl.h>
#include <wil/win32_helpers.h>
#include <appmodel.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <ShlObj.h>
#include <algorithm>
#include <filesystem>
#include <format>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace TerminalShellHelper
{

namespace
{

constexpr size_t MARKER_ID_LENGTH = 32;

std::wstring GetKnownFolder(REFKNOWNFOLDERID folderId)
{
	wil::unique_cotaskmem_string path;

	if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &path)))
	{
		return {};
	}

	return path.get();
}

// Returns the location of PowerShell 7 if it was installed from the Microsoft Store.
std::wstring GetPackagedPowerShellPath()
{
	// These functions aren't available on Windows 7.
	auto *kernel32 = GetModuleHandle(L"kernel32.dll");
	auto getPackages = reinterpret_cast<decltype(&GetPackagesByPackageFamily)>(
		GetProcAddress(kernel32, "GetPackagesByPackageFamily"));
	auto getPath = reinterpret_cast<decltype(&GetPackagePathByFullName)>(
		GetProcAddress(kernel32, "GetPackagePathByFullName"));

	if (!getPackages || !getPath)
	{
		return {};
	}

	constexpr wchar_t familyName[] = L"Microsoft.PowerShell_8wekyb3d8bbwe";
	UINT32 count = 0;
	UINT32 length = 0;

	if (getPackages(familyName, &count, nullptr, &length, nullptr) != ERROR_INSUFFICIENT_BUFFER)
	{
		return {};
	}

	std::vector<PWSTR> names(count);
	std::vector<wchar_t> buffer(length);

	if (getPackages(familyName, &count, names.data(), &length, buffer.data()) != ERROR_SUCCESS
		|| count == 0)
	{
		return {};
	}

	wchar_t path[MAX_PATH];
	UINT32 pathLength = static_cast<UINT32>(std::size(path));

	if (getPath(names[0], &pathLength, path) != ERROR_SUCCESS)
	{
		return {};
	}

	return std::wstring(path) + L"\\pwsh.exe";
}

// Only locations that can't be changed without administrator rights are used (so PATH isn't
// searched), as one of these programs may be started as an administrator.
std::vector<std::wstring> GetPowerShellPaths()
{
	std::vector<std::wstring> paths;

	for (const auto &path : { GetKnownFolder(FOLDERID_ProgramFiles) + L"\\PowerShell\\7\\pwsh.exe",
			 GetPackagedPowerShellPath() })
	{
		std::error_code error;

		if (!path.empty() && std::filesystem::exists(path, error))
		{
			paths.push_back(path);
		}
	}

	paths.push_back(
		GetKnownFolder(FOLDERID_System) + L"\\WindowsPowerShell\\v1.0\\powershell.exe");
	return paths;
}

// This can't contain a double quote, as it's part of a command line.
std::wstring BuildPowerShellSetup(const std::wstring &markerId)
{
	return LR"(
$global:__eppKey = '0';
try {
  Set-PSReadLineKeyHandler -Chord F24 -ScriptBlock {
    $line = $null; $cursor = $null;
    [Microsoft.PowerShell.PSConsoleReadLine]::GetBufferState([ref]$line, [ref]$cursor);
    [Microsoft.PowerShell.PSConsoleReadLine]::RevertLine();
    try {
      $path = [Text.Encoding]::Unicode.GetString([Convert]::FromBase64String($line));
      Set-Location -LiteralPath $path -ErrorAction Stop
    } catch { }
    [Microsoft.PowerShell.PSConsoleReadLine]::InvokePrompt()
  };
  $global:__eppKey = '1'
} catch { }
$global:__eppPrompt = $function:prompt;
$global:__eppStarted = $false;
function global:prompt {
  if (-not $global:__eppStarted) { $global:__eppStarted = $true; Clear-History }
  $text = -join (& $global:__eppPrompt);
  $path = (Get-Location -PSProvider FileSystem).ProviderPath;
  [string][char]27 + ']9009;)"
		+ markerId + LR"(;' + $global:__eppKey + ';' + $path + [char]7 + $text
})";
}

std::wstring ToSingleLine(std::wstring text)
{
	std::ranges::replace(text, '\n', ' ');
	std::erase(text, '\r');
	return text;
}

std::wstring EncodeBase64(const std::wstring &text)
{
	auto *data = reinterpret_cast<const BYTE *>(text.data());
	auto size = static_cast<DWORD>(text.size() * sizeof(wchar_t));
	constexpr DWORD flags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
	DWORD length = 0;
	TerminalError::ThrowLastErrorIfFalse(CryptBinaryToString(data, size, flags, nullptr, &length));
	std::wstring encoded(length, '\0');
	TerminalError::ThrowLastErrorIfFalse(CryptBinaryToString(data, size, flags, encoded.data(), &length));
	encoded.resize(length);
	return encoded;
}

std::wstring QuoteForPowerShell(const std::wstring &text)
{
	std::wstring quoted = L"'";

	for (wchar_t c : text)
	{
		quoted += c;

		// PowerShell treats typographic quotes the same as a normal quote.
		if (c == '\'' || (c >= 0x2018 && c <= 0x201b))
		{
			quoted += c;
		}
	}

	return quoted + L"'";
}

}

std::wstring GetEnvironmentValue(const std::wstring &name)
{
	std::wstring value(32767, '\0');
	value.resize(GetEnvironmentVariable(name.c_str(), value.data(),
		static_cast<DWORD>(value.size())));
	return value;
}

std::wstring CreateMarkerId()
{
	BYTE data[MARKER_ID_LENGTH / 2];
	TerminalError::ThrowIfFailed(HRESULT_FROM_NT(
		BCryptGenRandom(nullptr, data, sizeof(data), BCRYPT_USE_SYSTEM_PREFERRED_RNG)));

	std::wstring markerId;

	for (BYTE value : data)
	{
		markerId += std::format(L"{:02x}", value);
	}

	return markerId;
}

bool IsValidMarkerId(const std::wstring &markerId)
{
	return markerId.size() == MARKER_ID_LENGTH
		&& std::ranges::all_of(markerId,
			[](wchar_t c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::vector<Command> BuildCommands(TerminalShell shell, const std::wstring &markerId)
{
	std::vector<Command> commands;

	// This shell isn't a program on this computer.
	if (shell == TerminalShell::Ssh)
	{
		return commands;
	}

	if (shell == TerminalShell::CommandPrompt)
	{
		auto prompt = GetEnvironmentValue(L"PROMPT");

		if (prompt.empty())
		{
			prompt = L"$P$G";
		}

		auto application = GetKnownFolder(FOLDERID_System) + L"\\cmd.exe";
		commands.push_back({ application, L"\"" + application + L"\"",
			{ { L"PROMPT", L"$E]9009;" + markerId + L";0;$P$E\\" + prompt } } });
		return commands;
	}

	auto setup = ToSingleLine(BuildPowerShellSetup(markerId));

	for (const auto &application : GetPowerShellPaths())
	{
		commands.push_back({ application,
			L"\"" + application + L"\" -NoLogo -NoExit -Command \"" + setup + L"\"", {} });
	}

	return commands;
}

std::optional<std::pair<std::string, std::string>> BuildRemoteShellSetup(
	const std::string &loginShell, const std::wstring &markerId)
{
	auto name = loginShell.substr(loginShell.find_last_of('/') + 1);

	if (!loginShell.starts_with('/') || (name != "bash" && name != "zsh")
		|| !IsValidMarkerId(markerId))
	{
		return std::nullopt;
	}

	// A valid ID only has characters that are the same in every encoding.
	auto id = WideToUtf8(markerId);

	// The space at the start keeps the command out of the history of most shells.
	std::string command = " __epp_prompt() { local s=$?; printf '\\033]9009;" + id
		+ ";0;%s\\007' \"$PWD\"; return $s; }; ";

	if (name == "bash")
	{
		command += "PROMPT_COMMAND=\"__epp_prompt${PROMPT_COMMAND:+;$PROMPT_COMMAND}\"\r";
	}
	else
	{
		command += "precmd_functions=(__epp_prompt $precmd_functions)\r";
	}

	return std::pair{ command, "\x1b]9009;" + id + ";" };
}

std::optional<std::wstring> BuildChangeDirectoryInput(TerminalShell shell, const std::wstring &path,
	bool canUseKey)
{
	auto isUnsafe = [](wchar_t c) { return c < 0x20 || c == '"' || (c >= 0x7f && c <= 0x9f); };

	// The path is one of the server. Within single quotes, the shell takes every other character as
	// it is. The replacement character means the name couldn't be read, so it's not the real one.
	if (shell == TerminalShell::Ssh)
	{
		auto isUnsafeOnServer = [](wchar_t c)
		{ return c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0xfffd; };

		if (!path.starts_with(L'/') || std::ranges::any_of(path, isUnsafeOnServer))
		{
			return std::nullopt;
		}

		std::wstring quoted;

		for (wchar_t c : path)
		{
			quoted += c == '\'' ? std::wstring(L"'\\''") : std::wstring(1, c);
		}

		return L" cd -- '" + quoted + L"'\r";
	}

	if (path.empty() || std::ranges::any_of(path, isUnsafe))
	{
		return std::nullopt;
	}

	if (shell == TerminalShell::CommandPrompt)
	{
		// cmd.exe can't use a network path as its directory. It also replaces text between percent
		// signs, even within quotes, and there's no way to prevent that.
		if (path.starts_with(L"\\\\") || path.find(L'%') != std::wstring::npos)
		{
			return std::nullopt;
		}

		return L"cd /d \"" + path + L"\"\r";
	}

	if (canUseKey)
	{
		// The key is F24. This is the format in which Windows Terminal sends keys to the console.
		return EncodeBase64(path) + L"\x1b[135;0;0;1;0;1_\x1b[135;0;0;0;0;1_";
	}

	return L"Set-Location -LiteralPath " + QuoteForPowerShell(path) + L"\r";
}

}
