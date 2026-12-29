// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "TerminalOutputFilter.h"
#include <algorithm>

TerminalOutputFilter::TerminalOutputFilter(const std::wstring &markerId) :
	m_prefix(L"\x1b]9009;" + markerId + L";")
{
}

TerminalOutputFilter::Result TerminalOutputFilter::Process(std::string_view data)
{
	std::wstring text = std::move(m_incompleteSequence) + Decode(data);
	m_incompleteSequence.clear();

	Result result;
	size_t position = 0;

	while (position < text.size())
	{
		size_t start = text.find(L'\x1b', position);

		if (start == std::wstring::npos)
		{
			break;
		}

		result.text.append(text, position, start - position);
		position = start;

		auto candidate = std::wstring_view(text).substr(start);

		if (candidate.size() < m_prefix.size() && m_prefix.starts_with(candidate))
		{
			m_incompleteSequence = candidate;
			return result;
		}

		if (!candidate.starts_with(m_prefix))
		{
			result.text += text[position++];
			continue;
		}

		// The sequence ends with either BEL or ESC and a backslash.
		auto content = candidate.substr(m_prefix.size());
		size_t end = content.find_first_of(L"\x07\x1b");
		bool endsWithEscape = end != std::wstring_view::npos && content[end] == L'\x1b';

		if (end == std::wstring_view::npos || (endsWithEscape && end + 1 == content.size()))
		{
			if (candidate.size() <= MAX_SEQUENCE_LENGTH)
			{
				m_incompleteSequence = candidate;
				return result;
			}

			result.text += text[position++];
			continue;
		}

		auto value = content.substr(0, end);

		if (value.size() >= 2 && value[1] == ';')
		{
			result.prompts.push_back({ std::wstring(value.substr(2)), value[0] == '1' });
		}

		position = start + m_prefix.size() + end + (endsWithEscape ? 2 : 1);
	}

	result.text.append(text, position);
	return result;
}

std::wstring TerminalOutputFilter::Decode(std::string_view data)
{
	std::string bytes = std::move(m_incompleteCharacter) + std::string(data);
	m_incompleteCharacter.clear();

	// A null character would end the text early, as the terminal takes a null-terminated string.
	std::erase(bytes, '\0');

	// Leave out a character at the end that isn't complete yet.
	size_t size = bytes.size();

	for (size_t i = 1; i <= (std::min)(size, size_t{ 3 }); i++)
	{
		auto byte = static_cast<unsigned char>(bytes[size - i]);

		if ((byte & 0xc0) == 0x80)
		{
			continue;
		}

		size_t length = byte >= 0xf0 ? 4 : byte >= 0xe0 ? 3 : byte >= 0xc0 ? 2 : 1;

		if (length > i)
		{
			m_incompleteCharacter = bytes.substr(size - i);
			bytes.resize(size - i);
		}

		break;
	}

	if (bytes.empty())
	{
		return {};
	}

	auto length = static_cast<int>(bytes.size());
	std::wstring text(MultiByteToWideChar(CP_UTF8, 0, bytes.data(), length, nullptr, 0), '\0');
	MultiByteToWideChar(CP_UTF8, 0, bytes.data(), length, text.data(),
		static_cast<int>(text.size()));
	return text;
}
