# TitanAI

TitanAI is a lightweight, local-first AI assistant specifically designed for **Arch Linux** users.

## Project Vision
TitanAI aims to deliver a privacy-respecting, high-performance desktop AI companion integrated tightly into the Arch Linux system environment. It is engineered from the ground up to be fast, efficient, and zero-bloat while providing system automation and local AI capabilities.

## Current Project Status
- **Milestone 1**: Initial project foundation setup (C++20, CMake, Ninja).
- **Status**: Pre-alpha foundation. Advanced features (LLM engine, agent architecture, database, GUI, tools integration) will be introduced in subsequent milestones.

## Technology Stack
- **Language**: C++20
- **Compiler**: GCC
- **Build System**: CMake (>= 3.20)
- **Generator**: Ninja
- **Target OS**: Arch Linux
- **IDE**: Antigravity IDE
- **GUI**: Qt 6 (Core, Network, Widgets)
- **Voice (optional)**: Qt 6 Multimedia (microphone capture), Qt 6 TextToSpeech / `espeak-ng` (spoken replies), Vosk (offline speech-to-text)

## Image Analysis

TitanAI can analyze images captured from your camera or selected from disk using a
vision-capable local model (the default model `gemma3:4b` supports images):

- Say **"open camera"** in the chat (or click the **Camera** button) to open the live
  camera dialog, point it at an object, and press **Capture**.
- Or click **Image** to pick an image file instead.
- The captured/selected image is attached to your next message. Type a question (e.g.
  *"suggest me what things I can create using this board"*) and press **Send** — the
  assistant analyzes the image and answers.

The image is downscaled and compressed before being sent to the model, and a thumbnail
of every analyzed image is shown in the chat.

## System Performance

Open **System Performance** from the sidebar to see live CPU, RAM, swap, GPU, storage,
network and process measurements. Collection runs in the background with a default
two-second interval and the latest 60 samples in memory. **Pause dashboard** freezes
the display while collection and alerts continue. Use **Collect metrics** in settings
to stop collection.

- **CPU and memory** show overall and per-core CPU use, model, logical CPUs, frequency
  when exposed, load averages, temperature, available RAM and swap. RAM usage uses
  Linux `MemAvailable`. CPU percentages need two samples.
- **GPU** uses DRM and driver-provided sysfs telemetry for AMD, Intel and NVIDIA.
  AMD commonly exposes utilization and VRAM through sysfs. NVIDIA can use the optional
  `nvidia-smi` utility. Intel i915 can report the busiest engine's utilization when
  Linux permits access to its performance counters. Other Intel configurations may expose
  only device identity or selected sensors. Optional `lspci` supplies PCI model names. GPU availability
  depends on the driver and hardware. The GPU chart tracks the highest measured usage.
- **Storage and network** show capacity for recognized local filesystems, aggregate
  block-device activity and rates for the selected active interface. Storage avoids
  duplicate mounts and excludes pseudo and remote filesystems. Network interface state
  and traffic are local observations. Internet reachability is unverified.
- **Top processes** can be sorted by CPU or resident RAM. A process can exceed 100% CPU
  when it uses multiple logical CPUs. Resident RAM can include shared pages. Linux
  permissions may limit which processes or owners are visible. The monitor reads
  process names, PIDs, status and usage without reading command lines or environments.

Ask chat questions such as **“How much RAM is available?”**, **“Which applications are
using the most RAM?”**, **“Is my CPU overheating?”**, or **“Why is my laptop slow?”**.
Factual replies use measured data directly and work when Ollama is unavailable.
For diagnostics, the local Ollama model prioritizes evidence-backed findings. TitanAI
renders measured values and recommendations directly. Recommendations are informational.
CPU thermal alerts require a readable sensor with a critical limit. Missing telemetry
appears as **Unavailable**.

Open **Settings** on the performance page to configure sampling, history length,
alert thresholds, notifications and AI analysis. CPU and RAM alerts default to over
90% for 30 seconds, disk to over 90% on detection, and GPU to over 95% for 60 seconds.
Alerts show the recorded and peak values, resolution, mute and dismiss controls, and an
option to explain the selected alert in chat. Re-trigger notifications have a five-minute
cooldown.

**Save local trends and alerts** is off by default. Enabling it stores at most one
aggregate point per minute and recent alerts using TitanAI's local Qt settings.
The default retention is seven days and can be set from one to 30 days. **Show saved
trends** displays these samples, and **Clear monitoring history** removes saved trends,
alert events and the in-memory chart history. Monitoring history excludes process details.
Performance answers are saved through the existing local chat history.

Run the project's Qt Test suites after building:

```bash
ctest --test-dir build --output-on-failure
```

The monitoring suite also runs directly as `./build/titanai_monitoring_tests` and
includes an offscreen dashboard test. It can run without GPU telemetry or Ollama.
The existing application suite includes a live inference test that requires Ollama
with `qwen2.5-coder:3b` installed.

## AI Project Analyzer

Open **AI Project Analyzer** in the sidebar or Developer Hub. Pick a directory or
enter its absolute path and select **Register path**. TitanAI remembers registered
projects by canonical path. Switch projects from the selector. **Remove project**
removes its registration and local vectors while leaving its source files in place.

- **Scan** reads the registered project and prepares exact search. **Reindex** uses
  the existing local Ollama embedding client to embed new and changed chunks. It
  prioritizes entry points, small root manifests, and module coverage, reuses cached
  vectors for unchanged chunks, and prunes vectors for removed source.
  Use **Settings → Rebuild semantic index** to regenerate the vectors. Exact search
  and the inventory remain available when Ollama or its embedding model is offline.
- **Overview** shows observed file and directory counts, language, framework
  indicators, and source-line statistics. Comment counts, entry points, and module
  boundaries are approximate. **Files** offers a directory tree, search, syntax
  highlighting, and explanations of the selected file or code at the cursor.
- **Architecture** shows resolved import/include relationships and directory
  structure. Click a node to inspect its files, or double-click a relationship to
  open the declaration. Export the diagram as PNG.
- **Dependencies** lists declarations and version constraints recognized in local
  manifests. **Findings** shows measured or heuristic evidence, severity, source
  ranges, potential benefits, and suggested improvements. Findings need review.
- **Ask about project** provides answers with project-relative source references.
  Use ordinary chat for questions such as “Analyze my project” or “Explain this
  codebase.” The active project supplies the context. **Preview proposed fix** asks
  Ollama for a textual diff for review.
- **Export report** saves the measured inventory and findings as Markdown or JSON.
  **Clear index** removes the project's vector cache and in-memory analysis. Reports
  exported to a path you chose are standalone files.

The scanner recognizes C, C++, Python, JavaScript, TypeScript, Java, C#, Go, Rust,
HTML, CSS, JSON, YAML, TOML, XML, Markdown, shell, and common build and dependency
manifests. Declaration boundaries and dependency parsing use heuristics. Import
resolution is path-based and its coverage varies by language. The analyzer cannot
establish a complete call graph, prove a symbol is unused, measure test coverage,
or determine current dependency vulnerabilities. AI explanations may contain
inferences, and citation validation confirms source IDs and locations rather than
independently proving every claim.

Scans skip generated directories, symlinks, hard-linked files, mount crossings,
binary files, and common secret files. Nested `.gitignore` and `.titanaiignore`
support anchored paths, directory rules, negation, and `*`, `**`, and `?` globs.
Settings add project-specific exclusions, resource limits, and up to four
concurrent embedding requests. The credential
filter detects common patterns and cannot identify every secret. Exclude files
that may contain secrets before indexing. Project content is untrusted data.
Analyzer requests use the local loopback Ollama endpoint, and vectors are kept in
a project-specific cache separate from general RAG. The analyzer does not run
project code, build commands, package installs, or analysis scripts. Diff previews
stay in the analyzer and require manual application outside it.

If the scan is partial, review the configured byte limits and the reported skipped
count. If semantic indexing is unavailable, start local Ollama and make the
configured embedding model available. The default is `nomic-embed-text`, and the
analyzer honors the existing `TITANAI_EMBED_MODEL` setting. For stale
citations, scan again to refresh the source snapshot.

The analyzer fixture suite runs with `ctest --test-dir build -R project_analyzer
--output-on-failure` and includes an offscreen Qt dashboard test.

## AI Git Assistant

Open **AI Git Assistant** from the sidebar or **Developer Hub**. Select a standard local Git checkout to register it, then use the repository selector to switch between recent checkouts. **Remove** unregisters the selected checkout from TitanAI.

- **Changes** shows the current branch, commit, tracking counts, and file states. Inspect a staged or unstaged patch, select part of it for explanation, or select specific files to stage.
- **Commit** generates an editable message from staged changes. Choose Conventional Commits, Short, Detailed, or enter a format preference. Preview the message and staged patch before approving a local commit.
- **Review** displays AI findings backed by added lines in the patch. Filter by severity, category, or file and select a finding to read its evidence and suggestion.
- **Branches** creates, switches, renames, or deletes merged local branches after confirmation. Compare local or remote-tracking refs, inspect unique commits and changed paths, or draft a PR description. Anonymous HTTPS remotes support approved fetch, fast-forward pull, and non-force push.
- **Conflicts** shows base, current, incoming, and working-tree content. Use Ollama to explain a conflict or propose a full-file resolution. Edit and preview the proposal before saving it with a backup.
- **History** shows 30 commits per page with branch and file inspection. Filter the current page by author, date, or message. AI history summaries use commit subjects and IDs without author names.

Ask in the Git page or main chat with requests such as `Explain my current changes`, `Review my staged changes`, `Review my current changes and prepare a commit`, and `Compare my current branch with main`.

Git inspection works without Ollama. If analysis is unavailable, check that the selected local model is ready and try a smaller text diff. For commit identity errors, configure `user.name` and `user.email` locally in the selected repository. Sensitive paths and recognizable credentials are excluded from model evidence. Hooks, external filters, and unsupported repository settings are blocked. Linked worktrees and authenticated remote operations are unsupported. See the [Git Assistant development guide](docs/git-assistant.md) for the execution policy and test commands.

## Local Knowledge Base (RAG)

TitanAI can index your own documents and ground its answers in them — fully offline,
using **Ollama embeddings** and a local vector index. Nothing is uploaded.

- **Index a folder or files** from the sidebar **Knowledge Base** button (books icon) or
  the Developer Hub card. Supported inputs include PDF, Markdown, plain text, notes and
  most source-code/config formats (recursive folder indexing skips `.git`, `node_modules`,
  `build`, caches, etc.).
- **Automatic grounding** — once documents are indexed, normal chat answers are retrieved
  with cosine similarity over your chunks and answered with source citations. Toggle this
  off in the Knowledge Base dialog if you prefer plain chat.
- **Explicit questions** — say *"ask my documents about …"*, *"search my notes for …"*,
  *"according to my documents …"* or *"what do my notes say about …"*.
- **Manage the index** — say *"index my documents"*, *"index /path/to/folder"*,
  *"knowledge base status"*, *"remove <path> from my knowledge base"*, or
  *"clear knowledge base"*. The dialog also supports add/remove/reindex/clear and shows
  live progress.
- **Citations** — grounded replies mention the source file (and line range) used.

Embedding setup (one-time):

```bash
# Small, fast embedding model (~270 MB)
ollama pull nomic-embed-text

# PDF text extraction (optional, for .pdf files)
sudo pacman -S poppler
```

TitanAI uses Ollama's `/api/embeddings` endpoint (falling back to `/api/embed` on newer
servers). To use a different embedding model, set the environment variable before launch:

```bash
TITANAI_EMBED_MODEL=mxbai-embed-large ./build/TitanAI
```

The index is stored locally under your application data directory
(`~/.local/share/TitanAI/TitanAI/rag/index.json` by default) and rebuilds automatically
if you switch embedding models.

## File Organization

TitanAI can help you tidy up messy folders. It works fully offline on any directory:

- Click **Organize && Find Duplicates** (uses the Project directory, or your home folder
  if none is set), or just ask in the chat:
  - *"find duplicate files in /home/you/Downloads"*
  - *"suggest a folder structure for my files"*
- **Duplicate detection** compares file contents with SHA-256 (files are first grouped by
  size so only real candidates are hashed) and reports every group of identical files
  together with the wasted disk space.
- **Folder suggestions** categorize your files by type (Documents, Images, Videos, Audio,
  Archives, Code, Data, Fonts, Misc) and propose a clean folder layout.

Suggestions are previews only — TitanAI never moves or deletes files on its own.

## Disk Cleanup

TitanAI can monitor your disk usage and suggest safe cleanup actions, tuned for Arch Linux:

- Click **Analyze Disk Usage** in the Developer Hub (or ask in the chat):
  - *"analyze my disk usage for cleanup"*
  - *"free up disk space"*
  - *"clean up my cache"*
- **Disk usage monitoring** lists every real mounted file system with total/used/free
  space and a fill percentage, and warns when a volume is nearly full.
- **Cleanup suggestions** measure common space hogs and propose safe commands:
  - Pacman package cache (`sudo paccache -rk1`)
  - User application cache (`~/.cache`)
  - Trash (`~/.local/share/Trash`)
  - Systemd core dumps (`/var/lib/systemd/coredump`)
  - Journal logs (`journalctl --disk-usage`, then `journalctl --vacuum-size`)
  - Orphan packages (`pacman -Qtdq`, then `pacman -Rns`)

Directory sizes are measured with a batched background scan so the UI stays responsive.
Suggestions are previews only — TitanAI never deletes files on its own; run the suggested
commands yourself after reviewing them.

## Update Checker

TitanAI tracks your installed package versions and tells you what can be updated:

- Click **Check for Updates** in the Developer Hub (or ask in the chat):
  - *"check my system for updates"*
  - *"are there any pending updates"*
  - *"upgrade my packages"*
- **Installed package tracking** reads every installed package and its version with
  `pacman -Q` and reports the total count.
- **Update detection** compares installed versions against the repositories:
  - Official repos via `checkupdates` (pacman-contrib) — safe, unprivileged, never
    touches the real database. Falls back to `pacman -Qu` (last synced state) if it is
    not installed.
  - AUR packages via `paru -Qua` or `yay -Qua`, when a helper is available.
- The report lists every outdated package (`old -> new`), grouped official-first, and
  suggests the commands to apply them (`sudo pacman -Syu`, `paru -Syu`).

TitanAI never installs anything on its own — review the list first, then update yourself.

## Export Conversations

Save any chat log as **Markdown** or **PDF**:

- **From the main chat window** — click the **⬇ Export** button in the chat header
  (or press **Ctrl+H** to open the history), pick *Markdown (.md)* or *PDF (.pdf)*,
  choose where to save, and the current conversation is exported as a styled,
  human-readable transcript.
- **From the history panel** — select any saved conversation and use the
  **⬇ Export** menu (Markdown / PDF / Plain Text) in the bottom-left action bar.

Exports include message timestamps, sender labels, and image-attached markers.
MD files are plain Markdown; PDFs are paginated A4 documents with a clean
print-oriented theme generated locally — nothing is uploaded anywhere.

## Meeting Notes (Record & Summarize)

Capture a meeting with the microphone, transcribe it live, take typed notes,
then generate a local AI summary and export the whole thing:

- **Record & transcribe** — click the **Record Meeting** sidebar button (or press
  **Ctrl+M**). Speech is captured continuously and transcribed utterance-by-utterance
  with Vosk; speak for as long as you like, then press **Stop Meeting**.
- **Manual notes** — type notes anytime in the "Add note" field, even without a
  microphone; they are merged into the transcript with a 📝 marker.
- **Generate Summary** — the accumulated transcript is summarized by the local
  Ollama model (the current chat model) into suggested title, key points,
  decisions, action items, and open questions.
- **Send Summary to Chat** — drop the summary directly into the active chat and
  chat history.
- **Export** — save the meeting as **Markdown** (`.md`) or **PDF** (`.pdf`),
  including the summary block and every timestamped entry. Everything runs
  locally.

> **Note:** Live transcription requires Vosk to be installed and rebuilt
> (see [Voice Features](#voice-features)). Without it, Meeting Notes still works
> as a manual note-taker and summarizer.

## Voice Features

TitanAI includes a fully local voice assistant built on top of the chat GUI:

- **Voice input (speech-to-text)** — press the **Mic** button, speak, and the transcript is
  inserted into the chat. Auto-stop on silence (energy-based VAD) or a hard 45 s cap.
- **Wake word** — enable hands-free listening (default wake word "hey titan"). When the wake
  word is heard, the assistant starts listening automatically.
- **Auto-send** — send the message as soon as you stop speaking.
- **Spoken replies (text-to-speech)** — assistant responses are read aloud with selectable
  voice, rate, pitch, and volume. Listening is paused while speaking so the assistant never
  talks over you.
- **Live mic level meter** and voice status indicator in the chat window.
- All voice settings persist between sessions (`Voice Settings` button).

Voice input uses **Vosk**, a lightweight offline recognizer. Install it (AUR) and rebuild to
enable it:

```bash
paru -S vosk-api
```

Download a model and set its path in **Voice Settings** (e.g. the small English model):

```bash
wget https://alphacephei.com/vosk/models/vosk-model-small-en-us-0.15.zip
unzip vosk-model-small-en-us-0.15.zip
```

Spoken replies work out of the box with `qt6-speech` (speech-dispatcher) or `espeak-ng`.
Without Vosk the app still builds and runs; only voice input is disabled.


## AI Terminal Assistant

TitanAI includes a secure, local-first **AI Terminal** that turns natural-language
requests into reviewed Linux commands. It uses the same local Ollama model as the
chat assistant and runs entirely on your machine.

Open **AI Terminal** from the sidebar (terminal icon), or just ask in chat, for example:

- *"Find the 5 largest files in my Downloads folder."*
- *"Check how much RAM my computer is using."*
- *"Find all PDF files in my Documents folder."*
- *"Show available disk space."*
- *"Explain this command: `df -h`"*

### How it works

1. **Describe the task** in the AI Terminal input and click **Generate Command**.
2. TitanAI asks the local model for a structured JSON proposal (executable + arguments,
   explanation, risk level, privilege requirement, working directory).
3. The proposal is parsed as JSON and passed through `CommandSafetyValidator`, a
   deterministic layer that does **not** trust the model's risk label.
4. TitanAI displays the command, explanation, risk badge, working directory and any
   warnings.
5. **Nothing runs automatically.** Click **Execute** and confirm the approval dialog.
6. Output, errors, exit code and duration appear live. **Stop Execution** terminates a
   running process.
7. Click **Explain Output** to have the local model interpret the (sanitized) output.
8. Every operation is recorded in local history with copy/regenerate actions.

The same flow is available from chat: terminal requests are detected, a preview is shown,
and the AI Terminal page opens for approval. Chat never executes a command on its own.

### Security model

The initial release is deliberately conservative:

- **Executable allowlist** — only a small set of read-only and low-impact programs
  (`free`, `df`, `du`, `ls`, `ps`, `find`, `stat`, `mkdir`, `touch`, `cp`, `mv`, `ln`, …)
  can execute. Read-only `git` subcommands (`status`, `log`, `diff`, `branch`, `show`,
  `rev-parse`) are also allowed, while global options, destructive branch operations and
  protected filenames are blocked. Unknown programs are blocked.
- **No shell** — commands use `QProcess` with a program and literal argument list. `sh -c`,
  `bash -c`, pipes, redirection, command substitution, `;`, `&&`, globs passed to a shell
  and other compound syntax are rejected.
- **No privilege escalation** — `sudo`, `su`, `pkexec`, `doas`, package managers and other
  system-modifying tools are blocked, even if the model labels them safe.
- **High-risk commands blocked** — deletion, permission changes, system configuration,
  interpreters, downloaded scripts and similar operations are blocked by default. You can
  still copy the command and review/run it manually.
- **Path boundaries** — commands may only access your home directory and temporary
  directories. Protected paths such as `/etc/shadow`, `/root`, `~/.ssh`, key material and
  credential-like filenames are rejected. Symlinks are resolved, and dereference flags
  (`-L`, `-H`, `--dereference`, `find -follow`) are blocked so a link inside your home
  directory cannot be used to reach protected files.
- **Output limits and sanitization** — output sent for explanation is length-limited and
  obvious passwords/tokens/private keys are redacted. Output is explicitly wrapped as
  untrusted data so the model does not follow instructions embedded inside it.
- **No auto-execution** — generation, preview and explanation never start a process.

Because a safe single command cannot express every workflow (for example a real shell
pipeline for sorting the largest files), TitanAI prefers limited, reviewable functionality
over unrestricted shell access. Use **Copy Command** if you need to run something manually.

### Local history

Command metadata (original request, command, explanation, risk, timestamp, status, exit
code, duration) is stored locally under the application data directory
(`~/.local/share/TitanAI/TitanAI/terminal/history.json` by default). Terminal output is
**not** stored. Use the **Clear** button in the AI Terminal history panel to delete it.

### Tests

The automated suite covers proposal parsing, invalid model JSON, allowlisting, risk
classification, injection/substitution attempts, privilege escalation, path boundaries,
approval enforcement, cancellation, timeouts, output capture, history persistence and
untrusted-output sanitization:

```bash
./build/titanai_tests
```

## Desktop Automation Agent

TitanAI includes a local-first **Desktop Automation Agent**. Describe a desktop task in
natural language and TitanAI builds a structured plan, validates it, and waits for your
explicit approval before touching any application or window.

Open **Desktop Automation** from the sidebar (window-layout icon), or ask in chat:

- *"Open VS Code on the left and the browser on the right."*
- *"Arrange the windows side by side."*
- *"Move the terminal to the right side of the screen."*
- *"What windows are currently open?"*
- *"Focus the browser window."*
- *"Open my project folder."*
- *"Show git status in my project."*

### How it works

1. **Describe the task** and click **Generate Plan**.
2. The local Ollama model returns a strict JSON plan. The model output is untrusted.
3. TitanAI parses the plan, checks installed applications and desktop capabilities, and
   marks unavailable steps as **Unsupported** with a clear reason.
4. `AutomationPolicy` validates every action: allowed action types only, safe parameters,
   authorized paths, duplicate/action limits, and read-only terminal commands.
5. The plan, permissions, warnings and per-step status are shown in the page. The plan is
   fingerprinted with SHA-256.
6. **Nothing runs automatically.** Click **Approve & Execute** and confirm. Execution is
   bound to the fingerprint you approved and the plan is re-validated immediately before
   running.
7. Steps run asynchronously in order. A required failure stops the workflow and marks the
   remaining steps **Skipped**. **Stop Automation** cancels a running workflow.
8. **Retry Failed Step** requires a fresh confirmation. History entries can be reopened
   for review and a new approval, but never re-execute without one.

### Supported desktops

- **Hyprland (Wayland)** — full window management through `hyprctl`: list, focus, move,
  resize, active window, screen geometry, and wait-for-window. Modern Hyprland releases
  (0.56+, Lua dispatchers) are supported, with a fallback to the legacy dispatcher syntax
  for older versions.
- **X11** — window management through `wmctrl` when it is installed (`xprop` is used for
  the active window). If `wmctrl` is missing, window actions are reported as unsupported.
- **Other compositors** — application launch, directory/file open and terminal actions
  still work; window actions fail gracefully with an explanation. No unsafe fallback is
  attempted.

Application launching uses only system-trusted `.desktop` directories and never invokes a
shell. Shell/interpreter entries and entries containing shell syntax are rejected.

### Security model

- **Explicit approval only** — generation never launches, moves or executes anything.
  Approval is bound to the immutable plan fingerprint.
- **Allowlisted action types** — launch, focus, list, move, resize, open directory/file,
  get active window, wait for window and approved terminal commands.
- **No arbitrary shell** — application launches use tokenized `.desktop` `Exec` entries
  with `QProcess`; terminal steps reuse the AI Terminal's shell-free executor.
- **Low-risk terminal only** — automation terminal steps must pass `CommandSafetyValidator`
  at low risk. `sudo`, destructive commands, shell operators and protected paths are
  blocked.
- **Path boundaries** — file actions are limited to the project directory, home directory
  and `/tmp`; traversal, symlink escapes and protected paths are rejected.
- **Limits** — at most 12 actions per plan and at most 2 identical action signatures, to
  prevent runaway loops.
- **No invented window ids** — the planner is instructed to use application names;
  window ids are resolved locally at execution time.

### Local history

Automation metadata (request, task, plan, per-step status and short messages) is stored at
`~/.local/share/TitanAI/TitanAI/automation/history.json` with owner-only permissions.
Raw terminal output is deliberately **not** persisted. History is capped at 100 entries and
can be cleared from the page.

### Tests

The suite includes 18 desktop-automation tests covering JSON plan parsing, malformed and
unknown actions, intent detection, path/traversal/protected-path policy, restricted git
commands, approval and fingerprint enforcement, mocked launch/focus/move execution,
unsupported-step skipping, required-failure stopping, wait timeout, cancellation, history
sanitization/persistence, `.desktop` safety and graceful unsupported window backends:

```bash
./build/titanai_tests
```

## Building the Project

### Prerequisites
Ensure you have CMake, Ninja, and GCC installed on Arch Linux:
```bash
sudo pacman -S cmake ninja gcc qt6-base qt6-multimedia qt6-speech
```

### Build Instructions
Configure the build system using CMake and Ninja:
```bash
cmake -S . -B build -G Ninja
```

Build the application target:
```bash
cmake --build build
```

## Running the Project
After building, execute the binary:
```bash
./build/TitanAI
```

## License
This project is licensed under the [MIT License](LICENSE).

### AI Workflow Automation

Open **AI Workflow Automation** in the sidebar to build workflows from a natural-language request or a visual action canvas. Combine approved folder backups, Git status, project reports, performance metrics, desktop app launches, and local notifications. Review the workflow before running it or arming an in-session schedule. See the [Workflow Automation guide](docs/workflow-automation.md) for actions, conditions, schedules, imports, and approval behavior.

### Personal AI Memory

Open **AI Memory** to opt in, approve notes, inspect what TitanAI remembers, and manage deletion or export. Saved notes can be global or scoped to a project, conversation, or selected workflow. TitanAI combines keyword search with optional local Ollama embeddings. See the [Personal AI Memory guide](docs/personal-memory.md) for approval, privacy, storage, and retrieval details.

### Smart Notifications

Open **Smart Notifications** to search TitanAI alerts, inspect approved source activity, and summarize inbox records. Focus Mode defers TitanAI pop-ups, and independently approved workflows can react to supported internal event types. The optional session integration collects failed jobs for explicitly authorized systemd user services. See the [Smart Notifications guide](docs/smart-notifications.md) for supported sources, desktop capabilities, privacy, and retention.
