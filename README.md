# Wine for RenkuOS

> This repository is the source of the `wine` package for RenkuOS. Built packages are on its
> [Releases](https://github.com/RenkuOS/Wine/releases) page.

Patches for **Wine 12.0-rc2** on RenkuOS, built as a port with `haikuporter`. They give Windows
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
  wine-12.0~rc2.recipe         REVISION=6 (not built yet)
  patches/
    wine-12.0~rc2.patchset     the 45 patches in PATCHES.md (this is the deliverable)
  additional-files/
    wine.rdef.in               Deskbar icon/version resource template
    windows-font-names.py      gives the Liberation fonts the Windows names (see Fonts)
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
  VULKAN-PLAN.md               current Mesa and Vulkan on RenkuOS, and Vulkan for Wine
  probes/                      standalone programs establishing the plan's facts
attic/                         kept for reference, not built
  winerenku-cursor-shapes.diff Windows cursor shapes for winerenku.drv, not applied
.claude/                       Claude Code hooks that run tools/status.sh and tools/check.sh
PATCHES.md                     every patch, why it exists, and what each rebase dropped
AGENTS.md                      the rules and workflow, for people and coding agents
TODO.md                        what could make Wine better on RenkuOS
```

## The patchset

Forty-five patches against pristine Wine 12.0-rc2: 1 from the upstream port, 2–45 local. Every
patch, why it exists, and what was dropped in each rebase is in [PATCHES.md](PATCHES.md).

## Building

On the target RenkuOS machine, with a [haikuports](https://github.com/haikuports/haikuports)
checkout and `haikuporter` configured:

```sh
# 1. Overlay this port onto your haikuports checkout
cp -a app-emulation/wine/. ~/haikuports/app-emulation/wine/

# 2. Build (about 30 minutes with -j12 in the RenkuOS build VM; builds i386 and x86_64)
cd ~/haikuports
haikuporter -y -j8 wine-12.0~rc2
```

The package lands in `~/haikuports/packages/wine-12.0~rc2-4-x86_64.hpkg`.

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
haikuporter -y -c wine-12.0~rc2 && haikuporter -y -j12 wine-12.0~rc2   # 19 min in the build VM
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
was built for the same `REVISION`, `haikuporter -y -j12 wine-12.0~rc2` without `-c` makes it again:
`flag.build` makes it skip the build. Otherwise build clean.

Build dependencies are declared in the recipe (`BUILD_REQUIRES`/`BUILD_PREREQUIRES`) and include
llvm21 + clang + lld for the PE cross-build; `haikuporter` will tell you what is missing.
When installing them by hand with `pkgman`, `devel:libSDL2_2.0` is not found by name on
RenkuOS: install `libsdl2_devel`. The recipe declares no Wayland or xkb dependencies: nothing
built here uses them. It declares EGL (`devel:libEGL`, from `libglvnd_devel`), which the
driver's OpenGL needs; configure fails without it. libglvnd and Mesa 26.3.1 are not in
HaikuPorts' or RenkuOS's repositories yet (see *Installing*).

### Iterating without rebuilding everything

`haikuporter` applies `.patchset` files **with git**, so `work-12.0~rc2/sources/wine-wine-12.0-rc2`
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
<work tree>/loader/wine program.exe
```

(On 12.0-rc2, setting `WINELOADER` and running plain `wine` loads the installed Wine.)

(`WINEDLLPATH` does *not* work for this: its entries are appended *after* the installed
directory, so an installed builtin always wins.)

> **`haikuporter -c` deletes `work-12.0~rc2/sources/` without warning.** An edit that exists only
> there is one command from being lost; that has happened twice here. `tools/winework.sh
> status` lists such edits and `pull` copies them into the dev tree. Every source change
> ultimately belongs in the patchset (see below).

### Installing

```sh
pkgman install ./wine-12.0~rc2-4-x86_64.hpkg
```

- **On RenkuOS, build it there.** A package built on RenkuOS requires the build machine's
  system package as a floor (RenkuOS build 66 gave `haiku>=r1~beta6_hrev60072_422-1`;
  RenkuOS's system package is still named `haiku`).
  `haikuporter` bakes the build machine's system revision in as a floor, so an older system
  refuses to install it; newer is fine, as this is a userland package, not a kernel add-on. A
  package built on another system with the same `wine-12.0~rc2-4` label does not install here,
  so do not mix builds in one repository or on one machine.
  REVISIONs 11 to 16 were built on hrev60072+959 and require at least that; 11.21 REVISION 17
  and 11.22 REVISIONs 1 to 3 were built on hrev60072+1180 (nightly build 95), 11.23 REVISION 1
  on hrev60072+1418 (nightly build 105), whose kernel runs 32-bit Windows programs and sets
  hardware breakpoints (patches 10 and 12), 12.0~rc1 and 12.0~rc2 REVISIONs 1 to 4 on
  hrev60072+2416 (nightly build 116), and 12.0~rc2 REVISION 5 on hrev60072+3426 (nightly
  build 126), which they require. An older RenkuOS
  updates from the package repository in the
  [nightly release](https://github.com/RenkuOS/Source/releases/tag/nightly)
  (`renkuos-x86_64-repo.tar`): `pkgman install` its `haiku`, `haiku_loader`, `haiku_devel`
  and `haiku_datatranslators` packages (with any new package they require from the same
  tar), then reboot.
- **Mesa 26.3.1 first, from REVISION 17 on.** OpenGL needs libglvnd 1.7.0 and Mesa 26.3.1
  REVISION 3 or later (`mesa`, `mesa_eglvnd`), which are in no x86_64 package repository yet:
  their recipes (step A of [docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md), with Vulkan's in step
  C) are in [RenkuOS/RenkuOSPorts](https://github.com/RenkuOS/RenkuOSPorts), which builds no
  x86_64 packages yet, so build them with `haikuporter` from there.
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
# and tagged pristine-12.0-rc2 (tree 6c3d7049..., the same as upstream's wine-12.0-rc2 tag), then
# the patchset applied as one commit per patch on branch renku-12.0-rc2
tools/devtree.sh ~/src/wine-renku-dev

# Then, for every change: edit, commit, regenerate, commit the patchset here
git format-patch --stdout pristine-12.0-rc2..HEAD \
  > /path/to/renku-wine-port/app-emulation/wine/patches/wine-12.0~rc2.patchset
```

Each commit is one patch, in order. Bump `REVISION` in the recipe whenever the patchset or
recipe changes — never reuse a published revision.

To verify a regenerated patchset reproduces the tree it came from:

```sh
git worktree add --detach /tmp/verify pristine-12.0-rc2
cd /tmp/verify && git am /path/to/patches/wine-12.0~rc2.patchset
git rev-parse HEAD^{tree}   # must equal the dev tree's HEAD^{tree}
```

## Moving to a new Wine release

```sh
tools/rebase.sh             # or: tools/rebase.sh <version>
```

With no version it takes the newest release tag of the repository the recipe downloads from,
and does nothing if the port is already on it. A release candidate is taken only when named
(`tools/rebase.sh 12.0-rc1`): the recipe and patchset are then spelled the Haiku way,
`wine-12.0~rc1.recipe` (which sorts before `12.0`), with `${portVersion/\~/-}` for the
tarball's name and directory, while the dev tree's tag, branch and worktree keep upstream's
spelling, `pristine-12.0-rc1` (git refuses `~` in a ref name). Otherwise it downloads that release's tarball,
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
needs `haikuporter -c`), test, update the patch table in [PATCHES.md](PATCHES.md) and the revision history here, and commit.

## Where things live

| | Role |
|---|---|
| **this repo** | **Authoritative.** The recipe and patchsets, in git. If it is not committed here, it is not kept. |
| the dev tree (`WINE_DEV_TREE`) | Working tree for editing source and regenerating the patchset, made by `tools/devtree.sh`: the pristine tarball tagged `pristine-<version>`, and the patches as commits on branch `renku-<version>`. Regenerable; safe to delete and recreate. |
| the build machine's `<haikuports>/app-emulation/wine/` | Build machine only: a RenkuOS install (a VM is fine) of the release the package is built for. Copy the port in, build it clean, copy the `.hpkg` out. Has no git history of its own: anything edited only there is one `haikuporter -c` from gone (`tools/winework.sh status`). |

## Graphics driver

**The driver is `winerenku.drv` (patches 13, 15–19, 34 and 35), and it is unfinished.**
Patch 14 puts it first in explorer's default list (`renku,mac,x11,wayland`,
`programs/explorer/desktop.c:46`), so a prefix with no `Graphics` setting uses it. Windows
programs open in native RenkuOS windows, take keyboard and mouse input, and are moved, resized,
minimized, zoomed and closed with the RenkuOS decorator, and OpenGL and Direct3D render in
software through Mesa's EGL driver. Vulkan programs present into their windows through
`VK_RENKU_surface` (patch 34), which needs the Vulkan loader 1.4.369 REVISION 3 and Mesa
26.3.1 REVISION 5 of the RenkuOS graphics ports (the loader's REVISION 2 has the extension
under its provisional number and refuses Wine's surfaces); so do wined3d's Vulkan renderer
(`renderer=vulkan`), Wine's d3d12, and vkd3d-proton and DXVK installed in a prefix. DXVK
up to 3.1.1 shows a back buffer that was only cleared before `Present` as never cleared, on
any system: that is fixed in DXVK 3.2 (its commit 84383189), so use DXVK 3.2 or later
([docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md) §2.3 has what works and what
does not). What is still missing is listed under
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

**The audio driver is `winemediakit.drv` (patches 20–26, 29–31, 45).** WASAPI, winmm (`waveOut`,
`waveIn`), DirectSound and XAudio2 all go through mmdevapi, and mmdevapi picks it whenever
media_server runs. Each stream a program opens is a node named after the program, connected
to the system mixer, so it can be seen, and its volume set, in the Media preferences and in
Cortex. The render endpoint is the system mixer; the capture endpoint is the default audio
input set in the Media preferences.

- Shared mode: the mixer converts every stream to the sound card's format, so programs may
  play 8, 16, 24 or 32-bit PCM or 32-bit float at any rate; the mix format is the mixer's
  output rate and channel count, as float. The mixer's buffer adds to the latency. A stream
  is asked for 10 ms at a time unless it chooses another period.
- Exclusive mode, for the lowest latency (an audio program's "exclusive" device type): the
  stream bypasses the mixer and plays straight to the sound card the mixer plays to, beside
  it, so other programs keep playing. It must have the card's rate (set in the Media
  preferences) and at most its channel count, in any of those sample formats: the stream's
  channels are the card's first ones, the others play silence. Recording in exclusive mode
  takes the input's own rate, and its first channels (a mono stream is the first input).
- The shortest period of an exclusive stream is 2 ms, or the card's buffer if that is longer (the buffer size in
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

### wine-12.0~rc2

| REVISION | Notes |
|---|---|
| 7 | Patch 46 lets TCP connections of Windows programs grow their receive window (`docs/probes/netspeed.c`), and patch 47 keeps the other programs running while one makes a file much larger (`docs/probes/growprobe.c`: the slowest server request took 10181 ms before and 3 ms after, on the build VM, 2026-12-24, one run each); the figures are in [PATCHES.md](PATCHES.md). REVISION 6 was never released as a package; this one takes its place. The patchset applies to pristine 12.0-rc2 and gives tree `b74341ea`, the dev tree's. **Not built as a package yet**, and Steam has not been tested with patch 47. |
| 6 | Patch 45 gives shared render streams a 10 ms period instead of the sound card's buffer. `docs/probes/xaudioprobe.c` with one buffer of 1,024 frames at 44.1 kHz, one run each, in a copy of REVISION 5 with the changed files, 2026-12-23: 182 of about 260 buffers were not ready in time before and 0 after on the build VM, 171 of 303 and 0 of 344 on a machine with a Ryzen 5 5600X (both hrev60072+3426). `audioprobe` passes on the VM. The person playing Medieval Dynasty there heard clean sound. On that machine the copy also had a patch that woke threads through a semaphore of their own; it was taken out of this revision because Steam deadlocked once with it (*Left out of 12.0~rc2 REVISION 6* in [PATCHES.md](PATCHES.md)). The patchset applies to pristine 12.0-rc2 and gives tree `e6c23afd`, the dev tree's. **Not built as a package yet**, and not verified: patch 45 without the semaphore patch on hardware, in a 32-bit program, or with another game; `audioprobe` on hardware. |
| 5 | Patch 44 reports the processor's cores and caches. `GetLogicalProcessorInformation(Ex)` had no code for RenkuOS and failed, and `GetActiveProcessorCount()` returned 0, while `GetSystemInfo()` was right; programs size their thread pools from these calls, and Way of the Hunter 2 (Unreal Engine 5.7) logs the failure at every start. Two new probes: `docs/probes/cpuprobe.c`, which fails 7 of 7 checks with REVISION 4 and passes 7 of 7 from the build tree on the build VM (nightly 126, hrev60072+3426, 12 processors, one thread per core), 2026-12-22, and `docs/probes/waitprobe.c`, which checks that waits end only when they should and passes 10 of 10 with both. The patchset applies to pristine 12.0-rc2 and gives tree `10fec2c3`, the dev tree's. **Built** clean on the build VM, 2026-12-22, in 22 minutes: the work tree's tree is `10fec2c3`; `checkpkg` OK (only `/packages/wine-12.0~rc2-5/`, 28 times). Built on nightly 126, so it requires hrev60072+3426 or later. **Installed** on a machine with a Ryzen 5 5600X and an RX 9060 XT (hrev60072+3426), 2026-12-22: cpuprobe 7 of 7, but the 6 cores with two threads each show as 12 cores, because RenkuOS's kernel reports them so. Way of the Hunter 2 starts 9 background and 2 foreground workers instead of one of each, and in one run of about 6 minutes the person saw it drawn correctly, without the white objects of the run before, and without a crash; one run doesn't show that either is fixed. Not verified: two threads per core reported as one core, several packages or L3 caches, hybrid processors. |
| 4 | Patch 43 shows OpenGL frames drawn by another process. Chromium-based programs (Steam's sign-in window) draw in a GPU process, into a child window that the browser process owns; RenkuOS cannot put one team's view into another team's window, so every frame was dropped and the window stayed black, without a GPU (llvmpipe) as well as with one. The drawing process now hands each frame to the owner through a shared area (three slots, one queued message), and the owner shows it. **This is an interim**: upstream's external swapchains (`d3dkmt_swapchain_create_remote()`) do the same with dma-bufs, and the patch is to be removed once every RenkuOS system shares buffers between teams as dma-bufs and they work there ([docs/REMOTE-SURFACE-PLAN.md](docs/REMOTE-SURFACE-PLAN.md)). Vulkan is not forwarded yet, so with DXVK in a prefix such a window is black again. Fonts: DirectWrite, which Chromium uses, does not apply Wine's font substitutes, so Arial, Times New Roman, Courier New, Segoe UI and `sans-serif` measured 0×0 in Steam's sign-in page (on the build VM and on an RX 9060 XT), its text fields were 0 px high and took no typing. The recipe now ships Liberation 2.1.5 renamed to Arial, Times New Roman and Courier New, four styles each, in Wine's fonts directory, which every prefix loads, as Proton does (`windows-font-names.py`, *Fonts* below); it needs `fonttools_python3.14` to build. From the build tree on the RenkuOS build VM (nightly 116, hrev60072+2416, llvmpipe), 2026-12-21, three runs each: remoteglprobe 16/16 on OpenGL and 12/12 through Direct3D 11 (wined3d), vkwin32probe 50/50, glprobe 29/29, d3dprobe 8/8. The patchset applies to pristine 12.0-rc2 and gives tree `79689b6f`, the dev tree's. **Built** clean on the build VM, 2026-12-21: the work tree's tree is `79689b6f`; the package has the 12 fonts in `data/wine/fonts` and Liberation's licence in `documentation/packages/wine/liberation-fonts`; `checkpkg` OK (only `/packages/wine-12.0~rc2-4/`, 28 times). **The package is not yet installed or tested anywhere, and Steam's typing with these fonts is not yet tested**; not verified: Vulkan, a child of a third process, an owner that stops answering. Steam's GPU process still starts only with `-cef-disable-sandbox`. |
| 3 | Patch 42 gives raw input the mouse's motion and lets programs move, clip and hide the pointer. Programs that turn their camera from raw input got 0, 0 for every move, because the driver flagged its moves `SEND_HWMSG_RAWINPUT` without supplying the motion; Way of the Hunter 2's camera never moved, though its menus worked. The motion comes from the input server's `be:delta_x`/`be:delta_y`; `SetCursorPos`, `ClipCursor` and `SetCursor` are new, and `RENKU_LIBS` adds `-lgame` for `set_mouse_position()`. A copy of the installed REVISION 1 with this patch's `winerenku.so` was tested once with the game on an RX 9060 XT (hrev60072+2416): the person saw the camera turn, the pointer hidden while looking around, and the menus working. The patchset applies to pristine 12.0-rc2 and gives tree `66b14756`, the dev tree's. **Built** clean on the build VM (nightly 116, hrev60072+2416), 2026-12-20: the work tree's tree is `66b14756`; `winerenku.so` needs `libgame.so`; `checkpkg` OK (only `/packages/wine-12.0~rc2-3/`, 28 times). **The package itself is not yet installed or tested anywhere** (nor was REVISION 2's); not verified: `ClipCursor`'s pointer moves, motion at a screen edge, tablets, cursor shapes. |
| 2 | Patch 41 makes wineserver wait with kqueue. configure looked for `kqueue()` only in the C library and RenkuOS has it in libbsd, so the server's main loop called `poll()` on every descriptor it watches each time it woke: with a game running, 791 descriptors per call, for three to five ready ones, and wineserver used a whole core, 99% in the kernel. configure now finds kqueue in libbsd and only the server is compiled and linked with it; ntdll's kqueue code needs `EVFILT_USER`, which RenkuOS's kqueue lacks, so `config.h` doesn't define `HAVE_KQUEUE`. The first REVISION 2 build defined it there and stopped in `dlls/ntdll/unix/sync.c` (`EVFILT_USER` undeclared). A server built by hand from the same patch used 65 ms of CPU in 3 s with a game on an RX 9060 XT, against about 3000 ms before. The patchset applies to pristine 12.0-rc2 and gives tree `1c43ace1`, the dev tree's. **Built** clean on the build VM (nightly 116, hrev60072+2416), 2026-12-20: the work tree's tree is `1c43ace1`; `config.h` leaves `HAVE_KQUEUE` undefined; the server alone gets `-DHAVE_KQUEUE` and `-lbsd`, and `bin/wineserver` needs `libbsd.so` and imports `kqueue` and `kevent`; `checkpkg` OK (only `/packages/wine-12.0~rc2-2/`, 28 times). **The package is not yet installed or tested anywhere**; not verified: descriptor types other than pipes and sockets, and the `poll()` fallback after a refused change. |
| 1 | The 36 patches of 12.0~rc1 REVISION 1 moved to Wine 12.0-rc2 with `tools/rebase.sh`; all applied without conflicts. The GDI (111), OpenGL (41) and Vulkan (48) driver interfaces are unchanged; rc2 adds a `layered` flag to win32u's `client_surface`, which win32u fills in itself. Four new patches (37 to 40) fix the network information Wine reports on RenkuOS. Steam's sign-in window stayed black under 12.0~rc1 ("Unexpected Transport Error (0x3014)"): its client logged `GetAdaptersAddresses failed: 1`, `GetExtendedTcpTable()` failed with `ERROR_NOACCESS`, and it rejected every connection from its web helper ("WebUITransport: Connection rejected"); that the TCP table is what it checks is not verified (Steam is closed source). The causes were a null `ifa_addr` from `getifaddrs()` (patch 37), no route table (patch 38), every socket reported ESTABLISHED (patch 39), and the interface table patch 1 left mostly empty (patch 40). The new probe `docs/probes/netprobe.c` checks both calls: with the installed 12.0~rc1 both fail; from the 12.0-rc2 build tree on the RenkuOS build VM (nightly 116), 2026-12-17, it passed 10/10 (the network card with its type, MTU, hardware address, address and gateway, loopback, and the TCP table with a LISTEN listener and both ends of a loopback connection ESTABLISHED, owned by the probe). Pristine 12.0-rc2 is upstream's `wine-12.0-rc2` tree (`6c3d7049`); the patchset applies to it and gives tree `8c0e60ac`, the dev tree's. **Built** clean on the build VM, 2026-12-17: the work tree's tree is `8c0e60ac`, `checkpkg` OK (only `/packages/wine-12.0~rc2-1/`, 28 times). **Not yet installed or tested on hardware, and Steam not yet retested.** |

### wine-12.0~rc1

| REVISION | Notes |
|---|---|
| 1 | The 36 patches of 11.23 REVISION 1 moved to Wine 12.0-rc1 with `tools/rebase.sh`, which now takes a release candidate when named: the port is spelled the Haiku way, `12.0~rc1`, and the dev tree's refs upstream's, `12.0-rc1`. All 36 applied without conflicts. The GDI driver interface went from 110 to 111 for a new, optional `pCreateD3DKMTResource` hook, which `winerenku.drv` leaves to the null driver (its -1 keeps win32u's own texture export for OpenGL swapchains); OpenGL 41 and Vulkan 48 are unchanged. 12.0-rc1 pins `vk.xml` 1.4.370, which has Khronos' disabled `VK_RENKU_surface` entry: `make_vulkan` run on it reproduces patch 33's files, and without the `winevk.xml` addition upstream's, so only patch 33's message changed. The recipe takes the Deskbar version numbers from before the `~` (with `0~rc1` as its minor number, `rc` refused `wine.rdef`). Pristine 12.0-rc1 is upstream's `wine-12.0-rc1` tree (`1be5954f`). The patchset applies to it and gives tree `3ba689f5`, the dev tree's. **Built** clean on the RenkuOS build VM (nightly 116, hrev60072+2416), 2026-12-11: the work tree's tree is `3ba689f5`, `SONAME_LIBEGL` and `SONAME_LIBVULKAN` in `config.h`, `checkpkg` OK (only `/packages/wine-12.0~rc1-1/`); it requires `haiku>=r1~beta6_hrev60072_2416-1`, otherwise the same as 11.23. **Installed** there, over 11.23-1: a new prefix in 55 s with Wine Mono's two products and no "No LDT support"; 32-bit `cmd.exe` reports `x86`; `int3`, single steps and hardware breakpoints raise their exceptions in 64-bit and 32-bit programs; three runs each: vkwin32probe 50/50, glprobe 29/29, d3dprobe 8/8 on OpenGL and on wined3d's Vulkan renderer, d3d12 15/15, vkd3d-proton 15/15, DXVK 3.1.1 with its fix 8/8 (6/8 in the first run, the first in that prefix after the package changed, while Wine updated it; 10 more runs 8/8), the 3.1.1 release 6/8 (DXVK's bug), audioprobe 60/60; the packaged dxvk and vkd3d_proton verbs 8/8 and 15/15, Winetricks' own `dxvk` verb (now DXVK 3.2.1) 8/8. **On bare metal**, 2026-12-11 (RenkuOS nightly 116), installed over 11.23-1: the same results, with the new prefix in 99 s, vksurfaceprobe 34/34, DXVK with its fix 8/8 in every run, every Wine module loaded from the package, and audioprobe 60/60 three times (playback through the system mixer at 192 kHz, capture from a USB audio interface); one of the packaged dxvk verb's nine d3dprobe runs drew the D3D11 window black (7/8), as one of DXVK 3.2's did on the VM before. |

### wine-11.23

| REVISION | Notes |
|---|---|
| 1 | The 35 patches of 11.22 REVISION 3 moved to Wine 11.23 with `tools/rebase.sh`, plus patch 36. The driver interface versions are unchanged (GDI 110, OpenGL 41, Vulkan 48). Two conflicts, both from upstream's new `case 0x2e` beside `case 0x2d` in `handle_interrupt()` (`dlls/ntdll/unix/signal_x86_64.c`): patch 1 still leaves out only `case 0x2d`, and patch 10 still removes that again. Patch 33's `include/wine/vulkan.h` was generated again, as 11.23 pins `vk.xml` 1.4.369: `make_vulkan` without the `winevk.xml` addition reproduces upstream's files, and with it the generated diff is the same 23 lines as before (also with Khronos' disabled entry added to `vk.xml`). 11.23 added texture export and import to the OpenGL driver table, which win32u calls without a check; patch 18 now passes win32u's EGL ones on, as winewayland.drv does (on RenkuOS they fail with a FIXME: Mesa's EGL driver has no dma-buf export). Patch 36: 11.23 loads ntdll.so with `RTLD_NODELETE`, which RenkuOS does not define, so the build stopped; it is 0 there. Patch 34's message now names DXVK 3.2 and vkstallprobe. Pristine 11.23 is upstream's `wine-11.23` tree (`c994c767`). The patchset applies to it and gives tree `5c87d137`, the dev tree's. **Built** clean on the RenkuOS build VM (nightly 105, hrev60072+1418, the first build here on a kernel with the WoW64 calls), 2026-11-30: the work tree's tree is `5c87d137`, `SONAME_LIBEGL` and `SONAME_LIBVULKAN` in `config.h`, `checkpkg` OK (only `/packages/wine-11.23-1/`); it requires `haiku>=r1~beta6_hrev60072_1418-1`, otherwise the same as 11.22 REVISION 3. **Installed** there, over 11.22-3: a new prefix created in 49 s, with Wine Mono's two products and no "No LDT support", and the same `err:` lines as 11.22's on the same system, less two; 32-bit `cmd.exe` reports `x86`; `int3`, single steps and hardware breakpoints raise their exceptions in 64-bit and 32-bit programs; three runs each: vkwin32probe 50/50, glprobe 29/29, d3dprobe 8/8 on OpenGL and on wined3d's Vulkan renderer, d3d12 15/15, vkd3d-proton 15/15, DXVK with its fix 8/8 (the 3.1.1 release 6/8, DXVK's bug; DXVK's 3.2 release, tested the same day, 8/8 three times, here and on bare metal), audioprobe 60/60. **On bare metal**, 2026-11-30 (RenkuOS nightly 105, Mesa 26.3.1 REVISION 5, loader 1.4.369 REVISION 3), installed over 11.22-3: the same results, with the new prefix in 126 s and vksurfaceprobe 34/34; every Wine module loaded from the package. audioprobe 60/60 three times through the built-in HD Audio (mixer at 192 kHz) and three times through a USB audio interface (48 kHz, 5 ms minimum period). |

### wine-11.22

| REVISION | Notes |
|---|---|
| 1 | The 31 patches of 11.21 REVISION 17 moved to Wine 11.22 with `tools/rebase.sh`. All applied without a conflict, and each changes the same lines as before. The driver interface versions are unchanged (GDI 110, OpenGL 41, Vulkan 48). win32u's OpenGL code changed in two ways that touch patch 18, and neither needs a change to it. The driver hook for a dummy "null surface" is gone: internal contexts are now made current with no surface, which Mesa's EGL driver for RenkuOS supports (`EGL_KHR_surfaceless_context`). A new `UseEGL` setting can turn EGL off, and is on by default. Pristine 11.22 is upstream's `wine-11.22` tree (`b30fda2f`). The patchset applies to it and gives tree `c3044226`, the dev tree's. **Built** clean on the RenkuOS build VM (nightly 95, hrev60072+1180), 2026-11-21: `SONAME_LIBEGL` and `SONAME_LIBVULKAN` in `config.h`, `checkpkg` OK (only `/packages/wine-11.22-1/`), the same requirements as 11.21 REVISION 17. **Installed** there, upgrading 11.21-17: a new prefix created in 24 s, with Wine Mono and the same `err:` lines as on 11.21; glprobe 29/29 (GL 4.6 compatibility and core, about 1,200 to 1,250 frames per second), d3dprobe 8/8 and hostprobe 20/20 (built against the 11.22 work tree), three runs each, checked on screen; audioprobe 60/60 once. **On bare metal**, 2026-11-22 (RenkuOS nightly 95), installed over 11.21-17: an existing prefix updated with `wineboot -u` in 71 s. Plug-in editors in a native VST3 host, checked on screen by hand: Amped Roots and NA 808 draw. Stormblade II (JUCE 8.0.13) stayed black on its first open and drew when opened again; REVISION 2 fixes it. |
| 2 | Patch 32: DirectWrite's `CreateFontFaceFromHdc()` makes the font file reference from the DOS path of a GDI font's file, not the NT path win32u reports (`\??\Z:\...`). A face made from a GDI font now matches its font in the system collection. Before, `GetFontFromFontFace()` failed for every such face, on Linux too, and a JUCE 8 plug-in editor built DirectWrite's system font set again for each piece of text it could not find a family for: 180 to 280 ms each on RenkuOS, so its first paint did not finish for minutes. `docs/probes/fontprobe.cpp` shows it: before, 0 of 4 lookups pass on bare metal, in the build VM and on Linux (wine-staging 11.21); with patch 32, from the work tree and installed, 4/4 in the build VM. The patchset applies to pristine 11.22 and gives tree `536129ca`, the dev tree's. **Built** clean on the RenkuOS build VM (nightly 95, hrev60072+1180), 2026-11-22: `checkpkg` OK (only `/packages/wine-11.22-2/`), the same requirements as REVISION 1. **On bare metal**, 2026-11-22, installed over 11.22-1: an existing prefix updated with `wineboot -u` in 49 s; fontprobe 4/4. Plug-in editors in a native VST3 host, checked on screen by hand: Stormblade II draws on its first open, after under a second of black, and loads DirectWrite once (before, it loaded it 76 times in 27 s and still showed nothing); Amped Roots and NA 808 still draw. |
| 3 | Vulkan in windows. Patch 33 adds `VK_RENKU_surface`, the RenkuOS surface extension, to winevulkan (unexposed); patch 34 maps `VK_KHR_win32_surface` to it in `winerenku.drv`, presenting into a view of the window's own; patch 35 has a driver window take its own messages only from its own team. Needs the Vulkan loader 1.4.369 REVISION 3 and Mesa 26.3.1 REVISION 5 of the RenkuOS graphics ports, which carry the extension number Khronos registered (735, Vulkan-Docs #2859). The patchset applies to pristine 11.22 and gives tree `cf18acbf`, the dev tree's. **From the build tree** in the RenkuOS build VM and, as a copy of the 11.22 REVISION 2 package with the 20 rebuilt modules, on bare metal (both hrev60072+1180), 2026-11-26, three runs each: vkwin32probe 50/50, wined3d on Vulkan 8/8, Wine's d3d12 15/15, vkd3d-proton 3.1 15/15, DXVK 3.1.1 with its commit 84383189 8/8 (the 3.1.1 release 6/8, DXVK's bug), glprobe 29/29 and d3dprobe 8/8 on OpenGL, remotemsgprobe 9/9, and, of the graphics ports, vksurfaceprobe 34/34 and vkmoveprobe 4/4 (no surface reported lost while its view moves between windows; Mesa REVISION 4 reported it about 2,400 times a run). **Built** clean on the RenkuOS build VM, 2026-11-26: all 35 patches applied from the committed patchset, the work tree's tree is `cf18acbf`, `SONAME_LIBEGL` and `SONAME_LIBVULKAN` in `config.h`, `checkpkg` OK (only `/packages/wine-11.22-3/`), the same requirements as REVISION 2. Its `lib:libvulkan>=1.4.369` and `mesa_eglvnd>=26.3.1` do not tell the loader REVISION 3 and Mesa REVISION 5 from the earlier ones. **Installed** there, over 11.22-2: three prefixes updated with `wineboot -u` in 32 to 42 s; then, three runs each, the same results as from the build tree: vkwin32probe 50/50, glprobe 29/29, d3dprobe 8/8 on OpenGL and on wined3d's Vulkan renderer, d3d12 15/15, vkd3d-proton 15/15, DXVK with its fix 8/8 (the 3.1.1 release 6/8), remotemsgprobe 9/9. **On bare metal**, 2026-11-26 (RenkuOS nightly 95, with the same loader and Mesa), installed over 11.22-2: three prefixes updated with `wineboot -u` in 55 to 101 s; three runs each, every Wine module loaded from the package: vksurfaceprobe 34/34, and the same results as in the build VM. |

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
| 17 | Patch 18: OpenGL through EGL instead of OSMesa, which Mesa removed in 25.1. GL goes through win32u's own EGL code (pixel formats, contexts, pbuffers); the driver adds the default display, Mesa's native platform for RenkuOS, and window surfaces whose native window is a `BitmapHook` (`be_opengl.cpp`), to which every swap hands Mesa's frame as a `BBitmap`; presentation (a layer, or GDI when clipped) is unchanged. configure is no longer `--without-opengl`, and fails without libEGL; the recipe declares `devel:libEGL`, `lib:libEGL` and `mesa_eglvnd` instead of OSMesa, and needs libglvnd 1.7.0 and Mesa 26.3.1 REVISION 3 built for RenkuOS, whose EGL driver got four fixes for this ([docs/VULKAN-PLAN.md](docs/VULKAN-PLAN.md) §3.4). Testing found two faults, fixed before packaging: the first frame after a resize was drawn at the old size, and every Direct3D program stopped in the `BBitmap` constructor because wined3d's first context is on a window never shown, before the driver had started its BApplication. The patchset applies to pristine 11.21 and gives tree `b3f30a5e`, the dev tree's. Verified from the work tree on the RenkuOS build VM (nightly 95, hrev60072+1180), three runs each, checked on screen: a new prefix created in 27 s with no hang (Mesa 22's EGL setup used to hang explorer); glprobe 29/29 (GL 4.6 compatibility and core); d3dprobe 8/8 (D3D9, D3D11 feature level 11_0); hostprobe 20/20. **Built** clean on that VM, 2026-11-21: `SONAME_LIBEGL` in `config.h`, `checkpkg` OK (only `/packages/wine-11.21-17/`), requires `haiku>=r1~beta6_hrev60072_1180-1`, `lib:libegl>=1.1.0`, `mesa_eglvnd>=26.3.1` and no `lib:libosmesa`. **Installed** there: glprobe 29/29 and d3dprobe 8/8 once each. **On bare metal**, 2026-11-21 (RenkuOS nightly 95 with the same Mesa and libglvnd packages), installed, three runs each: eglhookprobe 40/40, glviewprobe 9/9, glprobe 29/29, d3dprobe 8/8, audioprobe2 60/60; an existing prefix updated with `wineboot -u` in 49 s. Plug-in editors, checked on screen by hand: ML Sound Lab's Amped Roots (the window moves and resizes, dials and menus work), and Nembrini Audio's NA 808 VST3 in SAVIHost 1.44, which draws with Direct3D 11 and Direct2D on wined3d (it loads and its dials move; its audio ran through winemediakit, according to the log, but was not checked by ear). Steinberg's VST3PluginTestHost 3.11.0 does not start: it stops with its own "graphics driver" error when `DCompositionCreateDevice` fails, and Wine's `dcomp.dll` is a stub (upstream too). |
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
commit body says what was removed; the *Dropped* sections of [PATCHES.md](PATCHES.md) list it. X512's "Add Wayland
input header" was used through 11.21 REVISION 7, and Ken Mays' "Opensound support" through
REVISION 15. The recipe is derived from the haikuports `app-emulation/wine` recipe.

### Fonts

Since 12.0~rc2 REVISION 4 the package carries Arial, Times New Roman and Courier New in four
styles each, in Wine's own fonts folder, which Wine loads into every prefix. **They are not
those fonts:** they are the [Liberation fonts](https://github.com/liberationfonts/liberation-fonts)
2.1.5 (Sans, Serif, Mono), which have the same metrics, renamed for programs that ask for the
Windows fonts by name, as Proton does. Wine ships none of the three, and DirectWrite, which
Chromium and so every CEF program draws text with, finds a family only by its own name (Wine's
font substitutes reach GDI only): Steam's sign-in fields had no line height, and typing showed
nothing. `additional-files/windows-font-names.py` changes only the naming records (family,
full and PostScript names as the Windows fonts have them, and a description saying what the
font really is); outlines, hinting and metrics are Liberation's release. The fonts are under
the **SIL Open Font License 1.1**, copyright 2010 Google Corporation and 2012 Red Hat, Inc.,
with the Reserved Font Names Liberation, Arimo, Tinos and Cousine, none of which the renamed
fonts use; the licence, authors and README go with the package in
`documentation/packages/wine/liberation-fonts/`. A real Arial installed in a prefix's
`windows\Fonts` is loaded as well; which of the two a program then gets is not verified.
