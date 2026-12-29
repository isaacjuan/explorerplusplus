// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/TextExtractor.h"
#include "Plugins/FilesApi.h"
#include "Plugins/SpreadsheetReader.h"
#include "../Helper/StringHelper.h"
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Storage.h>
#include <Filter.h>
#include <Filterr.h>
#include <NTQuery.h>
#include <propsys.h>
#include <algorithm>
#include <array>
#include <cwctype>
#include <format>
#include <fstream>
#include <thread>

#pragma comment(lib, "NtQuery.lib")
#pragma comment(lib, "WindowsApp.lib")

namespace
{

namespace Imaging = winrt::Windows::Graphics::Imaging;
namespace Ocr = winrt::Windows::Media::Ocr;
namespace Pdf = winrt::Windows::Data::Pdf;
namespace Storage = winrt::Windows::Storage;

constexpr char STOPPED_ERROR[] = "The operation was stopped.";

// A page of a PDF with less text than this is assumed to be scanned. It isn't zero, since a scanned
// page can have a small amount of real text, such as a page number or a stamp.
constexpr size_t MIN_CHARACTERS_PER_PAGE = 50;

// PDF pages are measured in units of 1/96 inch. This renders them at 240 DPI.
constexpr double PDF_RENDER_SCALE = 2.5;

bool IsImage(const std::wstring &path)
{
	static constexpr std::array extensions = { L".png", L".jpg", L".jpeg", L".tif", L".tiff",
		L".bmp", L".gif", L".heic", L".webp" };
	auto extension = std::filesystem::path(path).extension().wstring();
	return std::ranges::any_of(extensions, [&extension](const wchar_t *candidate)
		{ return _wcsicmp(extension.c_str(), candidate) == 0; });
}

// Returns true if the text of the file can only be read by something that knows its format.
bool IsDocument(const std::wstring &path, const std::string &start)
{
	auto extension = std::filesystem::path(path).extension().wstring();

	// These are text, but contain more markup or encoded data than content.
	if (start.starts_with("{\\rtf") || _wcsicmp(extension.c_str(), L".eml") == 0
		|| _wcsicmp(extension.c_str(), L".mht") == 0)
	{
		return true;
	}

	return start.starts_with("%PDF") || start.find('\0') != std::string::npos;
}

bool IsWorkbook(const std::wstring &path)
{
	auto extension = std::filesystem::path(path).extension().wstring();
	return _wcsicmp(extension.c_str(), L".xlsx") == 0 || _wcsicmp(extension.c_str(), L".xlsm") == 0;
}

bool IsPdf(const std::string &start)
{
	return start.starts_with("%PDF");
}

size_t CountCharacters(const std::wstring &text)
{
	return std::ranges::count_if(text, [](wchar_t c) { return !std::iswspace(c); });
}

// Cuts text off at maxBytes, without leaving part of a character at the end.
void LimitSize(std::string &text, size_t maxBytes)
{
	if (text.size() <= maxBytes)
	{
		return;
	}

	size_t end = maxBytes;

	while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
	{
		end--;
	}

	text.resize(end);
}

bool IsValidUtf8(const std::string &text)
{
	return text.empty()
		|| MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
			   static_cast<int>(text.size()), nullptr, 0)
		> 0;
}

std::string AnsiToUtf8(const std::string &text)
{
	int size = MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
	std::wstring wide(size, L'\0');
	MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
	return WideToUtf8(wide);
}

Plugins::TextExtractionResult ReadPlainText(const std::wstring &path, size_t maxBytes)
{
	Plugins::TextExtractionResult result;

	// The margin leaves room for the byte order mark.
	size_t readLimit = maxBytes + 4;
	auto text = Plugins::FilesApi::ReadText(WideToUtf8(path), readLimit, result.error);

	if (!text)
	{
		return result;
	}

	// The end of the text that was read can be in the middle of a character, which would make all of
	// it look invalid.
	std::string complete = *text;

	for (int i = 0; i < 3 && !complete.empty() && !IsValidUtf8(complete); i++)
	{
		complete.pop_back();
	}

	result.text = IsValidUtf8(complete) ? std::move(complete) : AnsiToUtf8(*text);

	// UTF-16 text gets smaller when it's converted, so the size of the result isn't enough.
	std::error_code sizeError;
	auto fileSize = std::filesystem::file_size(path, sizeError);
	result.truncated = result.text.size() > maxBytes || (!sizeError && fileSize > readLimit);

	LimitSize(result.text, maxBytes);
	return result;
}

// Appends the text of the current chunk. Returns false once maxCharacters has been reached.
bool AppendChunk(IFilter *filter, std::wstring &text, size_t maxCharacters)
{
	while (true)
	{
		std::array<wchar_t, 4096> buffer;
		ULONG length = static_cast<ULONG>(buffer.size() - 1);
		HRESULT hr = filter->GetText(&length, buffer.data());

		if (FAILED(hr))
		{
			return true;
		}

		length = (std::min)(length, static_cast<ULONG>(buffer.size()));

		// Some filters return a null character at the end of a chunk.
		std::copy_if(buffer.begin(), buffer.begin() + length, std::back_inserter(text),
			[](wchar_t c) { return c != L'\0'; });

		if (text.size() > maxCharacters)
		{
			return false;
		}

		if (hr == FILTER_S_LAST_TEXT)
		{
			return true;
		}
	}
}

// Creates the PDF filter that's part of Windows. LoadIFilter() can't be used for it, as this filter
// only accepts a stream. Another benefit is that the result doesn't depend on the PDF software
// that's installed.
HRESULT CreatePdfFilter(const std::wstring &path, IFilter **filter)
{
	// {6C337B26-3E38-4F98-813B-FBA18BAB64F5}
	static constexpr CLSID CLSID_WindowsPdfFilter = { 0x6c337b26, 0x3e38, 0x4f98,
		{ 0x81, 0x3b, 0xfb, 0xa1, 0x8b, 0xab, 0x64, 0xf5 } };

	wil::com_ptr_nothrow<IStream> stream;
	RETURN_IF_FAILED(SHCreateStreamOnFileEx(path.c_str(), STGM_READ | STGM_SHARE_DENY_NONE, 0, FALSE,
		nullptr, &stream));

	wil::com_ptr_nothrow<IInitializeWithStream> initialize;
	RETURN_IF_FAILED(CoCreateInstance(CLSID_WindowsPdfFilter, nullptr, CLSCTX_INPROC_SERVER,
		IID_PPV_ARGS(&initialize)));
	RETURN_IF_FAILED(initialize->Initialize(stream.get(), STGM_READ));

	return initialize->QueryInterface(IID_PPV_ARGS(filter));
}

// Reads a document through a filter: the one that's part of Windows for a PDF, or else the one that's
// registered for the type of the file.
HRESULT ReadDocument(const std::wstring &path, bool isPdf, size_t maxCharacters,
	std::stop_token stopToken, std::wstring &text, bool &truncated)
{
	wil::com_ptr_nothrow<IFilter> filter;

	if (isPdf)
	{
		RETURN_IF_FAILED(CreatePdfFilter(path, &filter));
	}
	else
	{
		RETURN_IF_FAILED(LoadIFilter(path.c_str(), nullptr, filter.put_void()));
	}

	ULONG flags = 0;
	RETURN_IF_FAILED(filter->Init(IFILTER_INIT_CANON_PARAGRAPHS | IFILTER_INIT_HARD_LINE_BREAKS
			| IFILTER_INIT_CANON_HYPHENS | IFILTER_INIT_CANON_SPACES,
		0, nullptr, &flags));

	while (!stopToken.stop_requested())
	{
		STAT_CHUNK chunk = {};
		HRESULT hr = filter->GetChunk(&chunk);

		// Part of the document (e.g. an attachment) can be unreadable.
		if (hr == FILTER_E_EMBEDDING_UNAVAILABLE || hr == FILTER_E_LINK_UNAVAILABLE)
		{
			continue;
		}

		if (hr == FILTER_E_END_OF_CHUNKS)
		{
			return S_OK;
		}

		// What was read before an error is still useful.
		if (FAILED(hr))
		{
			return text.empty() ? hr : S_OK;
		}

		if (WI_IsFlagClear(chunk.flags, CHUNK_TEXT))
		{
			continue;
		}

		if (!text.empty())
		{
			switch (chunk.breakType)
			{
			case CHUNK_NO_BREAK:
				break;

			case CHUNK_EOW:
			case CHUNK_EOS:
				text += L' ';
				break;

			default:
				text += L'\n';
				break;
			}
		}

		if (!AppendChunk(filter.get(), text, maxCharacters))
		{
			truncated = true;
			return S_OK;
		}
	}

	return E_ABORT;
}

class TextRecognizer
{
public:
	TextRecognizer(const Plugins::TextExtractionOptions &options, std::stop_token stopToken) :
		m_options(options),
		m_stopToken(stopToken),
		m_engine(Ocr::OcrEngine::TryCreateFromUserProfileLanguages())
	{
		if (!m_engine)
		{
			throw std::runtime_error(
				"Windows has no text recognition for any of your languages. Add one in Settings -> "
				"Time & language -> Language.");
		}
	}

	void ReadImage(const std::wstring &path)
	{
		auto file = Storage::StorageFile::GetFileFromPathAsync(path).get();
		ReadFrames(file.OpenReadAsync().get());
	}

	// Does nothing if the PDF already has enough text for its number of pages.
	void ReadPdf(const std::wstring &path, size_t existingCharacters)
	{
		auto file = Storage::StorageFile::GetFileFromPathAsync(path).get();
		auto document = Pdf::PdfDocument::LoadFromFileAsync(file).get();
		auto pageCount = document.PageCount();

		if (existingCharacters >= MIN_CHARACTERS_PER_PAGE * pageCount)
		{
			return;
		}

		for (uint32_t i = 0; i < pageCount && CanContinue(); i++)
		{
			auto page = document.GetPage(i);
			double scale = (std::min)(PDF_RENDER_SCALE,
				Ocr::OcrEngine::MaxImageDimension()
					/ static_cast<double>((std::max)(page.Size().Width, page.Size().Height)));

			Pdf::PdfPageRenderOptions renderOptions;
			renderOptions.DestinationWidth(
				(std::max)(1u, static_cast<uint32_t>(page.Size().Width * scale)));
			renderOptions.DestinationHeight(
				(std::max)(1u, static_cast<uint32_t>(page.Size().Height * scale)));

			Storage::Streams::InMemoryRandomAccessStream stream;
			page.RenderToStreamAsync(stream, renderOptions).get();
			ReadFrames(stream);
		}
	}

	std::wstring text;
	bool truncated = false;

private:
	bool CanContinue()
	{
		if (m_stopToken.stop_requested())
		{
			throw winrt::hresult_canceled();
		}

		if (m_pagesRead >= m_options.maxOcrPages || text.size() > m_options.maxBytes)
		{
			truncated = true;
			return false;
		}

		return true;
	}

	// An image has more than one frame if it's, for example, a scanned TIFF.
	void ReadFrames(const Storage::Streams::IRandomAccessStream &stream)
	{
		auto decoder = Imaging::BitmapDecoder::CreateAsync(stream).get();

		// The frames of a GIF are an animation, rather than pages.
		uint32_t frameCount =
			decoder.DecoderInformation().CodecId() == Imaging::BitmapDecoder::TiffDecoderId()
			? decoder.FrameCount()
			: 1;

		for (uint32_t i = 0; i < frameCount && CanContinue(); i++)
		{
			ReadFrame(decoder.GetFrameAsync(i).get());
			m_pagesRead++;
		}
	}

	void ReadFrame(const Imaging::BitmapFrame &frame)
	{
		Imaging::BitmapTransform transform;
		auto largest = (std::max)(frame.PixelWidth(), frame.PixelHeight());
		auto limit = Ocr::OcrEngine::MaxImageDimension();

		if (largest > limit)
		{
			double scale = static_cast<double>(limit) / largest;
			transform.ScaledWidth((std::max)(1u, static_cast<uint32_t>(frame.PixelWidth() * scale)));
			transform.ScaledHeight(
				(std::max)(1u, static_cast<uint32_t>(frame.PixelHeight() * scale)));
			transform.InterpolationMode(Imaging::BitmapInterpolationMode::Fant);
		}

		// Photos of documents are often stored on their side, with a flag that says so.
		auto bitmap = frame
						  .GetSoftwareBitmapAsync(Imaging::BitmapPixelFormat::Bgra8,
							  Imaging::BitmapAlphaMode::Premultiplied, transform,
							  Imaging::ExifOrientationMode::RespectExifOrientation,
							  Imaging::ColorManagementMode::DoNotColorManage)
						  .get();

		for (const auto &line : m_engine.RecognizeAsync(bitmap).get().Lines())
		{
			text += line.Text();
			text += L'\n';
		}
	}

	const Plugins::TextExtractionOptions &m_options;
	const std::stop_token m_stopToken;
	Ocr::OcrEngine m_engine;
	unsigned int m_pagesRead = 0;
};

// Runs a function that uses the TextRecognizer. WinRT calls can only be waited for in a
// multithreaded apartment, so this uses a separate thread. Returns an error description, or an empty
// string.
template <typename Function>
std::string RunInMultithreadedApartment(Function function)
{
	std::string error;

	std::thread(
		[&function, &error]
		{
			try
			{
				winrt::init_apartment();
				function();
			}
			catch (const winrt::hresult_error &exception)
			{
				// The message that comes with the error usually isn't helpful to a user.
				error = std::format("The file is damaged, protected or of an unsupported type "
									"(error 0x{:08X}).",
					static_cast<unsigned long>(exception.code().value));
			}
			catch (const std::exception &exception)
			{
				error = exception.what();
			}
		})
		.join();

	return error;
}

std::string DescribeFilterError(HRESULT hr)
{
	switch (hr)
	{
	case FILTER_E_PASSWORD:
	case FILTER_E_ACCESS:
		return "The document is protected, or can't be opened.";

	case FILTER_E_UNKNOWNFORMAT:
	case E_FAIL:
	case E_NOINTERFACE:
	case REGDB_E_CLASSNOTREG:
		return "Windows has no text reader for this type of file.";

	default:
		return std::format("The document couldn't be read (error 0x{:08X}).",
			static_cast<unsigned long>(hr));
	}
}

Plugins::TextExtractionResult ReadDocumentOrScan(const std::wstring &path, bool isPdf,
	const Plugins::TextExtractionOptions &options, std::stop_token stopToken)
{
	Plugins::TextExtractionResult result;
	result.source = Plugins::TextSource::Document;

	std::wstring text;
	HRESULT hr = IsWorkbook(path)
		? Plugins::ReadWorkbook(path, options.maxBytes, text, result.truncated)
		: ReadDocument(path, isPdf, options.maxBytes, stopToken, text, result.truncated);

	if (stopToken.stop_requested())
	{
		result.error = STOPPED_ERROR;
		return result;
	}

	size_t characters = CountCharacters(text);

	if (isPdf && options.ocr && !result.truncated)
	{
		std::wstring recognized;
		bool recognizedTruncated = false;
		auto error = RunInMultithreadedApartment(
			[&]
			{
				TextRecognizer recognizer(options, stopToken);
				recognizer.ReadPdf(path, characters);
				recognized = std::move(recognizer.text);
				recognizedTruncated = recognizer.truncated;
			});

		if (CountCharacters(recognized) > characters)
		{
			text = std::move(recognized);
			characters = CountCharacters(text);
			result.source = Plugins::TextSource::Ocr;
			result.truncated = recognizedTruncated;
		}
		else if (characters == 0 && !error.empty())
		{
			result.error = error;
			return result;
		}
	}

	if (characters == 0)
	{
		result.error = FAILED(hr) ? DescribeFilterError(hr) : "No text was found in this file.";
		return result;
	}

	result.text = WideToUtf8(text);
	return result;
}

Plugins::TextExtractionResult ReadImage(const std::wstring &path,
	const Plugins::TextExtractionOptions &options, std::stop_token stopToken)
{
	Plugins::TextExtractionResult result;
	result.source = Plugins::TextSource::Ocr;

	if (!options.ocr)
	{
		result.error = "Text recognition is turned off.";
		return result;
	}

	std::wstring text;
	result.error = RunInMultithreadedApartment(
		[&]
		{
			TextRecognizer recognizer(options, stopToken);
			recognizer.ReadImage(path);
			text = std::move(recognizer.text);
			result.truncated = recognizer.truncated;
		});

	if (result.error.empty() && CountCharacters(text) == 0)
	{
		result.error = "No text was found in this file.";
	}

	result.text = WideToUtf8(text);
	return result;
}

}

Plugins::TextExtractionResult Plugins::ExtractText(const std::wstring &path,
	const TextExtractionOptions &options, std::stop_token stopToken)
{
	if (stopToken.stop_requested())
	{
		return { .error = STOPPED_ERROR };
	}

	TextExtractionResult result;

	if (IsImage(path))
	{
		result = ReadImage(path, options, stopToken);
	}
	else
	{
		std::ifstream file(std::filesystem::path(path), std::ios::binary);

		if (!file)
		{
			return { .error = std::format("'{}' couldn't be opened.", WideToUtf8(path)) };
		}

		std::string start(4096, '\0');
		file.read(start.data(), start.size());
		start.resize(static_cast<size_t>(file.gcount()));
		file.close();

		bool isUtf16 = start.starts_with("\xFF\xFE") || start.starts_with("\xFE\xFF");

		if (!isUtf16 && IsDocument(path, start))
		{
			if (!options.documents)
			{
				return { .error = "This isn't a text file." };
			}

			result = ReadDocumentOrScan(path, IsPdf(start), options, stopToken);
		}
		else
		{
			result = ReadPlainText(path, options.maxBytes);
		}
	}

	result.truncated |= result.text.size() > options.maxBytes;
	LimitSize(result.text, options.maxBytes);
	return result;
}
