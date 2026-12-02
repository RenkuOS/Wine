# TODO: making Wine better on RenkuOS

What could be done to improve the port, grouped by area, most useful first within each group.
Each item says why it matters, and where the work goes when that is known. Items marked
**check** describe a gap that hasn't been confirmed yet. Look before starting on one of those.

State as of 2026-11-30: Wine 11.23, REVISION 1, 64-bit Windows programs, and 32-bit ones on
RenkuOS hrev60072+1418 (nightly build 105) or later. Facts about
the build come from that build's `config.h`, its `config.log`, and the libraries its unix
modules link (`objdump -p`).

Big pieces of work are planned in [docs/NATIVE-DRIVER-PLAN.md](docs/NATIVE-DRIVER-PLAN.md).
How to change a patch is in [AGENTS.md](AGENTS.md) and the [README](README.md).

## 1. Quick wins: packaging

- [x] **Declare the libraries Wine's modules need at run time.** Done in REVISION 11: SDL2,
  GStreamer with the good, bad, ugly and libav plugin packages, FFmpeg 6 and krb5 are
  required (the README's *Installing* table lists them). Still optional: SANE (`sane.so`),
  libgphoto2 (`gphoto2.so`), libpcap (`wpcap.so`) and OpenCL (`opencl.so`); a sub-package per
  feature could require them, if anyone needs that.
- [ ] **Wine Mono and Wine Gecko as packages**, installed in the shared location Wine looks
  in. Prefixes then set up offline, with no download prompt.
- [x] **A Deskbar entry for winecfg.** Done in REVISION 11. The old link failed because a Deskbar
  launch passes the menu entry's own path as `argv[0]` and Wine picks the program from that
  name; the entry now links to a small script that runs `winecfg` by name (see the recipe).
- [ ] **A `wine_devel` sub-package** (winegcc, winebuild, headers), for people building
  Winelib programs.

## 2. Kernel: 32-bit programs and debugging (RenkuOS/Source)

These changes go to [RenkuOS/Source](https://github.com/RenkuOS/Source) as their own pull
requests, never into this repo. The Wine side is here (patches 10 and 12).

- [x] **WoW64: 32-bit Windows programs.** Per-team LDT entries, FS/DS/ES kept per thread, and
  FS saved across signals: RenkuOS/Source #627 and #628, merged 2026-11-26 and 2026-11-27.
  Before, every 32-bit program exited with "No LDT support".
- [x] **Hardware breakpoints** (`THREAD_SET_DEBUG_REGISTERS`, and DR6 in the signal frame):
  RenkuOS/Source #629, merged 2026-11-28. Copy protection and debuggers use them.
- [x] **`int3` and single-step reported as SIGTRAP**, which Wine turns into breakpoint and
  single-step exceptions: RenkuOS/Source #631, merged 2026-11-28.

  All four are in RenkuOS since hrev60072+1418 (nightly build 105).
- [ ] **check:** faults in threads Wine didn't create (Be API looper threads), and shared file
  mappings. Another Haiku-family port needed kernel fixes for both.
- [ ] **A toolchain identity of RenkuOS's own:** its own target triple and a predefined
  RenkuOS macro. Today the compiler identifies RenkuOS as Haiku (`__HAIKU__`, and meson's
  `host_machine.system()` is `haiku`), so Mesa and every port build RenkuOS as Haiku. This
  is a RenkuOS-wide decision: every port's `__HAIKU__` and configure checks would need to
  accept the new name, this one included. It unblocks Mesa's `renku` platform
  ([docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md) §4).

## 3. The graphics driver (`winerenku.drv`)

Open items from the patch table ([PATCHES.md](PATCHES.md)) and [docs/NATIVE-DRIVER-PLAN.md](docs/NATIVE-DRIVER-PLAN.md):

- [ ] Dead (accent) keys. win32u's layout tables have none, so an accent types at once.
- [ ] Input methods (IME), for Chinese, Japanese and Korean input, through RenkuOS's input
  method protocol.
- [ ] Clipboard images and other formats. Only text is carried today.
- [ ] Display mode changes and multiple monitors. Today the screen is only reported from
  `BScreen`; no mode switching. Games that set a resolution need this.
- [ ] **check:** raw mouse input (`WM_INPUT` with relative motion) and `ClipCursor`. Games
  with mouse look need both. Find out what the driver gives today.
- [ ] A work area that leaves out the Deskbar.
- [ ] Showing a window without activating it, and Deskbar "Quit".
- [ ] Window icons in the Deskbar and window tab, as far as RenkuOS supports them.
- [ ] Systray icons, as a Deskbar replicant.
- [ ] HiDPI scaling.
- [ ] Program cursor shapes. Left out on purpose so far; a version is in `attic/`.
- [ ] Layered (translucent) and shaped windows, as far as app_server can draw them.
- [ ] Direct3D in a window shown in another program's view (patch 19's hosted mode).

## 4. 3D graphics

Planned in [docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md), written against Mesa 26.3.1, Vulkan
1.4.369, DXVK v3.1.1 and vkd3d-proton v3.1.

- [ ] **Current Mesa and Vulkan on RenkuOS.** RenkuOS has Mesa 22.0.5 and no Vulkan driver
  installed. Mesa 26.3.1, libglvnd 1.7.0 and Vulkan 1.4.369 are built for RenkuOS and
  probed (plan §2.1, §5 A): lavapipe runs and meets DXVK's and vkd3d-proton's driver
  requirements, surfaceless EGL gives desktop GL 4.6, and native `BGLView` programs draw
  through the new libGL. Mesa's EGL driver needed four fixes for Wine (REVISION 3 of its
  recipe). This port's OpenGL moved from OSMesa to EGL in REVISION 17 (patch 18; plan §3.4,
  §5 D). Their recipes are in RenkuOS/RenkuOSPorts (#19 and #27, merged 2026-11-23 and
  2026-11-26). Still to do: x86_64 packages built from them in a RenkuOS repository (it builds
  arm64 packages only so far), so that this port installs anywhere.
- [x] **Vulkan presentation, so DXVK and vkd3d-proton can work.** Done in 11.22 REVISION 3 (patches
  33–35), with `VK_RENKU_surface` (number 735, registered with Khronos on 2026-11-25), a
  RenkuOS back end in Mesa's WSI and the platform in the Vulkan loader, in the RenkuOS
  graphics ports (loader 1.4.369 REVISION 3, Mesa 26.3.1 REVISION 5). Vulkan, wined3d's Vulkan
  renderer, Wine's d3d12, vkd3d-proton and DXVK present into windows (plan §2.3); DXVK needs
  3.2 or later (its fix 84383189). Still to do: packages of those graphics ports in RenkuOS's
  repositories (above), and Khronos publishing the extension's interface, after which patch
  33's `winevk.xml` addition goes.
- [ ] **Hardware OpenGL and Vulkan.** Needs GPU drivers for Mesa, which expects Linux's DRM
  interface, and Zink in Mesa's EGL driver for RenkuOS. Long-term RenkuOS work (plan §5 F).

## 5. Input: game controllers

- [ ] **Game controllers through SDL2.** On systems other than Linux and macOS, SDL2 is
  Wine's only controller backend (`dlls/winebus.sys/bus_sdl.c`). This build already finds it
  (`SONAME_LIBSDL2`), but the package doesn't require SDL2 (section 1), and nobody has tried a
  controller.
  - **check:** does SDL2's Haiku joystick backend give Wine a usable controller? Look at its
    buttons and axes, its controller mappings (XInput needs them), plugging in while running,
    and rumble.
  - If SDL's backend falls short, either improve it in SDL, or add a native `BJoystick`
    backend to winebus.

## 6. Audio and MIDI

- [x] **A Media Kit audio driver.** `winemediakit.drv`, patches 20–22 (REVISION 11): playback
  through `BSoundPlayer` and the system mixer, capture through `BMediaRecorder`, chosen by
  mmdevapi whenever media_server runs; patches 23–25 (REVISION 12): lower latency in shared
  mode, and exclusive mode straight to the sound card; patches 26–29 (REVISION 13): exclusive
  streams with fewer channels than the device, Windows thread priorities on RenkuOS, and a
  real-time priority for MMCSS audio tasks and the driver's event thread; patch 30 (REVISION
  14): exclusive streams whose period is not the device's buffer; patch 31 (REVISION 15):
  exclusive events in the card's time, capture as the input comes, and discontinuities
  flagged; REVISION 16: wineoss no longer built, the Media Kit is the only audio path. See the README's
  *Audio*. Still open:
  - the latency of a real round trip, measured (only the Media Kit's figures so far);
  - what a running stream does when the media services restart (not tried);
  - the period's events still pass through wineserver (`NtSetEvent`), which runs at normal
    priority;
  - listing hardware outputs and inputs as endpoints of their own, besides the mixer and the
    default input.
- [ ] **MIDI through the Midi Kit**, for winmm's MIDI in and out, then a General MIDI synth: [docs/MIDI-PLAN.md](docs/MIDI-PLAN.md).

## 7. Desktop and file system integration

- [ ] **File system change notifications.** configure found no inotify, so
  `ReadDirectoryChangesW` and `FindFirstChangeNotification` don't report changes. Programs
  that watch folders (file managers, editors, game launchers) don't see updates. RenkuOS has
  node monitoring (`watch_node`), which a backend in wineserver (`server/change.c`) could use.
- [ ] **Drives and devices (plug and play).** There is no udev, so mountmgr doesn't learn of
  volumes and USB devices as they come and go. A backend on `BVolumeRoster` and volume
  watching would give mounted volumes drive letters, as the macOS and D-Bus backends do in
  `dlls/mountmgr.sys`.
- [ ] **Printing.** There is no CUPS, so Windows programs can only print to a file. A spooler
  backend on RenkuOS's print_server would fix that.
- [ ] **Start menu entries and file associations.** `winemenubuilder` writes freedesktop
  files. Making it create Deskbar menu links and MIME types instead would let installed
  Windows programs appear in the Deskbar, and their documents open from Tracker.
- [ ] **Open `.exe` and `.msi` files from Tracker**, with Wine as their preferred application.
- [ ] **Webcams** (no v4l2): qcap on Media Kit video input. Low priority.
- [ ] **Smart cards** (no pcsclite). Low priority.

## 8. Speed and system behaviour

- [ ] **Faster synchronisation.** Linux has esync, fsync and ntsync; RenkuOS has none of
  them, so every wait goes through wineserver. A fast path, for example on kernel semaphores
  or an ntsync-like driver, would be a large project with large gains for games and
  multi-threaded programs.
- [ ] **Start processes with `posix_spawn()` instead of `fork()`.** Another Haiku-family port
  did this; it should make starting programs cheaper.
- [ ] **check:** CPU topology for `GetLogicalProcessorInformation`, from
  `get_cpu_topology_info()`.
- [ ] **check:** network interface information (`nsiproxy`, `iphlpapi`) on RenkuOS.
- [ ] **check:** debugging and reading another process's memory. Wine's server uses ptrace or
  `/proc`, which RenkuOS doesn't have; RenkuOS has its own debugger API.

## 9. Build, test and release

- [ ] **Build on RenkuOSPorts.** The recipe moves to
  [RenkuOS/RenkuOSPorts](https://github.com/RenkuOS/RenkuOSPorts) once its build bots run.
  Then this repo stays the source of the patches, and RenkuOSPorts builds the package.
- [ ] **Run Wine's own tests.** The recipe builds with `--disable-tests`. Building them and
  running `winetest` (or a chosen subset) on RenkuOS would catch regressions in every
  revision, ideally on the build bots.
- [ ] **A list of programs checked on each release**, with results: notepad, winecfg, an
  installer, a GL program, a Direct3D program, a game.
- [ ] **Follow Wine's releases** with `tools/rebase.sh`, including Wine 12.0, the next stable
  release, expected in January 2027.

## 10. Upstream

- [ ] **Offer the fixes that aren't RenkuOS-specific to Wine** (WineHQ's GitLab), so this
  port carries fewer patches. Candidates: patch 4 (dxgi `WaitForVBlank`), 5 (sechost failure
  actions), 6 (msiexec and rundll32 manifests) and 7 (`free_async_queue()` double release).
  Read WineHQ's contribution rules first, including any on AI-assisted work.
