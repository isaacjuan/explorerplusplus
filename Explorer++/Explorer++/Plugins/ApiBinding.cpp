// Copyright (C) Explorer++ Project
// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the top level directory

#include "stdafx.h"
#include "Plugins/ApiBinding.h"
#include "AppServices.h"
#include "Plugins/AiApi.h"
#include "Plugins/CommandApi/Events/CommandInvoked.h"
#include "Plugins/FilesApi.h"
#include "Plugins/MenuApi.h"
#include "Plugins/SelectionApi.h"
#include "Plugins/UiApi.h"
#include "Plugins/VectorApi.h"
#include "Plugins/TabsApi/Events/TabCreated.h"
#include "Plugins/TabsApi/Events/TabMoved.h"
#include "Plugins/TabsApi/Events/TabRemoved.h"
#include "Plugins/TabsApi/Events/TabUpdated.h"
#include "Plugins/TabsApi/TabsApi.h"
#include "ShellBrowser/SortModes.h"
#include "ShellBrowser/ViewModes.h"
#include "../Helper/EnumHelper.h"
#include <magic_enum/magic_enum.hpp>
#include <sol/sol.hpp>

void BindTabsAPI(sol::state &state, TabEvents *tabEvents, BrowserList *browserList,
	TabList *tabList, const Config *config);
void BindMenuApi(sol::state &state, Plugins::PluginMenuItemsRegistry *pluginMenuItemsRegistry);
void BindCommandApi(int pluginId, sol::state &state,
	Plugins::PluginCommandManager *pluginCommandManager);
void BindSelectionApi(sol::state &state, BrowserList *browserList);
void BindFilesApi(sol::state &state, const Runtime *runtime);
void BindAiApi(sol::state &state, AiClient *aiClient, BrowserList *browserList);
void BindUiApi(sol::state &state, BrowserList *browserList);
void BindVectorApi(sol::state &state);
template <typename T>
void BindObserverMethods(sol::state &state, sol::table &parentTable,
	const std::string &observerTableName, const std::shared_ptr<T> &object);
template <Enum T>
void AddEnum(sol::state &state, sol::table &parentTable, const std::string &name);
sol::table MarkTableReadOnly(sol::state &state, sol::table &table);
int deny(lua_State *state);

void Plugins::BindAllApiMethods(int pluginId, sol::state &state, AppServices *appServices)
{
	BindTabsAPI(state, appServices->GetTabEvents(), appServices->GetBrowserList(),
		appServices->GetTabList(), appServices->GetConfig());
	BindMenuApi(state, appServices->GetPluginMenuItemsRegistry());
	BindCommandApi(pluginId, state, appServices->GetPluginCommandManager());
	BindSelectionApi(state, appServices->GetBrowserList());
	BindFilesApi(state, appServices->GetRuntime());
	BindAiApi(state, appServices->GetAiClient(), appServices->GetBrowserList());
	BindUiApi(state, appServices->GetBrowserList());
	BindVectorApi(state);
}

void BindTabsAPI(sol::state &state, TabEvents *tabEvents, BrowserList *browserList,
	TabList *tabList, const Config *config)
{
	std::shared_ptr<Plugins::TabsApi> tabsApi =
		std::make_shared<Plugins::TabsApi>(browserList, tabList, config);

	sol::table tabsTable = state.create_named_table("tabs");
	sol::table tabsMetaTable = MarkTableReadOnly(state, tabsTable);

	tabsMetaTable.set_function("getAll", &Plugins::TabsApi::GetAll, tabsApi);
	tabsMetaTable.set_function("get", &Plugins::TabsApi::Get, tabsApi);
	tabsMetaTable.set_function("getActive", &Plugins::TabsApi::GetActive, tabsApi);
	tabsMetaTable.set_function("create", &Plugins::TabsApi::Create, tabsApi);
	tabsMetaTable.set_function("update", &Plugins::TabsApi::Update, tabsApi);
	tabsMetaTable.set_function("refresh", &Plugins::TabsApi::Refresh, tabsApi);
	tabsMetaTable.set_function("move", &Plugins::TabsApi::Move, tabsApi);
	tabsMetaTable.set_function("close", &Plugins::TabsApi::Close, tabsApi);

	std::shared_ptr<Plugins::TabCreated> tabCreated =
		std::make_shared<Plugins::TabCreated>(tabEvents);
	BindObserverMethods(state, tabsMetaTable, "onCreated", tabCreated);

	std::shared_ptr<Plugins::TabMoved> tabMoved = std::make_shared<Plugins::TabMoved>(tabEvents);
	BindObserverMethods(state, tabsMetaTable, "onMoved", tabMoved);

	std::shared_ptr<Plugins::TabUpdated> tabUpdated =
		std::make_shared<Plugins::TabUpdated>(tabEvents);
	BindObserverMethods(state, tabsMetaTable, "onUpdated", tabUpdated);

	std::shared_ptr<Plugins::TabRemoved> tabRemoved =
		std::make_shared<Plugins::TabRemoved>(tabEvents);
	BindObserverMethods(state, tabsMetaTable, "onRemoved", tabRemoved);

	// clang-format off
	tabsMetaTable.new_usertype<Plugins::TabsApi::FolderSettings>("FolderSettings",
		"viewMode", &Plugins::TabsApi::FolderSettings::viewMode,
		"__tostring", &Plugins::TabsApi::FolderSettings::ToString);

	tabsMetaTable.new_usertype<Plugins::TabsApi::Tab>("Tab",
		"id", &Plugins::TabsApi::Tab::id,
		"location", &Plugins::TabsApi::Tab::location,
		"name", &Plugins::TabsApi::Tab::name,
		"locked", &Plugins::TabsApi::Tab::locked,
		"addressLocked", &Plugins::TabsApi::Tab::addressLocked,
		"folderSettings", &Plugins::TabsApi::Tab::folderSettings,
		"__tostring", &Plugins::TabsApi::Tab::ToString);
	// clang-format on

	AddEnum<ViewMode>(state, tabsMetaTable, "ViewMode");
	AddEnum<SortMode>(state, tabsMetaTable, "SortMode");
}

void BindMenuApi(sol::state &state, Plugins::PluginMenuItemsRegistry *pluginMenuItemsRegistry)
{
	std::shared_ptr<Plugins::MenuApi> menuApi =
		std::make_shared<Plugins::MenuApi>(pluginMenuItemsRegistry);

	sol::table menuTable = state.create_named_table("menu");
	sol::table metaTable = MarkTableReadOnly(state, menuTable);

	metaTable.set_function("create", &Plugins::MenuApi::Create, menuApi);
	metaTable.set_function("remove", &Plugins::MenuApi::Remove, menuApi);
}

void BindCommandApi(int pluginId, sol::state &state,
	Plugins::PluginCommandManager *pluginCommandManager)
{
	sol::table commandsTable = state.create_named_table("commands");
	sol::table commandsMetaTable = MarkTableReadOnly(state, commandsTable);

	std::shared_ptr<Plugins::CommandInvoked> commandInvoked =
		std::make_shared<Plugins::CommandInvoked>(pluginCommandManager, pluginId);
	BindObserverMethods(state, commandsMetaTable, "onCommand", commandInvoked);
}

void BindSelectionApi(sol::state &state, BrowserList *browserList)
{
	std::shared_ptr<Plugins::SelectionApi> selectionApi =
		std::make_shared<Plugins::SelectionApi>(browserList);

	sol::table selectionTable = state.create_named_table("selection");
	sol::table metaTable = MarkTableReadOnly(state, selectionTable);

	// Returning the vector itself would result in items that refer to its elements. Those items would
	// become invalid once the vector is garbage collected, even if the plugin is still using them.
	metaTable.set_function("getAll",
		[selectionApi] { return sol::as_table(selectionApi->GetAll()); });

	// clang-format off
	metaTable.new_usertype<Plugins::SelectionApi::Item>("SelectionItem",
		"name", &Plugins::SelectionApi::Item::name,
		"path", &Plugins::SelectionApi::Item::path,
		"extension", &Plugins::SelectionApi::Item::extension,
		"isFolder", &Plugins::SelectionApi::Item::isFolder,
		"size", &Plugins::SelectionApi::Item::size,
		"__tostring", &Plugins::SelectionApi::Item::ToString);
	// clang-format on
}

void BindFilesApi(sol::state &state, const Runtime *runtime)
{
	std::shared_ptr<Plugins::FilesApi> filesApi =
		std::make_shared<Plugins::FilesApi>(runtime);

	sol::table filesTable = state.create_named_table("files");
	sol::table metaTable = MarkTableReadOnly(state, filesTable);

	metaTable.set_function("readText", &Plugins::FilesApi::LuaReadText, filesApi);
	metaTable.set_function("writeText", &Plugins::FilesApi::LuaWriteText, filesApi);
	metaTable.set_function("rename", &Plugins::FilesApi::LuaRename, filesApi);
	metaTable.set_function("getDataDirectory", &Plugins::FilesApi::LuaGetDataDirectory, filesApi);
	metaTable.set_function("scan", &Plugins::FilesApi::Scan, filesApi);
	metaTable.set_function("hash", &Plugins::FilesApi::Hash, filesApi);
	metaTable.set_function("extractText", &Plugins::FilesApi::ExtractText, filesApi);
	metaTable.set_function("move", &Plugins::FilesApi::LuaMove, filesApi);
	metaTable.set_function("createFolder", &Plugins::FilesApi::LuaCreateFolder, filesApi);
	metaTable.set_function("recycle", &Plugins::FilesApi::Recycle, filesApi);
}

void BindAiApi(sol::state &state, AiClient *aiClient, BrowserList *browserList)
{
	auto uiApi = std::make_shared<Plugins::UiApi>(browserList);
	std::shared_ptr<Plugins::AiApi> aiApi = std::make_shared<Plugins::AiApi>(aiClient,
		[uiApi](const std::string &text, const std::string &title)
		{ return uiApi->Confirm(text, title); });

	sol::table aiTable = state.create_named_table("ai");
	sol::table metaTable = MarkTableReadOnly(state, aiTable);

	metaTable.set_function("chat", &Plugins::AiApi::Chat, aiApi);
	metaTable.set_function("ask", &Plugins::AiApi::Ask, aiApi);
	metaTable.set_function("embed", &Plugins::AiApi::Embed, aiApi);
	metaTable.set_function("confirmSend", &Plugins::AiApi::ConfirmSend, aiApi);
	metaTable.set_function("getInfo", &Plugins::AiApi::GetInfo, aiApi);
}

void BindUiApi(sol::state &state, BrowserList *browserList)
{
	std::shared_ptr<Plugins::UiApi> uiApi = std::make_shared<Plugins::UiApi>(browserList);

	sol::table uiTable = state.create_named_table("ui");
	sol::table metaTable = MarkTableReadOnly(state, uiTable);

	metaTable.set_function("messageBox", &Plugins::UiApi::MessageBox, uiApi);
	metaTable.set_function("showText", &Plugins::UiApi::ShowText, uiApi);
	metaTable.set_function("showProgress", &Plugins::UiApi::ShowProgress, uiApi);
	metaTable.set_function("confirm", &Plugins::UiApi::Confirm, uiApi);
	metaTable.set_function("prompt", &Plugins::UiApi::Prompt, uiApi);
	metaTable.set_function("select", &Plugins::UiApi::Select, uiApi);
	metaTable.set_function("selectMany", &Plugins::UiApi::SelectMany, uiApi);
}

void BindVectorApi(sol::state &state)
{
	sol::table vectorTable = state.create_named_table("vector");
	sol::table metaTable = MarkTableReadOnly(state, vectorTable);

	metaTable.set_function("encode", &Plugins::VectorApi::Encode);
	metaTable.set_function("similarities", &Plugins::VectorApi::Similarities);
	metaTable.set_function("average", &Plugins::VectorApi::Average);
}

template <typename T>
void BindObserverMethods(sol::state &state, sol::table &parentTable,
	const std::string &observerTableName, const std::shared_ptr<T> &object)
{
	static_assert(std::is_base_of<Plugins::Event, T>::value, "T must inherit from Plugins::Event");

	sol::table observerTable = parentTable.create_named(observerTableName);
	sol::table observerMetaTable = MarkTableReadOnly(state, observerTable);

	observerMetaTable.set_function("addListener", &T::addObserver, object);
	observerMetaTable.set_function("removeListener", &T::removeObserver, object);
}

// This is used instead of the new_enum function provided by Sol, as
// that function is designed for compile-time enum value lists (there is
// a variant that accepts std::initializer_list, but that's designed for
// static lists of items as well). There's no way to specify a list of
// enum values that are created at runtime.
// The new_enum function is simple enough to emulate though, as all it
// does is create a (possibly read-only) table with the specified enum
// values.
template <Enum T>
void AddEnum(sol::state &state, sol::table &parentTable, const std::string &name)
{
	sol::table enumTable = parentTable.create_named(name);
	sol::table enumMetaTable = MarkTableReadOnly(state, enumTable);

	for (auto &[enumValue, enumName] : magic_enum::enum_entries<T>())
	{
		enumMetaTable.set(enumName, enumValue);
	}
}

sol::table MarkTableReadOnly(sol::state &state, sol::table &table)
{
	sol::table metaTable = state.create_table();

	metaTable[sol::meta_function::new_index] = deny;
	metaTable[sol::meta_function::index] = metaTable;

	table[sol::metatable_key] = metaTable;

	return metaTable;
}

int deny(lua_State *state)
{
	return luaL_error(state, "Attempt to modify read-only table");
}
