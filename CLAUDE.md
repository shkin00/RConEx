# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

RConEx is an Unreal Engine plugin with one `Runtime` module (`RConEx`) that runs a Source RCON (binary TCP protocol)
server inside the game process, for remote console access to a dedicated server. It is runtime-only and server-only:
no content, no Blueprint surface, no editor tooling. `RConEx.uplugin` allows both the `Server` and `Editor` targets on
purpose, so the server can be run and iterated on in the editor.

## Host projects and engines

Deadside is the only user today. The plugin must build, unchanged, on both of its engines:

| | Deadside | Deadside 5.8 port (Jira DEAD-8124) |
|---|---|---|
| Project working copy (SVN) | `C:\work\sfps` | `C:\work\DEAD-8124\Deadside` |
| Engine | custom 4.27.2 source build at `C:\work\ueditor\UnrealEngine` | custom 5.8.4 source build at `C:\unwork\UnrealEngine` (git) |
| How the project finds it | `EngineAssociation` `4_24_custom`, a legacy name (it is 4.27) | native project: `C:\work\DEAD-8124` has `Default.uprojectdirs`, and its `Engine` folder is a junction to `C:\unwork\UnrealEngine\Engine` |

The versions come from each engine's `Engine/Build/Build.version`. When an API question comes up, read both engines'
sources rather than relying on memory of either version.

## Engine version differences

The same source builds on both engines, for the Server and Editor targets (see *Build and test*). Where an engine API
differs, the code picks a version with `UE_VERSION_OLDER_THAN` from `Misc/EngineVersionComparison.h`, which both
engines provide. Include that header in every file that uses the macro. The version boundaries were checked against
the release tags in the 5.8 engine's git history:

- Ticker, `UE_VERSION_OLDER_THAN(5, 0, 0)`: `FTicker` before 5.0, `FTSTicker` from 5.0 on. `FTSTicker`'s handle type
  is `FTSTicker::FDelegateHandle` (a `TWeakPtr`), and its `RemoveTicker` is static. `RConExServer.h` hides this behind
  `FRConExTicker` / `FRConExTickerHandle`; use those rather than either engine type.
- `TArray::RemoveAt` shrinking flag, `UE_VERSION_OLDER_THAN(5, 4, 0)`: a `bool` before 5.4, the `EAllowShrinking`
  enum class from 5.4 on. 5.8's `RemoveAt` no longer accepts the `bool`. Wrapped in `RConExRemoveFront`
  (`RConExTypes.cpp`); use that rather than passing a shrink flag yourself.
- `.uplugin`: keep `WhitelistTargets` and don't add `TargetAllowList`. 4.27's UBT reads only `WhitelistTargets`.
  5.8's UBT reads `TargetAllowList` and silently falls back to `WhitelistTargets`. Having both keys is a UBT error.
- `FTCHARToUTF8` and `UTF8_TO_TCHAR` carry commented-out deprecation notes in 5.8 but still compile.

Behaviour differences in 5.8.4:

- `FExec::Exec` is split into `Exec_Editor` / `Exec_Dev` / `Exec_Runtime`, and `Exec_Dev` is compiled out of
  Shipping builds (from reading the source). If a target sets `bUseExecCommandsInShipping = false`, `Exec` `ensure`s
  and returns false. The default is `true`, and Deadside's targets don't set it. Console variables and console
  commands are handled in `UEngine::Exec` itself, so they still work in Shipping.
- 5.8 runs a dedicated log thread, dedicated servers included, unless `-NoLogThread`, `-onethread` or
  `-noperfthreads` is passed. GLog queues lines for *buffered* output devices and delivers them later from that
  thread. *Unbuffered* devices (`CanBeUsedOnMultipleThreads()` returns true) are called synchronously on the thread
  that logs, as buffered ones are on 4.27. `FRConExOutputCapture` is unbuffered for this reason. When it was
  buffered, 5.8 replies were missing every `UE_LOG` line (observed by the `LogOutput` test). Other threads now call
  its `Serialize`, so it must keep returning for them before it touches `Output`.

## Build and test

There are two scripts in `TestProjects/`, both run from the repo root. Their engine roots default to this machine's
paths (`-Engine427Root`, `-Engine58Root`).

```powershell
.\TestProjects\Build-TestProjects.ps1                             # compile check, 6 builds
.\TestProjects\Build-TestProjects.ps1 -Engine 5.8 -Target Server  # a single target
.\TestProjects\Test-RConEx.ps1                                    # runtime tests on both engines
.\TestProjects\Test-RConEx.ps1 -Engine 5.8 -SkipBuild             # one engine, binaries from the last build
```

**`Build-TestProjects.ps1`** compiles RConEx for the Server and Editor targets of two test projects, `RConExTest427`
(4.27) and `RConExTest58` (5.8). It also builds the `RConExTestCommands` fixture plugin for the Editor target. The
test projects' target files copy Deadside's compile settings: V2 on 4.27, and on 5.8 V7 plus `IncludeOrderVersion`
`Unreal5_8` (according to Deadside's CLAUDE.md, V7 means C++20, strict conformance and several warnings treated as
errors).

- Each plugin's `<Name>.uplugin` and `Source\` are copied from the working tree into the project's `Plugins\`
  (gitignored), then built with UBT `-plugin=<that copy> -NoUBTMakefiles`. `-plugin=` limits the build to that
  plugin's modules, so engine modules are never rebuilt and the monolithic Server target compiles without linking.
  If a plugin gains folders other than `Source\` (`Config\`, `Resources\`), extend the copy in `Copy-Plugin`.
- 5.8's UBT loads an existing makefile despite `-NoUBTMakefiles` (in `BuildMode.cs` the flag gates only the preload).
  A makefile left by one plugin's build makes the next one report "Target is up to date" without compiling, so the
  script deletes the test project's `Makefile.bin` files before each build.
- Logs go to `TestProjects\<project>\Saved\TestBuild\<target>-<plugin>.log`. Errors and warnings are echoed to the
  console, and the exit code is 1 if any build fails.

**`Test-RConEx.ps1`** builds the Editor targets and starts `UE4Editor-Cmd` / `UnrealEditor-Cmd` on each test project
as a dedicated server (`-server -nullrhi -unattended`, random ports and password). It waits until RConEx answers a
command, which needs the world (`/Engine/Maps/Entry`) to be loaded. It then runs the tests with its own RCON client
and kills the server's process tree. The tests are `Reconnect`, `Auth`, `ArOutput`, `LogOutput`, `WrongPassword`,
`LongReply` and `AuthSequence`; the script's help describes each. They send the fixture's commands
`RConExTest.Ar`, `RConExTest.Log` and `RConExTest.Long`.

- The server log goes to `TestProjects\<project>\Saved\TestRun\Server.log`. The exit code is 1 if a test fails or a
  server doesn't start.
- Never add `-NoLogThread` to the server: it turns off the 5.8 log thread that `LogOutput` checks.
- `RConExTest58.uproject` sets `DisableEnginePluginsByDefault`. On this 5.8 engine the binaries of default engine
  plugins that Deadside disables (`PerforceSourceControl` and others) are stale, and the server exits when it can't
  load them.
- The server allows one client at a time and notices a closed connection on its next tick, so the client waits a
  second after each disconnect.

For both:

- Don't build by passing `-plugin=` with this repo's path to a host project. 5.8's UBT finds no modules in a plugin
  outside the project. 4.27's UBT loads a cached makefile, reports "Target is up to date" and compiles nothing.
- The repo root is the plugin folder, so don't add top-level folders with names UBT reads as plugin content. 5.8 scans
  a plugin's `Tests\` for target and module rules, and its `Build\` for automation projects. That is why the test
  projects live under `TestProjects\`.
- Neither script builds or runs Deadside itself.

## Running

- The server starts only if `-RConPassword=<pw>` is on the command line and is non-empty. Otherwise the module logs
  `[RConEx] Disabled ...` and creates nothing.
- `-RConPort=<n>` sets the port (default `27015`). If the bind fails, the module logs an error and stays loaded with
  no listener and no ticker.
- The listener lives for the whole process: it is created in `StartupModule`, independent of worlds and PIE sessions.
  In the editor it reads the editor's own command line. Commands still need a world (see `FindGameWorld` below).
- All log lines use `LogRConEx` and start with `[RConEx]`.

## Architecture

- `FRConExModule` parses the flags and owns a `TUniquePtr<FRConExServer>`. `ShutdownModule` tears it down.
- `FRConExServer` has no thread. It uses a non-blocking listen socket built with `FTcpSocketBuilder` and is polled
  from the core ticker on the game thread. Each tick it: accepts a connection -> sends what is left in `SendBuffer`
  -> reads with `Recv` into `RecvBuffer` until it returns no data -> extracts complete packets in a loop ->
  `HandlePacket`. Handlers, command execution included, run inside the engine tick, so anything that blocks stalls
  the frame.
- `Recv` returning false is how a disconnect shows up. Don't decide whether to read with `HasPendingData`: it reports
  0 bytes both when nothing is waiting and when the client has closed the connection. Gating on it once left the
  server refusing every client after the first one disconnected.
- One client at a time. Further connections are accepted and closed immediately. Per-connection state
  (`RecvBuffer`, `SendBuffer`, `bAuthenticated`) is reset in `CloseConnection`. A handler may close the connection,
  so the extract loop re-checks `ClientSocket` after every `HandlePacket`.
- Everything sent goes through `QueueSend`, which appends to `SendBuffer` and sends until the non-blocking socket
  would block (`SE_EWOULDBLOCK`); later ticks send the rest. Any other send error closes the connection, and so does
  more than 1 MiB waiting (`RConExMaxPendingSendSize`).
- `ExecuteCommand` runs the command synchronously with `GEngine->Exec` on the world returned by `FindGameWorld` (the
  first world context of type `Game` or `PIE`). Without such a world (for example, the editor with no PIE running)
  it replies `No world available to execute command`. Output is collected by `FRConExOutputCapture`, which is passed
  as `Ar` and also added to `GLog` for the duration of the call. It keeps only lines from the thread that created it,
  which keeps other threads' logging out of the reply, and it is unbuffered so GLog delivers lines during the call
  (see the 5.8 section above). Console variables and commands flagged `ECVF_Cheat` are rejected in Shipping builds on
  both engines (`DISABLE_CHEAT_CVARS`), so RCON can't run them there.
- `RConExTypes` is the wire codec and doesn't depend on sockets. `RConExTryExtractPacket` returns
  `NeedMoreData` / `Success` / `Oversized` and removes bytes from the buffer only on `Success`.

## Protocol details that span files

- Wire format: `int32 Size` (the bytes after the Size field) + `int32 RequestId` + `int32 Type` + UTF-8 body + two
  NUL bytes. Integers are `memcpy`'d in host byte order; the protocol itself is little-endian.
- Type `2` is `ExecCommand` when the client sends it and `AuthResponse` when the server sends it.
  `RConExPacketType` defines both names with the same value, so both can't appear as case labels in one `switch`
  (duplicate case value).
- Auth: the body is compared with the password. The server first sends an empty `ResponseValue` with the client's
  RequestId, as Valve's servers do, then `AuthResponse`. On success that carries the client's RequestId. On failure it
  carries `-1`, and the connection is closed. An `ExecCommand` or `ResponseValue` before auth closes the connection
  without a reply. Unknown types are logged and ignored.
- Replies (`RConExEncodeResponse`) are split into as many `ResponseValue` packets as needed, all with the command's
  RequestId. Each has a Size of at most 4096 (`RConExMaxResponseSize`, Valve's limit), and no split falls inside a
  UTF-8 character. An empty reply is one empty packet.
- End of reply: an empty `ResponseValue` from the client is echoed back with its RequestId. Requests are answered in
  order, so clients send one after a command to learn where the reply ends (Valve's workaround for multiple-packet
  responses). Valve's servers send one more packet after the echo; RConEx doesn't.
- Incoming `Size` must be between `RConExPacketHeaderSize + 2` and `RConExMaxPacketSize` (body up to 4096 bytes), a
  little more lenient than Valve's 4096 limit. Anything else, too small or negative included, comes back as
  `Oversized` and the connection is closed.
- Reference: Valve's "Source RCON Protocol" page on developer.valvesoftware.com. It blocks scripted fetches, so save
  it from a browser when you need to quote it.

## File conventions

- `.h` / `.cpp` files are UTF-8 **with** a BOM (added in commit `901d394`), and new C++ files need one too. All other
  files (`.uplugin`, `.uproject`, `.Build.cs`, `.Target.cs`, `.ps1`, dotfiles, this file) have no BOM.
- Every file uses LF line endings, even on Windows (`core.autocrlf=false`). `.gitattributes` forces CRLF only for
  `*.bat`.
- All content is currently ASCII. Keep the `.ps1` scripts ASCII: they have no BOM and are written for Windows
  PowerShell 5.1, which reads BOM-less scripts in the ANSI code page.
- Free functions and constants are prefixed with `RConEx` (`RConExEncodePacket`, `RConExMaxBodySize`). Wire constants
  live in the `RConExPacketType` namespace.

## Vendoring into host projects

This git repo is the source of truth. Host projects get snapshots, and those copies are never edited in place:
change the code here, commit, then re-vendor. Both Deadside working copies are SVN:

```powershell
.\Tools\Update-VendoredCopy.ps1 -Vcs Svn -Target C:\work\sfps\Plugins\RConEx [-Revision <rev>] [-Submit]
.\Tools\Update-VendoredCopy.ps1 -Vcs Svn -Target C:\work\DEAD-8124\Deadside\Plugins\RConEx [-Revision <rev>] [-Submit]
```

- `-Vcs Perforce|Svn` and `-Target <plugin folder>` are required. The folder is created if it is missing.
- The script copies only what is committed at `-Revision` (default `HEAD`), using `git archive`. Uncommitted changes
  are never copied. `.gitattributes` marks `/TestProjects` and `/Tools` `export-ignore`, so a vendored copy holds the
  plugin and this file only.
- It makes the target match the export. SVN: edits, adds and deletes are scheduled in the working copy. Perforce:
  they go into a new pending changelist named `RConEx <short-sha>`, and an empty changelist is deleted. Without
  `-Submit`, everything is left for review.
- `Binaries\`, `Intermediate\` and `.svn\` inside the target are never touched.
- It refuses a target that is a junction or symbolic link, lies inside this repo, or has a `.git` entry in it or in
  any parent folder.
