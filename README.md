# Explorer++, modified version by Juan Palma

This is an independent, modified version of [Explorer++](https://github.com/derceg/explorerplusplus), the file manager for Windows created by **David Erceg**. It isn't made, supported or endorsed by the original project, so please don't report problems with this version there.

## What's different

* __Details panel__ on the right, with file previews (including a hex view of binary files and the contents of zip archives), formatted Markdown and the answers of plugins
* __SSH__ terminal and server files, see [below](#ssh)
* __Terminal__ below the file list (PowerShell, PowerShell as administrator or Command Prompt) that follows the current folder
* __Git__ panel, a Git column in the file list, and changes shown with line numbers and colors. Repositories are only read, never changed
* __AI plugins__ for explaining, organizing, renaming, tagging and semantically searching files, using a local or remote AI. Nothing is sent to a remote AI without asking first. See [Plugins/Readme.txt](Plugins/Readme.txt)
* A plugin for finding duplicates and cleaning up files, and more functions for plugins
* Subtle gridlines and a new icon

## SSH

__Tools > Connect to SSH Server__ asks for an address, user name and password, and then shows:

* a terminal on the server
* the server's files in place of the local file list, with upload, download, rename, delete and new folder. The folder stays in step with the terminal
* previews of server files in the details panel

The key of a server is shown the first time and has to be confirmed. A changed key is refused. Addresses and user names are remembered; passwords aren't stored. A file that's replaced by an upload keeps its old content until the new one has fully arrived.

Current limits:

* Sign-in is by password (including keyboard-interactive) only. SSH keys aren't supported yet
* One server at a time
* No drag and drop of server files, and no editing of a file directly on the server
* This is new and has had little use against real servers

The changes were made in December 2026 and are listed in the [commit history](https://github.com/isaacjuan/explorerplusplus/commits/feature/git-pane).

## Credits

* __Explorer++__: David Erceg and the [contributors](https://github.com/derceg/explorerplusplus/graphs/contributors) and translators of the original project. Nearly everything this version is built on is their work
* __Changes in this version__: Juan Palma, developed with AI (Claude by Anthropic, using Claude Code). The commits that were written with AI say so
* __Added libraries__: [libgit2](https://libgit2.org/) (GPLv2 with linking exception) with [PCRE2](https://www.pcre.org/) (BSD), [http-parser](https://github.com/nodejs/http-parser) (MIT) and [zlib](https://zlib.net/) (zlib), [libssh2](https://libssh2.org/) (BSD) with [OpenSSL](https://openssl-library.org/) (Apache 2.0), [MD4C](https://github.com/mity/md4c) by Martin Mitáš (MIT), and the terminal control of [Windows Terminal](https://github.com/microsoft/terminal) by Microsoft (MIT)
* All libraries are listed under Help > About > Third-party credits

## License

Like the original, this version is licensed under the [GNU General Public License, version 3](LICENSE).

---

_The rest of this page is the readme of the original project. The badges, builds, documentation and translations below belong to it and don't include the changes above._

[![Build](https://github.com/derceg/explorerplusplus/actions/workflows/build.yml/badge.svg)](https://github.com/derceg/explorerplusplus/actions/workflows/build.yml)
[![Documentation Status](https://readthedocs.org/projects/explorerplusplus/badge/?version=latest)](https://explorerplusplus.readthedocs.io/en/latest/?badge=latest)
[![Crowdin](https://d322cqt584bo4o.cloudfront.net/explorerplusplus/localized.svg)](https://crowdin.com/project/explorerplusplus)

# Explorer++

Explorer++ is a lightweight and fast file manager for Windows.

## Features

* With the option to save to the registry or a configuration file, Explorer++ is __completely portable__
* __Tabbed browsing__ for easy management of multiple folders
* Display window shows previews of files as they are selected
* __Easy-to-remember keyboard shortcuts__ for quick navigation
* Customizable user interface
* Full drag-and-drop support with other applications, including Windows Explorer
* Advanced file operations such as merging and splitting supported
* Change file dates and attributes
* Save a directory listing
* Bookmark tabs
* __Search__ for files using their name and attributes
* Switch between icon, list, detail, thumbnail and tile view
* Filter files

## Latest Builds

### 32-bit

[explorerpp_x86.zip](https://download.explorerplusplus.com/dev/latest/explorerpp_x86.zip)

### 64-bit

[explorerpp_x64.zip](https://download.explorerplusplus.com/dev/latest/explorerpp_x64.zip)

### ARM64

[explorerpp_arm64.zip](https://download.explorerplusplus.com/dev/latest/explorerpp_arm64.zip)

### Translations

[explorerpp_translations.zip](https://download.explorerplusplus.com/dev/latest/explorerpp_translations.zip)

For a full list of builds, see https://explorerplusplus.com/builds.

## Building Explorer++

For instructions on how to build Explorer++, see [BUILDING.md](BUILDING.md).

## Documentation

Documentation is available online at [Read the Docs](https://explorerplusplus.readthedocs.io/en/latest/).

## Translations

Translations are managed with [Crowdin](https://crowdin.com/project/explorerplusplus). To contribute to a translation, sign up with Crowdin, then edit the file corresponding to your language. If your language isn't listed, use the contact link shown on the project page to request it.
