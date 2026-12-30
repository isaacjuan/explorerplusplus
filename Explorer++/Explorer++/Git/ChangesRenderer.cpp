// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Git/ChangesRenderer.h"
#include "RtfHelper.h"
#include <algorithm>
#include <format>

namespace Git
{

namespace
{

constexpr int TAB_SIZE = 4;

// The position in the color table.
int GetColorIndex(ChangedLineType type)
{
	switch (type)
	{
	case ChangedLineType::Added:
		return 2;

	case ChangedLineType::Deleted:
		return 3;

	case ChangedLineType::Section:
		return 4;

	default:
		return 1;
	}
}

std::wstring GetPrefix(ChangedLineType type)
{
	switch (type)
	{
	case ChangedLineType::Added:
		return L"+";

	case ChangedLineType::Deleted:
		return L"-";

	case ChangedLineType::Unchanged:
		return L" ";

	default:
		return L"";
	}
}

// The width of a character is rounded to pixels in a way that depends on the font and its size. So tab
// stops wouldn't always match the text.
std::wstring ExpandTabs(const std::wstring &text)
{
	std::wstring expanded;

	for (wchar_t character : text)
	{
		if (character == '\t')
		{
			expanded.append(TAB_SIZE - expanded.size() % TAB_SIZE, ' ');
		}
		else
		{
			expanded += character;
		}
	}

	return expanded;
}

std::string FormatLineNumber(int number, int width)
{
	return number > 0 ? std::format("{:>{}}", number, width) : std::string(width, ' ');
}

}

std::string RenderChangesAsRtf(const std::vector<ChangedLine> &lines, const ChangesStyle &style)
{
	int maxNumber = 0;

	for (const auto &line : lines)
	{
		maxNumber = (std::max)({ maxNumber, line.oldNumber, line.newNumber });
	}

	int numberWidth = (std::max)(static_cast<int>(std::to_string(maxNumber).size()), 2);

	// The part of a long line that's wrapped starts below the text, rather than below the numbers.
	auto getWidth = [&style](int numCharacters) { return numCharacters * style.characterWidth; };
	int prefixWidth = 2 * numberWidth + 3;
	auto numberedParagraph =
		std::format("\\pard\\fi-{}\\li{}", getWidth(prefixWidth), getWidth(prefixWidth));

	auto rtf = std::format("{{\\rtf1\\ansi\\deff0\\uc1{{\\fonttbl{{\\f0\\fmodern {};}}}}"
						   "{{\\colortbl;{}{}{}{}{}}}\n\\f0\\fs{} ",
		EscapeForRtf(style.fontName), GetRtfColor(style.textColor), GetRtfColor(style.addedColor),
		GetRtfColor(style.deletedColor), GetRtfColor(style.sectionColor),
		GetRtfColor(style.lineNumberColor), style.fontSize / 10);
	bool isNumbered = false;
	bool isFirst = true;

	for (const auto &line : lines)
	{
		if (!isFirst)
		{
			rtf += "\\par\n";
		}

		bool hasNumber = line.oldNumber > 0 || line.newNumber > 0;

		if (isFirst || hasNumber != isNumbered)
		{
			rtf += (hasNumber ? numberedParagraph : "\\pard") + " ";
			isNumbered = hasNumber;
		}

		isFirst = false;

		if (hasNumber)
		{
			rtf += std::format("\\cf5 {} {} ", FormatLineNumber(line.oldNumber, numberWidth),
				FormatLineNumber(line.newNumber, numberWidth));
		}

		bool isBold = line.type == ChangedLineType::File;
		rtf += std::format("\\cf{} {}{}{}", GetColorIndex(line.type), isBold ? "\\b " : "",
			EscapeForRtf(GetPrefix(line.type) + ExpandTabs(line.text)), isBold ? "\\b0 " : "");
	}

	return rtf + "}";
}

std::wstring GetChangesAsText(const std::vector<ChangedLine> &lines)
{
	std::wstring text;

	for (const auto &line : lines)
	{
		text += GetPrefix(line.type) + line.text + L"\r\n";
	}

	return text;
}

}
