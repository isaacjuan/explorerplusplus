// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "SshUrl.h"
#include <algorithm>
#include <optional>

namespace Ssh
{

namespace
{

bool IsAsciiLetterOrDigit(wchar_t character)
{
	return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z')
		|| (character >= '0' && character <= '9');
}

bool HasControlCharacter(std::wstring_view text)
{
	return std::ranges::any_of(text,
		[](wchar_t character) { return character < 0x20 || character == 0x7F; });
}

std::wstring ToLowerAscii(std::wstring_view text)
{
	std::wstring result(text);

	for (auto &character : result)
	{
		if (character >= 'A' && character <= 'Z')
		{
			character += 'a' - 'A';
		}
	}

	return result;
}

std::wstring_view Trim(std::wstring_view text)
{
	constexpr std::wstring_view whitespace = L" \t\r\n";
	auto start = text.find_first_not_of(whitespace);

	if (start == std::wstring_view::npos)
	{
		return {};
	}

	return text.substr(start, text.find_last_not_of(whitespace) - start + 1);
}

// A host name can't start with "-", so that it can never be read as an option.
bool IsValidHostName(std::wstring_view host)
{
	return !host.empty() && host.front() != '-'
		&& std::ranges::all_of(host,
			[](wchar_t character)
			{
				return IsAsciiLetterOrDigit(character) || character == '.' || character == '-'
					|| character == '_';
			});
}

bool IsValidIpv6Address(std::wstring_view host)
{
	// The part after "%" is the zone, i.e. the name or number of a network adapter.
	auto zoneStart = host.find('%');
	auto address = host.substr(0, zoneStart);

	if (std::ranges::count(address, ':') < 2
		|| !std::ranges::all_of(address,
			[](wchar_t character)
			{
				return (character >= '0' && character <= '9')
					|| (character >= 'a' && character <= 'f')
					|| (character >= 'A' && character <= 'F') || character == ':'
					|| character == '.';
			}))
	{
		return false;
	}

	return zoneStart == std::wstring_view::npos || IsValidHostName(host.substr(zoneStart + 1));
}

std::optional<uint16_t> ParsePort(std::wstring_view text)
{
	if (text.empty() || text.size() > 5)
	{
		return std::nullopt;
	}

	uint32_t port = 0;

	for (auto character : text)
	{
		if (character < '0' || character > '9')
		{
			return std::nullopt;
		}

		port = port * 10 + (character - '0');
	}

	if (port == 0 || port > UINT16_MAX)
	{
		return std::nullopt;
	}

	return static_cast<uint16_t>(port);
}

std::optional<UrlError> ParseHostAndPort(std::wstring_view text, Url &url)
{
	std::wstring_view host = text;
	std::optional<std::wstring_view> port;
	bool isIpv6 = false;

	if (text.starts_with('['))
	{
		auto end = text.find(']');

		if (end == std::wstring_view::npos)
		{
			return UrlError::InvalidHost;
		}

		host = text.substr(1, end - 1);
		isIpv6 = true;

		auto rest = text.substr(end + 1);

		if (!rest.empty())
		{
			if (!rest.starts_with(':'))
			{
				return UrlError::InvalidHost;
			}

			port = rest.substr(1);
		}
	}
	else if (std::ranges::count(text, ':') > 1)
	{
		// An IPv6 address without brackets can't be followed by a port.
		isIpv6 = true;
	}
	else if (auto separator = text.find(':'); separator != std::wstring_view::npos)
	{
		host = text.substr(0, separator);
		port = text.substr(separator + 1);
	}

	if (isIpv6 ? !IsValidIpv6Address(host) : !IsValidHostName(host))
	{
		return UrlError::InvalidHost;
	}

	url.host = ToLowerAscii(host);

	if (port)
	{
		auto parsedPort = ParsePort(*port);

		if (!parsedPort)
		{
			return UrlError::InvalidPort;
		}

		url.port = *parsedPort;
	}

	return std::nullopt;
}

}

std::variant<Url, UrlError> ParseUrl(std::wstring_view text)
{
	auto remaining = Trim(text);

	if (remaining.empty())
	{
		return UrlError::Empty;
	}

	if (auto schemeEnd = remaining.find(L"://"); schemeEnd != std::wstring_view::npos)
	{
		auto scheme = ToLowerAscii(remaining.substr(0, schemeEnd));

		if (scheme != L"ssh" && scheme != L"sftp")
		{
			return UrlError::UnsupportedScheme;
		}

		remaining.remove_prefix(schemeEnd + 3);
	}

	Url url;
	auto pathStart = remaining.find('/');
	auto authority = remaining.substr(0, pathStart);

	if (pathStart != std::wstring_view::npos)
	{
		url.path = remaining.substr(pathStart);

		if (HasControlCharacter(url.path))
		{
			return UrlError::InvalidPath;
		}
	}

	if (auto userEnd = authority.rfind('@'); userEnd != std::wstring_view::npos)
	{
		auto user = authority.substr(0, userEnd);

		if (user.find(':') != std::wstring_view::npos)
		{
			return UrlError::PasswordInAddress;
		}

		if (user.empty() || HasControlCharacter(user))
		{
			return UrlError::InvalidUser;
		}

		url.user = user;
		authority.remove_prefix(userEnd + 1);
	}

	if (auto error = ParseHostAndPort(authority, url))
	{
		return *error;
	}

	return url;
}

std::wstring JoinRemotePath(std::wstring_view directory, std::wstring_view name)
{
	std::wstring path(directory);

	if (!path.empty() && !path.ends_with('/'))
	{
		path += '/';
	}

	path += name;
	return path;
}

std::wstring GetRemoteParentPath(std::wstring_view path)
{
	while (path.size() > 1 && path.ends_with('/'))
	{
		path.remove_suffix(1);
	}

	auto separator = path.rfind('/');

	if (separator == std::wstring_view::npos)
	{
		return std::wstring(path);
	}

	return std::wstring(path.substr(0, separator == 0 ? 1 : separator));
}

}
