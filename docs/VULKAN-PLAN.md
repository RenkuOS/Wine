# Plan: Vulkan on RenkuOS, for DXVK, vkd3d-proton and games

Goal: Direct3D 9–12 games run through Wine on RenkuOS on every machine, through Vulkan:
DXVK for Direct3D 8–11, vkd3d-proton (or Wine's own vkd3d) for Direct3D 12. Software
rendering (lavapipe) comes first so that it works on any computer. Hardware drivers follow,
one GPU family at a time.

This is a fresh design: a RenkuOS window-system platform inside Mesa's own Vulkan code, not a
layer that intercepts calls. Nothing here builds on earlier Vulkan window-system work for this
OS family.

**Names.** The new pieces are RenkuOS's and are named for it: a RenkuOS surface extension, a
RenkuOS platform in the Vulkan loader, and `wsi_common_renku.cpp` in Mesa. Where this plan
says `haiku`, it is quoting an upstream name that RenkuOS inherits: Mesa's platform switch
(`-Dplatforms=haiku`, `with_platform_haiku`), its file names (`egl_haiku.cpp`, `hgl`), and
the compiler's `__HAIKU__` macro on RenkuOS (AGENTS.md §6).

Every claim cites the source it was read from: a release's tree (path and line), or a probe
run on RenkuOS. Items marked **check** have not been verified yet.

---

## 1. Releases this plan is written against

Latest releases as of 2026-11-21, from each project's release tags:

| Project | Release | Why it matters here |
|---|---|---|
| Mesa | 26.3.1 | lavapipe, the Vulkan WSI code, EGL on RenkuOS |
| Vulkan-Loader | v1.4.369 | `libvulkan.so.1`; manages surfaces |
| Vulkan-Headers | v1.4.369 | `vk.xml`, `vk_icd.h` |
| DXVK | v3.1.1 | Direct3D 8–11 |
| vkd3d-proton | v3.1 | Direct3D 12 |

Wine 11.21's winevulkan is generated from `vk.xml` 1.4.363
(`dlls/winevulkan/make_vulkan:65`), Wine 11.23's from 1.4.369.

## 2. What RenkuOS has today

Probed on the build VM, 2026-11-21, hrev60072+959, with `probes/vkenum.c` and
`probes/vkext.c`:

- **Packages:** Mesa 22.0.5-3 (`mesa`, `mesa_devel`, `mesa_swpipe`) and `vulkan_loader`
  1.4.367.
- **No Vulkan driver is installed.** The loader searches the four `add-ons/vulkan/icd.d`
  folders and finds no manifest (`VK_LOADER_DEBUG=driver`). `vkCreateInstance` returns
  -9 (`VK_ERROR_INCOMPATIBLE_DRIVER`).
- **The only instance extensions are the loader's own:** `VK_EXT_debug_report`,
  `VK_EXT_debug_utils`, `VK_KHR_portability_enumeration`,
  `VK_LUNARG_direct_driver_loading`. There is no surface extension of any kind.
- **lavapipe exists only in the old release.** The repository offers `mesa_lavapipe`
  22.0.5-3. It could not be installed in the VM, which failed to download from any
  repository ("Operation not supported"), so it has not been run. The cause: that RenkuOS
  build (nightly 91, hrev60072+959) was built without OpenSSL. Its `libbnetapi.so` links
  neither libssl nor libcrypto, so its TLS socket is the stub that returns `B_UNSUPPORTED`
  (`src/kits/network/libnetapi/Jamfile:22`, `SecureSocket.cpp`), and every HTTPS request
  fails. Plain HTTP worked. Nightly 94 (hrev60072+1108) links both, and pkgman works on it.
- **HaikuPorts has a Mesa 25.3.6 recipe** that builds EGL (glvnd) and lavapipe with
  `-Dplatforms=haiku -Dvulkan-drivers=swrast`. Its patchset has two patches: renderdoc's
  Haiku platform, and the EGL Haiku build. Neither adds Vulkan presentation. The
  repository still serves 22.0.5.

### 2.1 After step A

Mesa 26.3.1, libglvnd 1.7.0 and Vulkan-Loader and Vulkan-Headers 1.4.369, built for RenkuOS
(step A, §5) and installed in the build VM. Probed 2026-11-21 on hrev60072+1108:

- **lavapipe runs.** `probes/vkenum.c`: one device, `llvmpipe (LLVM 21.1.8, 256 bits)`,
  Vulkan 1.4.363, type 4 (CPU).
- **It has everything DXVK v3.1.1 and vkd3d-proton v3.1 ask of a driver.**
  `probes/vkdevice.c` checks each feature and extension DXVK marks as required, and
  vkd3d-proton's list: all 63 pass. The update-after-bind limits are 1,015,808 per set for
  samplers, sampled images, storage images and storage buffers, and 2^32 - 1 in all pools.
  The three extensions vkd3d-proton recommends are there too. That settles §3.3's check.
- **There is still no swapchain.** `VK_KHR_swapchain` is absent from lavapipe's 173 device
  extensions, and `probes/vkext.c` finds no surface extension among the instance's nine.
  This is §3.1's gap, unchanged, and steps B and C close it.
- **Surfaceless EGL works.** `probes/eglprobe.c`, three runs out of three: a surfaceless
  display (`EGL_MESA_platform_surfaceless`) initializes (EGL 1.4, `Mesa Project`), a
  desktop GL context is made current with no surface, and it reports
  `4.6 (Compatibility Profile) Mesa 26.3.1` on llvmpipe. A framebuffer object cleared to
  green reads back `00ff00ff`. On Mesa 22.0.5, `eglInitialize` failed. There is no GLES
  config.
- **Native OpenGL kit programs work on the new libGL.** `probes/glviewprobe.cpp`, 9/9 three
  times: a `BGLView` (libglvnd's, on Mesa's EGL driver for RenkuOS) reports
  `4.6 (Compatibility Profile) Mesa 26.3.1` on llvmpipe. The pattern it draws reads back
  from the screen the right way up and in the right colours, and after a resize the added
  area draws too. The window was seen on screen. GLInfo and GLTeapot (system package) start,
  keep running and quit cleanly. GLTeapot's window changes from second to second, so it
  animates. GLInfo logs one Mesa error: it always asks for the `ARB_imaging` convolution
  limits (`src/tests/kits/opengl/glinfo/CapabilitiesView.cpp:143-148`), which Mesa does not
  have.

### 2.2 After steps B and C

`vulkan_headers` and `vulkan_loader` 1.4.369 REVISION 2 and Mesa 26.3.1 REVISION 4, with
`VK_RENKU_surface` (§4.1, §4.2), built for RenkuOS and installed in the build VM and on bare
metal, 2026-11-24 (nightly 95, hrev60072+1180):

- **The instance offers `VK_RENKU_surface`**, and lavapipe offers `VK_KHR_swapchain`
  (`probes/vkext.c`, `probes/vkdevice.c`, which passes as before). §3.1's gap is closed for
  lavapipe.
- **A native program presents.** `probes/vksurfaceprobe.cpp`, 34/34 three times on each
  machine: a swapchain on a plain `BView`, its frame read back from the screen the right way
  up and in the right colours; FIFO 60 presents in 0.984 to 0.985 s at 60 Hz; IMMEDIATE
  unpaced (about 2,000 to 4,000 presents a second at 200x200); with another thread holding
  the window's lock, a present gives up after 100 ms and drops its frame; the frame comes
  back after a minimize and restore with no present; after a resize a present returns
  `VK_SUBOPTIMAL_KHR`, the surface reports the new size and a recreated swapchain fills it;
  destroying the surface takes the frame off the view.
- **Renumbered, 2026-11-26.** Khronos registered the extension as number 735, not the 734
  these revisions used (§3.5), so `vulkan_headers` and `vulkan_loader` REVISION 3 and Mesa
  REVISION 5 carry 735 (structure type 1000734000). Mesa REVISION 5 also never reports the
  surface lost when the view's size cannot be read (its window busy, or the view moving
  between windows as the lock is taken): the view outlives the surface, so it reports the
  size as unknown. `probes/vkmoveprobe.cpp` moves a view between two windows and out, about
  4,700 times in three seconds, while another thread asks for the surface's capabilities:
  REVISION 4 answered `VK_ERROR_SURFACE_LOST_KHR` about 2,400 times a run, REVISION 5 never
  (three runs in the build VM, three on bare metal). vksurfaceprobe 34/34 three times on each
  machine with the new revisions.
- **OpenGL is unchanged:** `glviewprobe` 9/9, `eglhookprobe` 40/40, and the port's
  (11.22 REVISION 2) `glprobe` 29/29 and `d3dprobe` 8/8, three times each on both.
- Wine did not use it yet: that was step E (§2.3).

### 2.3 After step E

Wine 11.22 REVISION 3 (patches 33 to 35, §4.4) on the loader REVISION 3 and Mesa REVISION 5,
2026-11-26 (nightly 95, hrev60072+1180), three runs each: in the build VM from the build tree,
and on bare metal with the build tree's modules in a copy of the 11.22 REVISION 2 package.
(The first round, 2026-11-24, on the loader REVISION 2 and Mesa REVISION 4, gave the same
results in the build VM.)

| Gate | Probe | Result |
|---|---|---|
| V1 | `probes/vkwin32probe.c` | **Passes.** The instance offers `VK_KHR_win32_surface` and hides the host's `VK_RENKU_surface`; a top-level window's surface has the client area's extent, B8G8R8A8 formats and FIFO; its frame is on screen the right way up, in the right colours and in the right place. |
| V2 | `probes/d3dprobe.c` with `WINE_D3D_CONFIG=renderer=vulkan` | **Passes**, 8/8: wined3d's Vulkan renderer makes D3D9 and D3D11 devices on lavapipe, and their surfaces through the driver (`renku_vulkan_surface_create` in a `+vulkan` trace). |
| V3 | `probes/d3d12probe.cpp` | **Passes**, 15/15: Wine's d3d12 (vkd3d) on lavapipe, a flip-model swap chain, two presents checked on screen. |
| V4 | `probes/d3dprobe.c` on DXVK 3.1.1 | **Passes**, 8/8, with DXVK's commit 84383189 (below). The 3.1.1 release fails the two screen checks of a back buffer that was only cleared (6/8), DXVK's bug; the 3.2 release, the first with that commit, passes 8/8 (Wine 11.23, 2026-11-30). DXVK's log reports lavapipe (`Found device: llvmpipe (LLVM 21.1.8, 256 bits) (llvmpipe 26.3.1)`); the HUD has not been looked at. |
| V5 | `probes/d3d12probe.cpp` on vkd3d-proton 3.1 | **Passes**, 15/15. |
| V6 | `probes/vkwin32probe.c` | **Passes.** FIFO 60 presents in 0.985 s at 60 Hz; a surface on a child window inside a parent painted with GDI, at the child's place with the parent's drawing around it; a resize (`VK_SUBOPTIMAL_KHR`, a swapchain recreated with `oldSwapchain` fills the new size); a minimize and restore; the window destroyed before its swapchain (`VK_ERROR_OUT_OF_DATE_KHR`, no crash). 50/50. |

OpenGL is unchanged: `glprobe` 29/29 and `d3dprobe` 8/8 on the driver's GL.

**A window whose looper is stuck.** The driver waits up to a second for a window's looper
to take a Vulkan surface's view. `probes/vkstallprobe.c`, with `probes/loopstall.cpp`
suspending the window's looper thread for a few seconds, reaches the two cases nothing else
does. An attach that timed out is asked again: once the looper runs, the next present is quick
and its frame is on screen at the client area. Messages left for a view that has gone, when
the surface or the window is destroyed while the looper is stuck, are dropped: a new
window's surface presents afterwards, and nothing crashes. 33/33 three times in the build VM
and three times on bare metal with the 11.22 REVISION 3 package, 2026-11-26.

**DXVK and a cleared back buffer.** DXVK 3.1.1 presents through the driver: a back buffer
written with `UpdateSubresource` is on screen in the right colour, 60 frames out of 60. But a
back buffer that was only cleared (`ClearRenderTargetView`, or D3D9's `Clear`) and then
presented shows as never written: D3D11 `00000000`, D3D9 `ff000000` (its X8 alpha). That is
DXVK's bug, in 3.0 to 3.1.1 on any driver and system: `DxvkContext::prepareSharedImages()`
flushed the deferred clears only of shared images in a non-default layout, which a back buffer
only cleared is not, so its clear was still pending when the frame went to presentation (2.7.1
walked the deferred clears themselves). Logging in a DXVK build showed one clear still pending
after the frame's commands were ended. DXVK fixed it in 84383189, "[dxvk] Fix clearing shared
images" (2026-09-22, issue #5919), which DXVK 3.2 (2026-11-26) is the first release to have. **DXVK 3.1.1 with that commit
passes d3dprobe 8/8** three times in the build VM and three times on bare metal, so a DXVK
build that has it is the one to use; the 3.1.1 release still gives 6/8. **DXVK's 3.2 release
passes 8/8** three times in the build VM and three times on bare metal, with Wine 11.23
REVISION 1, 2026-11-30. Nothing in Wine or
Mesa needs to change for it.

**A driver window takes its own messages only from its own team** (patch 35):
`probes/remotemsgprobe.cpp`, a native program, sends a Wine window the driver's
`MSG_SET_FRAME` and `MSG_SET_TITLE`; the window ignores both, while a scripting
`B_SET_PROPERTY "Frame"` still moves it (9/9, three runs in the VM and three on bare metal).
Wine 11.22 REVISION 2 moves the window and takes the title (7/9).

Known limits of the driver: the view covers any Win32 window overlapping a clipped client area
(Mesa's frames cannot be read back for GDI, §4.4); DPI scaling is not handled; a hosted
window gets no Vulkan output.

## 3. What is missing, read from the sources

### 3.1 Mesa has no Vulkan window system for RenkuOS

- Mesa's `platforms` option includes `haiku` (`meson.options:15`), the switch RenkuOS
  builds Mesa with. It builds only the OpenGL side: the `hgl` frontend and sw winsys
  (`src/gallium/meson.build`) and the EGL driver in `src/egl/drivers/haiku/`
  (`src/egl/meson.build`).
- `src/vulkan/wsi/meson.build` builds x11, wayland, win32, metal and display back ends,
  and `wsi_common_headless.c` everywhere except Windows. There is no back end for RenkuOS.
- **Without a platform there is no swapchain.** lavapipe advertises `VK_KHR_swapchain`
  only when a window-system platform is built (`src/gallium/frontends/lavapipe/lvp_device.c:66-72`
  defines `LVP_USE_WSI_PLATFORM` for Wayland, Win32, XCB, Xlib and Metal; lines 222-226).
  DXVK refuses a device without `VK_KHR_swapchain` (`src/dxvk/dxvk_device_info.cpp`,
  `ENABLE_EXT(khrSwapchain, true)`).
- **Mesa already has the pieces a new platform needs.** It has CPU-image and buffer-blit
  swapchains (`wsi_configure_cpu_image`, `wsi_configure_buffer_image`,
  `WSI_SWAPCHAIN_BUFFER_BLIT`, `src/vulkan/wsi/wsi_common.c`). The Win32 back end
  (`wsi_common_win32.cpp`) uses them both for lavapipe and for GPU drivers.
- **Each driver lists the platforms it supports:** `LVP_USE_WSI_PLATFORM`,
  `RADV_USE_WSI_PLATFORM` (`src/amd/vulkan/radv_wsi.h:18`), `ANV_USE_WSI_PLATFORM`
  (`src/intel/vulkan/anv_api_version.h:11`), `NVK_USE_WSI_PLATFORM`
  (`src/nouveau/vulkan/nvk_physical_device.h:109`) and others. A new platform is one line
  in each.
- **Platforms are set up in one place:** `wsi_device_init` calls each back end's
  `wsi_*_init_wsi` (`wsi_common.c:243-273`).

### 3.2 Vulkan itself has no RenkuOS platform

- **The registry.** `vk.xml` v1.4.369 lists 18 platforms (xlib, xcb, wayland, win32,
  metal, screen, ohos, …), none of them RenkuOS (nor Haiku). `vk_icd.h` has a fixed
  `VK_ICD_WSI_PLATFORM_*` enum (lines 105-121), again without one.
- **The loader must be patched; a driver can't add a platform on its own.**
  - The loader resolves unknown commands only as device or physical-device commands
    (`loader/unknown_function_handling.h`). A `vkCreate…SurfaceKHR` that takes a
    `VkInstance` is neither.
  - Every call that takes a `VkSurfaceKHR` goes through the loader's own surface table
    (`loader/wsi.c`, `surface_index`). Only the create functions the loader knows fill it
    (`docs/LoaderDriverInterface.md`, "Handling KHR Surface Objects in WSI Extensions").
  - The QNX Screen platform (`VK_QNX_screen_surface`, `VK_USE_PLATFORM_SCREEN_QNX` in
    `loader/wsi.c`) is a recent, self-contained example to follow.
- **Wine has to know the extension too.** winevulkan generates its extension tables from
  `vk.xml`. Host-only window-system extensions such as `VK_EXT_metal_surface` are listed
  in `UNEXPOSED_EXTENSIONS` and `UNEXPOSED_PLATFORMS` (`dlls/winevulkan/make_vulkan:125-147`).

So one surface extension touches four projects: Vulkan-Headers, Vulkan-Loader, Mesa and
Wine. Registered with Khronos, it reaches all four through their normal updates. Kept
local, every one of them carries a patch, including Wine's generated files. RenkuOS wants it
registered (2026-11-23): a request that reserves the author ID and the extension number is
submitted by RenkuOS and merged on 2026-11-25 (§3.5): the patches carry the extension with
the number Khronos registered, 735, until its interface is published. §3.5 has the process
and what keeping it local would have cost.

### 3.3 What DXVK and vkd3d-proton need, and lavapipe 26.3.1 has

- **DXVK v3.1.1** asks for Vulkan 1.3 (`src/dxvk/dxvk_instance.h:12`). It requires:
  - core 1.0–1.3 features, including `geometryShader`, `textureCompressionBC`,
    `bufferDeviceAddress`, `timelineSemaphore`, `dynamicRendering` and `synchronization2`;
  - `VK_EXT_robustness2` (`robustBufferAccess2`, `nullDescriptor`),
    `VK_KHR_load_store_op_none`, `VK_KHR_maintenance5`, `VK_KHR_maintenance6` and
    `VK_KHR_swapchain` (`src/dxvk/dxvk_device_info.cpp:826-1062`).
- **vkd3d-proton v3.1** needs (README, "Drivers"):
  - Vulkan 1.3;
  - descriptor indexing with at least 1,000,000 update-after-bind descriptors;
  - `samplerMirrorClampToEdge` and `shaderDrawParameters`;
  - `VK_EXT_robustness2` and `VK_KHR_push_descriptor`.

  It recommends `VK_EXT_image_view_min_lod`, `VK_EXT_mutable_descriptor_type` and
  `VK_EXT_descriptor_buffer`.
- **lavapipe in Mesa 26.3.1:**
  - reports Vulkan 1.4 with LLVM 10 or newer (`lvp_device.c:75-79`);
  - enables every extension above, plus `VK_EXT_graphics_pipeline_library`
    (`lvp_device.c:181-331`);
  - sets `textureCompressionBC`, `bufferDeviceAddress`, `robustBufferAccess2` and
    `nullDescriptor`;
  - reports `geometryShader` when the gallium screen has geometry shaders (llvmpipe).

  The only thing missing is the swapchain (§3.1), which steps B and C add (§2.2).
- **check:** vkd3d-proton's descriptor limits on lavapipe, read from a running device and
  not from the source.

### 3.4 OpenGL: OSMesa is gone, EGL replaces it

- Mesa removed OSMesa in 25.1.0 (`docs/relnotes/25.1.0.rst`, "Remove osmesa"). Patch 19
  draws software OpenGL with `libOSMesa.so.8`, so it cannot move to a current Mesa as it is.
- **The replacement is already in both projects.**
  - Mesa 26.3.1's EGL driver for RenkuOS (`src/egl/drivers/haiku/`) starts on the
    surfaceless, native and device platforms
    on the hgl software winsys (llvmpipe). It offers pbuffers, surfaceless contexts and
    `EGL_KHR_create_context` (`src/egl/drivers/haiku/egl_haiku.cpp:333-410`).
  - win32u's default EGL path asks for exactly that platform
    (`egldrv_init_egl_platform` sets `EGL_PLATFORM_SURFACELESS_MESA`,
    `dlls/win32u/opengl.c:1260-1262`).
- **Things to fix or set on the way:**
  - EGL is off by default on this platform (`meson.build:571-573`,
    `.disable_auto_if(with_platform_haiku)`). HaikuPorts' 25.3.6 recipe sets
    `-Degl=enabled`.
  - The driver prints debug lines to stdout when it creates a surface
    (`egl_haiku.cpp:96`, `130`, `138`), which a Mesa patch should remove. Every `BGLView`
    program prints `haiku_create_window_surface`.
  - That EGL driver knows only the software winsys; there is no Zink in `hgl` or
    `winsys/sw/hgl`. Hardware OpenGL through Zink on a Vulkan GPU driver is new Mesa
    work.
- Surfaceless desktop GL works on Mesa 26.3.1 and draws (§2.1).
- **Answered (step D, 2026-11-21, nightly 95 hrev60072+1180):** win32u's EGL path passes the
  GL gates of NATIVE-DRIVER-PLAN.md §6, and its setup no longer hangs explorer: a new prefix
  is created in 27 s. It took a different design than the one above, and four fixes to Mesa's
  EGL driver, both found with `probes/eglhookprobe.cpp`, a native program that drives EGL as
  the driver does (40/40 three times on Mesa REVISION 3):
  - **Not the surfaceless platform.** Mesa makes window surfaces only on its native platform,
    the default display; on the surfaceless and device platforms `eglCreateWindowSurface`
    fails (`src/egl/main/eglapi.c`). win32u's own surfaceless driver renders a window into
    framebuffer objects but shows a same-process window's frames nowhere. So the driver asks
    for the default display, and gives each window surface a `BitmapHook`, the native window
    `BGLView` passes too: Mesa asks it the window's size, and every swap hands it the
    `BBitmap` llvmpipe rendered into, with no readback. Mesa pads that bitmap (a 200x100
    surface had a 256x128 one), reads a new size only at make-current and after a swap, and
    needs a BApplication to make it.
  - **Mesa's fixes** (in the Mesa recipe's REVISION 3): the display lacked
    `EGL_KHR_create_context_no_error`, which win32u requires, so win32u refused it; context
    attributes were ignored, so a core request got a compatibility context; the config
    claimed alpha and no stencil while surfaces had stencil and no alpha; and making a
    pbuffer current called the window hook a pbuffer does not have and crashed. The
    surface functions' debug lines are gone too.
  - Results, from the work tree, three runs each: `glprobe` 29/29 (4.6 core and
    compatibility contexts, about 1,200 to 1,370 frames a second), `d3dprobe` 8/8, `hostprobe`
    20/20. A window surface still reports 0x0 to `eglQuerySurface` (nothing in Wine reads
    it), and there is one config, without multisampling.

### 3.5 Registering the extension with Khronos, or keeping it local

Read from Vulkan-Docs (`style/extensions.adoc`, *Registering an Author ID With Khronos* and
*Registering Extensions and Layers*, at the Vulkan 1.4.369 spec update, 2026-11-20):

- **Membership is not needed.** "Vulkan allows non-Khronos developers to extend and modify
  the API via layers and extensions in the same manner as Khronos members. However,
  extensions must still be registered with Khronos." Non-members do it on GitHub, with
  merge requests against `xml/vk.xml` in the default branch of
  [KhronosGroup/Vulkan-Docs](https://github.com/KhronosGroup/Vulkan-Docs).
- **1. An author ID.** One merge request adds a `<tag>` with `name` (the ID, here `RENKU`),
  `author` (the project's formal name) and `contact`. It is reserved once the merge is
  accepted. Khronos may decline an ID that is not asked for in good faith, or that belongs
  to another project. Neither `RENKU` nor `HAIKU` is a tag in `vk.xml` now. OS projects
  have tags of their own: `QNX` (BlackBerry Limited), `OHOS` (Huawei), `FUCHSIA` (Google
  LLC), and `MESA` (the Mesa project).
- **2. An extension number.** A second merge request adds an `<extension>` at the end of
  `vk.xml` with the name (`VK_RENKU_surface`), the next unused number (the highest number
  in use is 733), the author and `supported="disabled"`. Only the number is reserved; no
  specification is published yet.
- **3. Publishing.** Later merge requests add the extension's interfaces to `vk.xml`, its
  text to the specification, and change it to `supported="vulkan"`. For a surface, the
  platform needs its own `<platform>` entry too (as `screen` and `ohos` have, `vk.xml`
  lines 37-38). From the next spec update on, Vulkan-Headers carries it.
- The loader still has to be taught the platform, upstream in Vulkan-Loader, as it was for
  QNX Screen (§3.2). Registration makes that a normal upstream change, not a RenkuOS patch.

**State, 2026-11-26.** RenkuOS chose to register (2026-11-23). Its maintainer submitted the
request for step 2, the `RENKU` tag and a number with `supported="disabled"`, as
Vulkan-Docs #2859, following R5 Operating System, another Haiku-based system, whose tag and
surface number were reserved the same way (#2851). It was merged on 2026-11-25 with
**number 735**: 734, the next free one when the request was prepared, had gone to
`VK_NV_extension_734` meanwhile. The structure type is therefore 1000734000. Step B's first
packages used 734 (1000733000); `vulkan_headers` and `vulkan_loader` REVISION 3, Mesa
REVISION 5 and Wine 11.22 REVISION 3 use 735. Step 3 (publishing the interface) is still to
come.

**Kept local** (the state until 2026-11-25), the extension lives in RenkuOS patches to
Vulkan-Headers (`vk.xml` and the generated headers), Vulkan-Loader, Mesa and Wine's
winevulkan (`make_vulkan` and its generated files), each rebased at every update. Its name
and number are not reserved:
- `RENKU` could later be registered by someone else, or Khronos could decline it.
- **The extension number fixes its enum values**: a structure type is
  1000000000 + (number - 1) x 1000 + offset (`enum_offset` in `style/extensions.adoc`).
  A number chosen locally will one day be
  assigned to another extension. From then on the two collide in the headers, and the
  local patch must take a new number, which changes the binary interface for every
  program built against the old one.
- Step 2 alone is a middle way: it reserves the tag and the number and publishes nothing,
  so the code can stay local with values that will never collide.

## 4. Design

**Naming rule:** everything new is named for RenkuOS now. Only the build switch keeps the
inherited name, until RenkuOS's toolchain has an identity of its own (below).

1. **A RenkuOS surface extension, `VK_RENKU_surface`** (extension 735, registered
   2026-11-25), on a `renku` platform (`VK_USE_PLATFORM_RENKU`, header `vulkan_renku.h`),
   with the author ID `RENKU`. Carried as local patches until Khronos publishes its interface
   (§3.5).
   - **Precedent:** OS projects register a tag and name their surface after it:
     `VK_QNX_screen_surface` (tag `QNX`, platform `screen`) and `VK_OHOS_surface` (tag
     `OHOS`, platform `ohos`) in `vk.xml` v1.4.369.
   - **The interface** (step B) follows `VK_OHOS_surface`: `vkCreateSurfaceRENKU` takes a
     `VkSurfaceCreateInfoRENKU` (`sType`, `pNext`, `VkSurfaceCreateFlagsRENKU flags`,
     `BView* pView`), with `VK_STRUCTURE_TYPE_SURFACE_CREATE_INFO_RENKU` = 1000734000. A
     view, not a window, because a window's content is a view and Wine already gives GL its
     own child view. `BView` is a C++ class; C sees an incomplete struct of that name, as
     `vulkan_metal.h` does for `CAMetalLayer`. The loader hands drivers a
     `VkIcdSurfaceRenku` (`VK_ICD_WSI_PLATFORM_RENKU`, 17 in Vulkan-Headers 1.4.369).
   - **Locking:** every call on the view locks its window with a 100 ms timeout, because the
     window's thread may be waiting for the thread that presents. A present that cannot get
     the lock drops its frame and succeeds (`probes/vksurfaceprobe.cpp`).
   - The view must outlive the surface, and the application should not draw into it while it
     presents.
2. **A RenkuOS back end in Mesa**, `src/vulkan/wsi/wsi_common_renku.cpp`.
   - It uses the Be API and Mesa's common WSI code only, and nothing from the inherited
     OpenGL side (`hgl`, the EGL driver), so it can move to another build switch with a
     one-line `meson.build` change.
   - **The build switch for now is Mesa's existing `with_platform_haiku`**
     (`meson.build:500`), because RenkuOS's toolchain still identifies itself that way.
     - Mesa picks the platform from the build machine's OS name: `host_machine.system() ==
       'haiku'` gives `_platforms = ['haiku']` (`meson.build:485-486`).
     - RenkuOS's compiler predefines `__HAIKU__`. The RenkuOS source (6d022dab7b, 2026-11-17)
       defines no RenkuOS macro of its own.
     - A `renku` platform in Mesa today would only be a second name for the same switch,
       kept in step by hand.
   - **When RenkuOS gets its own toolchain identity** (a target triple of its own and a
     predefined RenkuOS macro, TODO.md §2), Mesa gets a real `renku` platform. The back end
     moves to it, and the inherited OpenGL side follows.
   - It starts with the CPU-image and buffer-blit swapchains. A present copies the image
     into a `BBitmap` and makes it the view's view bitmap (`BView::SetViewBitmap`), two
     bitmaps a swapchain. app_server keeps a reference to it and redraws the view from it by
     itself, so the last frame survives a minimize or a covered window with no present. That
     works on lavapipe and on any GPU driver.
   - FIFO pacing is timed: presents one refresh interval apart, from the main screen's
     display mode. `BScreen::WaitForRetrace` is not used (**check** what RenkuOS's display
     drivers return for it).
   - A size it cannot read (the window busy for 100 ms, the view moving between windows as
     the lock is taken) is reported as unknown (`UINT32_MAX`), never as a lost surface: the
     view outlives the surface (Mesa REVISION 5, `probes/vkmoveprobe.cpp`).
   - Faster paths (GPU-shared buffers, overlays, the GPU driver's own scan-out) come later,
     behind the same extension.
3. **The loader and headers** get the `renku` platform, following QNX Screen. Their
   platform guard is `VK_USE_PLATFORM_RENKU`, set by whatever build switch is current, so
   the toolchain change later doesn't touch their code.
4. **winerenku.drv** gets `dlls/winerenku.drv/vulkan.c`, a `pVulkanInit` returning four
   `vulkan_driver_funcs` (`include/wine/vulkan_driver.h:359`), as `winemac.drv/vulkan.c`
   does in 119 lines. **Done in REVISION 3, patches 33 and 34**, with patch 35 (§2.3).
   - **The view.** A Vulkan surface is made for one `BView` and keeps it until it is
     destroyed, while a window's `BWindow` comes and goes, so an OpenGL layer (which is
     created and deleted with its window, and addressed by id) cannot be it. The client
     surface of a Vulkan surface gets a view of its own for its whole life (`be_vk_view`,
     `be_window.cpp`), owned by no window: attached to the top-level's `BWindow` as a child
     of its surface view, moved and resized there with the window's client area, detached
     when there is no `BWindow` (a hosted window), when the client area is empty, and when
     the window is destroyed. A `BWindow` that goes detaches its Vulkan views first, so Mesa
     never sees a freed view, and `BHandler::LockLooperWithTimeout` checks that the looper
     is still valid (`BLooper::_Lock`, `src/kits/app/Looper.cpp`), so a view moving between
     windows is safe for the presenting thread. The view is reference counted between its
     owner and the window that holds it. Messages name it by an id, never by its address:
     a window takes its reference by looking the id up among the live views, so a message
     that is never handled holds nothing and one that comes after the view has gone finds
     nothing. Attaching, moving and detaching wait for the window's looper, so the view is
     in place before the next present; an attach that did not take (another window has not
     got to its detach yet, or the window did not answer within a second) is asked for again
     at the next present, since win32u updates the client surface before each one.
   - **Only this team's messages** (patch 35). A window drops the driver's own messages when
     they come from another team (`BMessage::IsSourceRemote()`), since some carry addresses.
     Not a guard against a program set on harm, which can forge the reply team or debug the
     team, but against one that sends messages it does not know.
   - `map_instance_extensions` pairs `VK_KHR_win32_surface` with `VK_RENKU_surface`, which
     winevulkan knows from `winevk.xml` (patch 33), unexposed: Windows programs do not see it.
   - With no `vkCreateSurfaceRENKU` in the loader, `pVulkanInit` returns
     `STATUS_NOT_IMPLEMENTED` and win32u keeps its headless surfaces, as before.
   - **Clipped windows.** win32u passes an `hdc` when the client area is offscreen
     (`include/wine/gdi_driver.h:265`), and patch 18 draws GL frames through it. Mesa's frames
     cannot be read back for that, so the Vulkan view stays when something clips the client
     area, and then covers whatever Win32 window overlaps it.

## 5. Order of work

Steps A–C are RenkuOS work and live outside this repo, like the kernel patches. Steps D and
E change this port.

- **A. Current Mesa and Vulkan on RenkuOS:** Mesa 26.3.1 built with `-Dplatforms=haiku
  -Degl=enabled -Dvulkan-drivers=swrast`, and Vulkan-Loader and Vulkan-Headers 1.4.369.
  **Built and probed 2026-11-21** (§2.1). The recipes are HaikuPorts' current ones, moved
  to these releases:
  - Mesa 26.3.1 carries one of the 25.3.6 recipe's two patches; the other is upstream now.
    It no longer claims `lib:libglapi`, which Mesa stopped building as a shared library in
    25.1.
  - The loader's four HaikuPorts patches apply to 1.4.369 after upstream reformatted the
    loader.
  - libglvnd 1.7.0 needs one new patch. Its `src/HGL/GLView.cpp` (the `BGLView` kit) uses
    `PTHREAD_RECURSIVE_MUTEX_INITIALIZER`, which Haiku renamed to `..._NP` in March 2026
    and RenkuOS inherited.

  On the VM, installing Mesa 26 needed only two removals: `mesa_swpipe` (Mesa 22's renderer,
  which `mesa_eglvnd` replaces) and this port's package, which requires `libosmesa`.
  `BGLView` programs work on the new libGL (§2.1).
- **B. `VK_RENKU_surface`:** the extension, as patches to Vulkan-Headers and Vulkan-Loader,
  until Khronos publishes it (§3.5); its number, 735, is registered. **Done 2026-11-24** (§4.1),
  renumbered from the provisional 734 on 2026-11-26: the headers are generated with Vulkan-Docs' own
  scripts from a `vk.xml` with the extension, and differ from 1.4.369 only by it; the
  loader's surface code is generated too, and the generator reproduces its committed files
  exactly from the unpatched registry, so the diff is the extension alone.
- **C. `wsi_common_renku.cpp`**, plus the platform line in lavapipe. **Done 2026-11-24**
  (§4.2), tested with `probes/vksurfaceprobe.cpp`, a native program, rather than vkcube,
  which has no RenkuOS platform. RADV, ANV and NVK get the line when they build on RenkuOS
  (step F): they need the kernel's DRM interface first.
- **D. Wine OpenGL on EGL:** patch 18 (19 before REVISION 16 dropped a patch) moves from
  OSMesa to win32u's EGL code, and the recipe's requirements change from `libosmesa` to
  `libEGL` and `mesa_eglvnd`. NATIVE-DRIVER-PLAN.md §6's gates must pass again. **Done in
  REVISION 17, 2026-11-21** (§3.4): on the default display, not the surfaceless one, and with
  four fixes to Mesa's EGL driver.
- **E. Wine Vulkan:** `winerenku.drv/vulkan.c`, and the extension in winevulkan
  (`make_vulkan`). **Done in REVISION 3, 2026-11-24** (§2.3, §4.4): every gate passes, V4 with a
  DXVK build that has DXVK's fix 84383189 (the 3.1.1 release shows a back buffer that was only
  cleared as uncleared, DXVK's bug). Retested on the renumbered packages, in the build VM and
  on bare metal, 2026-11-26. Gates:

  | Gate | What has to work |
  |---|---|
  | V1 | A Win32 Vulkan program gets a `VK_KHR_win32_surface` swapchain and shows frames in its window, right way up, right colours. |
  | V2 | wined3d with `renderer=vulkan` creates D3D9 and D3D11 devices and presents. |
  | V3 | Wine's own d3d12 (vkd3d) creates a device and presents. |
  | V4 | DXVK v3.1.1 in a prefix: a Direct3D 11 program runs and its HUD reports lavapipe. |
  | V5 | vkd3d-proton v3.1 in a prefix: a Direct3D 12 program runs. |
  | V6 | A resize, a minimize and restore, and a swapchain recreated with the window left on screen. |

- **F. Hardware drivers.** Mesa's GPU drivers (RADV, ANV, NVK) expect Linux's kernel
  graphics interface (DRM). One way to cover AMD, Intel and NVIDIA together is a DRM
  compatibility layer in the RenkuOS kernel, as FreeBSD's drm-kmod does. That is a very
  large RenkuOS project. Until then, every machine renders in software.

## 6. Other things games need

Already in [TODO.md](../TODO.md); listed here in order of what most games need first:

1. 32-bit programs (WoW64, §2): many games, and most older ones, are 32-bit.
2. Display mode changes and full-screen (§3).
3. Raw mouse input and `ClipCursor` (§3), for mouse look.
4. Game controllers (§5).
5. Faster synchronisation (§8).

DXVK and vkd3d-proton are Windows DLLs installed into a prefix. They could later ship as a
RenkuOS package with a script that installs them into a prefix, as Proton does. Steam
itself doesn't provide them.

Games protected by kernel anti-cheat are out of reach.

**check:** whether the current Steam client for Windows is 64-bit only, and whether
steamwebhelper (Chromium) runs under this port.
