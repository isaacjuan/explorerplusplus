# Windows Terminal control

`Microsoft.Terminal.Control.dll` is the terminal control of [Windows Terminal](https://github.com/microsoft/terminal)
(MIT license, see `LICENSE`). It's used by the terminal panel and is loaded when that's first shown.

- Source: NuGet package `CI.Microsoft.Terminal.Wpf`, version 1.25.260303002, built by Microsoft from
  commit 9ae724aa5b080aafbeea2bbf88db630b182cc802.
- The files are unchanged and signed by Microsoft Corporation.
- Package: https://www.nuget.org/packages/CI.Microsoft.Terminal.Wpf

To update: replace the files, check their signature with `Get-AuthenticodeSignature` and compare the
functions in `HwndTerminal.hpp` with `Terminal/TerminalControl.cpp`.

SHA-256:

    9769a85590a4a337f1860440bc2076c7710e2ec021f67b32d26fe36ac7f153f1 *native-ARM64/Microsoft.Terminal.Control.dll
    cc575e24b32806a6e8d3a022022cc22e4179d9aba6b8aca217982a96d03a2de3 *native-Win32/Microsoft.Terminal.Control.dll
    37c26108dad75c1f73784184cb34e8b14de8aff8f1053319e40aa47453476e5f *native-x64/Microsoft.Terminal.Control.dll
