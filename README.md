# FastChat

An accessible desktop app for chatting and coding with AI models from many
providers, written in C++ with wxWidgets.

## What it does

- **Conversations list** (the main window). New conversation (Ctrl+N) asks for a
  name (leave it empty to have one generated after the first reply), the type -
  chat, code or computer use - and for code, a folder. With a base folder for
  code conversations set (Settings > General, such as your dev folder), the
  folder starts there and a project's name is enough ("FastChat" for
  C:\dev\FastChat); a folder that does not exist yet is created when you say so.
- **Conversation windows**: the messages, a multiline box to write in (Enter
  sends, Shift+Enter starts a new line; can be switched to Ctrl+Enter), an
  Actions button, and a status bar with the model, context used of the model's
  window, the last response's tokens and cost, the conversation's total, and the
  provider's credits where it reports them.
- **Send while it works**: a message sent while the model is busy is queued
  ("Queued: ..." in the list) and goes to it at its next step, between tool
  calls or right after it answers. Delete on a queued row takes it back; if you
  stop the response, queued messages return to the message box. Claude Code
  and Codex take them while they work, with a follow-up turn if the current turn has already finished.
- **Activity** (Ctrl+T, or Actions): what is running alongside the
  conversation and what has finished - Claude Code's subagents (their prompt,
  every step they take, tokens and tool uses, and their summary), background
  shells (their command and live output), and FastChat's own tools. It updates
  every second without moving you while you read the details. A subagent's
  current step also shows in the waiting row, its approval requests name it
  ("Agent 'count files' wants to: Run: dir /b"), and agents and background
  shells starting and finishing are events with their own sounds and speech.
- **Compaction**: Ctrl+K (or Actions) summarizes the conversation so far; the
  summary replaces the older messages in what is sent, and the list then starts
  at the summary, as the model's context does (the older messages stay in the
  Full history buffer). It also happens on its own when the context passes a
  share of the model's window (80% by default, Settings > General). Claude Code
  uses its own /compact; its compactions, automatic ones too, show its summary
  in the list (Enter reads all of it).
- **Errors explain themselves**: each one becomes a row in the conversation
  ("Error: ..."); Enter on it shows the provider, address, HTTP status, request
  id and what the server sent. Rate limits, server errors and dropped
  connections are tried again automatically (twice) before giving up. Failures
  are also written to fastchat.log.
- **Code conversations** give the model tools inside the folder: list, read,
  find, search, write and edit files, and run commands (asks first by default;
  can be set to run freely or never). Asking shows the command (or what an
  action does) in a read-only box, focused so it is read first and can be gone
  through line by line; Run (or Enter) runs it, Don't run (or Escape) doesn't.
- **Looking things up**: in chat and code conversations, models can search the
  web (DuckDuckGo, no key needed), read a page as text (long pages in parts)
  and check the date and time, so "what's the weather in London" gets an
  answer rather than "I can't access that". These only read, so nothing is
  asked first. It works with every API provider whose model takes tools;
  Claude Code chats get its own WebSearch and WebFetch. Turn it off in Settings >
  General ("Let models search the web and read pages") or per conversation
  (Web search and pages). Codex and Freebuff chats don't have it yet.
- **On the fly, from Actions**: Reasoning effort (Ctrl+Shift+E for the next
  level) offers the levels the model takes - Claude Code low to max, Codex none
  to extra high, Anthropic's per model, Gemini's and Ollama's where they think -
  and is left out for models that don't reason. Commands (Ctrl+Shift+M for the
  next) switches between asking, running without asking and never running, from
  the next command on; computer use has the same for its actions.
- **Computer use conversations** (Windows, the Mac, and Linux in an X11 session) let a model operate this computer.
  It sees the window in front through its accessibility tree (every control,
  numbered, the way a screen reader reads it) and, for models that take
  images, a screenshot. It acts on controls directly (press, set text, focus)
  or with the keyboard and mouse (keys, typing, clicks, drags, scrolling).
  FastChat asks before every action (Allow / Don't allow, with an option to
  allow the rest of the conversation), never acts on its own windows, and sends
  nothing unless the target app is really in front. Ctrl+Alt+Escape
  (Control+Option+Escape on the Mac) stops it from any window. Coding agents (Claude Code, Codex, Freebuff) can't drive it; use a
  model from an API provider.
- **Providers** (Settings > Providers): OpenAI, Anthropic, Google Gemini,
  OpenRouter, Ollama Cloud, Ollama on your own machine, DeepSeek, Groq, Mistral,
  xAI, any OpenAI-compatible server, and the coding agents **Claude Code**,
  **Codex CLI** and **Freebuff CLI**, run on this computer with your own login. OpenAI goes through its
  Responses API (newer models take tools only there when reasoning, and it gives
  summaries of their reasoning); the others through their own APIs or OpenAI's
  chat completions. Each lists its models with context
  length and prices where the service gives them, and reports what it can about
  the account:
  - OpenRouter: credits remaining, purchased and used; the key's limit and its
    usage today, this week, this month; free-tier status.
  - OpenAI and Anthropic: this month's spend and token counts, with an optional
    admin key.
  - DeepSeek: balance.
  - Ollama: version and the models loaded in memory.
  - Claude Code: your login and plan, and plan usage (for example "50% used,
    seven-day window") as it reports it, shown in the status bar.
  - Codex: your login status and ChatGPT usage limits, with reset times when available.
  - Freebuff: whether you are logged in, from its own config folder.
  - Every provider: the rate-limit headers of the last response.
- **Coding agents** (Claude Code, Codex, Freebuff) run their own tools in code
  conversations. Claude Code's approval requests become FastChat's Allow / Don't
  allow dialog. FastChat starts it in its default permission mode while asking
  is on, even if your own settings use auto mode; your CLAUDE.md, MCP servers
  and allow list still apply. Actions > Permission mode (Ctrl+Shift+M cycles
  ask, accept edits, plan and auto, as Shift+Tab does in Claude Code) chooses
  Claude Code's own mode for the conversation: ask before edits and commands,
  accept edits, plan first, auto (Claude Code decides what needs asking),
  don't ask (refuse what isn't allowed already), or allow everything. A change
  while it works takes effect at once. In plan mode it only reads until its
  plan is ready; the Plan ready dialog shows the plan and starts on it accepting
  edits or asking before them, or keeps planning with what you want changed.
  When Claude Code changes mode itself (a plan approved, entering plan mode),
  the conversation follows and says so. When Claude Code asks you questions with choices,
  a Questions dialog shows each one as a group of options (radio buttons for one
  answer, check boxes for any number) with a box for an answer in your own
  words; Answer sends your choices back, Don't answer tells it you declined.
  Questions are always asked, even with everything allowed, and have their own
  event (Question for you). Codex uses App Server. If you choose Codex or it is
  your default, FastChat asks for a workspace when you create a conversation.
  In a code conversation,
  use **Conversation settings → Model → Choose session** before the first message
  to start with a local Codex session's history. Clear **This workspace only**
  to see sessions across workspaces for the current account. You can also enter a Codex session ID directly.
  FastChat continues in a new session copied from the one you select.
  To add or remove folders, use **Conversation settings → Model → Additional Codex writable folders**.
  Changes apply from the next turn. With **Ask for additional access**, Codex can ask
  to run a command or use files outside its workspace. When Codex requests extra
  permissions, you can grant access for the current turn or for the live session.
  Changes to the sandbox policy or workspace clear live grants. The Codex provider's
  network setting controls network access inside the workspace sandbox. Freebuff asks in its own
  question box, which becomes the Questions dialog. Each reply keeps the
  agent's session id, so the next message resumes that session. Freebuff has no
  headless mode at all, so it is driven the way BlindPilot drives it: its own
  terminal interface runs in a pseudo-terminal off screen, the prompt is typed
  into its composer, and the answer is taken from the chat Freebuff saves
  (`~/.config/manicode/projects`); its screen is watched for the composer, the
  model picker and its questions while the turn runs.
  Freebuff is looked for on the PATH and in
  npm's, Volta's, bun's, pnpm's, Yarn's, Scoop's and Homebrew's folders (%APPDATA%\npm,
  %LOCALAPPDATA%\Volta\bin and the like), not only the PATH FastChat started with.
- **Speech and sounds**: every event (message sent, response started, thinking,
  complete, error, tool call, tool result, tool failed, command approval, and
  more) can play a sound (a file, a sound pack's, or a built-in tone) and speak
  a text template such as
  `{model} is responding`. Responses can be spoken when complete or sentence by
  sentence as they arrive. Tool calls and commands are only spoken with "Speak
  tool calls and commands" on (Settings > Speech, or per conversation). Speech goes through **Prism** (statically linked:
  NVDA, JAWS, ZDSR, OneCore, SAPI, UIA... or automatic) or straight to the
  system's own voices with their own voice, rate and volume: **SAPI 5** on
  Windows, AVSpeech on the Mac, **Speech Dispatcher** on Linux. On Windows that includes 32-bit SAPI voices, which
  64-bit FastChat cannot load itself: FastChatSapi32.exe, a small 32-bit helper
  beside it, speaks with them (a voice installed only for 32-bit programs is
  listed as "Name (32-bit)"), and an old voice that crashes takes down only the
  helper, which starts again when next needed. The voices are listed once in
  the background (when FastChat starts) and kept, so the settings open at once
  even with hundreds of voices installed.
- **Sound packs**: a folder of sound files named after the events, chosen in
  Settings > Sounds and events. "Import sound pack" takes a zip of the sound
  files (named after the zip, or after the one folder they are in) and chooses
  it; "Open sound packs folder" opens where packs are kept: `soundpacks` in the
  data folder (packs in `soundpacks` beside FastChat.exe come with it). A file is named after the event's key, such as
  `response_complete.wav` (WAV, OGG, MP3 or FLAC). Tool events can have
  variants, the most specific found winning: `tool_call-command-git-commit`,
  `tool_call-command-git`, `tool_call-bash` (the tool's own name),
  `tool_call-command` (its kind: command, read, write, edit, search, list, web,
  agent, todo, plan, mcp), then `tool_call`. The same goes for `tool_result`
  and `tool_failed`; `task_started` and `task_finished` have `-agent` and
  `-shell`, and `task_finished` also `-agent-failed`. An event the pack has no
  sound for plays its built-in tone, and a sound file chosen for an event
  plays instead of the pack's. Event keys: message_sent, response_started,
  reasoning_started, response_complete, response_error, generation_stopped,
  tool_call, tool_result, tool_failed, approval_needed, question_asked, conversation_opened,
  conversation_created, title_generated, message_deleted, compacted,
  task_started, task_finished.
- **Per-conversation settings** (Ctrl+Shift+Comma) override any of it: model,
  system prompt, reasoning effort, temperature, response length, command
  approval, web search, speech, voice, rate, sound pack, and each event's sound and speech.
- **Attachments**: any file goes with a message: images (PNG, JPEG, GIF, WebP,
  up to 5 MB), PDFs (up to 30 MB), text files of any kind (up to 1 MB: source,
  notes, CSV, REAPER projects..., in UTF-8, UTF-16 or an older encoding, which
  becomes UTF-8), and anything else (MIDI, Word documents, archives...). Those
  other files are saved in a code conversation's folder, in
  fastchat-attachments (a file of the same name is not overwritten), and the
  message says where, so the model's tools can open them; in a chat, one up to
  100 KB goes in the message as base64. Attach files (Ctrl+Shift+F),
  pasting a copied image or files with Ctrl+V, or dropping files on the window.
  They wait in the Attachments list under the message box (Delete removes one).
  Images and PDFs go to the model as themselves (OpenAI-style APIs, Anthropic,
  Gemini; Ollama takes images only; Claude Code and Codex take both, Freebuff is given
  their names and paths),
  text files go into the message's text. Your messages' rows name what went
  with them, and Edit and resend brings the attachments back.
- **Updates**: every change to FastChat is built and published as the
  [latest build](https://github.com/masonasons/FastChat/releases/latest).
  Help > Check for updates looks for a newer one; Settings > Updates checks
  automatically when FastChat starts and, if you like, every hour, 6 or 12 hours,
  day or week, and can install what it finds without asking (it waits for any
  response that is running to finish). Installing downloads the new build, puts
  it over FastChat's folder (or app, on the Mac) and restarts FastChat; a
  portable copy stays portable. A copy running from its source folder (a build
  of your own) does not update itself.
- **Importing conversations**: File > Import conversation (Ctrl+I) opens a
  Basilisk conversation (.bskc) as a new chat: every exchange with its times
  and models, the system prompt (earlier ones kept in notes where they
  changed), temperature and response length, the model when you have a
  provider of that kind, attachments and citations. A note at the top says
  where it came from and anything that did not come over.
  VoLlama JSON saves (.json), including older bare message lists, can also be
  imported. These retain the system prompt, messages, reasoning and tool calls,
  and use your default model. Saved summaries appear in notes; the full history
  is restored as context. VoLlama saves do not include attachments or timestamps.

## Keys

Main window:

| Key | Does |
|---|---|
| Ctrl+N | New conversation |
| Enter | Open the conversation |
| F2 | Rename |
| Delete | Delete |
| Ctrl+P | Pin or unpin |
| Ctrl+E | Export |
| Ctrl+I | Import a conversation (Basilisk .bskc or VoLlama .json) |
| Ctrl+F | Search |
| Ctrl+Comma | Settings |
| Ctrl+Shift+A | Account and credits |
| Shift+F10 / Applications | Context menu |

Conversation window:

| Key | Does |
|---|---|
| Enter | Send (Shift+Enter: new line; Ctrl+Enter always sends) |
| Escape | Stop the response, or close the window when nothing is running |
| Ctrl+Alt+Escape | Stop computer use, from any window |
| F6 | Move between the messages and the message box |
| Alt+M / Alt+W | The messages / the message box |
| Alt+A | Actions |
| Ctrl+Shift+F / Alt+C | Attach files (images, PDFs, text files) |
| Ctrl+V | In the message box: attach a copied image or copied files (text pastes as usual) |
| Alt+N, then Delete | The attachments waiting to be sent; Delete removes one |
| Ctrl+M | Change model |
| Ctrl+Shift+E | Next reasoning effort level (Default, then each level the model takes) |
| Ctrl+Shift+M | Next permission mode (Claude Code: ask, accept edits, plan, auto) or command setting (ask, run without asking, never) |
| Ctrl+Shift+Comma | Conversation settings |
| Ctrl+R | Regenerate the last response |
| Left / Right | Previous / next buffer of the messages list |
| Ctrl+K | Compact the conversation |
| Ctrl+T | Running tools and agents (Activity) |
| Ctrl | Stop speaking (anywhere in FastChat; can be turned off in Settings > Speech) |
| Ctrl+Shift+R | Speak the last response |
| Ctrl+Shift+S | Stop speaking |
| Ctrl+Shift+C | Copy the last response |
| Ctrl+I | Conversation information (tokens, cost, model, limits) |
| Ctrl+Shift+A | Account and credits |
| F2 | Rename |
| Ctrl+E | Export |
| Ctrl+W | Close |

In the messages list, the model's text and each command it runs are separate
rows: "Command: cmake --build build, exit code 0, 5 minutes ago". Each row ends
with when it was: relative by default ("just now", "5 minutes ago", kept up to
date as time passes), or absolute ("14:32", with the date when not today) or
none, in Settings > General > Times in the messages list. A row holds one line;
Enter on it opens the whole message, line breaks and all, in a read-only box.

The messages list has buffers, switched with Left and Right (or Actions >
Show): All, Conversation (your messages and the replies), Responses, Yours,
Thinking (the model's reasoning), Tools, Commands, Errors and notes, and Full
history. After a compaction all but Full history start at its summary.
Switching says the buffer's name, how many items it holds and the one you are
on, and keeps you on the same message when it is in the new buffer.
These announcements go to the screen reader through Prism, whichever engine reads
the replies (Settings > Speech can send them to the speech engine instead).

On a message: Enter views it, Ctrl+C copies it, Delete deletes it (a tool call
goes with its results), Shift+Delete deletes it and everything after, and
Shift+F10 opens a menu with view, copy, copy code blocks, speak, show thinking,
details, edit and resend, regenerate from here, and delete.

## Building

Windows, with Visual Studio 2022 (C++ workload), CMake 3.24+ and Git:

```bat
build.bat
```

To package it, run `dist.bat` (or `build.bat dist` to build first): it makes
`FastChat.zip`, a FastChat folder with FastChat.exe and this readme. FastChat.exe
needs nothing else; everything it uses comes with Windows. `dist.bat portable`
makes `FastChat-portable.zip`, which keeps settings and conversations beside the
exe instead of in %APPDATA%.

It works while FastChat is running: the running FastChat.exe is renamed to
FastChat.old.exe so the new one can be written; restart FastChat to use it.

GitHub Actions (`.github/workflows/build.yml`) builds every push to master on
Windows (on the windows-2022 image, whose compiler still supports Windows 7),
macOS and Linux, runs the tests and the Windows 7 check, and replaces the `latest`
release with FastChat.zip, FastChat-portable.zip, FastChat-mac.zip and
FastChat-linux.zip. Each
build records the commit it was made from (`cmake/BuildCommit.cmake`); the
updater compares it with the commit the release was made at.

CMake fetches wxWidgets, Prism, nlohmann/json, SQLite, miniaudio, miniz and
YY-Thunks into `build\` on the first run, which takes a while.

FastChat.exe runs on Windows 7 SP1 and later. Prism and the libraries it uses
call some Windows 8 and 10 functions; [YY-Thunks](https://github.com/Chuyu-Team/YY-Thunks)
(linked in, along with `src/core/platform/win7_compat.cpp` for the one it lacks)
stands in for them, calling the real function wherever Windows has it. On
Windows 7 the OneCore voices are missing (they are Windows 10's), as are Claude
Code, Codex and Freebuff (their programs need Windows 10); speech goes through the screen
reader or SAPI. Secure connections there need the TLS 1.2 update for WinHTTP
(KB3140245, part of the convenience rollup). `-DFASTCHAT_WIN7=OFF` leaves
YY-Thunks out. `tests\check_win7.ps1` checks that the exe asks Windows for
nothing Windows 7 lacks. To reuse a wxWidgets checkout you
already have (FastPlay's, for instance), configure once with
`-DFETCHCONTENT_SOURCE_DIR_WXWIDGETS=<its source folder>`.

### macOS

With the Xcode command line tools (`xcode-select --install`), CMake 3.24+ and
Ninja (`brew install cmake ninja`):

```sh
./build.sh
```

It makes `FastChat.app` in this folder, one app for Apple silicon and Intel Macs
(macOS 11 or later); `./build.sh native` builds for this Mac only, which is
faster. `./dist.sh` (or `./build.sh dist`) makes `FastChat-mac.zip` with the app
and this readme. The app is signed ad hoc rather than by an Apple developer, so
on another Mac it opens the first time with Control-click > Open.

`./dist.sh notarize` (or `./build.sh notarize`) instead signs the app with a
Developer ID and has Apple notarize it, making `FastChat-mac.dmg` (the app beside
a link to Applications) and `FastChat-mac.zip`, which open on any Mac without
warnings. It needs a Developer ID Application certificate in the keychain and an
App Store Connect API key for the notary service, `AuthKey_<key ID>.p8` in
`~/.appstoreconnect/private_keys` (set `ASC_KEY_ID`, `ASC_ISSUER_ID` and
`ASC_KEY_PATH` for another key; the comments in `dist.sh` have the rest).

On the Mac:

- The keys above that use Ctrl use Command (Command+N, Command+Comma...), except
  stopping speech, which is Control as in VoiceOver, and stopping computer use,
  which is Control+Option+Escape (Command+Option+Escape is Force Quit). Command+Delete deletes in
  the lists. Settings is in the FastChat menu.
- Speech goes through Prism (VoiceOver, or the system voices), or straight to
  the macOS voices (Settings > Speech > Engine) with their own voice, rate and
  volume.
- FastChat takes the PATH your shell sets up (as Terminal has it), so Claude
  Code, Codex, Freebuff, Homebrew's tools and the commands of code conversations are found
  even when it is opened from the Finder.
- Data lives in `~/Library/Application Support/FastChat`. API keys are only
  obfuscated there, not encrypted; the settings file is readable by you alone.
- Computer use needs two permissions, which macOS asks for the first time:
  Accessibility (to read and operate other apps) and Screen & System Audio
  Recording (for screenshots; the accessibility tree works without it). Turn
  FastChat on in System Settings > Privacy & Security. Because the app is
  signed ad hoc, macOS treats each new build as a different app: after
  rebuilding, remove FastChat from those lists and add it again. The look tool
  lists the window's controls, then the app's open menu and its menu bar.

### Linux

With a compiler for C++23 and C23 (GCC 14 or later, or Clang 18; Prism needs
them), CMake 3.24+, Ninja and the
development files for GTK 3, libcurl, D-Bus and Speech Dispatcher (speech),
and AT-SPI, XTest, XFixes, XRandR, XInput and XCB (computer use). On Fedora:

```sh
sudo dnf install gcc-c++ cmake ninja-build gtk3-devel libcurl-devel dbus-devel \
    speech-dispatcher-devel glib2-devel libX11-devel libXtst-devel libXfixes-devel \
    libXrandr-devel libxcb-devel at-spi2-core-devel wayland-devel
```

On Debian and Ubuntu:

```sh
sudo apt install g++-14 cmake ninja-build libgtk-3-dev libcurl4-openssl-dev libdbus-1-dev \
    libspeechd-dev libx11-dev libxtst-dev libxfixes-dev libxrandr-dev libxcb1-dev \
    libxcb-xinput-dev libatspi2.0-dev libwayland-dev
```

(Where GCC 14 is not the default, as on Ubuntu 24.04, build with
`CC=gcc-14 CXX=g++-14 ./build.sh`.)

Then:

```sh
./build.sh
./FastChat
```

It makes the `FastChat` program in this folder. `./build.sh install` also
installs it in `~/.local/share/fastchat` with an entry in the applications menu;
that copy updates itself like the Windows and Mac builds, from
`FastChat-linux.zip` in the latest release (built on Ubuntu 24.04 for x86-64; it
runs on distributions as new or newer, with GTK 3 and libcurl, which desktops
have). A FastChat run from this source folder is never replaced: pull and build
again. `./dist.sh` (or `./build.sh dist`) makes `FastChat-linux.zip`. Without
the computer use files it still builds, leaving computer use out (CMake says
so).

On Linux:

- Speech goes through Prism (Orca when it is running, else Speech Dispatcher),
  or, with "Speech Dispatcher voices" as the engine, straight to Speech
  Dispatcher with a voice, rate and volume of its own, whichever voice Orca
  uses. Every output module's voices are listed (espeak-ng, RHVoice, Piper...);
  espeak-ng's variants ("English (America)+Max") only for your own language.
  libspeechd is loaded when FastChat starts, so it runs without it (with no
  Speech Dispatcher voices to offer).
- The lists FastChat shows are GTK's own, which Orca reads; the conversations
  list is one line per conversation (name, type, model, last used, messages,
  cost), as on the Mac. Labels name the controls after them.
- FastChat takes the PATH your shell sets up (as a terminal has it), so Claude
  Code (in `~/.local/bin`), Codex, Freebuff and the commands of code
  conversations are found when it is started from the applications menu too.
- Data lives in `~/.config/fastchat` (or `$XDG_CONFIG_HOME/fastchat`). API keys
  are only obfuscated there, not encrypted; the settings file is readable by you
  alone.
- Computer use needs an X11 (Xorg) session; under Wayland other apps' windows
  can't be read or operated, and FastChat says so. It reads windows through
  AT-SPI, which it turns on for the session if it is off (as Orca does, so that
  Qt, Chromium and Electron apps show their controls), presses keys and clicks
  through XTest, and takes screenshots of the monitor the window is on. A
  character the keyboard layout lacks (an accented letter, a euro sign) is
  typed by putting it on a spare key for the moment. Ctrl+Alt+Escape stops it:
  FastChat takes the key for itself, or, where the window manager already has
  it (MATE's uses it to move focus to the panels), listens for it alongside,
  so both happen.

## Tests

```bat
build.bat tests
python tests\mock_server.py 8765
set FASTCHAT_MOCK=http://127.0.0.1:8765
build\Release\fastchat_tests.exe
```

`powershell -ExecutionPolicy Bypass -File tests\check_win7.ps1` checks every
function FastChat.exe imports against Windows 7's own export lists.

On the Mac and Linux: `./build.sh tests`, `python3 tests/mock_server.py 8765 &`,
then `FASTCHAT_MOCK=http://127.0.0.1:8765 build/fastchat_tests`. On Linux the
desktop tests use a small GTK window (`tests/desktop_window.py`, which needs
PyGObject); without an X11 session they say so and are skipped.

`mock_server.py` imitates the OpenAI, Anthropic, Gemini and Ollama streaming
APIs, and `fake_claude.py` / `fake_codex.py` / `fake_freebuff.py` imitate the
coding agents, so the providers, tool loops, approvals and account reports are
tested without keys. The desktop tests drive a small window of their own through accessibility
only; set `FASTCHAT_TEST_INPUT=1` to also send it real keystrokes and a click
(it takes the foreground for a moment). Set `FASTCHAT_REAL_CLAUDE=1` to also run
a short real Claude Code session
(a chat, an approved file write and a resume, using Haiku; it costs a fraction
of a cent).

## Data

Settings (`settings.json`, API keys encrypted for your Windows account with
DPAPI) and conversations (`fastchat.db`) live in `%APPDATA%\FastChat`, or beside
FastChat.exe when a file named `portable.txt` is there (on the Mac and Linux,
see their sections above). `FASTCHAT_DATA_DIR`
overrides both. Unexpected errors are written to `fastchat.log` there.

## Layout

```
src/core/            everything but the windows
  providers/         one file per API style: OpenAI-compatible, Anthropic, Gemini, Ollama
  platform/          HTTP, paths, secrets, processes, speech, the desktop
                     (computer use) - per system
  chat_engine.*      runs a turn on a worker thread, with the tool loop
  code_tools.*       the tools code conversations give the model
  notify.*, speech.*, sound.*, events.*   speech and sound events
  soundpack.*        sound packs: finding them, the sound for an event, and
                     importing a pack's zip
  attachments.*      files attached to a message: what they are, where they go
  updater.*          checking the latest build, downloading it, the script that installs it
  conversation_import.*   other apps' conversations (Basilisk and VoLlama)
  zip.*              reading zips (miniz)
src/ui/              the wxWidgets windows and dialogs
tests/               core tests and the mock server
```
