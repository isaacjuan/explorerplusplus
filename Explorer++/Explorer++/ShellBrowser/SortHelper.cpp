// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "SortHelper.h"
#include "ItemData.h"
#include <wil/common.h>
#include <propvarutil.h>
#include <memory>
#include <optional>

namespace
{

template <typename Getter>
const auto &GetSortValue(const BasicItemInfo_t &itemInfo, Getter getter)
{
	using Value = decltype(getter(itemInfo));

	if (!std::any_cast<Value>(&itemInfo.sortValue))
	{
		itemInfo.sortValue = getter(itemInfo);
	}

	return *std::any_cast<Value>(&itemInfo.sortValue);
}

template <typename Getter>
int CompareText(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2, Getter getter)
{
	return StrCmpLogicalW(GetSortValue(itemInfo1, getter).c_str(),
		GetSortValue(itemInfo2, getter).c_str());
}

}

int SortByName(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	const GlobalFolderSettings &globalFolderSettings)
{
	if (itemInfo1.isRoot && !itemInfo2.isRoot)
	{
		return -1;
	}
	else if (!itemInfo1.isRoot && itemInfo2.isRoot)
	{
		return 1;
	}
	else if (itemInfo1.isRoot && itemInfo2.isRoot)
	{
		/* If the items been compared are both drives,
		sort by drive letter, rather than display name. */
		if (globalFolderSettings.useNaturalSortOrder)
		{
			return StrCmpLogicalW(itemInfo1.getFullPath().c_str(), itemInfo2.getFullPath().c_str());
		}
		else
		{
			return StrCmpIW(itemInfo1.getFullPath().c_str(), itemInfo2.getFullPath().c_str());
		}
	}

	auto getName = [&](const auto &itemInfo)
	{
		return GetNameColumnText(itemInfo, globalFolderSettings);
	};
	const auto &name1 = GetSortValue(itemInfo1, getName);
	const auto &name2 = GetSortValue(itemInfo2, getName);

	if (globalFolderSettings.useNaturalSortOrder)
	{
		return StrCmpLogicalW(name1.c_str(), name2.c_str());
	}
	else
	{
		return StrCmpIW(name1.c_str(), name2.c_str());
	}
}

int SortBySize(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	if (!itemInfo1.isFindDataValid && itemInfo2.isFindDataValid)
	{
		return -1;
	}
	else if (itemInfo1.isFindDataValid && !itemInfo2.isFindDataValid)
	{
		return 1;
	}
	else if (!itemInfo1.isFindDataValid && !itemInfo2.isFindDataValid)
	{
		return 0;
	}

	bool isFolder1 = WI_IsFlagSet(itemInfo1.wfd.dwFileAttributes, FILE_ATTRIBUTE_DIRECTORY);
	bool isFolder2 = WI_IsFlagSet(itemInfo2.wfd.dwFileAttributes, FILE_ATTRIBUTE_DIRECTORY);

	ULONGLONG size1;
	ULONGLONG size2;

	if (isFolder1 && isFolder2)
	{
		// Temporarily disabled.
		/*auto itr1 = m_cachedFolderSizes.find(InternalIndex1);
		auto itr2 = m_cachedFolderSizes.find(InternalIndex2);

		if (itr1 == m_cachedFolderSizes.end() && itr2 == m_cachedFolderSizes.end())
		{
			return 0;
		}
		else if (itr1 != m_cachedFolderSizes.end() && itr2 == m_cachedFolderSizes.end())
		{
			return 1;
		}
		else if (itr1 == m_cachedFolderSizes.end() && itr2 != m_cachedFolderSizes.end())
		{
			return -1;
		}

		size1 = itr1->second;
		size2 = itr2->second;*/

		size1 = 0;
		size2 = 0;
	}
	else
	{
		// Both items are files (as opposed to folders).
		ULARGE_INTEGER fileSize1 = { { itemInfo1.wfd.nFileSizeLow, itemInfo1.wfd.nFileSizeHigh } };
		ULARGE_INTEGER fileSize2 = { { itemInfo2.wfd.nFileSizeLow, itemInfo2.wfd.nFileSizeHigh } };

		size1 = fileSize1.QuadPart;
		size2 = fileSize2.QuadPart;
	}

	if (size1 > size2)
	{
		return 1;
	}
	else if (size1 < size2)
	{
		return -1;
	}

	return 0;
}

int SortByType(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	if (itemInfo1.isRoot && !itemInfo2.isRoot)
	{
		return -1;
	}
	else if (!itemInfo1.isRoot && itemInfo2.isRoot)
	{
		return 1;
	}

	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetTypeColumnText(itemInfo); });
}

int SortByDate(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	DateType dateType)
{
	if (!itemInfo1.isFindDataValid && itemInfo2.isFindDataValid)
	{
		return -1;
	}
	else if (itemInfo1.isFindDataValid && !itemInfo2.isFindDataValid)
	{
		return 1;
	}
	else if (!itemInfo1.isFindDataValid && !itemInfo2.isFindDataValid)
	{
		return 0;
	}

	switch (dateType)
	{
	case DateType::Created:
		return CompareFileTime(&itemInfo1.wfd.ftCreationTime, &itemInfo2.wfd.ftCreationTime);

	case DateType::Modified:
		return CompareFileTime(&itemInfo1.wfd.ftLastWriteTime, &itemInfo2.wfd.ftLastWriteTime);

	case DateType::Accessed:
		return CompareFileTime(&itemInfo1.wfd.ftLastAccessTime, &itemInfo2.wfd.ftLastAccessTime);

	default:
		assert(false);
		break;
	}

	return 0;
}

int SortByTotalSize(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	bool TotalSize)
{
	ULARGE_INTEGER driveSpace1;
	BOOL res1 = GetDriveSpaceColumnRawData(itemInfo1, TotalSize, driveSpace1);

	ULARGE_INTEGER driveSpace2;
	BOOL res2 = GetDriveSpaceColumnRawData(itemInfo2, TotalSize, driveSpace2);

	if (res1 && !res2)
	{
		return 1;
	}
	else if (!res1 && res2)
	{
		return -1;
	}
	else if (!res1 && !res2)
	{
		return 0;
	}

	if (driveSpace1.QuadPart > driveSpace2.QuadPart)
	{
		return 1;
	}
	else if (driveSpace1.QuadPart < driveSpace2.QuadPart)
	{
		return -1;
	}

	return 0;
}

int SortByAttributes(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetAttributeColumnText(itemInfo); });
}

int SortByRealSize(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	auto getRealSize = [](const auto &itemInfo) -> std::optional<ULONGLONG>
	{
		ULARGE_INTEGER realFileSize;

		if (!GetRealSizeColumnRawData(itemInfo, realFileSize))
		{
			return std::nullopt;
		}

		return realFileSize.QuadPart;
	};
	const auto &realFileSize1 = GetSortValue(itemInfo1, getRealSize);
	const auto &realFileSize2 = GetSortValue(itemInfo2, getRealSize);

	// Items without a size are placed first.
	if (realFileSize1 == realFileSize2)
	{
		return 0;
	}

	return realFileSize1 < realFileSize2 ? -1 : 1;
}

int SortByShortName(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetShortNameColumnText(itemInfo); });
}

int SortByOwner(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetOwnerColumnText(itemInfo); });
}

int SortByVersionInfo(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	VersionInfoType versionInfoType)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetVersionColumnText(itemInfo, versionInfoType); });
}

int SortByShortcutTo(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetShortcutToColumnText(itemInfo); });
}

int SortByHardlinks(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	const auto &numHardLinks1 = GetSortValue(itemInfo1, GetHardLinksColumnRawData);
	const auto &numHardLinks2 = GetSortValue(itemInfo2, GetHardLinksColumnRawData);

	if (!numHardLinks1 && !numHardLinks2)
	{
		return 0;
	}
	else if (!numHardLinks1 && numHardLinks2)
	{
		return -1;
	}
	else if (numHardLinks1 && !numHardLinks2)
	{
		return 1;
	}
	else
	{
		return *numHardLinks1 - *numHardLinks2;
	}
}

int SortByExtension(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetExtensionColumnText(itemInfo); });
}

int SortByItemDetails(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	const SHCOLUMNID *pscid)
{
	// The value is null if the item doesn't have the property.
	auto getDetails = [pscid](const auto &itemInfo)
	{
		auto details = std::make_shared<wil::unique_variant>();
		HRESULT hr = GetItemDetailsRawData(itemInfo, pscid, details->addressof());
		return SUCCEEDED(hr) ? details : nullptr;
	};
	const auto &details1 = GetSortValue(itemInfo1, getDetails);
	const auto &details2 = GetSortValue(itemInfo2, getDetails);

	if (!details1 || !details2 || details1->vt != details2->vt)
	{
		return 0;
	}

	return VariantCompare(*details1, *details2);
}

int SortByImageProperty(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	PROPID PropertyId)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetImageColumnText(itemInfo, PropertyId); });
}

int SortByVirtualComments(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetControlPanelCommentsColumnText(itemInfo); });
}

int SortByFileSystem(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetFileSystemColumnText(itemInfo); });
}

int SortByPrinterProperty(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	PrinterInformationType printerInformationType)
{
	return CompareText(itemInfo1, itemInfo2, [&](const auto &itemInfo)
		{ return GetPrinterColumnText(itemInfo, printerInformationType); });
}

int SortByNetworkAdapterStatus(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2)
{
	return CompareText(itemInfo1, itemInfo2,
		[&](const auto &itemInfo) { return GetNetworkAdapterColumnText(itemInfo); });
}

int SortByMediaMetadata(const BasicItemInfo_t &itemInfo1, const BasicItemInfo_t &itemInfo2,
	MediaMetadataType mediaMetadataType)
{
	return CompareText(itemInfo1, itemInfo2, [&](const auto &itemInfo)
		{ return GetMediaMetadataColumnText(itemInfo, mediaMetadataType); });
}
