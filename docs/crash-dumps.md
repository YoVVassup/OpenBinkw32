# Crash dumps (WER LocalDumps)

The DLL does not install its own crash handler. To collect a dump of a game
crash, use the Windows Error Reporting (WER) LocalDumps feature. Windows
writes a `.dmp` file when the game process crashes.

## Enable LocalDumps for the game

Dumps are configured per crashing executable, not per DLL. Use the game's
`.exe` name in the key:

```text
HKLM\SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\<game.exe>
```

On 64-bit Windows a 32-bit game reads the 32-bit registry view. Add the same
key and values under
`HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\Windows Error Reporting\LocalDumps\<game.exe>`
if dumps do not appear. Administrator rights are needed.

Values (all optional; the defaults are in parentheses):

| Value | Type | Meaning |
|---|---|---|
| `DumpFolder` | `REG_EXPAND_SZ` | Dump directory (`%LOCALAPPDATA%\CrashDumps`). The game must be able to write to it. |
| `DumpCount` | `REG_DWORD` | Maximum number of dumps kept (`10`). The oldest is replaced. |
| `DumpType` | `REG_DWORD` | `1` = mini dump (`1`), `2` = full memory dump (large file). |

Example from an elevated Command Prompt (replace `MyGame.exe` and the folder):

```bat
reg add "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\Windows Error Reporting\LocalDumps\MyGame.exe" /v DumpFolder /t REG_EXPAND_SZ /d "C:\CrashDumps\MyGame" /f
reg add "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\Windows Error Reporting\LocalDumps\MyGame.exe" /v DumpCount /t REG_DWORD /d 10 /f
reg add "HKLM\SOFTWARE\WOW6432Node\Microsoft\Windows\Windows Error Reporting\LocalDumps\MyGame.exe" /v DumpType /t REG_DWORD /d 1 /f
```

Dump files are named like `MyGame.exe.<pid>.dmp`. Delete the `MyGame.exe`
key to turn collection off.

## Get the matching binkw32.pdb

The debug symbols are published with each GitHub Release of openbinkw32
(https://github.com/YoVVassup/OpenBinkw32/releases): the `binkw32-<tag>`
release assets contain `binkw32.dll`, `binkw32.pdb` and `checksums.txt`
(SHA-256 for both files). The `binkw32-<tag>` CI artifact has the same files. The PDB must match the DLL build exactly: same commit,
compiler and build options. A locally built DLL uses
`build/bin/Release/binkw32.pdb`.

The DLL stores only the file name `binkw32.pdb`, so a debugger finds the
symbols when the PDB is in the symbol path. Put it next to the dump or add its
folder to the symbol path.

## Open the dump

- **WinDbg** (Modern WinDbg or WinDbg Preview): File > Open crash dump, select
  the `.dmp` file, then set the symbol path and analyse:

  ```text
  .symfix
  .sympath+ C:\path\to\folder\with\binkw32.pdb
  .reload
  !analyze -v
  ```

  `k` shows the call stack. Frames in `binkw32.dll` resolve to function names
  and source lines when the matching PDB is loaded. `.symfix` adds the
  Microsoft symbol server for Windows DLL symbols.
- **Visual Studio**: File > Open > File and select the `.dmp` file. Add the
  PDB folder under Debug > Options > Debugging > Symbols, then start debugging
  with mixed or native mode.

Crash dumps contain the game's memory and may contain personal data. Store
and share them accordingly.
