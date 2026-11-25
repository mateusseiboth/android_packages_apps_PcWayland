# Linux apps (PcWayland)

The Wayland compositor of LineageOS for PCs. Linux apps running in the containers of
[PcTerminal](../PcTerminal) (`pc-containerd`) connect to it, and **every Linux window becomes its own
Android window**: its own task, freeform in desktop windowing, with Android's caption (title, icon,
minimize, maximize, close). Nothing is composed into one big surface: each Wayland surface is its own
`ASurfaceControl`, and client buffers go to SurfaceFlinger as they are (dmabufs without a copy).

Phase 2 of Linux apps. Text input (IME), the clipboard, drag and drop, touch and XWayland are phase 3
(see "Not done yet").

## Usage

- Every graphical app of every container (from the desktop files the containers ship) is an app of
  its own in the launcher's app list and the taskbar's launcher panel, with its name and icon. Click it
  to run it, pin it to the taskbar or drag it to the desktop like any app. Containers are managed in
  Terminal.
- An app's windows open as normal Android windows. The caption's close button asks the app to close
  (it may ask to save first); an app that keeps its window gets it back.
- Apps started from a Terminal shell open their windows the same way: pc-containerd starts every
  command with `WAYLAND_DISPLAY=/run/pc-wayland/wayland-0`.
- The keyboard layout is the one picked for the physical keyboard in Android's settings (dead keys and
  AltGr included); changing it there changes it for the Linux apps.

## Architecture

```
 container (pc-containerd)                 Android: org.lineageos.pcwayland (system uid, one process per user)
 ┌──────────────────────┐   wayland-0      ┌───────────────────────────────────────────────────────────────┐
 │ GTK / Qt / SDL app   │ ───────────────► │ compositor thread: native/wl (libwayland-server)              │
 │ WAYLAND_DISPLAY=     │  /run/pc-wayland │   xdg_toplevel ──► Scene::onWindowMapped ──► WindowHub        │
 │ /run/pc-wayland/...  │  = /data/misc/   │                                   startActivity(WindowActivity)│
 └──────────────────────┘  pc-wayland/<u>  │   commit ──► WindowFrame (one node per surface) ──► Presenter  │
                                            │                 ASurfaceTransaction: buffer, crop, scale,     │
                                            │                 position, z, damage ──► SurfaceFlinger        │
                                            │   MotionEvent / KeyEvent (WaylandView) ──► Seat ──► client    │
                                            └───────────────────────────────────────────────────────────────┘
```

### Windows

1. A client makes an `xdg_toplevel` and commits without a buffer: the compositor answers with a
   configure of 0x0 (the client picks its size) and server-side decorations.
2. The first buffer after the ack maps the toplevel. Only now does Android hear of it
   (`NativeCompositor.onWindowMapped`): `WindowHub` starts a `WindowActivity` in a new task
   (`NEW_TASK | MULTIPLE_TASK | NEW_DOCUMENT`, `documentLaunchMode="always"`) with launch bounds of the
   client's size times the density, centered.
3. The Activity's content is a `WaylandView` (a `SurfaceView` above the window). Its `SurfaceControl`
   goes to native code (`ASurfaceControl_fromJava`) and becomes the parent of the window's layers. Its
   size becomes the next configure (logical size = pixels / density); focus, fullscreen and stopped
   (`suspended`, xdg_wm_base 6) become configure states.
4. Title and app id (`set_title`, `set_app_id`) become the task description; the icon is the one the
   app's desktop file names (looked up by app id).
5. Unmapping or destroying the toplevel finishes the Activity. Closing the Activity sends
   `xdg_toplevel.close`; if the client still has the window mapped 1.5 s later, the Activity comes back.
6. `set_fullscreen` uses `Activity.requestFullscreenMode`, `set_minimized` moves the task back.
   `set_maximized` has no app API in Android: the caption's maximize button does it.

Popups (`xdg_popup`) and subsurfaces are child layers of their parent's layer in the same Activity.
Popups are kept inside the window with the positioner's flip, slide and resize rules
(`native/core/positioner.cc`); grabbing popups are dismissed by a click outside them.

### Buffers

One `ASurfaceTransaction` per frame of a window, with every surface of its tree as one
`ASurfaceControl` (created with `ASurfaceControl_create`, parent first):

- **linux-dmabuf**: the client's dmabuf is wrapped, not copied. `native/core/gralloc_handle.cc` builds
  minigbm's `cros_gralloc_handle` around the plane fds (plus a zero-filled metadata memfd; ids in a
  range of their own per user so they never meet the allocator's), and `AHardwareBuffer_createFromHandle`
  clones it. The buffer's implicit GPU fence is exported (`DMA_BUF_IOCTL_EXPORT_SYNC_FILE`) as the
  acquire fence. The `wl_buffer` is released when SurfaceFlinger's release fence for it signals
  (`ASurfaceTransaction_setBufferWithRelease`).
- **wl_shm**: damaged rects are copied into one of four `AHardwareBuffer`s per surface; a buffer written
  frames ago also gets what changed since (`native/core/slot_damage.cc`). The `wl_buffer` is released
  right after the copy.
- Scale: the density is the scale between logical and pixel coordinates. `wp_fractional_scale_v1`
  announces it exactly (1.5 = 180/120) and `wp_viewporter` lets clients draw at that size; integer
  `buffer_scale` clients are scaled with `ASurfaceTransaction_setScale` (`native/core/scale.cc`).
- `wl_surface.frame` callbacks fire when SurfaceFlinger commits the frame (`setOnCommit`);
  `wp_presentation` feedback carries the present fence's time (`setOnComplete`). Windows nobody sees get
  their frame callbacks once a second.

Formats: ARGB8888, XRGB8888, ABGR8888, XBGR8888, RGB565, ABGR2101010, XBGR2101010, ABGR16161616F.
Modifiers: LINEAR for all, plus what the GPU's EGL imports (`eglQueryDmaBufModifiersEXT`) except
modifiers that add compression planes (AMD DCC, Intel CCS), which minigbm's handle cannot carry. The
feedback's main device is the GPU's render node.

### Input

`WaylandView` turns MotionEvents into `wl_pointer` events (logical coordinates, hit-tested through the
window's surfaces and their input regions), buttons (`BTN_LEFT`...`BTN_EXTRA`), wheel steps
(`axis_value120`, 15 per notch) and frames. A touch screen finger acts as the left button for now.
Key events send the kernel's scan code (evdev); the xkb keymap is built from Android's layout
(`native/core/keymap.cc`: four levels per key from `KeyCharacterMap`, a fixed table for keys that type
nothing) and compiled with the tree's libxkbcommon. Key repeats are the client's (`repeat_info`).
A locked pointer (`zwp_locked_pointer_v1`) becomes Android pointer capture and relative motion.
Cursor surfaces become a `PointerIcon`.

### Launcher entries

Android's launcher lists activities, and an app cannot add activities at run time (activity-aliases are
fixed in the manifest, labels and icons included). So each Linux app is a **dynamic shortcut**
(`ShortcutManager.setDynamicShortcuts`) with the category `org.lineageos.pcwayland.category.LINUX_APP`,
and our Launcher3 (`src/com/android/launcher3/model/LinuxApps.kt`) lists every shortcut of that
category as an app of its own: All Apps, the taskbar's launcher panel and search show it with its
label and icon, a click starts it through `LauncherApps.startShortcut`, and pinning it to the taskbar or
the desktop places the shortcut itself (Launcher3 pins it in ShortcutManager). Shortcuts were chosen
over a ContentProvider of our own because the launcher already reads, caches, pins and launches them,
with permissions the platform checks; nothing new crosses between the apps.

ShortcutManager takes a limited number of shortcuts per launcher activity (usually 15), so the
shortcuts are spread over `AppsActivity` and seven activity-aliases (`LinuxApps1`...`LinuxApps7`): about
120 apps. Launcher3 hides all of PcWayland's own launcher activities; other launchers would show them,
and `AppsActivity` is still a plain list of the Linux apps. Running windows show in the taskbar and
Overview with their own title and icon. The list comes from pc-containerd (`list`, then `apps` and
`icon` for each container) at start and every 2 minutes, and is published only when it changed. Launching asks pc-containerd to `exec` the app's argv (field codes already
removed by the daemon; `core/DesktopExec.kt` parses the Exec line when there is no argv) with the
Wayland environment (`core/Launch.kt`). Only apps the catalog knows run: no argv travels in an intent.

### Processes and the socket

The app runs as `android.uid.system` (pc-containerd only answers root and the system uid of each user),
one process per Android user (HSUM: user 10 and up; nothing runs for the headless user 0).
pc-containerd makes `/data/misc/pc-wayland/<user>` (owner: that user's system uid, 0711) and bind-mounts
it as `/run/pc-wayland` in every container. The compositor puts `wayland-0` there with mode 0666, since
container users are mapped uids (2147500000 + user * 100000 + n), and holds `wayland-0.lock`. Until the
folder exists the service connects to pc-containerd (which makes the folder for the connecting user)
and tries again every 5 s.

## Protocols

| Global | Version |
| --- | --- |
| wl_compositor | 6 |
| wl_subcompositor | 1 |
| wl_shm (ARGB8888, XRGB8888, ABGR8888, XBGR8888) | 1 |
| wl_seat (pointer, keyboard) | 9 |
| wl_output | 4 |
| wl_data_device_manager (stub: no selection, no drag) | 3 |
| xdg_wm_base | 6 |
| zxdg_decoration_manager_v1 (always server side) | 1 |
| zwp_linux_dmabuf_v1 (with feedback) | 4 |
| wp_presentation | 1 |
| wp_viewporter | 1 |
| wp_fractional_scale_manager_v1 | 1 |
| zwp_relative_pointer_manager_v1 | 1 |
| zwp_pointer_constraints_v1 (locked; confined is accepted, never active) | 1 |

The XML files are in `protocol/` (wayland-protocols 1.50, see `protocol/SOURCE`); the core protocol
comes from `external/wayland`.

## Code

| Path | What |
| --- | --- |
| `native/core` | Plain C++: regions, xdg configure/ack rules, popup positioning, scale math, keymap text, formats and modifiers, minigbm handle, dmabuf checks, shm copy damage, cursor pixels, socket, task queue |
| `native/wl` | The Wayland server: surfaces and subsurfaces, xdg-shell, decorations, seat, outputs and friends, linux-dmabuf; `Scene` is what it asks of Android |
| `native/android` | The `Scene` on Android (`Presenter`), buffer import, EGL formats, the compositor thread, JNI |
| `core/` | Plain Kotlin: pc-containerd client and JSON, Exec lines, shortcut plan, key layouts, pointer mapping, launch bounds, SVG icons |
| `src/` | Android: `NativeCompositor`, `WindowHub`, `WindowActivity`, `WaylandView`, `KeyboardLayouts`, `ShortcutSync`, `AppCatalog`, `LaunchActivity`, `AppsActivity`, `CompositorService` |

## Tests

```sh
make -C native test         # 116 C++ tests: core units, and the server driven by a real Wayland client
make -C native memcheck     # the same under valgrind (leaks and invalid accesses fail)
core/run_tests.sh           # 59 JUnit tests of core/ (external/kotlinc, JUnit from prebuilts)
python3 -m unittest discover -s tests   # UI strings: both languages, placeholders, no em dash
tools/typecheck_native.sh   # native/ for Android (NDK clang + the tree's newer headers), syntax only
tools/typecheck.sh          # Kotlin against a previous build's framework.jar
```

The server tests (`native/tests/test_wl_*.cc`) connect a libwayland-client over a socketpair and check
what reaches the client (configures, frame callbacks, releases, pointer and keyboard events, popup
placement, protocol errors) and what reaches Android (`FakeScene`: windows, frames with their nodes,
cursors, pointer locks). They need the host's libwayland-server, libwayland-client, libxkbcommon and
wayland-scanner. In Soong, `PcWaylandCoreTests` runs the Kotlin tests (`atest`-able).

## Build integration

- `device/pc/pc_x86_64/device.mk`: `PRODUCT_PACKAGES += PcWayland` (pulls `libpcwayland_jni`).
- `.repo/local_manifests/pc.xml`: `packages/apps/PcWayland`, remote `pc`, revision `lineage-24.0`.
- Modules: `PcWayland` (privileged, platform-signed, system_ext), `libpcwayland_jni` (links the tree's
  `libwayland_server` and `libxkbcommon` statically; `libandroid`, `libnativewindow`, `libEGL`,
  `libsync`, `liblog`, `libcutils`), `PcWaylandCore`, `PcWaylandCoreTests`, and the generated protocol
  code (`pcwayland_protocol_sources`, `pcwayland_protocol_server_headers`, from `wayland_scanner`).
- R8 is off for the app: the compositor calls `NativeCompositor`'s callbacks through JNI.

### SELinux

The device runs permissive. Enforcing needs, at least: a type for `/data/misc/pc-wayland` and its
socket that `system_app` can create and the container processes can connect to; `system_app` connecting
to `pc_containerd`'s socket; SurfaceFlinger (and the HWC and allocator) using the app's dmabuf and memfd
fds (`fd use` on `system_app`, the client's `dmabuf_heap_device`/GPU buffer types and `appdomain_tmpfs`);
`system_app` reading `/dev/dri/renderD*` attributes (for the main device number).

## Not done yet (phase 3)

Clean places to add them:

- **Text input / IME**: `zwp_text_input_v3` next to the seat (`native/wl/seat.cc`); the Activity's
  `onCreateInputConnection` would feed it.
- **Clipboard and drag and drop**: `native/wl/outputs.cc` has a `wl_data_device_manager` stub that
  cancels every source; a real one would bridge to `ClipboardManager`.
- **XWayland**: not started; X11 apps do not run.
- **Touch** (`wl_touch`), tablets, pointer gestures, `zwp_confined_pointer_v1` activation,
  `wp_cursor_shape_v1`, `xdg_activation_v1`, `linux-drm-syncobj-v1` (explicit sync), multi-plane
  (YUV) dmabufs, `wl_surface` buffer transforms other than normal.

## Limits

- Launcher: about 120 Linux apps at most (eight holder activities times ShortcutManager's limit). The
  taskbar groups running windows by package, so all Linux windows count as one running app there.
- Icons: PNG and SVG (drawn by `core/Svg.kt` and `SvgRenderer`: paths, basic shapes, groups,
  transforms, fill and stroke, opacity, linear and radial gradients). Group opacity is applied per
  shape, a radial gradient's focus is ignored, and `use`, clip paths, masks, filters, patterns and text
  are skipped. XPM icons show a letter tile.
- A maximize from the client is ignored (no app API); the configure's `maximized` state means the task
  is not freeform.
- Only one output (the default display); a window that moves to another display keeps its scale.
- Needs a device to validate: dmabuf import through minigbm on real GPUs (AMD, Intel, virtio-gpu),
  SurfaceFlinger and HWC with imported buffers, pointer capture, the caption close flow, keyboard layouts.

## Credits

Built on the work of these projects, with thanks:

- [Wayland](https://wayland.freedesktop.org/) (libwayland, wayland-scanner) and
  [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols), MIT license.
- [xkbcommon](https://xkbcommon.org/), for keymaps.
- [minigbm](https://chromium.googlesource.com/chromiumos/platform/minigbm/) (ChromiumOS), the gralloc
  whose handle layout the dmabuf import follows.
- [Android Open Source Project](https://source.android.com/) and [LineageOS](https://lineageos.org/):
  SurfaceControl, AHardwareBuffer, the desktop windowing this builds on.
- [Android-x86](https://www.android-x86.org/) and [BlissOS](https://blissos.org/), for Android on PCs.
- [Piperella](https://github.com/Piperella/Piperella-Wayland-Compositor), another Wayland compositor
  hosted on Android (no code taken: it composes every window into one SurfaceView, this one does not).
