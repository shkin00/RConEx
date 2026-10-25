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
  enum class from 5.4 on. 5.8's `RemoveAt` no longer accepts the `bool`. Used in `RConExTypes.cpp`.
- `.uplugin`: keep `WhitelistTargets` and don't add `TargetAllowList`. 4.27's UBT reads only `WhitelistTargets`.
  5.8's UBT reads `TargetAllowList` and silently falls back to `WhitelistTargets`. Having both keys is a UBT error.
- `FTCHARToUTF8` and `UTF8_TO_TCHAR` carry commented-out deprecation notes in 5.8 but still compile.

Behaviour differences in 5.8.4 (from reading the source, not observed at runtime):

- `FExec::Exec` is split into `Exec_Editor` / `Exec_Dev` / `Exec_Runtime`, and `Exec_Dev` is compiled out of
  Shipping builds. If a target sets `bUseExecCommandsInShipping = false`, `Exec` `ensure`s and returns false. The
  default is `true`, and Deadside's targets don't set it.
- Command output loses its `UE_LOG` lines:
  - `FRConExOutputCapture` is a buffered device, because `CanBeUsedOnMultipleThreads()` returns false.
  - 5.8 starts a dedicated log thread at launch unless `-NoLogThread` is passed or perf threads are off
    (`-onethread`, `-noperfthreads`, a single core). Dedicated servers are no longer excluded from this.
  - Lines logged on the game thread are queued and delivered from the log thread, so the capture's thread filter
    drops them, and `RemoveOutputDevice` doesn't flush. Only what a command writes to `Ar` reaches the client.
  - Unbuffered devices (`CanBeUsedOnMultipleThreads()` returns true) are still called synchronously on the thread
    that logs.
  - In 4.27, buffered devices receive lines synchronously on the game thread, so the capture works there.

## Build and test

`TestProjects/Build-TestProjects.ps1` is the build check. It compiles the plugin for the Server and Editor targets of
two test projects, `RConExTest427` (4.27) and `RConExTest58` (5.8). Their target files copy Deadside's compile
settings: V2 on 4.27, and on 5.8 V7 plus `IncludeOrderVersion` `Unreal5_8` (according to Deadside's CLAUDE.md, V7
means C++20, strict conformance and several warnings treated as errors).

```powershell
.\TestProjects\Build-TestProjects.ps1                             # all four builds
.\TestProjects\Build-TestProjects.ps1 -Engine 5.8 -Target Server  # a single build
```

- The script copies `RConEx.uplugin` and `Source\` from the working tree into each project's `Plugins\RConEx`
  (gitignored). It then runs UBT with `-plugin=<that copy> -NoUBTMakefiles`. `-plugin=` limits the build to the
  plugin's own modules, so engine modules are never rebuilt and the monolithic Server target compiles without
  linking. If the plugin gains folders other than `Source\` (`Config\`, `Resources\`), add them to `$PluginItems`.
- Logs go to `TestProjects\<project>\Saved\TestBuild\<target>.log`. Errors and warnings are echoed to the console,
  and the exit code is 1 if any build fails. Engine roots default to this machine's paths (`-Engine427Root`,
  `-Engine58Root`).
- Don't build by passing `-plugin=` with this repo's path to a host project. 5.8's UBT finds no modules in a plugin
  outside the project. 4.27's UBT loads a cached makefile, reports "Target is up to date" and compiles nothing.
- The repo root is the plugin folder, so don't add top-level folders with names UBT reads as plugin content. 5.8 scans
  a plugin's `Tests\` for target and module rules, and its `Build\` for automation projects. That is why the test
  projects live under `TestProjects\`.
- There are no runtime tests. The check proves the code compiles, not that it works, and it doesn't build Deadside
  itself.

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
  from the core ticker on the game thread. Each tick it: accepts a connection -> drains all pending data into
  `RecvBuffer` -> extracts complete packets in a loop -> `HandlePacket`. Handlers, command execution included, run
  inside the engine tick, so anything that blocks stalls the frame.
- One client at a time. Further connections are accepted and closed immediately. Per-connection state
  (`RecvBuffer`, `bAuthenticated`) is reset in `CloseConnection`. A handler may close the connection, so the
  extract loop re-checks `ClientSocket` after every `HandlePacket`.
- `ExecuteCommand` runs the command synchronously with `GEngine->Exec` on the world returned by `FindGameWorld` (the
  first world context of type `Game` or `PIE`). Without such a world (for example, the editor with no PIE running)
  it replies `No world available to execute command`. Output is collected by `FRConExOutputCapture`, which is passed
  as `Ar` and also added to `GLog` for the duration of the call. It keeps only lines from the thread that created it,
  which keeps other threads' logging out of the reply (see the 5.8 caveat above).
- `RConExTypes` is the wire codec and doesn't depend on sockets. `RConExTryExtractPacket` returns
  `NeedMoreData` / `Success` / `Oversized` and removes bytes from the buffer only on `Success`.

## Protocol details that span files

- Wire format: `int32 Size` (the bytes after the Size field) + `int32 RequestId` + `int32 Type` + UTF-8 body + two
  NUL bytes. Integers are `memcpy`'d in host byte order; the protocol itself is little-endian.
- Type `2` is `ExecCommand` when the client sends it and `AuthResponse` when the server sends it.
  `RConExPacketType` defines both names with the same value, so both can't appear as case labels in one `switch`
  (duplicate case value).
- Auth: the body is compared with the password. On success the server replies `AuthResponse` with the client's
  RequestId. On failure it replies `AuthResponse` with RequestId `-1` and closes the connection. An `ExecCommand`
  before auth closes the connection without a reply. Unknown types are logged and ignored.
- Incoming `Size` must be between `RConExPacketHeaderSize + 2` and `RConExMaxPacketSize` (body up to 4096 bytes).
  Anything else, too small or negative included, comes back as `Oversized` and the connection is closed.
- A command's whole output goes back as one `ResponseValue` packet. Three things aren't handled yet:
  - `RConExEncodePacket` doesn't enforce `RConExMaxBodySize`.
  - Nothing splits long output into several packets.
  - `SendPacket` doesn't retry a partial send on the non-blocking socket.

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
