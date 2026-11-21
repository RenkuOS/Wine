# Wine for RenkuOS

> This repository is the source of the `wine` package for RenkuOS. Built packages are on its
> [Releases](https://github.com/RenkuOS/Wine/releases) page.

Patches for **Wine 11.21** on RenkuOS, built as a port with `haikuporter`. They give Windows
programs native RenkuOS windows through a new graphics driver, `winerenku.drv`, and fix what
kept Windows programs, installers and Winelib modules from working on RenkuOS: the loader,
thread signals, wineserver, xattrs, C++ static constructors in Winelib modules, and more (the
table below).

To change the port, read [AGENTS.md](AGENTS.md) first: the rules and the workflow, for people
and coding agents alike. `tools/` has the scripts it describes.

> **`winerenku.drv` is work in progress.** It is a native graphics driver that gives Windows
> programs real RenkuOS windows with no Wayland in between. The plan, its probes and its gates are in
> [docs/NATIVE-DRIVER-PLAN.md](docs/NATIVE-DRIVER-PLAN.md). **The driver works but is not
> finished (patches 13 and 15-19):** Windows programs open in native RenkuOS windows and take
> keyboard and mouse input, and the windows can be moved, resized, minimized, zoomed and
> closed. Keys type what the RenkuOS keymap says, AltGr included. The pointer stays RenkuOS's
> own arrow. Text copied in a Windows program pastes into RenkuOS programs and the other way
> round. OpenGL, and with it Direct3D through wined3d, renders in software (llvmpipe) through
> Mesa's EGL driver for RenkuOS, which needs Mesa 26.3.1 built for RenkuOS (see *Installing*). Not yet: accent (dead) keys, images on the clipboard.
> configure runs `--without-wayland --without-x`. winewayland.drv is not built. The last Wayland-based package,
> Wine 11.19 REVISION 4, is tagged `v11.19-4`.

**This repository is the source of truth for these patches.** Nothing else is authoritative:
not the build machine, not any working tree. See [Where things live](#where-things-live).

The repo carries no Wine sources, only the recipe and the patchsets (~450 KB). `haikuporter`
downloads the upstream tarball (checksum pinned in the recipe) and applies the patchset to it.

## Layout

```
app-emulation/wine/            drop-in replacement for the haikuports port directory
  wine-11.21.recipe            REVISION=10
  patches/
    wine-11.21.patchset        the 32 patches below (this is the deliverable)
  additional-files/
    wine.rdef.in               Deskbar icon/version resource template
tools/                         scripts for maintaining the port (settings: tools/local.conf.example)
  devtree.sh                   make the dev tree: the tarball + the patchset, as git commits
  winework.sh                  the build-machine loop: push, build, test, sync, package, check
  rebase.sh                    move the port to a new Wine release
  check.sh                     the checks: REVISION, patchset vs dev tree, authors, leftovers
  status.sh                    where things stand: port, dev tree, sources, build machine
  git-hooks/pre-commit         runs check.sh --staged (git config core.hooksPath tools/git-hooks)
  common.sh                    shared settings, sourced by both
docs/
  NATIVE-DRIVER-PLAN.md        design, probes and gates for the native driver (winerenku.drv)
  probes/                      standalone programs establishing the plan's facts
attic/                         kept for reference, not built
  winerenku-cursor-shapes.diff Windows cursor shapes for winerenku.drv, not applied
.claude/                       Claude Code hooks that run tools/status.sh and tools/check.sh
AGENTS.md                      the rules and workflow, for people and coding agents
TODO.md                        what could make Wine better on RenkuOS
```

## The patchset

Thirty-one patches. **1 is from the upstream port** (see *Licensing and credit*), with its original authorship preserved in its
`From:` line. **2–31 are local.**

| # | Patch | Author | Why |
|---|---|---|---|
| 1 | 11.8 patches | X512 | upstream — the bulk of the port. Rebased onto 11.19 and then 11.21; the rebase notes are in the commit body. Its hunks for drivers this port does not build (winewayland, winex11, and configure's winewayland check) were dropped in REVISION 8, as was the patch that only supplied a header to them, and its fault dump in the SIGSEGV and SIGABRT handlers in REVISION 9; see *Dropped in the 11.21 rebase*.
| 2 | Run static initializers in Winelib modules | local | Winelib modules never ran their C++ static constructors, so a C++ Winelib module (a plug-in bridge's Wine side, for example) started with uninitialised globals. |
| 3 | loader: find the loader path via `find_path()` | local | RenkuOS has no `/proc`, so `get_self_exe()` returned NULL and the loader resolved `argv[0]` relative to the current directory — a bare `wine` from `PATH` failed with `could not load ntdll.so`. Fixed with `find_path(B_FIND_PATH_IMAGE_PATH)`. |
| 4 | dxgi: wait for a refresh interval in `IDXGIOutput::WaitForVBlank()` | local | `WaitForVBlank()` was a stub printing a FIXME and returning `E_NOTIMPL` immediately. JUCE 8's Direct2D renderer drives all repainting from a dedicated thread that calls it in a loop, so with no wait that thread spun — measured at 62,024 calls in ~25 s, saturating a core — and the editor rendered one frame then never responded to input again. Now sleeps to the next refresh-interval boundary. Not specific to RenkuOS: the same gap is why these plug-ins are reported as needing DXVK on Linux, DXVK shipping its own DXGI with a real vblank wait. |
| 5 | sechost: report no failure actions in `QueryServiceConfig2W` | local | `services.exe` keeps no failure actions, and `QueryServiceConfig2W` failed with `ERROR_INVALID_LEVEL` for them. WiX's ServiceConfig custom action (used by iLok's PACE License Support installer) reads them before setting them and aborts the whole install when the query fails. Now reports what Windows reports for a service with none: the structure, zeroed. Not specific to RenkuOS. |
| 6 | msiexec, rundll32: declare Windows 10 compatibility in their manifests | local | Without a `supportedOS` list, Wine reports Windows 8 to the process an MSI custom action runs in, as Windows does. Installers that check for Windows 10 there (iLok's PACE License Support) refuse to install. Adds the same list Windows' own `msiexec.exe`/`rundll32.exe` carry. Not specific to RenkuOS. On a kernel without LDT support these two only help 64-bit installers, since 32-bit Windows programs need patch 10 and a kernel with LDT support. |
| 7 | server: detach asyncs from a queue before terminating them in `free_async_queue()` | local | wineserver aborted (`release_object: obj->refcount`) every time a prefix shut down, so registry changes since the last 30-second periodic save were lost — `wine regedit file.reg` never persisted, which broke licences kept in the registry (MachineGuid, per-plugin IDs) — and each crash orphaned the prefix's `services.exe`. When an APC cannot be delivered, `async_terminate()` completes the async through `async_set_result()`, which unlinked it and dropped the queue's reference while `free_async_queue()` still held it, and `free_async_queue()` then dropped it again. On RenkuOS delivery always failed (before patch 8) for a thread not already waiting, because the client reports no Unix thread id (`get_unix_tid()` returns -1) and wineserver cannot signal it; `services.exe` closing its listening `svcctl` pipe at shutdown hits this every time. Not specific to RenkuOS in itself. |
| 8 | ntdll, server: deliver signals to specific threads | local | `get_unix_tid()` had no branch for this OS and returned -1, so wineserver could never signal one thread: an APC queued to a thread that was not already waiting was destroyed and the pending I/O completed with `STATUS_ALERTED`. Named-pipe readers saw `ERROR_ALERTED` — WiX Burn's engine and UI lost their pipe (`0x800702e3`). Reports `find_thread(NULL)` and signals with `send_signal()`. Also removes the trigger of patch 7's crash. |
| 9 | winegcc: do not link with `-ldl` | local | RenkuOS has no `libdl` (`dlopen` is in libroot), so every Winelib link failed unless a hand-made empty `libdl.a` stub was installed. |
| 10 | ntdll: support WoW64 (32-bit code) | local | 32-bit Windows code needs a 32-bit code selector and a per-thread `%fs` segment for its TEB; every 32-bit program exited with "No LDT support on this platform". Uses new `arch_thread_control()` calls (`THREAD_SET_LDT_ENTRY`, `THREAD_SET/GET_FS_BASE`, `THREAD_GET_GS_BASE`) that **only a locally built kernel provides** (per-team LDT, FS/DS/ES kept per thread, FS saved across signals); FreeBSD's model. On a stock kernel 32-bit programs exit with "No LDT support in this Haiku kernel" and 64-bit ones are unaffected. (Through REVISION 8 the check expected `B_BAD_HANDLER`, but the kernel answers `B_NAME_NOT_FOUND`, so on RenkuOS 32-bit programs hung instead of exiting; REVISION 9 exits on any failure.) Enables the iLok PACE installer's 32-bit parts (Bonjour, custom actions) and 32-bit installers in general. |
| 11 | ntdll, server: use the xattr functions from libgnu | local | Patch 1 disabled `HAVE_SYS_XATTR_H`, so reparse points (Windows symbolic links) failed with `ENOSYS`. Wine Mono's installer creates symlinks (`CREATELINKS64`, error 1603), so Mono never installed and every .NET custom action failed — iLok's License Support MSI with `0x80070643`. configure now finds `fgetxattr` in libgnu, which maps xattrs to BFS attributes. |
| 12 | ntdll, server: support hardware breakpoints | local | Copy protection (PACE/iLok: Neural DSP, Toontrack and others) points Dr0–Dr3 at a probe with `SetThreadContext` and expects `EXCEPTION_SINGLE_STEP` when it runs; a probe that does not trap marks the process as tampered and the licence check fails later ("no activation", or `LoadLibraryW` "DLL initialization failed" for a plug-in). The server cannot set debug registers on RenkuOS (no ptrace), so each thread loads its own through `THREAD_SET_DEBUG_REGISTERS`, which **only the locally built kernel provides**; `trap_handler` reports DR6 with the reserved bits set, as Windows does, which PACE checks. On a stock kernel the breakpoints are ignored with a warning. (Developed as "patch 18" in the 11.19 numbering; an SMBIOS patch numbered 17 there was dropped because it changed the hardware IDs licences are bound to.) |
| 13 | winerenku.drv: add a native RenkuOS (Be API) graphics driver | local | **Work in progress, stage 1 of the plan.** Every other Wine port for Haiku-family systems draws through Wayland, which on RenkuOS is an in-process server that turns the protocol back into BWindows. This driver uses the Be API directly: each shown top-level window gets a BWindow (titled for `WS_CAPTION` windows, so RenkuOS draws the tab and frame; borderless otherwise), Wine's window surface is copied into a `B_RGB32` BBitmap, and the screen is reported from `BScreen`. The BApplication starts on its own thread the first time it is needed, and every Be thread starts with Wine's signals blocked (without that, the sigprobe test shows a SIGINT killing a window's thread). configure builds it on Haiku and fails if the Be headers are missing; `--without-renku` turns it off. Verified: notepad opens in one native window and draws correctly (title, menu bar, edit area, caret). **Not done yet:** keyboard and mouse input, focus, moving/resizing/closing, the Deskbar-free work area, window shapes and layering, OpenGL (patch 18). A crash on a Be thread freezes that thread silently. |
| 14 | explorer: try the RenkuOS driver first | local | explorer loads the first driver in `default_driver` that exists; `renku` now comes first. explorer is Windows (PE) code and cannot test `__HAIKU__`, but it does not need to: where `winerenku.drv` is not built the load fails and the next name is tried, as `mac` already is everywhere but macOS. The RenkuOS port builds no other driver, so there `renku` is the only one; the rest of the list is upstream's, left as it is. |
| 15 | winerenku.drv: keyboard and mouse input, activation, and the decorator | local | **Work in progress, stage 2 of the plan.** Be threads cannot call Wine, so they queue events and one Wine thread passes them to win32u. Mouse input flushes the moves win32u holds back (without that, a drag reached the program only on release). Keys are sent as scancodes, from a table generated from RenkuOS's own scancode map, and are taken before BWindow's shortcuts (Command+Q, Control+Tab, Print Screen), so programs get them all. RenkuOS activations become Wine's foreground window and the other way round, without the two undoing each other; menus and tooltips, including JUCE's unowned ones, never take the focus. The decorator's close, minimize, zoom and resize follow the window style and become Wine's system commands, and moves and resizes are read back from the window. Also: a resized window keeps its picture until Wine has painted the new one, and click-through layered windows (drop shadows) are not shown, since RenkuOS cannot blend windows. Verified on notepad and Amped - Roots. The pointer stays RenkuOS's own arrow; programs' cursor shapes are not used, by choice. **Not done yet** (keyboard layouts: patch 16): showing a normal window without activating it, a work area that leaves out the Deskbar, Deskbar "Quit". |
| 16 | winerenku.drv: keyboard layout from the RenkuOS keymap | local | **Work in progress, stage 2 of the plan.** Without it win32u typed with its US tables whatever the RenkuOS keymap was: on German the Z key typed y and there was no AltGr. The driver now builds Wine's layout tables from the keymap in Keymap preferences, as winewayland does from xkb. Letters, digits and the + , - . keys get the virtual key of their character (so Ctrl+Z is the key marked Z), other keys keep their US one where free. Characters come from the keymap's normal, Shift, Caps Lock and Option tables. When the keymap makes Right Alt an Option key (German, French, US-International), Right Alt is sent as Windows sends AltGr, Left Ctrl + Right Alt. Verified with [docs/probes/kbdprobe.c](docs/probes/kbdprobe.c) on the US, US-International, German and French keymaps, and by typing in notepad on US-International (AltGr characters, Alt+F, Ctrl shortcuts). **Not done yet:** accent (dead) keys type the accent at once, since win32u's tables have no dead keys; a keymap change applies to programs started after it. |
| 17 | winerenku.drv: text clipboard, both ways | local | **Work in progress, stage 2 of the plan.** Wine's clipboard and RenkuOS's were separate. The driver now gives explorer's clipboard manager window its window procedure, as winemac does: a looper watches RenkuOS's clipboard and puts new text on Wine's as `CF_UNICODETEXT`, and text a Windows program copies goes to RenkuOS's as `text/plain` UTF-8 (a copy of anything else empties it, as on Windows). Line ends become CR LF and LF. Verified in the build VM between notepad and StyledEdit, both ways, from the menus and with Alt+C / Ctrl+C / Ctrl+V. **Not done yet:** images and other formats; non-ASCII text and line ends not checked yet. |
| 18 | winerenku.drv: OpenGL through EGL | local | **Work in progress, phase 6 of the plan.** There was no GL, and wined3d could create no Direct3D device: GL- and D3D-drawn plug-in editors stayed blank. GL now goes through win32u's own EGL code (pixel formats, contexts, pbuffers) on Mesa's EGL driver for RenkuOS (llvmpipe, desktop GL 4.6 compatibility or core); the driver adds the display, the default one, and the window surfaces, whose native window is a `BitmapHook` like `BGLView`'s, to which every swap hands Mesa's frame as a `BBitmap`. Until REVISION 16 it rendered with OSMesa from Mesa 22.0.5, whose EGL did not initialize; Mesa removed OSMesa in 25.1. A GL window that nothing clips shows its frames in a view of its own in its top-level's BWindow, which app_server draws at once, so a plug-in editor's GL child window draws straight into its native window; one that something clips (an overlapping window, DPI scaling) has its frames drawn into it with GDI, which clips them and reaches the screen with the window's next flush, up to 50 ms later. configure finds libEGL and fails without it unless `--without-opengl` is given; the recipe declares `devel:libEGL`, `lib:libEGL` and `mesa_eglvnd`, and needs Mesa 26.3.1 REVISION 3 or later (its EGL driver fixes: without them win32u refuses the display and pbuffers crash). Verified in the build VM with [docs/probes/glprobe.c](docs/probes/glprobe.c) and [docs/probes/d3dprobe.c](docs/probes/d3dprobe.c), checked on the screen by [docs/probes/screencheck.cpp](docs/probes/screencheck.cpp): GL contexts, the test pattern the right way up and the right colours, a GL child window in place, the GDI fallback under an overlapping window (which stays on top), the last frame of a burst left on screen, a resize, D3D9 and D3D11 devices presenting the right colours; on EGL also a 3.2 core request getting a core context, and a new prefix created with no hang. **Not done yet:** a real plug-in editor, the mouse over a GL view (same code as elsewhere, untested by hand), bare metal, multisampled formats (Mesa's EGL driver has one config, without). |
| 19 | winerenku.drv: show a window in a view of another program | local | **Work in progress, phase 7 of the plan.** A plug-in host could not show a bridged plug-in's editor inside its own window: app_server lets a program create views only in its own windows (`ServerWindow::_CreateView`), so the editor opened as a second window. A top-level window can now ask for the driver's *hosted mode* with the window property `__wine_renku_hosted`, set before it is first shown: it then gets no BWindow, the driver sets `__wine_renku_team` on it, and another program (the host) shows it in a view of its own. The protocol is `dlls/winerenku.drv/renku_host.h`, plain C so that a host can carry a copy: BMessages to and from the process's BApplication; the pixels in a `B_CLONEABLE_AREA` that the host clones, with each changed rectangle announced and acknowledged before the next (sends never wait, so a host that stops reading costs frames, not a Win32 thread); the host's mouse, wheel, keys and focus taken as the driver's own input; the host's position on screen applied to the window, so the program's own popups and dialogs, which keep their BWindows, open in the right place. A GL child of a hosted window takes the GDI path. Windows without the property are not affected. Verified in the build VM with [docs/probes/hostprobe.c](docs/probes/hostprobe.c) and its native host [docs/probes/hostprobe_host.cpp](docs/probes/hostprobe_host.cpp), 20/20 three times, checked on screen with screencheck; killing either side leaves the other running; glprobe and d3dprobe unchanged. **Not done yet:** Direct3D in a hosted window, dead keys and IME through a host, owner ties for its dialogs, HiDPI. |
| 20 | winemediakit.drv: a Media Kit audio driver (playback) | local | The only audio driver built was wineoss, which needs the OSS devices of the `opensound` package. Without them mmdevapi loaded no driver: programs had no sound, and some aborted on mmdevapi's `assert(!status)`. Each stream is now a `BSoundPlayer` node connected to the system mixer, named after the program, so it shows in the mixer like a native program; the mixer converts and resamples, so every shared-mode format plays at any rate. Built like winecoreaudio, whose AudioUnit callback has the same shape. Exclusive mode came with patch 24; MIDI and aux report no devices. See *Audio*. |
| 21 | winemediakit.drv: capture through `BMediaRecorder` | local | There was no capture endpoint. The default audio input now is one, recorded in its own format and converted to the program's (rate by linear interpolation). `BMediaRecorder::Connect(format)` would have recorded the system mixer's output, so the driver connects to `GetAudioInput()`'s node. |
| 22 | mmdevapi: try the Media Kit driver first | local | Puts `mediakit` at the head of mmdevapi's default list. mmdevapi is PE code, so `__HAIKU__` cannot select it; where the driver is not built it fails to load and the next name is tried. It reports `Priority_Preferred` while media_server runs, so it wins over any other driver built (wineoss was, until REVISION 16). |
| 23 | winemediakit.drv: lower the latency of shared streams | local | An amplifier simulator in its low-latency mode was audibly late. The player's buffers were one 10 ms period, and the player node schedules each one three quarters of its length ahead; they now have the system mixer's buffer length. The minimum period is 2 ms instead of 5 ms (what `IAudioClient3` low-latency streams get). Events follow the frames the node takes or sends, counted in its callbacks, instead of a timer of this machine's clock. Through the mixer at 192 kHz, a silent player reported 20.7 ms with 10 ms buffers and 14.0 ms with 1 ms buffers. |
| 24 | winemediakit.drv: exclusive streams straight to the sound card | local | Exclusive mode was refused. An exclusive stream now plays to the free jack of the card port that the system mixer plays into, in the card's own format (multi_audio's jacks take only that; it keeps a free jack per port and adds what several jacks play, so other programs keep playing). The stream has the card's rate and channels, in any sample format the driver converts; event-driven, the ring holds two periods. Capture takes the input's own rate and channels. The minimum period is never less than the device's buffer. Straight to the card, a silent player reported 8.45 ms. |
| 25 | mmdevapi: let winemediakit.drv take event-driven exclusive streams | local | Since upstream commit 2d55bd5d, mmdevapi refuses every event-driven exclusive stream for every driver (`AUDCLNT_E_DEVICE_IN_USE`, a FIXME), which is how audio programs use exclusive mode. The check is skipped when the driver loaded is `winemediakit.drv`, which double-buffers such streams itself; every other driver keeps upstream's refusal. |
| 26 | winemediakit.drv: an exclusive stream may have fewer channels than the device | local | A program that uses only the first input of a stereo interface opens a one-channel exclusive capture stream, and older JUCE versions try no other channel count: the input failed with "Couldn't open the input device!". An exclusive stream may now have up to the device's channel count; they are its first channels (client channel n is input n, so a mono stream is the first input alone), and the card's other channels play silence. |
| 27 | server: set thread priorities on Haiku | local | `apply_thread_priority()` had no Haiku version, so every Wine thread ran at `B_NORMAL_PRIORITY`, an audio program's time-critical thread level with its GUI. NT priorities [1,15] now map to the time-shared range [1,20] (normal 10, time-critical 20); realtime NT priorities are treated as 15, as on Linux, because Wine grants the realtime class to any process and JUCE sets it, which would put its GUI there too. A thread in the real-time band is left alone. The calls are in a new `server/haiku.c`: the server has functions named like the kernel's. |
| 28 | avrt: MMCSS audio tasks get a real-time priority on Haiku | local | `AvSetMmThreadCharacteristics()` was a stub. A thread registered as "Audio", "Capture", "Playback" or "Pro Audio" now runs at `B_REAL_TIME_DISPLAY_PRIORITY` (100, up to 102 with `AvSetMmThreadPriority`): above every window, under input_server's input thread and the Media Kit's nodes. Other tasks ("Games") are unchanged: a busy-waiting thread in the real-time band would hold a core. A new unix side, which does nothing on other systems. |
| 29 | winemediakit.drv: the event thread in the real-time band | local | The thread that wakes the client at every period ran at `B_NORMAL_PRIORITY`, between the Media Kit's thread and an audio task's, and could delay it under load. It now runs at 102. |
| 30 | winemediakit.drv: exclusive streams whose period is not the device's buffer | local | An exclusive stream's buffer is one period, which the device's buffers need not divide. Capture delivered nothing at a period of two input buffers or more (an audio program played silence at 256 frames on a card taking 96 at a time): its buffer was too short for the frame more than a period it waited for. It now holds a period and two input buffers, and needs only the frames a period reads. Render's event now comes when the ring has room for a period, and the ring holds one of the card's buffers more, so the client always has a period to write in, not less than one card buffer. Silence played and input dropped are reported with `WARN`. |
| 31 | winemediakit.drv: exclusive events in the card's time, capture as the input comes | local | A duplex program woken by its output's events takes, without waiting, what its input has at each (JUCE's WASAPI loop in exclusive mode does). A render event came as soon as the ring had room, so a client a little late got its next one at once, before the input of that period had come: it filled the input with silence and from then on held more input than it took, until the input overflowed (bursts of lost input, tens a second, at 256 and 384 frames on a card taking 96 at a time). Events now keep the card's time: one for each period the card takes once the ring is full, when there is room; at once for a client a period late or more, or when the ring is down to one card buffer; whenever there is room from Start or an underrun until the ring is full. Capture makes the client's periods as the input comes, and its exclusive ring holds two card buffers more. The period after lost input carries `AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY`. |

On RenkuOS, patches 10 and 12 do nothing: its kernel has neither the LDT calls nor
`THREAD_SET_DEBUG_REGISTERS`, so 32-bit programs exit and
hardware breakpoints are ignored. Only 64-bit Windows programs run. The kernel side is
being submitted to [RenkuOS/Source](https://github.com/RenkuOS/Source) separately.

Patch 3 removes the need for the `export WINELOADER=/boot/system/bin/wine` workaround earlier
Wine builds required in `~/config/settings/profile`: winegcc's generated `.exe` wrapper
scripts fall back to invoking a bare `wine`, which now works from any directory.

### Dropped in the 11.21 rebase

The 11.21 port drops what only served the Wayland path, or does nothing on RenkuOS:

- **Opensound support** (Ken Mays, was patch 2; dropped in REVISION 16). It pointed
  `wineoss.drv` at the `opensound` package's headers (`audio/soundcard.h`). Audio goes through
  the Media Kit (`winemediakit.drv`, patch 20), and `opensound` is not in RenkuOS's package
  repositories, so wineoss found no device anywhere; the recipe now configures
  `--without-oss` and no longer lists `opensound` in BUILD_REQUIRES. The patch remains in
  HaikuPorts' own port.
- **winewayland: add OSMesa software OpenGL backend** (local, was patch 8). It lived inside
  `winewayland.drv`, which this port no longer builds. Its backend returned inside the native
  driver as patch 18 (REVISIONs 8–16), with a new presentation, and REVISION 17 replaced it
  with EGL, keeping the presentation; the facts it
  rested on and its test gates are in [docs/NATIVE-DRIVER-PLAN.md](docs/NATIVE-DRIVER-PLAN.md) §6.
- **Disable Bluetooth on Beta 5** (Peppersawce, was patch 3). It only acts when
  `B_HAIKU_VERSION <= B_HAIKU_VERSION_1_BETA_5`; RenkuOS defines
  `B_HAIKU_VERSION_1_PRE_BETA_7` (`headers/config/HaikuVersion.h`), so it compiled to nothing.
- **Add Wayland input header** (X512, was patch 1; dropped in REVISION 8). It only supplied
  `input-event-codes.h` to the winewayland hunks of "11.8 patches", which were dropped with
  that patch's other hunks for drivers this port does not build: winewayland.drv's
  `wayland_keyboard.c` and `wayland_pointer.c`, winex11.drv's `Makefile.in`, `bitblt.c` and
  `keyboard.c` (for xlibe), and configure's `linux/input.h` check for winewayland. Upstream's
  `#include <linux/input.h>` is a system include, which makedep skips when it cannot find it
  (`tools/makedep.c`), so nothing needs the header now. "11.8 patches" keeps X512's authorship
  and records the trim in its commit body; both remain in HaikuPorts' own port.
- **The fault dump in "11.8 patches"** (X512, dropped in REVISION 9) and **Do not block in the
  SIGSEGV handler** (local, was patch 4) with it. The dump printed the fault from
  `segv_handler` and `abrt_handler`, with `printf` inside a signal handler, on every SIGSEGV
  including the page faults Wine handles itself, then waited on `fgetc(stdin)`; patch 4 only
  removed that wait. Its `WriteModuleName` reads `Peb->LdrData`, which is not set yet early in
  process start, so a fault there faulted again inside the handler and spun a core. On a kernel
  without LDT support every 32-bit process did that (Wine Mono's `installinf-x86.exe`,
  `syswow64\rundll32.exe` in a prefix update), which hung the prefix update on bare
  metal. The handlers are upstream's again.

Two upstream changes needed conflict resolution, both in `configure.ac` and recorded in the
commit bodies: patch 1 (upstream split the Wayland dependency check into one check per
library; that hunk was later dropped, above) and the opensound patch, then patch 2 (upstream
now uses `AC_CHECK_MEMBER` for the OSS check; dropped since, above).

### Dropped in the 11.19 rebase

- **Define `get_current_thread_data`** (Peppersawce) — upstream Wine made the function
  unconditional in wine-11.11, so the patch has nothing left to do.
- **ntdll: debug — name the faulting caller by scanning the stack** — development
  instrumentation from the 11.8 GL work, never a fix. It printed to stdout on every fault.

## Building

On the target RenkuOS machine, with a [haikuports](https://github.com/haikuports/haikuports)
checkout and `haikuporter` configured:

```sh
# 1. Overlay this port onto your haikuports checkout
cp -a app-emulation/wine/. ~/haikuports/app-emulation/wine/

# 2. Build (about 30 minutes with -j12 in the RenkuOS build VM; builds i386 and x86_64)
cd ~/haikuports
haikuporter -y -j8 wine-11.21
```

The package lands in `~/haikuports/packages/wine-11.21-16-x86_64.hpkg`.

That plain `haikuporter` build is right for a first build. **Do not rebuild a changed port
that way:** without `-c`, haikuporter does not re-apply a changed patchset, and the revision is
compiled into the binaries. `configure` records `prefix = /packages/wine-<version>-<revision>/.self`,
and Wine bakes that into `bindir`/`libdir`; the loader then resolves `ntdll.so` through it.
Re-running haikuporter after a `REVISION` bump re-runs `configure` (so the `Makefile` says the
new revision) but recompiles nothing, because no source changed, and the package ships
binaries still pointing at the **previous** revision's package directory. That package works on
any machine where the old revision is still installed, and fails everywhere else with:

```
wine: could not load ntdll.so: No such file or directory
runtime_loader: Cannot open file /packages/wine-11.8-8/.self/lib/wine/x86_64-unix/ntdll.so
```

So a changed port is always built clean, and left alone until it ends:

```sh
haikuporter -y -c wine-11.21 && haikuporter -y -j12 wine-11.21   # 19 min in the build VM
```

That is only needed for a package. Testing a change needs no package at all (below), so a
clean build comes at a milestone, not per change. Check the package before shipping it:
`tools/winework.sh checkpkg` extracts it and fails if a path of any other revision is compiled
in, as text or as UTF-16 (mscoree, mshtml and appwiz.cpl hold it in wide strings), or if none
holds the recipe's. On an installed system:

```sh
strings -a /boot/system/bin/wine | grep packages/wine   # must match the installed revision
```

Binaries whose hashes are *identical* to the previous revision's are not reassurance that the
payload is unchanged; they are the symptom.

**Stop the build VM cleanly.** A hard stop loses recently written file data on BFS (a fresh
hpkg came back zero-filled: `package list` reported "Invalid magic"), but not the older build
tree. After one, check the recent outputs. If only the package was lost, and the work tree
was built for the same `REVISION`, `haikuporter -y -j12 wine-11.21` without `-c` makes it again:
`flag.build` makes it skip the build. Otherwise build clean.

Build dependencies are declared in the recipe (`BUILD_REQUIRES`/`BUILD_PREREQUIRES`) and include
llvm21 + clang + lld for the PE cross-build; `haikuporter` will tell you what is missing.
When installing them by hand with `pkgman`, `devel:libSDL2_2.0` is not found by name on
RenkuOS: install `libsdl2_devel`. The recipe declares no Wayland or xkb dependencies: nothing
built here uses them. It declares EGL (`devel:libEGL`, from `libglvnd_devel`), which the
driver's OpenGL needs; configure fails without it. libglvnd and Mesa 26.3.1 are not in
HaikuPorts' or RenkuOS's repositories yet (see *Installing*).

### Iterating without rebuilding everything

`haikuporter` applies `.patchset` files **with git**, so `work-11.21/sources/wine-wine-11.21`
on the build machine is a git repo whose `HEAD^{tree}` is the patchset's tree, and every change
made in it since is visible to git. `tools/winework.sh` builds the loop on that. Set it up once:
copy `tools/local.conf.example` to `tools/local.conf` and fill in your dev tree (see
*Changing a patch*), the build machine's ssh host, and its haikuports path.

```sh
tools/winework.sh push dlls/winerenku.drv/window.c   # dev tree -> build machine
tools/winework.sh build dlls/winerenku.drv/all       # incremental make there (seconds)
tools/winework.sh howto                              # test without installing (below)
tools/winework.sh status    # edits that exist only on the build machine (exit 1 if any)
tools/winework.sh pull      # copy those into the dev tree
tools/winework.sh sync      # make the build machine's tree equal the dev tree's HEAD
tools/winework.sh verify    # check that it does
tools/winework.sh checkpkg  # check the built package of the recipe's REVISION
```

`push` and `build` touch only the files you name and the targets you ask for, and only while
no haikuporter build is running. Never change a work tree while haikuporter is building in it.

Nothing needs to be installed to test a change. Wine sets its internal `build_dir` when its
`ntdll.so` sits under `<tree>/dlls/ntdll`, and then omits the installed `/boot/system/lib/wine`
from the DLL search path entirely, so the build tree wins outright:

```sh
export WINELOADER=<work tree>/loader/wine
```

(`WINEDLLPATH` does *not* work for this: its entries are appended *after* the installed
directory, so an installed builtin always wins.)

> **`haikuporter -c` deletes `work-11.21/sources/` without warning.** An edit that exists only
> there is one command from being lost; that has happened twice here. `tools/winework.sh
> status` lists such edits and `pull` copies them into the dev tree. Every source change
> ultimately belongs in the patchset (see below).

### Installing

```sh
pkgman install ./wine-11.21-17-x86_64.hpkg
```

- **On RenkuOS, build it there.** A package built on RenkuOS requires the build machine's
  system package as a floor (RenkuOS build 66 gave `haiku>=r1~beta6_hrev60072_422-1`;
  RenkuOS's system package is still named `haiku`).
  `haikuporter` bakes the build machine's system revision in as a floor, so an older system
  refuses to install it; newer is fine, as this is a userland package, not a kernel add-on. A
  package built on another system with the same `wine-11.21-1` label does not install here,
  so do not mix builds in one repository or on one machine.
  REVISIONs 11 to 16 were built on hrev60072+959 and require at least that; REVISION 17 was
  built on hrev60072+1180 (nightly build 95). An older RenkuOS
  updates from the package repository in the
  [nightly release](https://github.com/RenkuOS/Source/releases/tag/nightly)
  (`renkuos-x86_64-repo.tar`): `pkgman install` its `haiku`, `haiku_loader`, `haiku_devel`
  and `haiku_datatranslators` packages (with any new package they require from the same
  tar), then reboot.
- **Mesa 26.3.1 first, from REVISION 17 on.** OpenGL needs libglvnd 1.7.0 and Mesa 26.3.1
  REVISION 3 or later (`mesa`, `mesa_eglvnd`), which are in no package repository yet: they
  are the recipes of step A of [docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md), not yet published,
  which are to move to [RenkuOS/RenkuOSPorts](https://github.com/RenkuOS/RenkuOSPorts).
  Install them before this package. Installing Mesa 26 replaces Mesa 22.0.5 and removes `mesa_swpipe`, and
  with it a Wine package before REVISION 17, which requires OSMesa.
- Runtime dependencies, all pulled from the system repositories automatically, except libglvnd
  and Mesa above. If the target machine is offline, bring them along too.

  | Declared since | Resolvable | Package |
  |---|---|---|
  | always | `lib:libfreetype` | `freetype` |
  | always | `lib:libvulkan` | `vulkan` |
  | 11.19 REVISION 4 | `lib:libgnutls` | `gnutls` |
  | 11.8 REVISION 10 | `lib:libusb_1.0` | `libusb` |
  | 11.21 REVISION 3 | `lib:libstdc++` | `gcc_syslibs` |
  | 11.21 REVISIONs 7–16 | `lib:libosmesa` | `mesa` (22.0.5) |
  | 11.21 REVISION 11 | `lib:libSDL2_2.0` | `libsdl2` |
  | 11.21 REVISION 11 | `lib:libgstreamer_1.0`, `lib:libgstbase_1.0` | `gstreamer` |
  | 11.21 REVISION 11 | `lib:libgstaudio_1.0`, `lib:libgstvideo_1.0`, `lib:libgsttag_1.0` | `gst_plugins_base` |
  | 11.21 REVISION 11 | `gst_plugins_good`, `gst_plugins_bad`, `gst_plugins_ugly`, `gst_plugins_libav` | the same |
  | 11.21 REVISION 11 | `lib:libglib_2.0`, `lib:libgobject_2.0` | `glib2` |
  | 11.21 REVISION 11 | `lib:libintl` | `gettext_libintl` |
  | 11.21 REVISION 11 | `ffmpeg6` | `ffmpeg6` |
  | 11.21 REVISION 11 | `lib:libkrb5`, `lib:libk5crypto`, `lib:libcom_err`, `lib:libgssapi_krb5` | `krb5` |
  | 11.21 REVISION 17 | `lib:libEGL`, `mesa_eglvnd` | `libglvnd`, `mesa_eglvnd` (Mesa 26.3.1 REVISION 3 or later) |

  `lib:libEGL` is what win32u dlopen()s for the driver's OpenGL, and libglvnd in turn loads
  Mesa's EGL driver (`mesa_eglvnd`), so haikuporter can see neither, as with gnutls; until
  REVISION 16 that was OSMesa (`lib:libosmesa`). REVISION 11 added what the media, controller and login modules use:
  `winegstreamer.so` links GStreamer and finds its demuxers and decoders in the plugin
  packages at run time; `winedmo.so` links FFmpeg 6's `libavcodec.so.60` (ffmpeg8 also
  provides `lib:libavcodec`, at version 62, so the package is named instead); `winebus.so`
  dlopen()s SDL2 for game controllers; `kerberos.so` links krb5. Still optional, so not
  required: `sane_backends` (scanners), `libgphoto2` (cameras), `libpcap` (packet capture) and
  an OpenCL loader. Without its library that one module does not load; install the package to
  use it. The 11.19 package (tag `v11.19-4`) also required the Wayland libraries (`wayland`,
  `wayland_server`, `libxkbcommon`). 11.21 does not build `winewayland.drv`, so it requires
  none of them.

  The last row was `lib:libusb` through REVISION 8, which resolves to `libusb_compat` — the
  libusb-0.1 API. `wineusb.so` links `libusb-1.0.so.0`, provided by the `libusb` package as
  `lib:libusb_1.0`. Nothing in the port links libusb-0.1 at all, so the old entry pulled in a
  library no module used while leaving the one `wineusb.so` needs undeclared.

**Lesson from 11.8 REVISION 8 and earlier, which declared none of the Wayland libraries: that made the package
un-GUI-able on a machine that did not already have them.** `winewayland.so` links
`libwayland-client`, `libwayland-egl`, `libxkbcommon` and `libxkbregistry` directly
(`objdump -p` shows them as `NEEDED`), and a recipe's `REQUIRES` is hand-written —
nothing scans the binaries for you. On a machine with those libraries already installed for
other reasons the package worked; on a clean one it installed happily and then had no display
driver. See *Graphics driver* below for the failure signature.

A recipe's `REQUIRES` must list everything the built modules link or dlopen; nothing checks it for you.

## Changing a patch

Do not edit the patchset by hand. Rebuild it from a git tree, which is how the current one was
produced:

```sh
# One-time: make the dev tree from this repo: the recipe's tarball (SHA256 checked), committed
# and tagged pristine-11.21 (tree db03e4c9..., the same as upstream's wine-11.21 tag), then the
# patchset applied as one commit per patch on branch renku-11.21
tools/devtree.sh ~/src/wine-renku-dev

# Then, for every change: edit, commit, regenerate, commit the patchset here
git format-patch --stdout pristine-11.21..HEAD \
  > /path/to/renku-wine-port/app-emulation/wine/patches/wine-11.21.patchset
```

Each commit is one patch, in order. Bump `REVISION` in the recipe whenever the patchset or
recipe changes — never reuse a published revision.

To verify a regenerated patchset reproduces the tree it came from:

```sh
git worktree add --detach /tmp/verify pristine-11.21
cd /tmp/verify && git am /path/to/patches/wine-11.21.patchset
git rev-parse HEAD^{tree}   # must equal the dev tree's HEAD^{tree}
```

## Moving to a new Wine release

```sh
tools/rebase.sh             # or: tools/rebase.sh <version>
```

With no version it takes the newest release tag of the repository the recipe downloads from,
and does nothing if the port is already on it. Otherwise it downloads that release's tarball,
commits it into the dev tree as a new root tagged `pristine-<version>` (the dev tree's checkout
and uncommitted work are not touched), and applies the current patchset with `git am -3` on a
new branch `renku-<version>`, in a worktree beside the dev tree. It prints the driver interface
versions (`WINE_GDI_DRIVER_VERSION` and the others) of both releases, and what changed between
them in the interfaces and in the reference drivers (win32u, winemac.drv, winewayland.drv,
explorer): `winerenku.drv` has to follow those changes.

When a patch does not apply, it stops and names the patch and the files. Resolve them in the
worktree, `git add`, `git am --continue`; a patch upstream made unnecessary is dropped with
`git am --skip` and the README says so. Then:

```sh
tools/rebase.sh --finish <version>
```

It regenerates the patchset, checks that it applies to `pristine-<version>` and reproduces the
branch's tree, renames the recipe to `wine-<version>.recipe` with the new `CHECKSUM_SHA256` and
`REVISION="1"`, and replaces the patchset. Nothing is committed: build it cleanly (a new tarball
needs `haikuporter -c`), test, update the patch table and revision history here, and commit.

## Where things live

| | Role |
|---|---|
| **this repo** | **Authoritative.** The recipe and patchsets, in git. If it is not committed here, it is not kept. |
| the dev tree (`WINE_DEV_TREE`) | Working tree for editing source and regenerating the patchset, made by `tools/devtree.sh`: the pristine tarball tagged `pristine-<version>`, and the patches as commits on branch `renku-<version>`. Regenerable; safe to delete and recreate. |
| the build machine's `<haikuports>/app-emulation/wine/` | Build machine only: a RenkuOS install (a VM is fine) of the release the package is built for. Copy the port in, build it clean, copy the `.hpkg` out. Has no git history of its own: anything edited only there is one `haikuporter -c` from gone (`tools/winework.sh status`). |

## Graphics driver

**The driver is `winerenku.drv` (patches 13 and 15–19), and it is unfinished.**
Patch 14 puts it first in explorer's default list (`renku,mac,x11,wayland`,
`programs/explorer/desktop.c:46`), so a prefix with no `Graphics` setting uses it. Windows
programs open in native RenkuOS windows, take keyboard and mouse input, and are moved, resized,
minimized, zoomed and closed with the RenkuOS decorator, and OpenGL and Direct3D render in
software through Mesa's EGL driver. What is still missing is listed under
patch 15 above; the stages are in [docs/NATIVE-DRIVER-PLAN.md](docs/NATIVE-DRIVER-PLAN.md).

Like every builtin DLL outside prefix creation, the driver loads only if the prefix's
`system32` has a placeholder file for it, which `wineboot` writes when it creates or updates a
prefix. A prefix created before the driver patch (11.21 REVISION 3) has none until it is updated. Wine updates a prefix
by itself on the first run after `wine.inf` changes (`programs/wineboot/wineboot.c:1697`), so
installing a new package should be enough. This hasn't been tried with an older prefix yet.
The exception is a prefix whose `.update-timestamp` reads `disable`: it is never updated, so
explorer cannot load the driver and the prefix behaves as described under *When no driver
loads at all*.

The `null` driver is part of win32u, not a module (`programs/explorer/desktop.c:1030`), so it is
still available (`Graphics` set to `null`). A window shown in another program's view through
patch 19's hosted mode needs `winerenku.drv`, so with `null` it stays blank. To go back to the
default driver in a prefix that was set to `null`:

```sh
wine reg delete 'HKCU\Software\Wine\Drivers' /v Graphics /f
```

The 11.19 package (tag `v11.19-4`) used `winewayland.drv` through RenkuOS's in-process
Wayland server. The README at that tag describes that arrangement and the dependencies it needs.

### When no driver loads at all

`explorer.exe` picks the driver by calling `LoadLibraryW()` on each name in its list (for example `winewayland.drv`) and writing the
result to `GraphicsDriver` under `HKLM\System\CurrentControlSet\Control\Video\{guid}\0000`
(`programs/explorer/desktop.c:1001,1040,1066`). If the load fails it writes `DriverError`
instead (`desktop.c:1069`), and `win32u` falls back to a null driver whose `nodrv_CreateWindow`
fails **every** window creation after logging one line (`dlls/win32u/driver.c:762-774`):

```
err:winediag:nodrv_CreateWindow Application tried to create a window, but no driver could be loaded.
err:winediag:nodrv_CreateWindow L"Make sure that your display server is running and that its variables are set."
```

What this looks like from the outside is *not* a crash:

- Wine runs and `wine --version` works.
- Programs start, but none of their windows appears; a plug-in loaded through a bridge loads,
  but its editor shows nothing.
- **The "The Wine configuration in ... is being updated, please wait..." dialog never appears on
  first run.** That text is `IDD_WAITDLG`, a dialog resource (`programs/wineboot/wineboot.rc:45`),
  so it is the first casualty. Its absence on a fresh prefix is the cleanest early signal that no
  display driver loaded.

  **The prefix is still created correctly** — the dialog is decorative.
  `update_wineprefix()` does its work in `rundll32` child processes and waits on the *process*
  handle, not the window; `show_wait_window()`'s return value is never checked, and
  `install_root_pnp_devices()` and `update_user_profile()` run afterwards regardless
  (`programs/wineboot/wineboot.c:1511-1516,1660-1690`). So there is no need to delete and
  recreate `~/.wine` once a display driver is available.

To confirm on a suspect machine:

```sh
wine reg query 'HKLM\System\CurrentControlSet\Control\Video' /s | grep -i driver
WINEDEBUG=+winediag wine notepad 2>&1 | head       # the ERR above, if any
```

## Audio

**The audio driver is `winemediakit.drv` (patches 20–26, 29–31).** WASAPI, winmm (`waveOut`,
`waveIn`), DirectSound and XAudio2 all go through mmdevapi, and mmdevapi picks it whenever
media_server runs. Each stream a program opens is a node named after the program, connected
to the system mixer, so it can be seen, and its volume set, in the Media preferences and in
Cortex. The render endpoint is the system mixer; the capture endpoint is the default audio
input set in the Media preferences.

- Shared mode: the mixer converts every stream to the sound card's format, so programs may
  play 8, 16, 24 or 32-bit PCM or 32-bit float at any rate; the mix format is the mixer's
  output rate and channel count, as float. The mixer's buffer adds to the latency.
- Exclusive mode, for the lowest latency (an audio program's "exclusive" device type): the
  stream bypasses the mixer and plays straight to the sound card the mixer plays to, beside
  it, so other programs keep playing. It must have the card's rate (set in the Media
  preferences) and at most its channel count, in any of those sample formats: the stream's
  channels are the card's first ones, the others play silence. Recording in exclusive mode
  takes the input's own rate, and its first channels (a mono stream is the first input).
- The shortest period is 2 ms, or the card's buffer if that is longer (the buffer size in
  the Media preferences sets it, for the card that has the setting).
- An exclusive stream's events keep the card's time, one a period, as a card's interrupts
  do; its ring holds two periods and one of the card's buffers. A program late by more than
  that glitches. In low-latency shared mode the system mixer's buffer absorbs more, so on a
  slow machine it may play with fewer glitches than exclusive mode, at a little more
  latency.
- Thread priorities (patches 27–29): Windows priorities map to RenkuOS's time-shared range,
  normal 10 and time-critical 20, as Wine does on Linux. A thread a program registers as an
  audio task through MMCSS (`AvSetMmThreadCharacteristics`, "Pro Audio", "Audio",
  "Playback" or "Capture"), as audio programs do for their audio thread, runs in the
  real-time band at 100–102, and so does the driver's own event thread: above every window,
  under the Media Kit's nodes. `docs/probes/prioprobe.c` shows what each case gets.
- Not supported yet: MIDI (winmm sees no MIDI devices; Midi Kit support is still to be
  written) and the aux volume devices.
- `wineoss.drv` is not built (REVISION 16 configures `--without-oss`): the Media Kit is the
  only audio path. When media_server is not running, programs find no audio device.

To choose a driver for a prefix, or none, set `Audio` under `HKCU\Software\Wine\Drivers`
(`mediakit`, or empty for none); winecfg's Audio tab shows the one in use. To see what the
driver does:

```sh
WINEDEBUG=+mediakit,+mmdevapi wine program.exe
```

`WINEDEBUG=warn+mediakit` alone reports, at most once a second, silence played because a
stream's ring ran short and input dropped because the client did not read it in time. The
period after dropped input carries `AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY`, which programs
count as an xrun.

As with the graphics driver, the driver DLL loads only once the prefix's `system32` has its
placeholder, which `wineboot` writes when it updates the prefix after a new package.

`docs/probes/audioprobe.c` checks the driver from a Windows program: endpoints, formats,
event timing, position, low-latency and exclusive streams, waveOut, DirectSound and
capture.

## Revision history

### wine-11.21

Patch numbers in each row are those of its revision. REVISION 8 dropped patch 1, so from it on
every patch is one lower than in the rows below it; REVISION 9 dropped patch 4, so from it on
the patches from 4 on are one lower again than in REVISION 8's row; REVISION 16 dropped patch
2, so from it on the patches from 2 on are one lower again than in REVISION 15's row.

| REVISION | Notes |
|---|---|
| 12 | Patches 24–26: lower latency for shared streams (player buffers of the mixer's length, a 2 ms minimum period, events from the node's callbacks), exclusive streams straight to the sound card, and mmdevapi letting `winemediakit.drv` take event-driven exclusive streams. An amplifier simulator's standalone program on REVISION 11 was playable at its smallest buffer but audibly late, at 48 kHz as at 192 kHz. The patchset applies to pristine 11.21 and gives tree `b165e256`, the dev tree's. Verified from the work tree in the RenkuOS build VM: audioprobe 50/50 three times (new: an `IAudioClient3` stream at the minimum period, exclusive formats, event-driven exclusive render and capture); SIGINT to a playing process ends it with no fault. **Built** clean on that VM (hrev60072+959), 2026-11-20; `checkpkg` OK (only `/packages/wine-11.21-12/`). **Installed** the same day on the bare-metal machine of REVISION 11 (RenkuOS nightly build 94, a USB audio interface with the mixer at 192 kHz and 192-frame buffers): audioprobe 50/50 three times; a 2 ms low-latency shared stream reports 15.95 ms of stream latency (the player 13.95 ms), an exclusive one 10.45 ms (the player 8.45 ms; through the mixer on REVISION 11, the player alone reported 20.7 ms at 192 kHz and 54.7 ms at 48 kHz). Not yet listened to. |
| 13 | Patches 27–30: an exclusive stream may have fewer channels than the device (an amplifier simulator's standalone program opened a mono exclusive input and failed with "Couldn't open the input device!"), Windows thread priorities applied on RenkuOS (all Wine threads ran at `B_NORMAL_PRIORITY`), a real-time priority for MMCSS audio tasks, and the driver's event thread in the real-time band. On REVISION 12 that program's 2 ms low-latency shared stream played with pops and crackles at 192 kHz, fewer at 48 kHz, and none at 48 kHz with 5 ms buffers. The patchset applies to pristine 11.21 and gives tree `66cd9823`, the dev tree's. Verified from the work tree in the RenkuOS build VM: audioprobe 60/60 three times (new: mono exclusive render and capture, more channels than the card refused); prioprobe: every case as expected. **Built** clean on that VM (hrev60072+959), 2026-11-20; `checkpkg` OK (only `/packages/wine-11.21-13/`). **Installed** the same day on a bare-metal RenkuOS build 91 (hrev60072+959, the VM's) with a USB audio interface at 48 kHz and 96-frame buffers: audioprobe 60/60 three times (exclusive at 2 ms: 18.70 ms of stream latency; low-latency shared: 25.20 ms); prioprobe: every case as in the VM. Listened to by the user in that program: the low-latency shared stream at 128 frames (2.7 ms) played without pops, and without distortion once the system mixer's master gain was lowered from +15 dB to 0 dB; exclusive streams crackled at 96 and 128 frames, popped at 192, and from 256 on played nothing (patch 31, REVISION 14). |
| 14 | Patch 31: exclusive streams whose period is not the sound card's buffer. Capture delivered nothing from a period of two card buffers and two frames on (the program played nothing), and a render event could leave the client less than a card buffer to write; gaps (silence played, input dropped) are now reported with `WINEDEBUG=warn+mediakit`. The patchset applies to pristine 11.21 and gives tree `d8624aaf`, the dev tree's. Verified from the work tree in the RenkuOS build VM: audioprobe 60/60 three times; `audioprobe --duplex` at 1, 1.5, 2 and 3 card buffers: input at every one. **Built** clean on that VM (hrev60072+959), 2026-11-20; `checkpkg` OK (only `/packages/wine-11.21-14/`). **Installed** the same day on the bare-metal build 91 with the USB interface at 48 kHz and 96-frame buffers: audioprobe 60/60 three times; exclusive duplex for 5 s at periods of 96, 128, 192, 256 and 384 frames: no output found dry, no period short of input, events at the period on average (at 128, gaps of one or two card buffers), one input overrun at start at 256 and 384 (28 and 92 frames). Listened to by the user in the amplifier simulator: exclusive mode now plays at every buffer size chosen, but still pops on that older laptop, and the low-latency shared stream plays better there. The driver's WARN lines from that session: almost all input dropped, in bursts of tens a second, and output short only a few times: patch 32 (REVISION 15). |
| 15 | Patch 32: exclusive render events keep the card's time, capture makes the client's periods as the input comes, and the period after lost input carries `AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY`. On REVISION 14 an amplifier simulator's exclusive stream lost input in bursts of tens a second (its own log, `warn+mediakit`), and `audioprobe --duplex` with 3–4 ms of work and a stall every 25 periods showed the cause on the USB interface: at 256 frames 0 to 41 periods short of input a run, at 384 28 every run, each followed by dropped input. The patchset applies to pristine 11.21 and gives tree `606a6b04`, the dev tree's. Verified before packaging: audioprobe 60/60 three times from the work tree in the RenkuOS build VM; on the bare-metal build 91, in a copy of REVISION 14's package with this driver, the same stall runs five times each: no period short of input at 256 and 384, 0 or 1 at 128 and 192. **Built** clean on that VM (hrev60072+959), 2026-11-21, at the second try (the first stopped when `lld` crashed linking `gphoto2.ds`: an invalid opcode in LLVM, not this port); `checkpkg` OK (only `/packages/wine-11.21-15/`). **Installed** the same day on the bare-metal build 91: audioprobe 60/60 three times; the stall runs at 128, 192, 256 and 384 frames three times each: no period short of input in any. About once in five runs, with this driver and the one before, output and input stop together for about 50 ms (a pause of the whole machine, its cause not found); the period after it is now flagged. Listened to by the user the same day in the amplifier simulator, exclusive mode at its buffer sizes: it worked well. Its `warn+mediakit` log: gaps only when a stream opened, and a few times output and input stopping together, no longer the bursts of lost input of REVISION 14. |
| 16 | Ken Mays' "Opensound support" (was patch 2) dropped, so every later patch is one lower, and the recipe configures `--without-oss` and no longer lists `opensound` in BUILD_REQUIRES: `wineoss.drv` is not built, and the Media Kit driver is the only audio path. The `opensound` package is not in RenkuOS's repositories, so wineoss never found a device. Patch 20 counts `winemediakit.drv` as a sound system in configure's check for one, which would otherwise warn that Windows programs are silent. The patchset applies to pristine 11.21 and gives tree `038e0166`, the dev tree's. **Built** clean on the RenkuOS build VM (hrev60072+959), 2026-11-21: no sound-system warning, no `wineoss` in the package; `checkpkg` OK (only `/packages/wine-11.21-16/`). **Installed** the same day on the bare-metal build 91: audioprobe 60/60 three times, both endpoints from `winemediakit.drv`; exclusive duplex at 256 frames with load and stalls, and low-latency shared duplex: no glitch. |
| 17 | Patch 18: OpenGL through EGL instead of OSMesa, which Mesa removed in 25.1. GL goes through win32u's own EGL code (pixel formats, contexts, pbuffers); the driver adds the default display, Mesa's native platform for RenkuOS, and window surfaces whose native window is a `BitmapHook` (`be_opengl.cpp`), to which every swap hands Mesa's frame as a `BBitmap`; presentation (a layer, or GDI when clipped) is unchanged. configure is no longer `--without-opengl`, and fails without libEGL; the recipe declares `devel:libEGL`, `lib:libEGL` and `mesa_eglvnd` instead of OSMesa, and needs libglvnd 1.7.0 and Mesa 26.3.1 REVISION 3 built for RenkuOS, whose EGL driver got four fixes for this ([docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md) §3.4). Testing found two faults, fixed before packaging: the first frame after a resize was drawn at the old size, and every Direct3D program stopped in the `BBitmap` constructor because wined3d's first context is on a window never shown, before the driver had started its BApplication. The patchset applies to pristine 11.21 and gives tree `b3f30a5e`, the dev tree's. Verified from the work tree on the RenkuOS build VM (nightly 95, hrev60072+1180), three runs each, checked on screen: a new prefix created in 27 s with no hang (Mesa 22's EGL setup used to hang explorer); glprobe 29/29 (GL 4.6 compatibility and core); d3dprobe 8/8 (D3D9, D3D11 feature level 11_0); hostprobe 20/20. **Built** clean on that VM, 2026-11-21: `SONAME_LIBEGL` in `config.h`, `checkpkg` OK (only `/packages/wine-11.21-17/`), requires `haiku>=r1~beta6_hrev60072_1180-1`, `lib:libegl>=1.1.0`, `mesa_eglvnd>=26.3.1` and no `lib:libosmesa`. **Installed** there: glprobe 29/29 and d3dprobe 8/8 once each. Not yet on bare metal or with a plug-in editor. |
| 11 | Patches 21–23: `winemediakit.drv`, a Media Kit audio driver (playback through `BSoundPlayer` and the system mixer, capture through `BMediaRecorder`), and mmdevapi trying it first. REQUIRES now lists SDL2, GStreamer with its good, bad, ugly and libav plugins, FFmpeg 6 and krb5 (see *Installing*), and winecfg has a Deskbar entry (Preferences, "Wine Configuration"), through a launcher script: a Deskbar launch passes the menu entry's own path as `argv[0]`, from which Wine picks the program. The patchset applies to pristine 11.21 and gives tree `546b789e`, the dev tree's. **Built** clean on the RenkuOS build VM (hrev60072+959), 2026-11-20; `checkpkg` OK. Verified there, from the work tree, with an emulated AC'97 card and no host audio: audioprobe 33/33 four times (endpoints from `winemediakit.drv`, events every period, position at the rate, padding drains, 8/16-bit and float streams at 22.05, 44.1 and 96 kHz, waveOut, DirectSound, capture); SIGINT to a playing process ends it with no fault on a Media Kit thread; with media_server stopped the driver reports Unavailable and mmdevapi falls back to wineoss. **Installed** 2026-11-20 on a bare-metal RenkuOS machine updated to the RenkuOS nightly build 94 (hrev60072+1108, stock kernel) over 11.21-10: pkgman resolved the new requires from HaikuPorts. A new prefix installs Wine Mono 11.3.0 in about a minute, with no hang; its 32-bit steps exit with "No LDT support in this Haiku kernel", so Mono's 32-bit half is missing, as expected on a stock kernel. audioprobe 33/33 three times, through a USB audio interface with the system mixer at 192 kHz (playback, conversions from 22.05, 44.1 and 96 kHz, waveOut, DirectSound, capture from the interface's input). Not yet listened to; the Deskbar entry not yet tried there. |
| 10 | Patch 20 (`winerenku.drv` hosted mode: a window shown in a view of another program, for plug-in editors in a host's window). The patchset applies to pristine 11.21 and gives tree `6b9b5125`, the dev tree's. Verified before packaging, from the work tree on the RenkuOS build VM: hostprobe 20/20 three times, checked on screen by screencheck; killing the host leaves the Wine program running and killing the Wine program leaves the host running; glprobe 29/29 and d3dprobe 8/8; through a Winelib plug-in bridge, the editors of two VST2 plug-ins (Fullbucket Blooo and FB-3300, GDI) reach the screen inside a native host's view, after moving its window and after reopening. **Built** 2026-11-12 on that VM, clean (`haikuporter -y -c` then `-y -j8`, about 20 minutes): the work tree's `HEAD^{tree}` is `6b9b5125`; `tools/winework.sh checkpkg` finds `/packages/wine-11.21-10/` 27 times and no other revision's path; the package contains `winerenku.drv` (i386 and x86_64 PE) and `x86_64-unix/winerenku.so`, and its requires are unchanged from REVISION 9. **Installed** 2026-11-12 on a bare-metal RenkuOS machine over 11.21-9: the prefix update after it hung in Wine Mono's 32-bit step and was ended with `wineserver -k`, after which the prefix runs (`cmd /c ver`). Plug-in editors not yet checked there. |
| 9 | Patch 11 (WoW64): any failure of the LDT call now exits with "No LDT support in this Haiku kernel", not only `B_BAD_HANDLER`, which the kernel never returns to the caller (`_user_generic_syscall()` answers `B_NAME_NOT_FOUND` when its only handler declines); before, 32-bit programs on RenkuOS spun on the `%fs` fault. X512's fault dump dropped from "11.8 patches", and with it the local "Do not block in the SIGSEGV handler" (was patch 4), so the patches from 4 on are one lower again: 19 patches. The patchset applies to pristine 11.21 and gives tree `63c6307a`, the dev tree's. **Built** 2026-11-11 on the RenkuOS build VM, clean: all 19 patches applied, configure found `libOSMesa.so.8`, `checkpkg` OK (only `/packages/wine-11.21-9/`). Verified from that tree on the VM's stock kernel: a 32-bit `cmd.exe` exits after 1 s with "No LDT support in this Haiku kernel (status 0x80000007)" (`B_NAME_NOT_FOUND`) and leaves no process behind; 64-bit `cmd` runs; glprobe 29/29 and d3dprobe 8/8, twice each. |
| 8 | Patch 20 (`winerenku.drv` OpenGL through OSMesa: frames in a view of their own in the BWindow when nothing clips the GL window, otherwise drawn into it with GDI), `devel:libosmesa` in BUILD_REQUIRES and `lib:libosmesa` in REQUIRES. X512's "Add Wayland input header" dropped and "11.8 patches" trimmed of its hunks for drivers this port does not build, so the patches are one lower from here on (patch 16 is now explorer's). Patch 16's commit message corrected (winewayland.drv is no fallback: it is not built), its code unchanged. The patchset applies to pristine 11.21 and gives tree `a4f42429`, the dev tree's. Verified before packaging, from the work tree on the RenkuOS build VM (the REVISION 7 build plus the driver changes, so not yet with the trimmed patch 1): the OpenGL gates 1–4 ([NATIVE-DRIVER-PLAN](docs/NATIVE-DRIVER-PLAN.md) §6): osprobe; glprobe 29/29 and d3dprobe 8/8, three runs each, checked on the screen by screencheck. Gate 5 (a Direct3D-drawn VST3 editor in a plug-in host) not run. Package built clean 2026-11-11 on the VM: configure found `libOSMesa.so.8` and makedep ran without the dropped header, `checkpkg` OK (only `/packages/wine-11.21-8/`, requires include `lib:libosmesa>=8.0.0`); glprobe 29/29 and d3dprobe 8/8 again, twice each, from the clean tree. **Installed** 2026-11-11 on a bare-metal RenkuOS machine (hrev60072+518, upgrading wine 11.19-4): winecfg on an existing prefix, and Amped - Roots (JUCE, 64-bit): its window, menus, drop-downs, dials, moving and resizing work. Found there: (1) the prefix update hung on its 32-bit steps (Wine Mono's `installinf-x86.exe`, `syswow64\rundll32.exe`): on a kernel without LDT support, patch 12's check never fires (the kernel answers `B_NAME_NOT_FOUND`, not `B_BAD_HANDLER`), the `%fs` load faults, and patch 1's SIGSEGV dump faults on the not yet set `Peb->Ldr`, a loop that pins a core. Fixed in REVISION 9. (2) No Wine audio driver loads without OSS devices (`opensound` was not installed), so standalone programs get no sound, and some (ToneLib BigPuff) exit on mmdevapi's `assert(!status)`. Plug-ins in a DAW do not use Wine audio. |
| 7 | Built 2026-11-11, never released or committed: patch 21 (OpenGL through OSMesa) presenting only with GDI, which could reach the screen up to 50 ms late. REVISION 8 replaced it. |
| 6 | Patch 20 (`winerenku.drv` text clipboard, both ways). The patchset applies to pristine 11.21 and gives tree `99051cfc`, the dev tree's. Verified before packaging, from the work tree on the RenkuOS build VM, by hand: text copied in StyledEdit pastes into notepad and text copied in notepad pastes into StyledEdit, from the menus and with Alt+C / Ctrl+C / Ctrl+V (Alt+V was taken by QEMU's own window). **Built** 2026-11-11 on that VM, clean (`haikuporter -y -c` then `-y -j12`): all 20 patches applied from the committed patchset; the work tree's `HEAD^{tree}` is `99051cfc`; `tools/winework.sh checkpkg` finds `/packages/wine-11.21-6/` 27 times, as text and as UTF-16, and no other revision's path; the package contains `winerenku.drv` (i386 and x86_64 PE) and `x86_64-unix/winerenku.so`, and its requires are unchanged (the recipe changed only REVISION). **Not installed or run as a package yet.** |
| 5 | Patch 19 (`winerenku.drv` keyboard layout from the RenkuOS keymap). The patchset applies to pristine 11.21 and gives tree `2aa3600d`, the dev tree's. Verified before packaging, from the work tree on the RenkuOS build VM: kbdprobe matches the US, US-International, German and French keymaps; typing in notepad on US-International works, AltGr characters included. **Built** 2026-11-11 on that VM with `haikuporter -c` then `-y -j12` (the first build of this revision was lost: the VM was stopped uncleanly and the fresh hpkg came back zero-filled, so it was rebuilt): all 19 patches applied from the committed patchset; the work tree's `HEAD^{tree}` is `2aa3600d`; the extracted package holds `/packages/wine-11.21-5/` in 7 files and no other revision's path; it contains `winerenku.drv` (i386 and x86_64 PE) and `x86_64-unix/winerenku.so`, and its requires are unchanged from REVISION 4. Clean compile 10 min, package creation 9 min. **Not installed or run as a package yet.** |
| 4 | Patch 18 (`winerenku.drv` input, activation and the decorator). The patchset applies to pristine 11.21 and gives tree `21a34855`, the dev tree's. Verified before packaging, from the work tree on the RenkuOS build VM, by hand: notepad and Amped - Roots (JUCE 6.1.5) take typing, mouse, menus and dialogs, and are moved, resized, zoomed, minimized and closed with the decorator. **Built** 2026-11-11 on that VM with `haikuporter -c` then `-y -j12`: all 18 patches applied from the committed patchset; the work tree's `HEAD^{tree}` is `21a34855`; `bin/wine` and `ntdll.so` carry `/packages/wine-11.21-4`; the package contains `winerenku.drv` (i386 and x86_64 PE) and `x86_64-unix/winerenku.so`, and its requires are unchanged from REVISION 3. **Not installed or run as a package yet.** |
| 3 | Patches 16 (`winerenku.drv`, first stage: native windows that draw, no input) and 17 (explorer tries `renku` first), and `lib:libstdc++` in REQUIRES, because the driver is C++. The patchset applies to pristine 11.21 and gives tree `b811720b`, the dev tree's. Verified before packaging, from the work tree on the RenkuOS build VM (hrev60072+518): notepad opens in one native window with its title, menu bar, edit area and caret drawn correctly, and the sigprobe test passes 15/15. **Built** 2026-11-11 on that VM with `haikuporter -c` then `-y -j12`: all 17 patches applied from the committed patchset; the work tree's `HEAD^{tree}` is `b811720b`; the Makefile has `RENKU_LIBS = -lbe -lstdc++` and `config.h` leaves `SONAME_LIBEGL` undefined; `bin/wine` and `ntdll.so` carry `/packages/wine-11.21-3`; the package contains `winerenku.drv` (i386 and x86_64 PE) and `x86_64-unix/winerenku.so`, and requires `haiku>=r1~beta6_hrev60072_518-1`, `lib:libfreetype`, `lib:libgnutls`, `lib:libstdc++`, `lib:libusb_1.0`, `lib:libvulkan`. **Not installed or run as a package yet.** |
| 2 | `--without-opengl`: with `SONAME_LIBEGL` defined, explorer hung for good in win32u's EGL setup, so no prefix could be created. **Built** 2026-11-10 on the RenkuOS build VM. It was used only from the work tree, for the sigprobe test and the driver work, and was never installed. Its recipe change was committed together with REVISION 3. |
| 1 | Rebase onto Wine 11.21 (tarball SHA256 `046cb051…cfb8029`, tree `db03e4c9`, the same as upstream's `wine-11.21` tag) as the base for the native driver. Fifteen patches: the 11.19 set minus the winewayland OSMesa backend and "Disable Bluetooth on Beta 5". configure runs `--without-wayland --without-x`, and the Wayland, xkb, EGL and OSMesa dependencies are gone from the recipe. Two `configure.ac` conflicts resolved (patches 2 and 3; notes in the commit bodies). The patchset applies to pristine 11.21 and gives tree `ff313c87`, the dev tree's. A first build attempt without HaikuPorts' Wayland input header failed in configure (makedep, see patch 1), so it is kept. Driver interface versions unchanged from 11.19 (gdi 110, opengl 41, vulkan 48). **Built** 2026-11-10 on the RenkuOS build VM (hrev60072+518) with `haikuporter -c` then `-y -j12`, 19 minutes: the work tree's `HEAD^{tree}` is `ff313c87`; `config.h` has `HAVE_SYS_XATTR_H 1`, the Makefile `XATTR_LIBS = -lgnu`, empty `WAYLAND_CLIENT_LIBS`/`XKBCOMMON_LIBS`; the package contains `wineoss.so` and no `winewayland.so`; `ntdll.so` and the `bin/wine` launcher carry `/packages/wine-11.21-1`; it requires `haiku>=r1~beta6_hrev60072_518-1`, `lib:libfreetype`, `lib:libgnutls`, `lib:libusb_1.0`, `lib:libvulkan`. configure still found `libEGL` in the build chroot (`SONAME_LIBEGL` is defined) although `devel:libEGL` is no longer declared, so win32u will try to `dlopen` it and carry on without it if it is missing. **Not installed or run anywhere.** |

### wine-11.19

| REVISION | Notes |
|---|---|
| 4 | Patch 17 (hardware breakpoints, for PACE/iLok copy protection), and `lib:libgnutls` in REQUIRES: Wine dlopens it, so haikuporter could not see the dependency, and without it TLS (and iLok sign-in) failed. Patch 17 was verified from the work tree on hrev60247: the Windows breakpoint tests pass, and the Fortin NTS and Archetype Gojira X VST3s load licensed in a DAW. The patchset applies to pristine 11.19 and gives tree `26fbb2d8`. **Built** 2026-10-16 with `haikuporter -c` on stock hrev60256-1: all 17 patches applied from the committed patchset; the package requires `haiku>=r1~beta6_hrev60256-1` and `lib:libgnutls`. **Verified installed** (VM, on a custom hrev60256-2 system package): a 32-bit `syswow64\cmd.exe` reports `x86`, Wine Mono installs, and the hardware breakpoint test passes. **Not yet run on bare metal.** **Built for RenkuOS** 2026-10-30 in a RenkuOS build 66 VM (`haikuporter -y -j12`, ~30 min, recipe and patchset unchanged): the package requires `haiku>=r1~beta6_hrev60072_422-1`. Installed on a bare-metal RenkuOS machine; `wine --version` reports `wine-11.19`. On first run the Wine Mono download stalled. No plug-in has been loaded yet. |
| 3 | Patches 13–16: thread-directed signals, no `-ldl` in winegcc, WoW64 (32-bit code) on a kernel with LDT support, xattrs through libgnu. Built on hrev60247, so it requires `haiku>=r1~beta6_hrev60247-1`. Verified with the work tree before packaging (VM, custom hrev60247 kernel): a 32-bit `syswow64\cmd.exe` runs and reports `x86`; Wine Mono 11.3.0 installs; iLok's PACE License Support bundle installs (exit `0x0`) and iLok License Manager starts. **Built** 2026-10-15 with `haikuporter -c`: the work tree's `HEAD^{tree}` equals the verified patchset's (`3035eeed`); `config.h` has `HAVE_SYS_XATTR_H 1` and the Makefile `XATTR_LIBS = -lgnu`; `ntdll.so` and `wineserver` link `libgnu.so`; `bin/wine` carries `/packages/wine-11.19-3`; the package requires `haiku>=r1~beta6_hrev60247-1`. **Not yet run as an installed package or on bare metal.** |
| 2 | Patch 12 (wineserver `free_async_queue()` double release). Built on hrev60236. |
| 1 | Rebase onto Wine 11.19 (tarball SHA256 `73eb0b02…c4087f`). Eleven patches: the 11.8 set minus `get_current_thread_data` (upstreamed in 11.11) and the debug stack scan, plus two installer fixes for iLok/PACE (sechost failure actions, Windows 10 manifests for msiexec/rundll32). Patch 2 needed two conflict resolutions; the OSMesa backend (patch 8) was ported to the version-41 GL driver interface and compile-checked only. Dependency declarations unchanged from 11.8-10. **Built** on hrev60236 (2026-10-14), after one more patch 2 fix: 11.19 adds a static `spawn_thread()` to `dlls/ntdll/unix/thread.c` that clashes with the system's `OS.h`, so it is renamed around that include like `cpu_info` and `exit_thread`. Confirmed in the build: `HAVE_OSMESA 1` in the work tree's `config.h`; the package requires `haiku>=r1~beta6_hrev60236-1` and `lib:libosmesa`; `bin/wine` carries `/packages/wine-11.19-1/.self`. In 11.19, `bin/wine` is a small launcher (`tools/wine`), and the loader that patch 7 changes is `lib/wine/x86_64-unix/Wine`, which imports `find_path`. **Not yet run on a test machine.** |

### wine-11.8

Revisions 3–10 of Wine 11.8 (July 2026) came before the rebase onto 11.19. Their notes are in
this file's git history. The lessons that still apply are under *Building* (a `REVISION` bump
needs a clean build) and *Installing* (the Wayland libraries must be declared).

## Attic

- `winerenku-cursor-shapes.diff`: `winerenku.drv` drawing Windows cursor shapes (I-beam,
  resize arrows) instead of keeping RenkuOS's pointer. Left out on purpose, so the pointer stays
  RenkuOS's; kept in case a program turns out to need its own cursors.

Removed, and still in this repo's history: X512's original Wine 7.1 port (`wine-7.1.recipe` and
`.patchset`) and upstream's optional `wine-11.8-home.patchset`, both also in
[haikuports](https://github.com/haikuports/haikuports) under `app-emulation/wine/`; and
`winehaiku.drv-11.8-abandoned.patch`, an in-tree native driver for 11.8 that did not work
(commit `ce1d1a3`). `winerenku.drv` is a fresh design and does not build on it.

## Licensing and credit

Wine is **LGPL v2.1**; these patches are derived work under the same licence. The first patch
(1 on 11.21) is upstream work from the HaikuPorts project (X512's original port), with its
authorship preserved in its `From:` line. Where this port trims or drops one of them,
because it serves only something this port does not build, the patch keeps its author and its
commit body says what was removed; the README's *Dropped* sections list it. X512's "Add Wayland
input header" was used through 11.21 REVISION 7, and Ken Mays' "Opensound support" through
REVISION 15. The recipe is derived from the haikuports `app-emulation/wine` recipe.
