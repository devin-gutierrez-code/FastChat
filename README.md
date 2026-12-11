# FastChat

FastChat is a keyboard- and screen-reader-friendly desktop app for chatting with
AI models, working on code, and controlling other apps with your approval. It runs
on Windows, macOS, and Linux.

## Get started

1. Download the build for your system from [GitHub Releases](https://github.com/masonasons/FastChat/releases/latest).
2. Open **Settings > Providers** and add a provider. If you use Codex, Claude Code,
   or Freebuff, install its CLI and sign in there first.
3. Press **Ctrl+N** to start a conversation. Choose **Chat** for text,
   **Code** to work in a project folder, or **Computer use** to work with another app.
   Leave the name blank to have FastChat name it after the first reply.

FastChat supports OpenAI, Anthropic, Google Gemini, OpenRouter, Venice AI, Ollama and Ollama
Cloud, DeepSeek, Groq, Mistral, xAI, and OpenAI-compatible servers. **Account and
credits** (Ctrl+Shift+A) shows the usage or balance your provider reports. The
conversation status bar shows context size, tokens, and cost when available.

### Use your ChatGPT plan on Windows

In **Settings > Providers**, add **ChatGPT plan**, then edit the provider and
choose **Continue with ChatGPT**. Finish signing in in your browser. The model
picker will show the models available to that account. This uses
[OpenAI's ChatGPT plan sharing preview](https://developers.openai.com/siwc/token-sharing-open-source/models-and-inference).

Add a named **ChatGPT plan** provider for each account or workspace and choose
the provider in the model picker to switch between them. Edit the provider to
sign out or open **Manage ChatGPT usage**.

## Coding agents

Coding agents run locally with their own tools and sign-in. FastChat keeps the
session ID so later messages can continue the same session. Use **Actions** to
see the approval and reasoning settings available for the selected provider.

### Codex

- Choose Codex in **New conversation** and press **OK**. **Codex workspace** opens
  with the folder you entered. Selecting an **Existing workspace** fills in
  its path. You can also browse to another folder or enter a new path and
  confirm its creation.
- Choose **Start a new session** or **Continue an existing session**. Search by
  title or folder and preview the last few messages before continuing. The picker starts with sessions
  from your workspace and can include sessions from other workspaces. Continuing
  copies the selected chat's history into a new Codex session.
- **Ask for additional access** lets Codex ask to run a command, change a file,
  or request access outside its workspace. In **Conversation settings > Model**,
  add extra writable folders for the next turn. You can approve extra access for
  one turn or the session when Codex offers that choice. Codex can still ask
  for extra access when routine command prompts are turned off.
- **Plan first (read-only)** lets Codex inspect the workspace, ask questions, and
  present a plan. When the plan is ready, you can start it in the workspace
  sandbox or send feedback and keep planning in read-only mode.
- On Windows, **Check Windows sandbox** shows the executable, version, workspace,
  and readiness reported by Codex. If setup is needed, you can ask Codex to run
  its elevated setup. Windows may ask for administrator approval.
- **Account and credits** shows the Codex usage windows and reset times available
  for your ChatGPT login.

### Claude Code and Freebuff

Claude Code uses the project's CLAUDE.md, MCP servers, and allow lists. FastChat
shows its permission requests, questions, and plan approval in dialogs, and
displays subagent work and background shells in **Activity**. Use **Permission
mode** to change how it handles edits and commands while it works.

Freebuff runs in a local terminal managed by FastChat. Questions show up in
FastChat's question dialog. The CLI must be installed and signed in.

## Working in a conversation

- **Read and send.** F6 moves between messages and the message box. Enter opens the
  selected message for reading or sends from the message box. Shift+Enter inserts a
  line break. Change the send key in Settings if you prefer Ctrl+Enter.
- **Send while it works.** New messages queue while a response is running. Codex
  and Claude Code can receive them during a turn. Delete takes a queued message
  back, and stopping the response returns queued text to the message box.
- **Review tool activity.** Ctrl+T opens **Activity**. Tool calls, results, and
  errors also appear as rows in the message list. Press Enter to read the details.
  Code tools use the conversation's folder. For FastChat's own command tool,
  approval is required by default.
- **Manage context.** Ctrl+K compacts the chat. FastChat uses the summary as
  context and retains earlier messages in **Full history**. Automatic compaction
  is configurable in **Settings > General**. Claude Code uses its own compaction.
- **Search the web.** Compatible API models can search and read pages when web
  tools are enabled. Coding agents use the web tools available through the agent.
- **Attach files.** Use Ctrl+Shift+F, paste an image or copied files, or drag files
  onto a conversation. Image and PDF support depends on the provider. Text
  attachments are included in the message. Other files in code conversations are
  copied to the project's fastchat-attachments folder for the model to open.
- **Import and export.** File > Import conversation opens Basilisk (.bskc) and
  VoLlama (.json) saves. Ctrl+E exports a conversation.

## Accessibility and speech

FastChat uses standard controls and includes shortcuts for reading messages,
switching buffers, opening tools, and stopping speech. **Settings > Speech** lets
you speak responses as they arrive or after they finish. You can use a screen
reader through Prism or use system speech directly. FastChat supports 32-bit
SAPI voices on Windows through the included FastChatSapi32.exe helper.

**Settings > Sounds and events** controls what gets spoken or played for events
such as messages, approvals, tool activity, and errors. You can import a sound
pack ZIP or add files to the soundpacks folder in FastChat's data directory.
Name a sound after its event, such as response_complete.wav or approval_needed.wav.
**Conversation settings** can override speech, prompts, sounds, and other defaults
for a single conversation.

## Computer use

On Windows, macOS, and Linux under X11, compatible API models can work with other
apps through the accessibility tree, screenshots, and keyboard or mouse input.
FastChat asks before acting by default. Press **Ctrl+Alt+Escape** from any window
to stop computer use. On macOS, use **Control+Option+Escape**.

## Updates

Use **Help > Check for updates** or enable automatic updates in **Settings >
Updates**. FastChat waits for running responses to finish before it installs an
update. For a checkout you built yourself, pull the changes and rebuild.

## Keyboard shortcuts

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

### Windows

Install Visual Studio 2022 with the C++ workload, CMake and Git. Run:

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

For Codex checks only, pass `--codex` to the test executable. The focused tests use a simulated Codex App Server.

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
