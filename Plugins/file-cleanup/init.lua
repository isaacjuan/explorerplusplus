-- File cleanup
--
--   Find duplicate files   Alt+Shift+D   files with exactly the same content
--   Find cleanup candidates  Alt+Shift+C   temporary files, old backups, old large files, ...
--
-- This plugin doesn't use AI: whether files are identical can be calculated, and what counts as
-- clutter is decided by the rules below. Both commands look in the current folder and its
-- subfolders. Nothing is selected for you, and files go to the Recycle Bin.

---------------------------------------------------------------------------------------------------
-- Settings
---------------------------------------------------------------------------------------------------

local MAX_ITEMS = 50000
local MAX_LISTED = 500

local DAY = 24 * 60 * 60
local MB = 1024 * 1024

-- Folders that belong to programs and version control. Files in them look like clutter or
-- duplicates, but are needed.
local EXCLUDED_FOLDERS = {
  "node_modules", "vcpkg", "vcpkg_installed", "site-packages", "__pycache__", "venv", ".git",
  ".svn", ".hg", ".vs", ".venv", "$RECYCLE.BIN", "System Volume Information", "Windows",
  "Program Files", "Program Files (x86)", "ProgramData", "AppData",
}

local TEMPORARY = {
  [".tmp"] = true, [".temp"] = true, [".crdownload"] = true, [".part"] = true, [".partial"] = true,
  [".dmp"] = true,
}
local BACKUP = { [".bak"] = true, [".old"] = true, [".orig"] = true }
local INSTALLER = { [".exe"] = true, [".msi"] = true, [".msix"] = true, [".iso"] = true }

-- Each rule returns a reason, or nil. "age" is the number of days since the file was changed, and
-- "paths" holds the lowercase paths of all files that were found.
local RULES = {
  function(item, age)
    if TEMPORARY[item.extension:lower()] and age > 7 then
      return "temporary file"
    end
  end,

  function(item, age, paths)
    -- Revit keeps numbered backups next to a file: House.0012.rvt belongs to House.rvt.
    local base, extension = item.path:lower():match("^(.*)%.%d%d%d%d(%.r[vft][tae])$")
    if base and age > 30 and paths[base .. extension] then
      return "Revit backup"
    end
  end,

  function(item, age)
    if BACKUP[item.extension:lower()] and age > 30 then
      return "old backup"
    end
  end,

  function(item, age)
    if item.extension:lower() == ".log" and age > 90 then
      return "old log"
    end
  end,

  function(item, age)
    if INSTALLER[item.extension:lower()] and age > 90 and item.path:lower():find("\\downloads\\", 1, true) then
      return "old installer"
    end
  end,

  function(item, age)
    if item.size > 100 * MB and age > 365 then
      return "large, not changed for over a year"
    end
  end,
}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local TITLE = "File cleanup"

local function formatSize(size)
  if size >= 1024 * MB then
    return string.format("%.1f GB", size / (1024 * MB))
  elseif size >= MB then
    return string.format("%.1f MB", size / MB)
  end
  return string.format("%d KB", math.ceil(size / 1024))
end

local running = false

-- Scans the current folder and calls callback(items, root, notes) with its files.
local function scanCurrentFolder(callback)
  if running then
    ui.messageBox("Still busy with the previous request.", TITLE)
    return
  end

  local tab = tabs.getActive()
  local root = tab and tab.location or ""
  if not (root:match("^%a:\\") or root:match("^\\\\")) then
    ui.messageBox("Open a folder on a disk first.", TITLE)
    return
  end

  running = true
  files.scan(root, { maxItems = MAX_ITEMS, excludeFolders = EXCLUDED_FOLDERS }, function(scan, err)
    if err then
      running = false
      ui.messageBox(err, TITLE)
      return
    end

    -- Cloud files that aren't on this disk take up no space, and reading them would download them.
    local items = {}
    for _, item in ipairs(scan.items) do
      if not item.isFolder and not item.isOffline then
        items[#items + 1] = item
      end
    end

    local notes = scan.truncated and string.format(
      " WARNING: only the first %d items in this folder were looked at.", MAX_ITEMS) or ""
    local ok, message = pcall(callback, items, root:gsub("\\+$", ""), notes)
    if not ok then
      running = false
      ui.messageBox("Something went wrong: " .. tostring(message), TITLE)
    end
  end)
end

-- Lets the user choose which of the entries to remove. Each entry has the fields item and text.
local function chooseAndRecycle(entries, root, label, notes)
  table.sort(entries, function(a, b)
    if a.item.size ~= b.item.size then
      return a.item.size > b.item.size
    end
    return a.item.path < b.item.path
  end)

  local lines, total = {}, 0
  for i, entry in ipairs(entries) do
    total = total + entry.item.size
    if i <= MAX_LISTED then
      lines[i] = string.format("%-10s   %s   |   %s", formatSize(entry.item.size),
        entry.item.path:sub(#root + 2), entry.text)
    end
  end

  local more = #entries > MAX_LISTED and string.format(" Only the largest %d are listed.", MAX_LISTED) or ""
  local chosen = ui.selectMany(TITLE, string.format("%d %s, %s in total.%s Click the files you want to remove.%s",
    #entries, label, formatSize(total), more, notes), lines)
  if not chosen or #chosen == 0 then
    return
  end

  local paths, size = {}, 0
  for i, index in ipairs(chosen) do
    paths[i] = entries[index].item.path
    size = size + entries[index].item.size
  end

  if ui.confirm(string.format("Move %d file(s) (%s) to the Recycle Bin?", #paths, formatSize(size)), TITLE) then
    local removed = files.recycle(paths)
    if removed < #paths then
      ui.messageBox(string.format("%d of %d files were removed.", removed, #paths), TITLE)
    end
  end
end

---------------------------------------------------------------------------------------------------
-- Duplicates
---------------------------------------------------------------------------------------------------

local PREFIX_BYTES = 64 * 1024
local WHOLE_FILE = 1 << 62

-- Returns the groups of two or more items that have the same key. Items without a key are left out.
local function groupBy(items, getKey)
  local byKey, order = {}, {}
  for _, item in ipairs(items) do
    local key = getKey(item)
    if key then
      if not byKey[key] then
        byKey[key] = {}
        order[#order + 1] = key
      end
      table.insert(byKey[key], item)
    end
  end

  local groups = {}
  for _, key in ipairs(order) do
    if #byKey[key] > 1 then
      groups[#groups + 1] = byKey[key]
    end
  end
  return groups
end

local function flatten(groups)
  local items = {}
  for _, group in ipairs(groups) do
    table.move(group, 1, #group, #items + 1, items)
  end
  return items
end

local function looksLikeCopy(name)
  name = name:lower()
  return name:find("%(%d+%)") or name:find("%- copy") or name:find("%- copia") or name:find("^copy of ")
    or name:find("^copia de ")
end

-- Whether a is the better of two copies to keep.
local function isBetterCopy(a, b)
  local copyA, copyB = looksLikeCopy(a.name) and 1 or 0, looksLikeCopy(b.name) and 1 or 0
  if copyA ~= copyB then
    return copyA < copyB
  elseif a.modified ~= b.modified then
    return a.modified < b.modified
  elseif #a.path ~= #b.path then
    return #a.path < #b.path
  end
  return a.path < b.path
end

local function hashItems(items, maxBytes, callback)
  local paths = {}
  for i, item in ipairs(items) do
    paths[i] = item.path
  end

  files.hash(paths, maxBytes, function(hashes)
    local ok, message = pcall(function()
      for i, item in ipairs(items) do
        item.hash = hashes[i]
      end
      callback()
    end)
    if not ok then
      running = false
      ui.messageBox("Something went wrong: " .. tostring(message), TITLE)
    end
  end)
end

local function hashKey(item)
  return item.hash and item.size .. ":" .. item.hash
end

local function duplicatesCommand()
  scanCurrentFolder(function(items, root, notes)
    -- Only files of the same size can be identical, and most of those already differ at the start.
    -- That leaves few files that need to be read completely.
    local sameSize = groupBy(items, function(item) return item.size > 0 and item.size or nil end)

    hashItems(flatten(sameSize), PREFIX_BYTES, function()
      local candidates = flatten(groupBy(flatten(sameSize), hashKey))

      -- The smaller files have already been read completely.
      local unfinished = {}
      for _, item in ipairs(candidates) do
        if item.size > PREFIX_BYTES then
          unfinished[#unfinished + 1] = item
        end
      end

      hashItems(unfinished, WHOLE_FILE, function()
        running = false

        -- One file of each group is kept, and isn't listed. That way, it's impossible to remove
        -- all copies.
        local entries = {}
        for _, group in ipairs(groupBy(candidates, hashKey)) do
          table.sort(group, isBetterCopy)
          for i = 2, #group do
            entries[#entries + 1] = {
              item = group[i], text = "same as " .. group[1].path:sub(#root + 2),
            }
          end
        end

        if #entries == 0 then
          ui.messageBox("No duplicate files were found." .. notes, TITLE)
          return
        end
        chooseAndRecycle(entries, root, "extra copies", notes)
      end)
    end)
  end)
end

---------------------------------------------------------------------------------------------------
-- Cleanup candidates
---------------------------------------------------------------------------------------------------

local function cleanupCommand()
  scanCurrentFolder(function(items, root, notes)
    running = false

    local paths = {}
    for _, item in ipairs(items) do
      paths[item.path:lower()] = true
    end

    local now = os.time()
    local entries = {}
    for _, item in ipairs(items) do
      local age = (now - item.modified) / DAY
      for _, rule in ipairs(RULES) do
        local reason = rule(item, age, paths)
        if reason then
          entries[#entries + 1] = {
            item = item, text = string.format("%s, last changed %s", reason, os.date("%Y-%m-%d", item.modified)),
          }
          break
        end
      end
    end

    if #entries == 0 then
      ui.messageBox("No cleanup candidates were found." .. notes, TITLE)
      return
    end
    chooseAndRecycle(entries, root, "candidates", notes)
  end)
end

---------------------------------------------------------------------------------------------------
-- Commands
---------------------------------------------------------------------------------------------------

menu.create("Find duplicate files\tAlt+Shift+D", duplicatesCommand)
menu.create("Find cleanup candidates\tAlt+Shift+C", cleanupCommand)

commands.onCommand.addListener(function(command)
  if command == "find_duplicates" then
    duplicatesCommand()
  elseif command == "find_cleanup" then
    cleanupCommand()
  end
end)
