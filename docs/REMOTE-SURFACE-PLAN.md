# Showing a GL surface in another process's window

Status: §3 (OpenGL) is implemented, as an interim, in patch 43 (12.0~rc2 REVISION 4), and
tested on the build VM; §4 (Vulkan) is deferred. The patch goes once every RenkuOS system
shares buffers between teams as dma-bufs and win32u's external swapchains (§2) work on it.

## 1. The problem

Chromium, and so every program built on CEF (Steam's client among them), draws its pages in a
separate GPU process. The browser process owns the top-level window and creates a child
window inside it; the GPU process renders into that child window from outside: on Windows,
ANGLE on Direct3D 11 with a swap chain on the child window, here ANGLE on wined3d's OpenGL
renderer, which makes a GL drawable on it.

Under `winerenku.drv` that window stays black. Steam 1797451042 under 12.0~rc2 REVISION 1 with
`-cef-disable-sandbox` (needed for its GPU process to start at all, a separate problem), traced
with `WINEDEBUG=+pid,+renkudrv`:

- The browser process (0168) creates the 700x440 child window `0x10106` in the sign-in
  window; it has no window surface of its own (`surface (nil)`).
- The GPU process (0268) creates a client surface and an EGL drawable on `0x10106` and
  presents to it: 303 frames in the first minute, every one through `renku_client_surface_present`
  with a DC, that is, offscreen.
- Offscreen, the driver draws the frame into the window with GDI. But `update_visible_region()`
  (`dlls/win32u/dce.c`) gives a DC no window surface when the top-level belongs to another
  process (`WND_OTHER_PROCESS`); the drawing goes to the driver's DC functions instead, which is
  how winex11 draws straight into the X window. `winerenku.drv` has none (it implements no
  `pGetDC` and no `dc_funcs`), so every frame is lost.
- The layer path cannot help either: `layer_window_for()` asks `renku_window_get()` for the
  top-level's BWindow, and only the process that owns a window has its BWindow.

A view cannot be put into another team's window (an established platform fact: there is no
cross-team BView embedding), so the GPU process can never show the frame itself. The process
that owns the window has to.

The black window in the user report was first seen with its contents for a moment, then black
after switching to another window and back. Where those first contents came from is not
explained by the trace above; the trace run was black from the start.

## 2. What upstream Wine does

Wine 12.0 has "external swapchains" for exactly this (`dlls/win32u/d3dkmt.c`,
`create_opengl_swapchain()` and the functions after it in `dlls/win32u/opengl.c`):

1. A drawable that is a win32u framebuffer surface finds, at its first present, that its
   window or top-level belongs to another process (`d3dkmt_swapchain_create_remote()`), and
   sends `WM_WINE_SWAPCHAIN_CREATE` to the top-level.
2. The owning process creates three shared images (`pCreateD3DKMTResource`, or a GL texture
   exported with `p_texture_export`) and a GL drawable of its own on the window.
3. The rendering process imports the images (`p_texture_import`), renders into one, and posts
   `WM_WINE_SWAPCHAIN_PRESENT`; the owner imports the image and blits it to its drawable.

It does not fit RenkuOS today:

- win32u's EGL code shares the images as Linux dma-bufs
  (`EGL_MESA_image_dma_buf_export`, `EGL_EXT_image_dma_buf_import(_modifiers)`,
  `GL_EXT_EGL_image_storage`), and the server knows only `FD_OPAQUE` (Vulkan), `FD_DMA_BUF`
  and `FD_MACH_PORT` descriptors. RenkuOS has no dma-buf, so a RenkuOS kind of shared texture
  would need a new descriptor type in the server protocol, plus export and import in Mesa.
- It is used only by win32u's framebuffer surface, not by a driver's own EGL window surface.
- Mesa on RenkuOS hands every frame to the driver as a `BBitmap` in ordinary memory
  (`BitmapHook`), even on a hardware driver, so the frame is in CPU memory anyway when the
  driver presents it. Sharing GPU textures would save nothing until that changes.

Revisit it when RenkuOS has a way to share GPU buffers between teams.

## 3. The design: the driver forwards the frame

The rendering process copies each frame into a shared area and tells the owning process with a
driver message; the owning process shows it as if it had rendered it. All of it is inside
`winerenku.drv`: no win32u, server or Mesa change.

### 3.1 Rendering process (`opengl.c`)

- `renku_client_surface_update()` finds that the top-level window belongs to another process
  (`NtUserGetWindowThread()`, an inline in `include/ntuser.h`, on `client->toplevel`, against
  the current process id). The surface is then *remote*: no layer, and
  `client->offscreen` FALSE, so win32u calls `present()` without a DC
  (`dlls/win32u/window.c:452`).
- The first remote present creates an area for the surface: `create_area()` with
  `B_CLONEABLE_AREA` and read/write protection, a header and three frame slots for the current
  size (made again when the size changes). The header holds a magic number, a version, width,
  height, stride, the slot written last and a frame sequence number, written with atomics.
- Each present copies `bits` into a free slot, publishes it in the header, and posts
  `WM_RENKU_REMOTE_FRAME` (a new driver message, `renku.h`) to the window with the area id. It
  posts only when the owner has taken the previous frame (a flag in the header), so a busy
  owner gets at most one message in its queue and always shows the newest frame.
- When the client surface is destroyed or stops being remote, the area is deleted, and
  `WM_RENKU_REMOTE_DETACH` is posted so the owner drops its copy.

### 3.2 Owning process (`window.c` or a new `remote.c`)

- `RENKU_WindowMessage()` takes `WM_RENKU_REMOTE_FRAME` for a window of its own whose top-level
  is its own. It clones the area once (again when the id changes), checks it (size, magic,
  version, dimensions within the area and within a sane limit), and marks the frame taken.
- It shows the frame the way the rendering process would have if it owned the window: a layer
  in the top-level's BWindow at the window's client area when nothing clips it, otherwise a
  `StretchDIBits` into a DC on the window, which this process can do because the top-level's
  window surface is its own. Both stay on screen when the window is covered and uncovered: the
  layer keeps its bitmap, the window surface keeps its pixels.
- It follows the window itself (it owns it): moves, resizes, hiding and showing, DPI.
- `RENKU_DestroyWindow()` and `WM_RENKU_REMOTE_DETACH` drop the layer and delete the clone.

The same layer code serves both cases, so the part of `opengl.c` that makes and fills layers
moves into a helper both sides use.

### 3.3 Trust

Any process of the prefix can post a driver message to any window, and the area could hold
anything. The owner treats the area as pixels only: it never follows a pointer from it, checks
every size against the area's real size (`get_area_info()`), and copies before use, so a bad
writer can at worst show garbage in its own window. Patch 35 makes the driver ignore BMessages
from other teams; this message is a Win32 message meant to come from another process, so that
rule does not apply to it, and the commit body will say so.

### 3.4 Cost

Two more copies of each frame: into the area in the rendering process, out of it in the owning
process. For a 1920x1080 window that is 8 MB each, about 1 GB/s at 60 frames a second;
Chromium presents only when the page changes. Programs that render into their own windows,
games included, are not affected.

## 4. Vulkan

With DXVK in the prefix, Chromium's ANGLE uses Direct3D 11 on Vulkan, and the GPU process
makes a Vulkan surface on the child window. The driver's Vulkan view goes into the top-level's
BWindow (`update_vulkan_view()`), which the GPU process does not have, so the view stays out of
a window and Mesa drops every frame: black again, for the same reason. Not tested; read from the
code.

Mesa's RenkuOS WSI presents by making a `BBitmap` the view's view bitmap
(`wsi_common_renku.cpp`, `BView::SetViewBitmap`), and win32u calls `present()` after every
`vkQueuePresentKHR` (`dlls/win32u/vulkan.c`). Forwarding needs the driver to get that bitmap
for a remote surface, which the WSI back end does not offer today. To work out in a second
step, after the OpenGL path works: either the view lives in an offscreen window of the rendering
process and the driver reads what it shows, or the WSI back end gets a way to hand the bitmap
over.

## 5. Tests

- A new probe pair, `remoteglprobe`: one process creates a top-level window with a child
  window and starts a second one with the child's handle; the second makes a GL context on it,
  clears it to green, draws a red rectangle, presents, and waits. `screencheck` reads the
  pixels; then the first process covers its window with another and uncovers it, and the pixels
  are checked again. A Direct3D 11 variant (like `d3dprobe`) goes through wined3d as Chromium
  does.
- Steam's sign-in window on RenkuOS hardware, shown, covered and uncovered, and a sign-in.
- The existing probes (glprobe, d3dprobe, vkwin32probe), to show that windows of a single
  process behave as before.

## 6. Steps

1. Probe first: write `remoteglprobe` and confirm it shows black today.
2. Driver message and area code, owner side, with the layer helper shared.
3. Rendering side; probe passes; Steam.
4. Vulkan (section 4).
5. One patch (on top of the driver patches), PATCHES.md, README history.

## 7. Not verified

- That the current process id is available to the driver's unix side in the form
  `NtUserGetWindowThread()` returns (`is_current_process_window()` is internal to win32u).
- A driver message posted by another process: win32u hands every message in the driver range
  to `pWindowMessage` in `handle_internal_message()` (`dlls/win32u/message.c`), in the thread
  that owns the window, but the driver's messages have all come from its own process so far.
- That Chromium's browser thread handles messages often enough; win32u's own external swapchain
  relies on the same.
- Where the first contents of Steam's sign-in window came from (section 1).
- The Vulkan path (section 4) entirely.
