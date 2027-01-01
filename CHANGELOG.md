# Changelog

All notable changes to this project will be documented in this file.

---

## [Unreleased]
### Added
- askagents chat: a long paste, such as a stack trace, can be compacted by a cheap model of your choice before you send it; the lines it keeps are word for word (needs an up-to-date askagents).
- askagents chat: a sent picture stays a blue "[Image #1]" in your message, as in the box, and a click shows it.

### Fixed
- Quitting with an askagents chat open no longer crashes.
- Plugging in or removing a display no longer re-applies the whole theme to every pane, which could leave the window not responding.
- askagents chat on Windows: a code block inside a numbered list no longer swallows the items after it.

### Changed
- A new icon, which can be made out on a taskbar. On Windows it is now part of the program itself.

### Added
- askagents chat: middle-click to scroll, as in Pluminate: move the mouse up or down from the mark, and middle-click again (or Esc) to stop.
- askagents chat: text between backticks shows as code, and lines between ``` as a code block, both as you type and in your sent messages, without showing the backticks.
- askagents chat: with text selected in the message box, typing `, " or ' surrounds it.
- askagents chat: the Up and Down arrows go through your earlier messages, as in the terminal.

---

## [1.4.0] - 2026-12-31
### Renamed
- PlumTerm is now **CoderTerm** (command `coderterm`), and the agent chat's tool is now **AskAgents** (command `askagents`).
- This is a clean break: settings and saved tabs from the old name are not read. To move them, see [MIGRATION.md](MIGRATION.md).
- The chat needs AskAgents: install it from https://github.com/Pluminate/askagents
### Added
- askagents chat: the pull request in the header says how many comments it has, and how many of them by bots (robot) and people (figure),, where there is room (needs an up-to-date askagents).
- askagents chat: right-click a session to **Close** it, or **Remove from history** one listed there, with **Undo remove** under the list for half a minute, counted down by a small pie.
- askagents chat: a download button on each picture in **Media** saves a copy to Downloads.
### Changed
- askagents chat: **Pull**, **Commit** and **Push** are at the foot of the session list, and the button for the right pane is a larger icon.
- askagents chat: **Add option** looks like the rest of the chat, and its instructions box can be seen.
- askagents chat: the right pane is open from the start in a wide window, just wide enough for its tab names, and never narrower. A width you dragged is kept.
- askagents chat: the large "From …" and "You sent" labels on those pictures are now a small arrow (down or up); hover for who.
- askagents chat: the box you type in stands out more from the background, above all in dark mode.
### Added
- askagents chat: the agent is told when a message was dictated, so it reads misheard words as such (needs an up-to-date askagents).
- Without Oh My Zsh: as you type, the rest of an earlier command is offered in gray, and → or End takes it.
- Without your own completion setup: Tab opens a menu in zsh and PowerShell. **Settings** turns both off.

---

## [1.3.0] - 2026-12-30
### Added
- Click a file name in a terminal or the chat to preview it beside the conversation, at its line.
- Click a class written as code in the chat, or Cmd-click any name, to see its definition and usages (a text search of the Git project).
- **Open in Pluminate** jumps from the preview to the same line in the IDE.
- Web addresses in the chat are clickable, also inside code and in your own messages. In a terminal they open with a plain click.
- The chat's **Activity** tab lists what you asked and how each reply ended, with **More** to expand. The tool calls moved to **Trace**.
- pluminate-ai chat: when Claude needs your approval for a command, it is shown with **Allow** and **Deny** instead of being refused (needs pluminate-ai 0.3.0).
- pluminate-ai chat: a rejected push that names one of your commands has a button to run it (needs pluminate-ai 0.3.0).
- pluminate-ai chat: an orange hand marks a session that needs your reply, a green dot one that finished while you were in another (needs pluminate-ai 0.3.0).
- pluminate-ai chat: **Send now** on a queued message stops the run and sends it (needs pluminate-ai 0.3.0); the queued row is no wider than its contents.
- pluminate-ai chat: rename a session by double-clicking it in the list or its title at the top (needs pluminate-ai 0.3.0).
### Changed
- **Settings › Appearance** has a font and a font size for the terminal, the chat and the file preview.
- The chat's side pane has a **Terminal** tab: your own shell in the project folder. `pluminate-ai` doesn't start in it.
- The chat's side pane keeps one width on every tab, and its left edge can be dragged.
- A trace line opens in full on a click, to read or select part of it; lines can be selected and copied.
- After a crash or a frozen window, PlumTerm offers at its next start to report it: a GitHub issue
  opens filled in, for you to read and submit. Nothing is sent on its own.
- A long session opens on its newest messages, much sooner; **Show earlier messages** draws the rest.
- **Activity** entries expand and collapse on a click, with an arrow to the message. **Trace** rows
  are tagged by what was done, newest first, with a button to turn the order round.
- The preview's file name can be selected and copied, and so can a changed file's path.
- The chat's sessions column can be dragged a little wider or narrower.
- **Media** is a grid, and each picture says whether you sent it or an agent did.
- **Pull request** in the chat's header when the session is about one: title, state, checks and review.
  Click to open it. It needs a `plumcode` that reads them, and `gh`, `glab` or `az`.
- **Pull, Commit and Push** keep their place while they work: a spinner turns in the button.
- The pull request's state and failures are shown as coloured badges.
- **Windows:** Ctrl+V pastes a screenshot into Claude Code and `plumcode`, as Alt+V does.
- **Windows:** an unchecked box no longer looks checked.
- **Pasted pictures** stand in your text as [Image #1], where you pasted them: click one to see it, backspace removes it.
- The commit dialog has a **Commit** and a **Commit & Push** button, instead of a push checkbox.
- The pull request card has a **refresh** button.
- A tidier row under the chat box, which no longer overlaps in a narrow pane.
- The chat box has no sideways scrollbar any more, and grows further for long messages.
- **Windows and Linux:** Shift with the mouse wheel scrolls sideways.
- Added and removed line counts are green and red, on the changes card and in the Changes list.
- Code in a reply sits in a rounded box, in bigger type.
- A range of lines such as `file.kt:37-39` is one link, opening at line 37.
- Above Pull, Commit and Push: the branch, and the lines added and removed but not committed yet.
- **Voice input**: a microphone beside Send. The words go into the box to check, or Send sends them.
  It needs a `pluminate-ai` that takes voice.
- **Usages** takes the whole preview, and the same button or Esc closes it.
- A very large paste is attached as a text file, and very long messages are shortened on screen, so
  neither freezes the window.
- A session that is working shows its spinner at the end of its row.
- pluminate-ai chat: code blocks wrap instead of cutting long lines off, and have a Copy button that copies the lines as written.
### Fixed
- Windows: text is larger, and code in the chat uses Cascadia Mono or Consolas instead of Courier New.
- Terminals keep their colors when PlumTerm was started by an agent or an installer that had switched them off.
- pluminate-ai chat: a short message of yours no longer wraps inside a bubble with room to spare.
- Windows: the pluminate-ai chat and restored AI sessions now start instead of waiting at the prompt.
- Windows: settings and sessions are saved in your user folder; the ones beside the app are copied over once.
- Windows: Pluminate is also found under `Programs`.

---

## [1.2.1] - 2026-12-30
- The terminal engine moved to `engine/`, shared with the Pluminate IDE.
- pluminate-ai chat: a right pane with the changes, media and activity of the session.
- pluminate-ai chat: a run of tool calls folds into one line that opens on a click.
- pluminate-ai chat: search your sessions; closed ones are under History. A × closes an open session or removes one from History (needs an up-to-date pluminate-ai).
- pluminate-ai chat: queued messages show in gray, with ✎ to edit them in the message box and ✕ to remove them.
- pluminate-ai chat: Pull, Commit and Push buttons; Commit opens the commit dialog.
- pluminate-ai chat: add and remove your own options.
- pluminate-ai chat: a ✕ button, which asks first, replaces "Back to terminal".
- Removed the "+" from "New chat".
- pluminate-ai chat: working sessions show a spinner in the sidebar instead of a dot.
- Dropdown lists widen to fit their entries, so names are no longer cut to "Clau…Code".

---

## [1.2.0] - 2026-12-29
- pluminate-ai run in a pane opens as a native chat view: sessions, messages, diffs, agent and model menus.
- Settings > Appearance: choose the theme (follow system, dark or light). The settings window is wider.

---

## [1.0.9] - 2026-04-04
Minor improvements and bug fixes

---

## [1.0.8] - 2026-04-04
Minor improvements and bug fixes

---

## [1.0.7] - 2026-04-04
Minor improvements and bug fixes

---

## [1.0.6] - 2026-04-04
Minor improvements and bug fixes

---

## [1.0.5] - 2026-04-04
Added automated installation script (install.sh) for macOS

---

## [1.0.4] - 2026-04-04
Added automated installation script (install.sh) for macOS

---

## [1.0.4] - 2026-04-04
Minor improvements and bug fixes

---

## [1.0.3] - 2026-04-04
Fixed release workflow permissions and added changelog

---
