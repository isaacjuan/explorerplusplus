This directory contains sample plugins that demonstrate functionality offered by the Explorer++ plugin API.

Loading plugins
---------------

Lua plugins are enabled by default. Explorer++ loads plugins from a "plugins" folder in the
same directory as the Explorer++ executable:

1. Create a "plugins" folder next to Explorer++.exe (or copy the sample folders below into it).
2. Each plugin is a subfolder containing a "plugin.json" manifest and the Lua file it names.
3. Start Explorer++.

Plugins can be turned off in Tools -> Options -> Advanced ("Enable plugins"). The setting takes
effect after Explorer++ is restarted. The legacy command line flag

    explorer++.exe --enable-features Plugins

is still accepted and forces plugins on.

Plugin API
----------

Global tables made available to every plugin:

  tabs       - get/getAll/create/update/refresh/move/close, plus onCreated/onMoved/onUpdated/onRemoved events.
               getActive() returns the active tab. create() accepts select = path, which selects an
               item once the folder has loaded.
  menu       - create(text, callback), remove(id): add/remove entries in the plugin menu.
  commands   - onCommand.addListener(function(command) ... end): called when a manifest command is invoked.
  selection  - getAll(): returns the selected items of the active tab. Each item has the fields
               name, path, extension, isFolder and size. Strings are UTF-8.
  files      - readText(path [, maxBytes]) -> content | nil, error
               writeText(path, content) -> true | nil, error
               Paths are UTF-8; readText defaults to 65536 bytes and handles UTF-8/UTF-16 BOMs.
               scan(path, options, callback): lists a folder in the background. options are
               recursive (default true), maxItems (default 2000) and excludeFolders (a list of
               names). callback(result) or callback(nil, error), where result has the fields items,
               truncated and unreadableFolders. Each item has the fields name, path, extension,
               isFolder, isOffline (a cloud file that isn't on this machine), size and
               modified. Hidden and system items are skipped.
               rename(path, newName) -> true | nil, error. Never overwrites an existing item.
               move(path, folder) -> true | nil, error. Never overwrites an existing item.
               createFolder(path) -> true | nil, error. Succeeds if the folder already exists.
               recycle(paths) -> count. Moves items to the Recycle Bin and returns how many are gone.
               hash(paths, maxBytes, callback): SHA-256 of the start of each file, calculated in
               the background. callback(hashes), with false for files that couldn't be read.
               extractText(path, options, callback): reads the text of a file in the background: text
               files, documents (PDF, Office and other formats Windows can read), images and scanned
               PDFs. options are maxBytes (default 65536), ocr (default true) and maxOcrPages
               (default 20). callback(text, { source, truncated }), where source is "text",
               "document" or "ocr", or callback(nil, error). Text recognition is done by Windows, on
               this machine, in the languages that are installed. It can misread or drop digits.
               getDataDirectory() -> path | nil, error. A per-user folder for plugin data.
  ai         - chat(messages [, callback]) -> requestId
               ask(prompt [, callback]) -> requestId
               messages is an array of { role = "system"|"user"|"assistant", content = "..." }.
               Requests use an OpenAI-compatible Chat Completions endpoint (POST
               <endpoint>/chat/completions). The callback is optional and runs later on the UI
               thread: callback(content) on success, callback(nil, error) on failure.
               embed(texts, options, callback) -> requestId
               Turns each text into a vector (POST <endpoint>/embeddings). options are model and
               endpoint. Without an endpoint, the configured endpoint and API key are used. The
               key is never sent to an endpoint given in options. Remote endpoints must use https.
               confirmSend(description [, title]) -> boolean: asks the user whether the content
               that's described can be sent. Returns true without asking if the AI is on this
               machine. The answer covers the next chat request and the ones made in its callback.
               If a plugin doesn't call this, Explorer++ asks a general question itself before
               anything is sent to a remote AI. For embed, that's once per plugin and AI until
               Explorer++ is restarted. If the user says no, the callback gets (nil, error).
               getInfo() -> { endpoint, model, isLocal }: where chat requests are sent.
  vector     - Compares vectors from ai.embed quickly. They are first turned into strings with one byte
               per number, which are also compact enough to store.
               encode(numbers) -> string
               similarities(encoded, list) -> array of numbers: the cosine similarity (-1 to 1) of a
               vector and each of the encoded vectors in list. It's -1 for a vector of another size.
               average(list) -> string: the average direction of a list of encoded vectors.
  ui         - Messages are shown in the details panel if that's open: turn on View -> Display Window.
               It's on the right by default. If it's at the bottom, right-click it and choose the
               option to position it on the right.
               messageBox(text [, title]): shows a message in the details panel, or else in a modal
               message box.
               showText(title, text): the same for longer text, which can be scrolled and copied.
               showProgress(title, text): shows text in the details panel until the next message.
               Does nothing if the panel isn't open.
               confirm(text [, title]) -> boolean: Yes/No question.
               prompt(title, label [, initialText]) -> string | nil: asks for a line of text.
               select(title, label, items) -> index | nil: lets the user pick from a list.
               selectMany(title, label, items [, selected]) -> array of indexes | nil: lets the user
               turn items on and off.

The AI endpoint (base URL, e.g. http://127.0.0.1:8080/v1), model and optional API key are
configured in Tools -> Options -> AI. The Preset drop-down can fill in the endpoint and model
for DeepSeek (cloud: https://api.deepseek.com, deepseek-chat) or Ollama (local:
http://127.0.0.1:11434/v1, qwen4:35b-a3b), or you can enter your own values ("Custom").
A remote endpoint must use https. Plain http is only allowed for this machine (127.0.0.1, ::1 or
localhost). When an API key is set it is sent as "Authorization: Bearer <key>". The key is stored
encrypted for your Windows user account. It has to be entered again on another machine.

The manifest's "std_libs_required" list controls which Lua standard libraries are opened
(e.g. ["base", "table", "string"]).

Sample plugins
--------------

  All plugins that read files also read PDF and Office files, images and scanned PDFs. The formats
  of Office need Office on this machine, except for .xlsx, .doc, .xls and .ppt.

  ai-content          - summarizes the selected files (Alt+Shift+U), extracts dates, amounts, people
                        and actions (Alt+Shift+X), explains what changed between two versions
                        (Alt+Shift+V) and shows the text of a file or scan (Alt+Shift+O).
  ai-explain          - asks the configured AI to explain the selected file
                        (Tools -> "AI: Explain selected file", or Alt+Shift+E; command
                        "ai_explain").
  ai-semantic-search  - finds files by meaning. Commands (all in the Tools menu):
                          Index this folder      Alt+Shift+I
                          Search by meaning      Alt+Shift+S
                          Find similar files     Alt+Shift+M
                          Find near-duplicates
                          Ask about this folder  Alt+Shift+Q
                        Needs an embedding model. The default runs locally through Ollama:
                            ollama pull embeddinggemma
                        The model and the limits are set at the top of its init.lua.
  ai-rename           - suggests names for the selected files, and renames them after you
                        confirm (Alt+Shift+N).
  ai-organize         - suggests subfolders for the files in the current folder and moves the
                        files you select (Alt+Shift+G). The last run can be undone.
  ai-tags             - suggests tags for the selected files (Alt+Shift+T) and lists files by
                        tag (Alt+Shift+B).
  file-cleanup        - finds duplicate files (Alt+Shift+D) and files that can probably be removed
                        (Alt+Shift+C). Doesn't use AI. Files go to the Recycle Bin.
  sort_tabs_by_name   - sorts tabs by name.
  update_accelerators - example of updating accelerators.
  update_theme_colors - example of updating theme colors.
