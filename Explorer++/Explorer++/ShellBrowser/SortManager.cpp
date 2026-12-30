// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "ShellBrowserImpl.h"
#include "Config.h"
#include "ItemData.h"
#include "SortHelper.h"
#include "SortModes.h"
#include "ViewModes.h"
#include <Shlwapi.h>
#include <gdiplus.h>
#include <propkey.h>
#include <cassert>

void ShellBrowserImpl::SortFolder()
{
	SortListView();

	if (m_folderSettings.viewMode == ViewMode::Details)
	{
		ApplyHeaderSortArrow();
	}
}

const BasicItemInfo_t &ShellBrowserImpl::SortContext::GetItem(int internalIndex)
{
	auto itr = m_items.find(internalIndex);

	if (itr == m_items.end())
	{
		itr = m_items.emplace(internalIndex, m_shellBrowser->getBasicItemInfo(internalIndex)).first;
	}

	return itr->second;
}

bool ShellBrowserImpl::SortContext::IsRecycleBin()
{
	if (!m_isRecycleBin)
	{
		m_isRecycleBin = m_shellBrowser->CompareVirtualFolders(CSIDL_BITBUCKET);
	}

	return *m_isRecycleBin;
}

void ShellBrowserImpl::SortListView()
{
	SortContext context(this);
	ListView_SortItems(m_listView, SortStub, &context);
}

int CALLBACK ShellBrowserImpl::SortStub(LPARAM lParam1, LPARAM lParam2, LPARAM lParamSort)
{
	auto *context = reinterpret_cast<SortContext *>(lParamSort);
	return context->GetShellBrowser()->Sort(*context, static_cast<int>(lParam1),
		static_cast<int>(lParam2));
}

/* Also see NBookmarkHelper::Sort. */
int ShellBrowserImpl::Sort(SortContext &context, int InternalIndex1, int InternalIndex2) const
{
	int comparisonResult = 0;

	const auto &basicItemInfo1 = context.GetItem(InternalIndex1);
	const auto &basicItemInfo2 = context.GetItem(InternalIndex2);

	bool isFolder1 = ((basicItemInfo1.wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
						 == FILE_ATTRIBUTE_DIRECTORY)
		? true
		: false;
	bool isFolder2 = ((basicItemInfo2.wfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
						 == FILE_ATTRIBUTE_DIRECTORY)
		? true
		: false;

	/* Folders will by default be sorted separately from files,
	except in the recycle bin. */
	if (!m_config->globalFolderSettings.displayMixedFilesAndFolders && isFolder1 && !isFolder2
		&& !context.IsRecycleBin())
	{
		comparisonResult = -1;
	}
	else if (!m_config->globalFolderSettings.displayMixedFilesAndFolders && !isFolder1 && isFolder2
		&& !context.IsRecycleBin())
	{
		comparisonResult = 1;
	}
	else
	{
		switch (m_folderSettings.sortMode)
		{
		case SortMode::Name:
			comparisonResult =
				SortByName(basicItemInfo1, basicItemInfo2, m_config->globalFolderSettings);
			break;

		case SortMode::Type:
			comparisonResult = SortByType(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::Size:
			comparisonResult = SortBySize(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::DateModified:
			comparisonResult = SortByDate(basicItemInfo1, basicItemInfo2, DateType::Modified);
			break;

		case SortMode::TotalSize:
			comparisonResult = SortByTotalSize(basicItemInfo1, basicItemInfo2, TRUE);
			break;

		case SortMode::FreeSpace:
			comparisonResult = SortByTotalSize(basicItemInfo1, basicItemInfo2, FALSE);
			break;

		case SortMode::DateDeleted:
			comparisonResult =
				SortByItemDetails(basicItemInfo1, basicItemInfo2, &SCID_DATE_DELETED);
			break;

		case SortMode::OriginalLocation:
			comparisonResult =
				SortByItemDetails(basicItemInfo1, basicItemInfo2, &SCID_ORIGINAL_LOCATION);
			break;

		case SortMode::Attributes:
			comparisonResult = SortByAttributes(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::RealSize:
			comparisonResult = SortByRealSize(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::ShortName:
			comparisonResult = SortByShortName(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::Owner:
			comparisonResult = SortByOwner(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::ProductName:
			comparisonResult =
				SortByVersionInfo(basicItemInfo1, basicItemInfo2, VersionInfoType::ProductName);
			break;

		case SortMode::Company:
			comparisonResult =
				SortByVersionInfo(basicItemInfo1, basicItemInfo2, VersionInfoType::Company);
			break;

		case SortMode::Description:
			comparisonResult =
				SortByVersionInfo(basicItemInfo1, basicItemInfo2, VersionInfoType::Description);
			break;

		case SortMode::FileVersion:
			comparisonResult =
				SortByVersionInfo(basicItemInfo1, basicItemInfo2, VersionInfoType::FileVersion);
			break;

		case SortMode::ProductVersion:
			comparisonResult =
				SortByVersionInfo(basicItemInfo1, basicItemInfo2, VersionInfoType::ProductVersion);
			break;

		case SortMode::ShortcutTo:
			comparisonResult = SortByShortcutTo(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::HardLinks:
			comparisonResult = SortByHardlinks(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::Extension:
			comparisonResult = SortByExtension(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::Created:
			comparisonResult = SortByDate(basicItemInfo1, basicItemInfo2, DateType::Created);
			break;

		case SortMode::Accessed:
			comparisonResult = SortByDate(basicItemInfo1, basicItemInfo2, DateType::Accessed);
			break;

		case SortMode::Title:
			comparisonResult = SortByItemDetails(basicItemInfo1, basicItemInfo2, &PKEY_Title);
			break;

		case SortMode::Subject:
			comparisonResult = SortByItemDetails(basicItemInfo1, basicItemInfo2, &PKEY_Subject);
			break;

		case SortMode::Authors:
			comparisonResult = SortByItemDetails(basicItemInfo1, basicItemInfo2, &PKEY_Author);
			break;

		case SortMode::Keywords:
			comparisonResult = SortByItemDetails(basicItemInfo1, basicItemInfo2, &PKEY_Keywords);
			break;

		case SortMode::Comments:
			comparisonResult = SortByItemDetails(basicItemInfo1, basicItemInfo2, &PKEY_Comment);
			break;

		case SortMode::CameraModel:
			comparisonResult =
				SortByImageProperty(basicItemInfo1, basicItemInfo2, PropertyTagEquipModel);
			break;

		case SortMode::DateTaken:
			comparisonResult =
				SortByImageProperty(basicItemInfo1, basicItemInfo2, PropertyTagDateTime);
			break;

		case SortMode::Width:
			comparisonResult =
				SortByImageProperty(basicItemInfo1, basicItemInfo2, PropertyTagImageWidth);
			break;

		case SortMode::Height:
			comparisonResult =
				SortByImageProperty(basicItemInfo1, basicItemInfo2, PropertyTagImageHeight);
			break;

		case SortMode::VirtualComments:
			comparisonResult = SortByVirtualComments(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::FileSystem:
			comparisonResult = SortByFileSystem(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::NumPrinterDocuments:
			comparisonResult = SortByPrinterProperty(basicItemInfo1, basicItemInfo2,
				PrinterInformationType::NumJobs);
			break;

		case SortMode::PrinterStatus:
			comparisonResult = SortByPrinterProperty(basicItemInfo1, basicItemInfo2,
				PrinterInformationType::Status);
			break;

		case SortMode::PrinterComments:
			comparisonResult = SortByPrinterProperty(basicItemInfo1, basicItemInfo2,
				PrinterInformationType::Comments);
			break;

		case SortMode::PrinterLocation:
			comparisonResult = SortByPrinterProperty(basicItemInfo1, basicItemInfo2,
				PrinterInformationType::Location);
			break;

		case SortMode::NetworkAdapterStatus:
			comparisonResult = SortByNetworkAdapterStatus(basicItemInfo1, basicItemInfo2);
			break;

		case SortMode::MediaBitrate:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Bitrate);
			break;

		case SortMode::MediaCopyright:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Copyright);
			break;

		case SortMode::MediaDuration:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Duration);
			break;

		case SortMode::MediaProtected:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Protected);
			break;

		case SortMode::MediaRating:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Rating);
			break;

		case SortMode::MediaAlbumArtist:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::AlbumArtist);
			break;

		case SortMode::MediaAlbum:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::AlbumTitle);
			break;

		case SortMode::MediaBeatsPerMinute:
			comparisonResult = SortByMediaMetadata(basicItemInfo1, basicItemInfo2,
				MediaMetadataType::BeatsPerMinute);
			break;

		case SortMode::MediaComposer:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Composer);
			break;

		case SortMode::MediaConductor:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Conductor);
			break;

		case SortMode::MediaDirector:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Director);
			break;

		case SortMode::MediaGenre:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Genre);
			break;

		case SortMode::MediaLanguage:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Language);
			break;

		case SortMode::MediaBroadcastDate:
			comparisonResult = SortByMediaMetadata(basicItemInfo1, basicItemInfo2,
				MediaMetadataType::BroadcastDate);
			break;

		case SortMode::MediaChannel:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Channel);
			break;

		case SortMode::MediaStationName:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::StationName);
			break;

		case SortMode::MediaMood:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Mood);
			break;

		case SortMode::MediaParentalRating:
			comparisonResult = SortByMediaMetadata(basicItemInfo1, basicItemInfo2,
				MediaMetadataType::ParentalRating);
			break;

		case SortMode::MediaParentalRatingReason:
			comparisonResult = SortByMediaMetadata(basicItemInfo1, basicItemInfo2,
				MediaMetadataType::ParentalRatingReason);
			break;

		case SortMode::MediaPeriod:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Period);
			break;

		case SortMode::MediaProducer:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Producer);
			break;

		case SortMode::MediaPublisher:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Publisher);
			break;

		case SortMode::MediaWriter:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Writer);
			break;

		case SortMode::MediaYear:
			comparisonResult =
				SortByMediaMetadata(basicItemInfo1, basicItemInfo2, MediaMetadataType::Year);
			break;

		case SortMode::GitStatus:
		{
			auto state1 = GetGitItemState(InternalIndex1);
			auto state2 = GetGitItemState(InternalIndex2);

			// Items without changes are placed last.
			comparisonResult = state1.empty() != state2.empty()
				? (state1.empty() ? 1 : -1)
				: StrCmpIW(state1.c_str(), state2.c_str());
		}
		break;

		default:
			assert(false);
			break;
		}
	}

	if (comparisonResult == 0)
	{
		/* By default, items that are equal will be sub-sorted
		by their display names. */
		if (m_config->globalFolderSettings.useNaturalSortOrder)
		{
			comparisonResult =
				StrCmpLogicalW(basicItemInfo1.szDisplayName, basicItemInfo2.szDisplayName);
		}
		else
		{
			comparisonResult = StrCmpIW(basicItemInfo1.szDisplayName, basicItemInfo2.szDisplayName);
		}
	}

	if (m_folderSettings.sortDirection == SortDirection::Descending)
	{
		comparisonResult = -comparisonResult;
	}

	return comparisonResult;
}
