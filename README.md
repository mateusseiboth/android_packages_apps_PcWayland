# Linux apps (PcWayland)

The Wayland compositor of LineageOS for PCs. Linux apps running in the containers of
[PcTerminal](../PcTerminal) (`pc-containerd`) connect to it, and **every Linux window becomes its own
Android window**: its own task, freeform in desktop windowing, with Android's caption (title, icon,
minimize, maximize, close), or with no caption at all when the app draws its own title bar (GTK4 and
libadwaita header bars). Nothing is composed into one big surface: each Wayland surface is its own
`ASurfaceControl`, and client buffers go to SurfaceFlinger as they are (dmabufs without a copy).

![Steam, an X11 app, running with the GPU through PcWayland.](docs/screenshots/01-steam-x11.png)

Phase 2 of Linux apps. X11 apps run through xwayland-satellite, and the containers' sound plays on
Android. The clipboard is shared with Android (text and pictures). Text input (IME), drag and drop and
touch are phase 3 (see "Not done yet").

## Usage

- Every graphical app of every container (from the desktop files the containers ship) is an app of
  its own in the launcher's app list and the taskbar's launcher panel, with its name and icon. Click it
  to run it, pin it to the taskbar or drag it to the desktop like any app. Containers are managed in
  Terminal.
- An app's windows open as normal Android windows. The caption's close button asks the app to close
  (it may ask to save first); an app that keeps its window gets it back.
- Apps that draw their own title bar (GTK4, libadwaita: GNOME apps) show only their own: dragging it
  moves the window, its maximize, minimize and close buttons work, and the window edges resize it.
- Apps started from a Terminal shell open their windows the same way: pc-containerd starts every
  command with `WAYLAND_DISPLAY=/run/pc-wayland/wayland-0`.
- X11 apps (VLC 3, older toolkits) work too: pc-containerd runs
  [xwayland-satellite](https://github.com/Supreeeme/xwayland-satellite) as `:0` in every container,
  and it shows each X11 window as a normal Wayland window, so it becomes an Android window like any
  other. Apps started from the launcher get `DISPLAY=:0`, and Qt and GTK fall back to X11 when their
  Wayland plugin is missing.
- Installing or removing an app in a container (`dnf install vlc`, `apt remove ...`) adds or takes away
  its launcher entry within a few seconds.
- Tray icons of the apps (Steam, for one) show in Android's status bar, or at the taskbar's end in the
  single bar layout: a click activates the app or opens its menu, a right click opens the menu, the
  wheel goes to the app (see "System tray").
- Sound: what the apps play comes out of Android's media volume (see "Audio").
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
   configure of 0x0 (the client picks its size) and, to a client with a decoration object
   (`zxdg_toplevel_decoration_v1`: Qt, xwayland-satellite, Chromium and Electron), the mode it asks for:
   server-side when it asks for it or for nothing, client-side when it asks for that (Electron's frameless
   windows, such as VS Code's custom title bar, and Chromium without the system title bar).
2. The first buffer after the ack maps the toplevel. Only now does Android hear of it
   (`NativeCompositor.onWindowMapped`): `WindowHub` starts a `WindowActivity` in a new task
   (`NEW_TASK | MULTIPLE_TASK | NEW_DOCUMENT`, `documentLaunchMode="always"`) with launch bounds of the
   client's size times the density, centered, plus Android's caption above it. A toplevel that had no
   decoration object when it was first mapped, or had asked for client-side, draws its own title bar (GTK4
   and libadwaita never bind `zxdg_decoration_manager_v1`): it is *self-decorated*
   (`WindowInfo.isSelfDecorated`), so its own buttons are the only ones, and gets a
   `SelfDecoratedWindowActivity` instead, with no caption height in its launch bounds (see
   "Self-decorated windows"). A toplevel with a parent (`xdg_toplevel.set_parent`: dialogs, such as
   GTK's transient and modal windows) is started by its parent's Activity, on the parent's display
   (`setLaunchDisplayId`), centered over the parent's task; started from the service, the system would
   put it on the display of whichever of our windows was on top.
3. The Activity's content is a `WaylandView` (a `SurfaceView` above the window). Its `SurfaceControl`
   goes to native code (`ASurfaceControl_fromJava`) and becomes the parent of the window's layers. Its
   size becomes the next configure (logical size = pixels / density); focus, fullscreen and stopped
   (`suspended`, xdg_wm_base 6) become configure states.
4. Title and app id (`set_title`, `set_app_id`) become the task description; the icon is the one the
   app's desktop file names (looked up by app id).
5. Unmapping or destroying the toplevel finishes the Activity. Closing the Activity sends
   `xdg_toplevel.close`; if the client still has the window mapped 1.5 s later, the Activity comes back.
6. `set_fullscreen` uses `Activity.requestFullscreenMode`, `set_minimized` moves the task back
   (`moveTaskToBack`). `set_maximized` moves the freeform task over the display without its bars
   (`AppTask.moveTaskTo`, the window repositioning API) and `unset_maximized` puts it back where it was.
   A window filling those bounds, or a task that is not freeform, gets the `maximized` configure state,
   whoever maximized it; focus gives `activated`. `wm_capabilities` lists fullscreen, maximize and
   minimize.

Popups (`xdg_popup`) and subsurfaces are child layers of their parent's layer in the same Activity.
Popups are kept inside the window with the positioner's flip, slide and resize rules
(`native/core/positioner.cc`); grabbing popups are dismissed by a click outside them.

### Self-decorated windows

Desktop windowing's caption also carries the window's resize edges (WMShell's
`DragResizeInputListener`), so dropping the caption alone would lose resizing. Our frameworks/base
(branch `pc`) adds a manifest property instead: an activity declaring

```xml
<property android:name="org.lineageos.desktop.PROPERTY_SELF_DECORATED" android:value="true" />
```

gets, in its freeform tasks, a window decoration with resize edges, rounded corners and shadows but no
header and no handle, so the content starts at the top of the task bounds
(`DesktopModeCompatPolicy.isTopActivitySelfDecorated`, read with `PackageManager.getProperty` and kept per
component; `DefaultWindowDecoration` picks `NO_CAPTION` for it). `SelfDecoratedWindowActivity` is
`WindowActivity` with that property.

The client's header bar drives the window:

- `xdg_toplevel.move` and `xdg_toplevel.resize` (with its edges) reach the Activity
  (`Scene::onWindowDrag`) while a button is held: the task then follows the pointer
  (`TaskDrag`, bounds from `core/WindowDrag.kt`), one `AppTask.moveTaskTo` at a time, until the button
  is released. The client gets no motion during the drag, only the release. `View.startMovingTask` is a
  stub in this Android (it returns false), and WMShell's own drag path cannot be started by an app.
- With several displays the window stays on its display while the button is held. Android keeps sending
  a drag that crossed onto another display to the window, in its own display's coordinates; a move
  released there puts the task on the display under the pointer (`moveTaskTo` with that display), placed
  through the display topology (`DisplayManager.getDisplayTopology`, `core/DisplayLayout.kt`), the same
  size in dp and kept inside that display.
- Maximize, minimize and fullscreen as above; the client closes its own window.
- The window edges resize the task through WMShell, as for any freeform window.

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
(`axis_value120`, 15 per notch), a touchpad's two-finger scroll (continuous `axis` in logical pixels,
`axis_source` finger, `axis_stop` at the end) and frames. A touch screen finger acts as the left button for now.
Key events send the kernel's scan code (evdev); the xkb keymap is built from Android's layout
(`native/core/keymap.cc`: four levels per key from `KeyCharacterMap`, a fixed table for keys that type
nothing) and compiled with the tree's libxkbcommon. Key repeats are the client's (`repeat_info`).
A locked pointer (`zwp_locked_pointer_v1`) becomes Android pointer capture and relative motion.
A cursor the client names (`wp_cursor_shape_manager_v1` 2, what GTK 4 and Qt 6 use) is Android's own pointer of
that kind (`WaylandView.SHAPE_TYPES`: `PointerIcon.getSystemIcon`), so a Linux window shows the system pointer and
follows the style chosen in Settings > System > Mouse (default, white, with tail). A client that draws its own
cursor surface (`wl_pointer.set_cursor`, GTK 3 and older toolkits) still becomes a `PointerIcon` of its image.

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
Overview with their own title and icon. Every window is a task of PcWayland's package, so the window's
task intent carries its Linux app in `Intent.setIdentifier` (`org.lineageos.pcwayland.app:` and the
shortcut id, matched from the Wayland app_id; the app_id itself when no entry matches). Launcher3's
taskbar keys apps by it (`quickstep/.../taskbar/TaskbarApp.kt`): each Linux app gets its own running
icon, a pinned Linux app lights up only for its own windows, and Close and Manage windows act on that
app's windows only. The list comes from pc-containerd (`list`, then `apps` and
`icon` for each container) and is published only when it changed.

pc-containerd has no change signal, so the service looks again on its own thread
(`core/AppWatch.kt`): `list` every 5 s while a container runs and every 30 s otherwise; `apps` only for
the running containers, for a container seen for the first time and once more right after a container
stops (stopped containers cannot install anything, so their list is remembered). The launcher is
touched only when the list of apps differs from the last one, and a container that could not be read
keeps its entries. The app holds `UNLIMITED_SHORTCUTS_API_CALLS` (a signature permission) so these
updates are not cut by ShortcutManager's daily limit for background apps. Launching asks pc-containerd to `exec` the app's argv (field codes already
removed by the daemon; `core/DesktopExec.kt` parses the Exec line when there is no argv) with the
Wayland environment (`core/Launch.kt`). Only apps the catalog knows run: no argv travels in an intent.

### X11 apps

xwayland-satellite (started by pc-containerd in every container as `xwayland-satellite :0`) runs
Xwayland rootless, acts as its window manager, and is a plain Wayland client of this compositor: every
X11 toplevel is an `xdg_toplevel` (title and `WM_CLASS` as title and app id), menus and tooltips are
`xdg_popup`s, scaling goes through `wp_viewporter` and `wp_fractional_scale_v1`. It needs `xdg_wm_base`
(2 or later), `wl_compositor` (4 or later), `wl_subcompositor`, `wl_shm` and `wp_viewporter`, and it
passes `wl_seat`, `wl_output`, `zxdg_output_manager_v1`, `zwp_linux_dmabuf_v1` (Xwayland's glamor finds
the GPU from the feedback's main device), relative pointer and pointer constraints on to Xwayland. It
uses `zxdg_decoration_manager_v1` (server side here, so it draws no frame of its own) and
`xdg_activation_v1`: an X11 window asking for focus raises its Android task
(`WindowRequest.ACTIVATE`, `ActivityManager.AppTask.moveToFront`). Activation tokens are random, kept
for the newest 64 and work once (`native/core/activation_tokens.cc`).

Its clipboard (`CLIPBOARD`) goes through `wl_data_device_manager` (see "Clipboard"), so copy and paste work
between X11 apps, Wayland apps and Android.

Optional protocols it can use that are not offered: `zwp_primary_selection_device_manager_v1` (the
middle-click selection stays inside each app), `zxdg_exporter_v2` (xdg-foreign: windows of
one app across clients), `zwp_tablet_manager_v2` (tablets) and `wp_linux_drm_syncobj_manager_v1`
(explicit sync), and `wl_drm` (Mesa's old buffer protocol; Xwayland's glamor is expected to take the
GPU from linux-dmabuf's feedback instead, and falls back to drawing in software when it cannot).

### Clipboard

Copy in an Android app, paste in a Linux app (Wayland or X11), and the other way round. Text and pictures
(PNG) travel; anything else a Linux app offers (HTML, files) stays between Linux apps.

```
Android ClipboardManager ◄─► ClipboardSync ◄─JNI─► Selection (native/wl/selection.cc) ◄─► wl_data_device
                                  │                                                          of the apps
                       ClipProvider (pictures)                     xwayland-satellite ◄─► X11 CLIPBOARD
```

- **Android to Linux.** `ClipboardSync` listens for primary clip changes, and also reads the clip each time a
  Linux window gets focus. Text goes as UTF-8, a picture as PNG (other image types are decoded and
  re-encoded). `Selection::setAndroidClip` replaces the selection (a Linux app that held it gets
  `cancelled`) and the keyboard-focused client's `wl_data_device` gets a `wl_data_offer` with
  `text/plain;charset=utf-8`, `text/plain`, `UTF8_STRING`, `TEXT`, `STRING` (or `image/png`). Other clients get
  it when they get focus, as the protocol wants. `wl_data_offer.receive` writes the bytes into the app's pipe
  without blocking the compositor.
- **Linux to Android.** When an app sets the selection, the compositor reads the best format it offers
  (text before picture) through a pipe on the event loop, at most 256 KiB of text (Android's binder carries
  the clip) or 16 MiB of picture, and gives up after 5 seconds. `ClipboardSync` sets it as the primary clip;
  a picture is saved in the cache and served by `ClipProvider` (a content URI the clipboard grants to the app
  that pastes). When the app that copied exits, its last content stays selected for the others.
- **No loops.** A clip set from Linux carries `FROM_LINUX` in its description and is skipped by the listener;
  the compositor also ignores a clip equal to what the selection already holds.
- **Permissions.** `READ_CLIPBOARD_IN_BACKGROUND` (signature|role, granted to this platform-signed app)
  lets it read the clip while an Android app has the focus; without it Android only lets the focused app
  read. `SUPPRESS_CLIPBOARD_ACCESS_NOTIFICATION` hides the "pasted from clipboard" toast for those reads.
  Writing the clip needs nothing. The compositor runs in the Android user of the app (one process per user),
  so it shares that user's clipboard.
- A Linux app may set the selection without having the focus (xclip run from a terminal); an app that
  clears it clears only its own. Limits: not primary selection, no drag and drop (`start_drag` cancels its
  source), no HTML or file lists.

### Audio

Inside every container PipeWire's default sink writes raw PCM, **S16LE, 48000 Hz, stereo interleaved**,
into the FIFO `/run/pc-wayland/audio-out` (`/data/misc/pc-wayland/<user>/audio-out` on Android, next to
`wayland-0`). The service makes it once the folder exists (`mkfifo`, then `chmod 0666`: Android services
run with umask 077 and container users are mapped uids) and replaces anything else found at that path.
One thread (`AudioOut`) keeps the FIFO open for reading and writing (a writer may come and go without an
end of file, and a writer never waits for a reader), shrinks the pipe to 16 KiB (about 85 ms) so a
writer is never far ahead, and hands whole frames to `AudioPlayer`: an `AudioTrack` with
`USAGE_MEDIA`/`CONTENT_TYPE_MUSIC`, low latency mode and a 60 ms buffer (or Android's minimum when
larger). A gap of 200 ms pauses the track (a silent source makes no underruns), 5 s of quiet release
it, and new data starts it again (`core/AudioOut.kt`: format, frame cutting, idle policy).

### Opening links and files

The X11 bundle's `xdg-open` (`x11/xdg-open`, a shell script at `/run/pc-x11/bin/xdg-open`; pc-containerd
also sets `BROWSER` to it, so the distro's xdg-utils and Python's `webbrowser` fall back to it) writes one
line per request into the FIFO `/run/pc-wayland/open` (`/data/misc/pc-wayland/<user>/open`, made like
`audio-out`): the caller's `$HOME`, a tab, then a URL or an absolute path with links resolved, at most
4000 bytes (one atomic pipe write). `OpenRequests` reads it on its own thread; `core/OpenRequest.kt`
parses each line:

- `http`, `https` and `mailto` URLs open with `ACTION_VIEW` in Android's default app (the browser). Other
  schemes are refused: the compositor runs as the system uid, which reaches components ordinary apps cannot.
  A sign-in page a Linux app opens reaches the Android browser, and its redirect to `127.0.0.1` comes back to
  the app (containers share Android's network).
- A path (or `file://` URL) inside `/home/<user>`, the shared home, is Android's storage: the document
  `primary:<path>` of `com.android.externalstorage.documents`. A folder opens in Files (DocumentsUI's
  `ACTION_VIEW` of `vnd.android.document/directory`); a file opens in the app of its type, through
  `OpenProvider`. The system uid may not grant URI permissions (`UriGrantsManagerService`), so that provider
  is exported and serves only random tokens made for one request each (the last 64), read only, reading the
  file through the storage provider. Paths outside the home are refused by the script.

A failure (no app for it, a missing file) shows a toast. The script's exit codes follow xdg-utils: 2 for a
missing file, 3 when the FIFO is missing, 4 when refused or nobody reads it for 5 s.

### System tray

```
 container: app ──D-Bus──► pc-tray ──pc_tray_v1──► compositor ──JNI──► TrayHub ──Messenger──► SystemUI
            StatusNotifierItem, dbusmenu           native/wl/tray.cc   TrayService            desktop/tray
            app ──X11──► pc-tray-x11 ──pc_tray_v1──► (the same)
            XEMBED
```

- **pc-tray** (`x11/pc-tray`, in the X11 bundle; pc-containerd starts it with the session) is the
  session bus's `org.kde.StatusNotifierWatcher` and its host. It reads each app's StatusNotifierItem and
  its `com.canonical.dbusmenu` menu, finds the icon (the app's own folder, the icon themes, Flatpak's
  exports, a Flatpak app's own home as in Steam, or the pixels the app sends) and hands it all to the
  compositor. Every call to an app is asynchronous; it connects again when the compositor restarts.
- **pc-tray-x11** (`x11/pc-tray-x11`, another piece of the session) is the same for old X11 apps that only
  know the freedesktop System Tray (XEMBED): it owns `_NET_SYSTEM_TRAY_S0` on the container's X server.
  Each icon window (24 at most, up to 128 pixels) is embedded in a container window redirected with
  Composite, and its picture is read when Damage tells it changed, five times a second at most. The
  containers live in one host window that nothing is ever drawn in: xwayland-satellite gives it a surface,
  but without a buffer the compositor announces no window. Clicks and the wheel are sent to the innermost
  window that takes core button events or, for an app on XInput 2 (GTK 3), made with XTEST over the icon.
  It connects only while an X server runs, and again when one comes back. If it goes away the icons return
  to the root unmapped.
- **`pc_tray_v1`** (`protocol/pc-tray-v1.xml`, ours): an item per icon, applied on commit, the icon in a
  sealed memfd; clicks, the wheel and the menu's events come back. The compositor caps text, menu
  entries and depth, icon bytes and pixels, and items per client (`native/core/tray_state.h`).
- **`TrayHub`** decodes the icons off the main thread into bitmaps of at most 48 pixels and
  **`TrayService`** gives the items to SystemUI, which binds it in the person's user and holds the
  signature permission `org.lineageos.pcwayland.permission.TRAY`. Both sides talk by Messenger with the
  values of `TrayContract` (SystemUI's copy is `LinuxTrayContract`: change both together). At most 24
  items and 400 menu entries travel in a message, sent at most every 50 ms.
- **SystemUI** (`frameworks/base`, `com.android.systemui.desktop.tray`) limits everything again and shows
  the icons left of the status icons. Up to five show; passive ones and the rest are behind an arrow. An
  item that is only a menu, as libappindicator's (no `Activate`), opens its menu on a click.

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
| zxdg_output_manager_v1 | 3 |
| wl_data_device_manager (clipboard; no drag and drop) | 3 |
| xdg_wm_base | 6 |
| zxdg_decoration_manager_v1 (the client's mode until mapped, then fixed) | 1 |
| zwp_linux_dmabuf_v1 (with feedback) | 4 |
| wp_presentation | 1 |
| wp_viewporter | 1 |
| wp_fractional_scale_manager_v1 | 1 |
| zwp_relative_pointer_manager_v1 | 1 |
| zwp_pointer_constraints_v1 (locked; confined is accepted, never active) | 1 |
| xdg_activation_v1 (raises the window's task) | 1 |
| pc_tray_manager_v1 (ours, for pc-tray) | 1 |

The XML files are in `protocol/` (wayland-protocols 1.50, see `protocol/SOURCE`; `pc-tray-v1.xml` is
ours); the core protocol comes from `external/wayland`.

## Code

| Path | What |
| --- | --- |
| `native/core` | Plain C++: regions, xdg configure/ack rules, popup positioning, scale math, keymap text, formats and modifiers, minigbm handle, dmabuf checks, shm copy damage, cursor pixels, socket, task queue |
| `native/wl` | The Wayland server: surfaces and subsurfaces, xdg-shell, decorations, seat, outputs and friends, linux-dmabuf; `Scene` is what it asks of Android |
| `native/android` | The `Scene` on Android (`Presenter`), buffer import, EGL formats, the compositor thread, JNI |
| `core/` | Plain Kotlin: pc-containerd client and JSON, Exec lines, shortcut plan, app watch, key layouts, pointer mapping, launch bounds, window drags, SVG icons, audio format and idle policy |
| `src/` | Android: `NativeCompositor`, `WindowHub`, `WindowActivity`, `SelfDecoratedWindowActivity`, `TaskBounds`, `TaskDrag`, `WaylandView`, `KeyboardLayouts`, `ShortcutSync`, `AppCatalog`, `LaunchActivity`, `AppsActivity`, `CompositorService`, `AudioOut`, `AudioPlayer`, `TrayHub`, `TrayService`, `ClipboardSync`, `ClipProvider` |
| `x11/` | The X11 bundle every container gets (`build_bundle.sh`) with `pc-tray` and `pc-tray-x11`, the tray of the container's session |

## Tests

```sh
make -C native test         # 132 C++ tests: core units, and the server driven by a real Wayland client
make -C native memcheck     # the same under valgrind (leaks and invalid accesses fail)
core/run_tests.sh           # 91 JUnit tests of core/ (external/kotlinc, JUnit from prebuilts)
python3 -m unittest discover -s tests   # UI strings: both languages, placeholders, no em dash
tools/typecheck_native.sh   # native/ for Android (NDK clang + the tree's newer headers), syntax only
tools/typecheck.sh          # Kotlin against a previous build's framework.jar and core-libart.jar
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
- `frameworks/base` (branch `pc`): `org.lineageos.desktop.PROPERTY_SELF_DECORATED` in
  `DesktopModeCompatPolicy` and WMShell's `DefaultWindowDecoration`. Without it a self-decorated window
  shows Android's caption above its own title bar.

### SELinux

The device runs permissive. Enforcing needs, at least: a type for `/data/misc/pc-wayland` and its
socket that `system_app` can create and the container processes can connect to; `system_app` connecting
to `pc_containerd`'s socket; SurfaceFlinger (and the HWC and allocator) using the app's dmabuf and memfd
fds (`fd use` on `system_app`, the client's `dmabuf_heap_device`/GPU buffer types and `appdomain_tmpfs`);
`system_app` reading `/dev/dri/renderD*` attributes (for the main device number); `system_app` creating,
reading and writing the `audio-out` and `open` FIFOs there and the container processes writing them; the clipboard's pipes
(fds passed over the socket: `fd use` and `fifo_file` read and write between `system_app` and the containers'
processes) and `system_app` reading Android's clipboard in the background.

## Not done yet (phase 3)

Clean places to add them:

- **Text input / IME**: `zwp_text_input_v3` next to the seat (`native/wl/seat.cc`); the Activity's
  `onCreateInputConnection` would feed it.
- **Drag and drop**: `native/wl/selection.cc` serves the clipboard; `start_drag` cancels its source. The
  primary selection (`zwp_primary_selection_device_manager_v1`) would sit next to it.
- **Audio input** (microphone) and per-app volume: only one output stream, the containers' default sink.
- **Touch** (`wl_touch`), tablets, pointer gestures, `zwp_confined_pointer_v1` activation,
  `linux-drm-syncobj-v1` (explicit sync), multi-plane
  (YUV) dmabufs, `wl_surface` buffer transforms other than normal.
- **Sound from Steam games**: a game installed through Steam played no sound on a PC. Steam's runtime
  (pressure-vessel, Proton) may not reach the containers' default sink that feeds the audio FIFO;
  to check what it opens and route it there.

## Limits

- Launcher: about 120 Linux apps at most (eight holder activities times ShortcutManager's limit).
- Decorations: the mode is fixed when a window is first mapped (the Activity, with or without a caption, is
  chosen then); a later `set_mode` is answered with the mode it has. KDE's `org_kde_kwin_server_decoration`
  is not offered: GTK 3 announces it only when a window is realized and drops it with the surface when the
  window is hidden, so a window shown again would come back with no title bar at all. GTK 3 apps keep
  drawing their own, as self-decorated windows.
- xdg-open: programs that open links through GIO (`gtk_show_uri`, `g_app_info_launch_default_for_uri`)
  look for a desktop file handling the scheme, so without a Linux browser they may not reach it.
- Taskbar: a window's app is fixed when it opens. An app that changes its app_id after mapping keeps
  the first one there.
- Icons: PNG and SVG (drawn by `core/Svg.kt` and `SvgRenderer`: paths, basic shapes, groups,
  transforms, fill and stroke, opacity, linear and radial gradients). Group opacity is applied per
  shape, a radial gradient's focus is ignored, and `use`, clip paths, masks, filters, patterns and text
  are skipped. XPM icons show a letter tile.
- A self-decorated window moves and resizes through one task move request at a time (each is a shell
  transition), so it follows the pointer less smoothly than a caption drag. Whether a window is
  self-decorated is decided when it is first mapped; a client that drops its decoration object later
  keeps Android's caption. A maximized window is one whose bounds equal the display without its bars
  as the app computes them.
- Only one output (the default display); a window that moves to another display keeps its scale.
- Audio: one FIFO for every container of the user. Two containers playing at once interleave their
  writes instead of mixing; the stream format is fixed (S16LE, 48 kHz, stereo).
- Needs a device to validate: dmabuf import through minigbm on real GPUs (AMD, Intel, virtio-gpu),
  SurfaceFlinger and HWC with imported buffers, pointer capture, the caption close flow, keyboard layouts,
  X11 apps through xwayland-satellite, the audio FIFO and its latency, the system tray.
- Tray icons keep the app's own colors, so one made for a light panel may be hard to see on a dark bar.
  Menu icons and keyboard shortcuts are not shown.
- The menu of an XEmbed icon is the app's own X11 window: it opens over the app's window or the X11 window
  last used, or as a window of its own, not next to the icon. Balloon messages of XEmbed icons are not shown.

## License

Apache License 2.0, see [LICENSE](LICENSE). Copyright 2026 Mateus Seiboth. Third-party code keeps its own
license (see Credits).

## Credits

Built on the work of these projects, with thanks:

- [Wayland](https://wayland.freedesktop.org/) (libwayland, wayland-scanner) and
  [wayland-protocols](https://gitlab.freedesktop.org/wayland/wayland-protocols), MIT license.
- [xkbcommon](https://xkbcommon.org/), for keymaps.
- [libffi](https://sourceware.org/libffi/), MIT license, used by libwayland_server.
- [xwayland-satellite](https://github.com/Supreeeme/xwayland-satellite) by Supreeeme (Shawn Wallace),
  Mozilla Public License 2.0: what lets X11 apps run (no code taken; this compositor only offers the
  protocols it uses).
- [Xwayland](https://gitlab.freedesktop.org/xorg/xserver) of the X.Org server, MIT/X11 license: the X
  server xwayland-satellite runs in the containers.
- [StatusNotifierItem](https://www.freedesktop.org/wiki/Specifications/StatusNotifierItem/) (KDE,
  freedesktop.org) and Canonical's dbusmenu, the D-Bus interfaces pc-tray speaks (no code taken), and
  [systemd](https://systemd.io)'s sd-bus, LGPL 2.1 or later, the library it uses.
- freedesktop.org's [System Tray](https://specifications.freedesktop.org/systemtray-spec/) and
  [XEMBED](https://specifications.freedesktop.org/xembed-spec/) specifications, which pc-tray-x11 implements
  (no code taken), and [XCB](https://xcb.freedesktop.org/), MIT/X11 license, the library it uses.
- [PipeWire](https://pipewire.org), MIT license: the audio inside the containers that writes the
  audio-out FIFO.
- [minigbm](https://chromium.googlesource.com/chromiumos/platform/minigbm/) (ChromiumOS), the gralloc
  whose handle layout the dmabuf import follows.
- [Android Open Source Project](https://source.android.com/) and [LineageOS](https://lineageos.org/):
  SurfaceControl, AHardwareBuffer, the desktop windowing this builds on.
- [Android-x86](https://www.android-x86.org/) and [BlissOS](https://blissos.org/), for Android on PCs.
- freedesktop's [Wayland core protocol](https://wayland.freedesktop.org/docs/html/apa.html) (`wl_data_device`)
  is what the clipboard speaks; no code taken.
- [Piperella](https://github.com/Piperella/Piperella-Wayland-Compositor), another Wayland compositor
  hosted on Android (no code taken: it composes every window into one SurfaceView, this one does not).
