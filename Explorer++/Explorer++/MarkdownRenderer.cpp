// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "MarkdownRenderer.h"
#include "../Helper/StringHelper.h"
#include <md4c.h>
#include <algorithm>
#include <charconv>
#include <format>
#include <numeric>
#include <string_view>
#include <utility>
#include <vector>

namespace
{

// All distances are in twips.
constexpr int INDENT = 300;
constexpr int CELL_MARGIN = 80;

std::string EscapeForRtf(const std::wstring &text)
{
	std::string escaped;

	for (wchar_t c : text)
	{
		if (c == L'\\' || c == L'{' || c == L'}')
		{
			escaped += '\\';
			escaped += static_cast<char>(c);
		}
		else if (c == L'\t')
		{
			escaped += "\\tab ";
		}
		else if (c == L'\n')
		{
			escaped += "\\line ";
		}
		else if (c >= 0x20 && c < 0x80)
		{
			escaped += static_cast<char>(c);
		}
		else if (c >= 0x80)
		{
			escaped += std::format("\\u{}?", static_cast<short>(c));
		}
	}

	return escaped;
}

std::wstring DecodeEntity(std::string_view entity)
{
	static constexpr std::pair<std::string_view, wchar_t> namedEntities[] = { { "&amp;", L'&' },
		{ "&lt;", L'<' }, { "&gt;", L'>' }, { "&quot;", L'"' }, { "&apos;", L'\'' },
		{ "&nbsp;", L'\u00a0' }, { "&copy;", L'\u00a9' }, { "&reg;", L'\u00ae' },
		{ "&trade;", L'\u2122' }, { "&hellip;", L'\u2026' }, { "&ndash;", L'\u2013' },
		{ "&mdash;", L'\u2014' }, { "&bull;", L'\u2022' }, { "&middot;", L'\u00b7' },
		{ "&larr;", L'\u2190' }, { "&rarr;", L'\u2192' }, { "&times;", L'\u00d7' } };

	for (const auto &[name, character] : namedEntities)
	{
		if (entity == name)
		{
			return std::wstring(1, character);
		}
	}

	if (entity.starts_with("&#") && entity.size() > 3)
	{
		bool isHex = entity[2] == 'x' || entity[2] == 'X';
		auto digits = entity.substr(isHex ? 3 : 2);
		unsigned int value = 0;
		std::from_chars(digits.data(), digits.data() + digits.size(), value, isHex ? 16 : 10);

		if (value >= 0x10000 && value <= 0x10FFFF)
		{
			value -= 0x10000;
			return { static_cast<wchar_t>(0xD800 + (value >> 10)),
				static_cast<wchar_t>(0xDC00 + (value & 0x3FF)) };
		}

		if (value >= 0x20 && value < 0x10000)
		{
			return std::wstring(1, static_cast<wchar_t>(value));
		}
	}

	return Utf8ToWide(std::string(entity));
}

// Returns the text of a block of HTML.
std::string RemoveHtmlTags(const std::string &html)
{
	std::string text;
	size_t position = 0;

	while (position < html.size())
	{
		if (html[position] == '<')
		{
			bool isComment = html.compare(position, 4, "<!--") == 0;
			auto end = html.find(isComment ? "-->" : ">", position);

			if (end == std::string::npos)
			{
				break;
			}

			position = end + (isComment ? 3 : 1);
			continue;
		}

		char c = html[position++];
		bool isSpace = c == ' ' || c == '\t' || c == '\r' || c == '\n';

		if (!isSpace)
		{
			text += c;
		}
		else if (!text.empty() && text.back() != ' ')
		{
			text += ' ';
		}
	}

	while (!text.empty() && text.back() == ' ')
	{
		text.pop_back();
	}

	return text;
}

// A file can start with a block of properties. That's not part of Markdown, so it would be shown as
// an arbitrary mix of lines and headings.
std::string ConvertFrontMatter(const std::string &markdown)
{
	auto firstLineEnd = markdown.find('\n');

	if (firstLineEnd == std::string::npos
		|| (markdown.compare(0, firstLineEnd, "---") != 0
			&& markdown.compare(0, firstLineEnd, "---\r") != 0))
	{
		return markdown;
	}

	auto end = markdown.find("\n---", firstLineEnd - 1);

	if (end == std::string::npos)
	{
		return markdown;
	}

	auto afterEnd = end + 4;

	if (afterEnd < markdown.size() && markdown[afterEnd] != '\n' && markdown[afterEnd] != '\r')
	{
		return markdown;
	}

	std::string properties;

	if (end > firstLineEnd)
	{
		properties = markdown.substr(firstLineEnd + 1, end - firstLineEnd);
	}

	return "~~~~~~\n" + properties + "~~~~~~\n" + markdown.substr(afterEnd);
}

class RtfRenderer
{
public:
	explicit RtfRenderer(const MarkdownStyle &style) : m_style(style)
	{
	}

	std::string Render(const std::string &markdown)
	{
		MD_PARSER parser = {};
		parser.flags = MD_DIALECT_GITHUB;
		parser.enter_block = [](MD_BLOCKTYPE type, void *detail, void *self)
		{ return static_cast<RtfRenderer *>(self)->EnterBlock(type, detail); };
		parser.leave_block = [](MD_BLOCKTYPE type, void *detail, void *self)
		{ return static_cast<RtfRenderer *>(self)->LeaveBlock(type, detail); };
		parser.enter_span = [](MD_SPANTYPE type, void *, void *self)
		{ return static_cast<RtfRenderer *>(self)->EnterSpan(type); };
		parser.leave_span = [](MD_SPANTYPE type, void *, void *self)
		{ return static_cast<RtfRenderer *>(self)->LeaveSpan(type); };
		parser.text = [](MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *self)
		{ return static_cast<RtfRenderer *>(self)->OnText(type, { text, size }); };

		auto content = ConvertFrontMatter(markdown);
		md_parse(content.c_str(), static_cast<MD_SIZE>(content.size()), &parser, this);
		CloseParagraph();

		auto getColor = [](COLORREF color)
		{
			return std::format("\\red{}\\green{}\\blue{};", GetRValue(color), GetGValue(color),
				GetBValue(color));
		};

		return std::format("{{\\rtf1\\ansi\\deff0\\uc1{{\\fonttbl{{\\f0 {};}}{{\\f1\\fmodern "
						   "Consolas;}}}}{{\\colortbl;{}{}}}\n",
				   EscapeForRtf(m_style.fontName), getColor(m_style.textColor),
				   getColor(m_style.linkColor))
			+ m_rtf + "}";
	}

private:
	struct List
	{
		bool ordered = false;
		unsigned int nextNumber = 0;
	};

	struct Cell
	{
		std::string rtf;
		size_t length = 0;
		size_t longestWord = 0;
		size_t currentWord = 0;
		MD_ALIGN align = MD_ALIGN_DEFAULT;
		bool header = false;
	};

	int EnterBlock(MD_BLOCKTYPE type, void *detail)
	{
		switch (type)
		{
		case MD_BLOCK_QUOTE:
			CloseParagraph();
			m_quoteDepth++;
			break;

		case MD_BLOCK_UL:
			CloseParagraph();
			m_lists.push_back({});
			break;

		case MD_BLOCK_OL:
			CloseParagraph();
			m_lists.push_back({ true, static_cast<MD_BLOCK_OL_DETAIL *>(detail)->start });
			break;

		case MD_BLOCK_LI:
		{
			CloseParagraph();
			const auto *item = static_cast<MD_BLOCK_LI_DETAIL *>(detail);

			if (item->is_task)
			{
				m_marker = item->task_mark == ' ' ? L"\u2610" : L"\u2611";
			}
			else if (m_lists.back().ordered)
			{
				m_marker = std::to_wstring(m_lists.back().nextNumber++) + L".";
			}
			else
			{
				m_marker = m_lists.size() % 2 == 1 ? L"\u2022" : L"\u25e6";
			}
		}
		break;

		case MD_BLOCK_H:
			CloseParagraph();
			m_headingLevel = static_cast<MD_BLOCK_H_DETAIL *>(detail)->level;
			break;

		case MD_BLOCK_CODE:
			CloseParagraph();
			m_inCodeBlock = true;
			break;

		case MD_BLOCK_HTML:
			CloseParagraph();
			m_inHtmlBlock = true;
			m_html.clear();
			break;

		case MD_BLOCK_P:
			CloseParagraph();
			break;

		case MD_BLOCK_HR:
			CloseParagraph();
			OpenParagraph();
			m_rtf += EscapeForRtf(std::wstring(20, L'\u2500'));
			CloseParagraph();
			break;

		case MD_BLOCK_TABLE:
			CloseParagraph();
			m_rows.clear();
			break;

		case MD_BLOCK_TR:
			m_rows.emplace_back();
			break;

		case MD_BLOCK_TH:
		case MD_BLOCK_TD:
			m_rows.back().push_back({ .align = static_cast<MD_BLOCK_TD_DETAIL *>(detail)->align,
				.header = type == MD_BLOCK_TH });
			m_inCell = true;
			break;

		default:
			break;
		}

		return 0;
	}

	int LeaveBlock(MD_BLOCKTYPE type, void *detail)
	{
		UNREFERENCED_PARAMETER(detail);

		switch (type)
		{
		case MD_BLOCK_QUOTE:
			CloseParagraph();
			m_quoteDepth--;
			break;

		case MD_BLOCK_UL:
		case MD_BLOCK_OL:
			CloseParagraph();
			m_lists.pop_back();
			break;

		case MD_BLOCK_LI:
			if (!m_marker.empty())
			{
				// The item is empty.
				OpenParagraph();
			}

			CloseParagraph();
			break;

		case MD_BLOCK_H:
			CloseParagraph();
			m_headingLevel = 0;
			break;

		case MD_BLOCK_CODE:
			CloseParagraph();
			m_inCodeBlock = false;
			m_pendingLineBreaks = 0;
			break;

		case MD_BLOCK_HTML:
			m_inHtmlBlock = false;

			if (auto text = RemoveHtmlTags(m_html); !text.empty())
			{
				Append(Utf8ToWide(text));
				CloseParagraph();
			}
			break;

		case MD_BLOCK_P:
			CloseParagraph();
			break;

		case MD_BLOCK_TABLE:
			RenderTable();
			break;

		case MD_BLOCK_TH:
		case MD_BLOCK_TD:
			m_inCell = false;
			break;

		default:
			break;
		}

		return 0;
	}

	int EnterSpan(MD_SPANTYPE type)
	{
		switch (type)
		{
		case MD_SPAN_EM:
			AppendRtf("{\\i ");
			break;

		case MD_SPAN_STRONG:
			AppendRtf("{\\b ");
			break;

		case MD_SPAN_DEL:
			AppendRtf("{\\strike ");
			break;

		case MD_SPAN_A:
			AppendRtf("{\\cf2\\ul ");
			break;

		case MD_SPAN_CODE:
			AppendRtf("{\\f1 ");
			break;

		case MD_SPAN_IMG:
			AppendRtf("{\\i ");
			Append(L"[Image: ");
			break;

		default:
			AppendRtf("{");
			break;
		}

		return 0;
	}

	int LeaveSpan(MD_SPANTYPE type)
	{
		if (type == MD_SPAN_IMG)
		{
			Append(L"]");
		}

		AppendRtf("}");
		return 0;
	}

	int OnText(MD_TEXTTYPE type, std::string_view text)
	{
		if (m_inHtmlBlock)
		{
			m_html += text;
			return 0;
		}

		switch (type)
		{
		case MD_TEXT_NULLCHAR:
			break;

		case MD_TEXT_BR:
			AppendRtf("\\line ");
			break;

		case MD_TEXT_SOFTBR:
			Append(L" ");
			break;

		case MD_TEXT_ENTITY:
			Append(DecodeEntity(text));
			break;

		case MD_TEXT_HTML:
			if (text.starts_with("<br") || text.starts_with("<BR"))
			{
				AppendRtf("\\line ");
			}
			break;

		case MD_TEXT_CODE:
			if (m_inCodeBlock)
			{
				AppendCode(text);
				break;
			}

			Append(Utf8ToWide(std::string(text)));
			break;

		default:
			Append(Utf8ToWide(std::string(text)));
			break;
		}

		return 0;
	}

	// The last line break of a block of code is left out, since the paragraph ends there anyway.
	void AppendCode(std::string_view text)
	{
		while (!text.empty())
		{
			if (text.front() == '\n')
			{
				m_pendingLineBreaks++;
				text.remove_prefix(1);
				continue;
			}

			auto line = text.substr(0, text.find('\n'));
			text.remove_prefix(line.size());
			OpenParagraph();

			for (; m_pendingLineBreaks > 0; m_pendingLineBreaks--)
			{
				m_rtf += "\\line ";
			}

			Append(Utf8ToWide(std::string(line)));
		}
	}

	void Append(const std::wstring &text)
	{
		AppendRtf(EscapeForRtf(text));

		if (m_inCell)
		{
			auto &cell = m_rows.back().back();
			cell.length += text.size();

			for (wchar_t c : text)
			{
				cell.currentWord = c == L' ' ? 0 : cell.currentWord + 1;
				cell.longestWord = (std::max)(cell.longestWord, cell.currentWord);
			}
		}
	}

	void AppendRtf(const std::string &rtf)
	{
		if (m_inCell)
		{
			m_rows.back().back().rtf += rtf;
			return;
		}

		OpenParagraph();
		m_rtf += rtf;
	}

	int GetIndent() const
	{
		return INDENT * (static_cast<int>(m_lists.size()) + m_quoteDepth);
	}

	int GetFontSize(double scale = 1) const
	{
		// RTF uses half-points.
		return (std::max)(2, static_cast<int>(m_style.fontSize * scale / 10 + 0.5));
	}

	void OpenParagraph()
	{
		if (m_paragraphOpen)
		{
			return;
		}

		m_paragraphOpen = true;

		int indent = GetIndent() + (m_inCodeBlock ? INDENT / 2 : 0);
		int spaceBefore = m_headingLevel > 0 && !m_rtf.empty() ? 120 : 0;
		int spaceAfter = !m_lists.empty() && !m_inCodeBlock ? 40 : 120;
		m_rtf += std::format("\\pard\\plain\\f{}\\fs{}\\cf1\\li{}\\sb{}\\sa{}", m_inCodeBlock ? 1 : 0,
			GetFontSize(GetFontScale()), indent, spaceBefore, spaceAfter);

		if (m_headingLevel > 0)
		{
			m_rtf += "\\b";
		}

		if (m_quoteDepth > 0)
		{
			m_rtf += "\\i";
		}

		if (!m_marker.empty())
		{
			m_rtf += std::format("\\fi-{}\\tx{} {}\\tab ", INDENT, indent, EscapeForRtf(m_marker));
			m_marker.clear();
		}
		else
		{
			m_rtf += ' ';
		}
	}

	double GetFontScale() const
	{
		if (m_inCodeBlock)
		{
			return 0.95;
		}

		switch (m_headingLevel)
		{
		case 1:
			return 1.6;

		case 2:
			return 1.35;

		case 3:
			return 1.15;

		default:
			return 1;
		}
	}

	void CloseParagraph()
	{
		if (!m_paragraphOpen)
		{
			return;
		}

		m_rtf += "\\par\n";
		m_paragraphOpen = false;
	}

	// Each column gets the width of its longest word, so that words aren't split. What remains is
	// divided based on the length of the text.
	std::vector<int> GetColumnEdges(int width) const
	{
		std::vector<int> minWidths;
		std::vector<int> weights;
		int characterWidth = m_style.fontSize / 2;

		for (const auto &row : m_rows)
		{
			minWidths.resize((std::max)(minWidths.size(), row.size()));
			weights.resize(minWidths.size(), 1);

			for (size_t i = 0; i < row.size(); i++)
			{
				auto wordLength = static_cast<int>((std::min)(row[i].longestWord, size_t(20)));
				auto length = static_cast<int>((std::min)(row[i].length, size_t(200)));
				minWidths[i] =
					(std::max)(minWidths[i], (wordLength + 1) * characterWidth + 2 * CELL_MARGIN);
				weights[i] = (std::max)(weights[i], length);
			}
		}

		int totalMinWidth = std::accumulate(minWidths.begin(), minWidths.end(), 0);
		int totalWeight = std::accumulate(weights.begin(), weights.end(), 0);
		int remaining = (std::max)(width - totalMinWidth, 0);
		std::vector<int> edges;
		int edge = 0;

		for (size_t i = 0; i < minWidths.size(); i++)
		{
			edge += totalMinWidth > width ? MulDiv(minWidths[i], width, totalMinWidth)
										  : minWidths[i] + MulDiv(remaining, weights[i], totalWeight);
			edges.push_back(edge);
		}

		return edges;
	}

	void RenderTable()
	{
		int left = GetIndent();
		auto rightEdges = GetColumnEdges((std::max)(m_style.width - left, 1000));

		for (const auto &row : m_rows)
		{
			m_rtf += std::format("\\trowd\\trgaph{}\\trleft{}", CELL_MARGIN, left);

			for (size_t i = 0; i < row.size(); i++)
			{
				m_rtf += "\\clbrdrt\\brdrs\\brdrw10\\brdrcf1\\clbrdrl\\brdrs\\brdrw10\\brdrcf1"
						 "\\clbrdrb\\brdrs\\brdrw10\\brdrcf1\\clbrdrr\\brdrs\\brdrw10\\brdrcf1";
				m_rtf += std::format("\\cellx{}", left + rightEdges[i]);
			}

			m_rtf += '\n';

			for (const auto &cell : row)
			{
				const char *align = cell.align == MD_ALIGN_CENTER ? "\\qc"
					: cell.align == MD_ALIGN_RIGHT				  ? "\\qr"
																  : "";
				m_rtf += std::format("\\pard\\plain\\intbl{}\\f0\\fs{}\\cf1{} {}\\cell\n", align,
					GetFontSize(), cell.header ? "\\b" : "", cell.rtf);
			}

			m_rtf += "\\row\n";
		}

		// Separates the table from what follows.
		m_rtf += "\\pard\\plain\\fs8\\par\n";
		m_rows.clear();
	}

	const MarkdownStyle m_style;
	std::string m_rtf;
	bool m_paragraphOpen = false;
	std::vector<List> m_lists;
	std::wstring m_marker;
	int m_quoteDepth = 0;
	unsigned int m_headingLevel = 0;
	bool m_inCodeBlock = false;
	int m_pendingLineBreaks = 0;
	bool m_inHtmlBlock = false;
	std::string m_html;
	std::vector<std::vector<Cell>> m_rows;
	bool m_inCell = false;
};

}

std::string RenderMarkdownAsRtf(const std::string &markdown, const MarkdownStyle &style)
{
	return RtfRenderer(style).Render(markdown);
}
