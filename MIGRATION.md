# Name migration (Windows)

PlumTerm is now **CoderTerm** and PlumCode is now **AskAgents**. The new apps do not read anything saved under the
old names, so a machine that had them is moved by hand, once.

**Untested:** these steps were written from the source code and installer scripts. Nobody has run them on Windows.

## Instructions for the AI assistant helping with this

- Use PowerShell. Look before you change anything, and show what you found.
- Copy, do not move. Delete nothing until the user confirms the new apps work (step 6).
- If something does not match this file, stop and ask.
- `settings.json` may hold an API token. Do not print its contents.

## 1. See what is installed

```powershell
$paths = "$env:LOCALAPPDATA\PlumTerm", "$env:LOCALAPPDATA\Programs\PlumTerm",
         "$env:USERPROFILE\.config\PlumTerm", "$env:USERPROFILE\.config\TerminalPro", "$env:USERPROFILE\.config\terminal",
         "$env:LOCALAPPDATA\Programs\plumcode", "$env:LOCALAPPDATA\plumcode-src"
$paths | ForEach-Object { "{0}  {1}" -f (Test-Path $_), $_ }
Get-Command plumterm, plumcode, pluminate-ai -ErrorAction SilentlyContinue | Select-Object Name, Source
"HOME=$env:HOME XDG_CONFIG_HOME=$env:XDG_CONFIG_HOME"
```

The terminal keeps `settings.json` and `session.json` in `<config>\PlumTerm`, where `<config>` is `XDG_CONFIG_HOME` if
set, otherwise `HOME\.config`, otherwise `%USERPROFILE%\.config`. If that folder has neither file, look in
`<config>\TerminalPro`, then `<config>\terminal`, then `.config\PlumTerm` inside the old install folder.

AskAgents keeps its settings and sessions where PlumCode did, so it needs no data migration.

## 2. Close the old apps

Ask the user to quit PlumTerm and every running `plumcode`. PlumTerm saves its tabs while it runs.

## 3. Back up and copy the terminal's data

Set `$old` to the folder found in step 1.

```powershell
$config = if ($env:XDG_CONFIG_HOME) { $env:XDG_CONFIG_HOME } elseif ($env:HOME) { "$env:HOME\.config" } else { "$env:USERPROFILE\.config" }
$old = "$config\PlumTerm"
$new = "$config\CoderTerm"
Copy-Item $old "$old.backup" -Recurse
if (Test-Path "$new\settings.json") { throw "$new already has settings: ask before overwriting" }
New-Item -ItemType Directory $new -Force | Out-Null
"settings.json", "session.json" | ForEach-Object { if (Test-Path "$old\$_") { Copy-Item "$old\$_" $new } }
```

## 4. Install CoderTerm

First check the [releases](https://github.com/Pluminate/coderterm/releases). If one has a `CoderTerm-*-windows-x64.zip`,
unzip it to `%LOCALAPPDATA%\CoderTerm` and run `coderterm.exe`. Releases up to 1.3.0 only have `PlumTerm` files; do
not use those.

Otherwise build from source. It needs Git for Windows, Visual Studio Build Tools (C++), CMake, Ninja, Rust and Qt 6
(Widgets, Concurrent, Svg). Run in Git Bash, with your Qt folder:

```bash
git clone https://github.com/Pluminate/coderterm.git
cd coderterm
QT_DIR=C:/Qt/<version>/<msvc folder> ./install-local.sh
```

## 5. Install AskAgents

In PowerShell:

```powershell
irm https://raw.githubusercontent.com/Pluminate/askagents/main/install.ps1 | iex
```

Open a new terminal and run `askagents`. Its interactive chat has not been tried on Windows yet, so test that too.

## 6. Check, then remove the old versions

Ask the user to confirm that CoderTerm opens with their settings and tabs, and that `askagents` answers a prompt. Only
then:

```powershell
Remove-Item "$env:LOCALAPPDATA\PlumTerm", "$env:LOCALAPPDATA\Programs\PlumTerm", "$env:LOCALAPPDATA\Programs\plumcode",
            "$env:LOCALAPPDATA\plumcode-src" -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\PlumTerm.lnk" -ErrorAction SilentlyContinue
$gone = "$env:LOCALAPPDATA\Programs\plumcode", "$env:LOCALAPPDATA\Programs\pluminate-ai"
$entries = [Environment]::GetEnvironmentVariable("Path", "User") -split ";" | Where-Object { $_ -and ($gone -notcontains $_) }
[Environment]::SetEnvironmentVariable("Path", ($entries -join ";"), "User")
```

Keep `<config>\PlumTerm.backup` until you are sure nothing is missing.

## Undo

The old data is untouched until you delete it. Before step 6, start PlumTerm or `plumcode` as before. To start the
move again, delete `<config>\CoderTerm` and return to step 3.
