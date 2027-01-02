# Linux apps (PcWayland)

The Wayland compositor of LineageOS for PCs. Linux apps running in the containers of
[PcTerminal](../PcTerminal) (`pc-containerd`) connect to it, and **every Linux window becomes its own
Android window**: its own task, freeform in desktop windowing, with Android's caption (title, icon,
minimize, maximize, close), or with no caption at all when the app draws its own title bar (GTK4 and
libadwaita header bars). Nothing is composed into one big surface: each Wayland surface is its own
`ASurfaceControl`, and client buffers go to SurfaceFlinger as they are (dmabufs without a copy).

![Steam, an X11 app, running with the GPU through PcWayland.](docs/screenshots/01-steam-x11.png)

Phase 2 of Linux apps. X11 apps run through xwayland-satellite, and the containers' sound plays on
Android. The clipboard is shared with Android (text, pictures and files), and so are drag and drop; middle-click
paste works between Linux windows. Touch screens, touchpad gestures and pens (pressure and tilt) reach Linux
apps, and Android's keyboard types into them (text input). Linux windows open on any of Android's displays, and a
Linux screen reader (Orca) can run in a container.

## Usage

- Every graphical app of every container (from the desktop files the containers ship) is an app of
  its own in the launcher's app list and the taskbar's launcher panel, with its name and icon. Click it
  to run it, pin it to the taskbar or drag it to the desktop like any app. Containers are managed in
  Terminal.
- An app's windows open as normal Android windows. The caption's close button, Alt+F4, the taskbar and Overview
  ask the app to close (it may ask to save first); the window stays up until the app closes it. An app that does
  not answer in 8 s gets a "not responding" dialog: Close app ends it, Wait asks again.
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
  AltGr included); changing it there changes it for the Linux apps. Ctrl+Space (Ctrl+Shift+Space for the
  previous one) switches the language in a Linux window too, as in an Android field (#468). With a layout that
  has no Latin letters (Russian, Greek), Ctrl+N, Ctrl+Q and the other shortcuts still work: the apps find them in
  a US layout the keymap carries as its second group, as GNOME and KDE do with "us,ru".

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
   client's size times the density, centered in the display's work area (without the status bar and the taskbar,
   so every edge and its resize handle can be reached), plus Android's caption above it. The `configure_bounds` a
   client gets is that work area too, in logical units (`DisplaySync` sends it with each display), so a client
   that picks its own size (Chromium takes the bounds less a margin) fits in it. A toplevel that had no
   decoration object when it was first mapped, or had asked for client-side, draws its own title bar (GTK4
   and libadwaita never bind `zxdg_decoration_manager_v1`): it is *self-decorated*
   (`WindowInfo.isSelfDecorated`), so its own buttons are the only ones, and gets a
   `SelfDecoratedWindowActivity` instead, with no caption height in its launch bounds (see
   "Self-decorated windows"). A toplevel with a parent (`xdg_toplevel.set_parent`: dialogs, such as
   GTK's transient and modal windows) is started by its parent's Activity, on the parent's display
   (`setLaunchDisplayId`), centered over the parent's task; started from the service, the system would
   put it on the display of whichever of our windows was on top. `zxdg_imported_v2.set_parent_of` (xdg-foreign,
   GTK and Qt dialogs of another process or of a portal) takes the same path (`XdgToplevel::setParentToplevel`), so
   an imported parent makes the child a dialog of the exported toplevel. A dialog that asked for `xdg_dialog_v1.set_modal`
   and is mapped blocks its parent: the parent's pointer, touch, wheel and keys are dropped (a click or touch there
   raises the dialog) and giving the parent the focus brings the dialog forward (`Server::modalOf`).
3. The Activity's content is a `WaylandView` (a `SurfaceView` above the window). Its `SurfaceControl`
   goes to native code (`ASurfaceControl_fromJava`) and becomes the parent of the window's layers. Its
   size becomes the next configure (logical size = pixels / density); focus, fullscreen and stopped
   (`suspended`, xdg_wm_base 6) become configure states. A client that acks the configure carrying the
   window's size and still commits another (a minimum size, a terminal's character grid, an app or an
   X11 window resizing itself) is reported (`onWindowSized`); after 300 ms with that size and no drag,
   `TaskFit` resizes the freeform task by the difference (`AppTask.moveTaskTo`, top left corner kept), so
   the frame matches the content instead of showing a black band at the right and bottom. Maximized and
   full screen windows are left alone.
4. Title and app id (`set_title`, `set_app_id`) become the task description. The icon is the one the app gave the
   window with `xdg_toplevel_icon_v1` while it has one (AppImages, Wine and Proton games, Python, Java and Electron
   apps whose app id matches no desktop file): a name that a desktop file of the catalog uses as its `Icon=` (or as
   its id) shows that file's icon, else the largest of the shm buffers it added, copied when it is added because the
   client may free the buffer (up to 512 pixels, scaled to 256 for the task). `set_icon` is applied on the next commit;
   a null or empty icon puts the desktop file's icon back, looked up by app id. The app's own icon wins over the
   desktop file's, as the protocol describes the reset.
   While a client's `zwp_keyboard_shortcuts_inhibitor_v1` is active (its window has the keyboard) the Activity turns
   on Android's keyboard capture (`WindowManager.LayoutParams.setKeyboardCaptureEnabled`, permission
   `CAPTURE_KEYBOARD`, normal level): Alt+Tab, Meta and Ctrl+Alt reach the app, as virtual machine and remote desktop
   windows want. Capture ends with the inhibitor, when the window loses the keyboard or is destroyed; if the system
   turns it off the client gets `inactive` until the window has the keyboard again. A long press of Esc is the
   system's way out (it closes the task).
5. Unmapping or destroying the toplevel finishes the Activity. A user close never removes the task first:
   `WindowActivity` declares `org.lineageos.window.PROPERTY_HANDLES_CLOSE_REQUEST`, so frameworks/base
   (`AppCloseRequest`, used by Shell's `DesktopTasksController.closeTask` and `ActivityTaskManagerService.removeTask`)
   broadcasts `org.lineageos.window.action.CLOSE_REQUESTED` with the task id to `CloseRequestReceiver` (exported,
   guarded by `MANAGE_ACTIVITY_TASKS`: Shell sends it from SystemUI, which is not the system uid), and
   `WindowHub` sends `xdg_toplevel.close` (WM_DELETE_WINDOW for X11 through xwayland-satellite). Window and task stay
   until the client unmaps; a dialog it opens over the window (a save prompt) counts as its answer. After 8 s of
   silence `WindowActivity.showNotResponding` (a glass dialog, `Theme.PcWayland.GlassDialog`) offers Close app
   or Wait. Close app asks the compositor for the client's host pid (`nativeAskClientPid`) and sends pc-containerd's
   `kill`: SIGTERM, SIGKILL after 2 s. When the client is xwayland-satellite (the daemon says `x11`, and never ends
   it) the X11 app is found by the window's title and class with `pc-x11-kill` (the X11 bundle, reads `_NET_WM_PID`),
   run in the container with `exec`. Then `nativeForceClose` drops the window. When the system itself removes a task (package update, stopped user), the client is asked to close
   and a window it keeps comes back 1.5 s later.
6. `set_fullscreen` uses `Activity.requestFullscreenMode`; one that comes before the window is mapped (SDL, Wine and
   xwayland-satellite ask that way) is kept and applied once the Activity is up. `set_minimized` moves the task back
   (`moveTaskToBack`). `set_maximized` moves the freeform task over the display without its bars
   (`AppTask.moveTaskTo`, the window repositioning API) and `unset_maximized` puts it back where it was.
   A window filling those bounds, or a task that is not freeform, gets the `maximized` configure state,
   whoever maximized it; focus gives `activated`. `wm_capabilities` lists fullscreen, maximize and
   minimize.

Subsurfaces are child layers of their parent's layer in the same Activity. Popups (`xdg_popup`: menus, combo box
lists, tooltips) go past the window's edges, as on a Linux desktop (see "Popups outside the window"); without the
display's popup overlay they are child layers too, kept inside the window. Either way the positioner's flip, slide and
resize rules place them (`native/core/positioner.cc`), and grabbing popups are dismissed by a click outside them.

### Popups outside the window

A task crops everything under it, so a popup that stays a child of the window's layer is cut at the window's edges
(a long context menu scrolls, a combo box list or a tooltip is cut or pushed inside). Each display therefore gets
one *popup overlay* (`PopupOverlays.kt`), added the first time a Linux window on it reports its place:

- The mechanism: an application overlay window (`TYPE_APPLICATION_OVERLAY`, through a window context of the
  display), full screen, never focusable, with a `SurfaceView` whose layer becomes the parent of popup layers
  (`Presenter::attachOverlay`). The system uid may add one without the person's overlay permission and without the
  "displaying over other apps" notification (`PhoneWindowManager.checkAddPermission`, `Session`), and it is marked a
  trusted overlay (`LayoutParams.setTrustedOverlay`, `INTERNAL_SYSTEM_WINDOW`), so the apps under it keep their
  touches. Its layer sits above the apps and below the input method, the status bar and the taskbar. Reparenting a
  layer to the display's root is not open to an app (only system_server holds the display areas' layers), and a
  panel window of the Activity (`TYPE_APPLICATION_PANEL`) is cropped by the task like the Activity, so neither was
  an option.
- Where: `WaylandView` sends its content's place in the overlay and the display's work area around it
  (`nativeSetPopupPlace`) when its surface comes, on layout, on configuration and display changes, and before
  each click or hover enter (a moved task does not always lay out again). The positioner then constrains popups
  to the work area instead of the window (`Scene::popupBounds`), in window coordinates, so they may sit past its
  edges.
- Showing: the root surface of each popup of the toplevel is parented to the overlay at the window's place plus its
  own (`NodeState::isPopup`, `windowX`/`windowY`); nested popups and subsurfaces ride inside it. A new place
  moves them with the window; a window that goes off screen takes them off screen.
- Input: the overlay takes input only where popups are (`AttachedSurfaceControl.setTouchableRegion`, from the
  presenter's `onPopupArea` after each frame), or over the whole display while a popup holds a grab. Each event is
  moved into the popup's window coordinates and handed to that window's `WaylandView`, which sends it on as if it had
  happened there: the seat finds the popup past the window's edge, and a click anywhere else during a grab dismisses
  it (the click is not passed on, as on GNOME). The overlay never takes focus, so the window keeps the keyboard and
  the menu's keys work. The pointer over a popup is the one its client asked for.
- Fallback: when the overlay cannot be added (it is logged) or `debug.pcwayland.popups_inside` is `true`, nothing
  changes: popups stay children of the window, inside it. Popups placed past the edge while an overlay goes away
  come back inside the window, cut.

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
- A move released at the left or right edge of the display (the 44dp strip of the WM Shell's
  `desktop_mode_transition_region_thickness`) takes that half of the work area (the display without the status
  bar and taskbar); released in the top center fifth (`desktop_mode_fullscreen_region_scale`, as tall as the
  status bar) it maximizes through the same path as the client's maximize request, so the client hears the
  state and a restore goes back to where the window was before the drag. This is what the shell's own drag
  snapping does for windows with Android's caption, which `moveTaskTo` skips. A resize never snaps; the
  decision is `core/WindowSnap.kt`.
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
- **YUV (NV12, P010)**: offered only with the modifiers the GPU's EGL lists for them (external-only ones
  included: SurfaceFlinger samples YUV as an external texture), so a GPU that cannot sample them never gets
  video decoded into them. Chrome for Linux lists its VA-API decoders only when the compositor offers NV12.
  Both planes travel in the handle (`AHARDWAREBUFFER_FORMAT_Y8Cb8Cr8_420` and `YCbCr_P010`), plane sizes
  as minigbm counts them, and a chroma plane at an offset must sit in the luma's dmabuf (Mesa reads it from
  there). Wayland says nothing about YUV colors, so the dataspace (minigbm's metadata, for Mesa's
  conversion, and the layer's) is a guess as video players make it: BT.709 from 1280x720, BT.601 below,
  BT.2020 for P010, limited range (`dataSpaceOf` in `native/core/formats.cc`).
- **wl_shm**: damaged rects are copied into one of four `AHardwareBuffer`s per surface; a buffer written
  frames ago also gets what changed since (`native/core/slot_damage.cc`). The `wl_buffer` is released
  right after the copy.
- Scale: the density is the scale between logical and pixel coordinates. `wp_fractional_scale_v1`
  announces it exactly (1.5 = 180/120) and `wp_viewporter` lets clients draw at that size; integer
  `buffer_scale` clients are scaled with `ASurfaceTransaction_setScale` (`native/core/scale.cc`). The density
  clients get is never below 1 (`ClientDensity` in `core`, applied before the density reaches the compositor):
  under 160 dpi (Scale 80% or 90%, a smaller Display size) a logical unit is one screen pixel, so Linux windows
  keep the size they have at 100% and stay sharp. Shrinking them with the Android UI meant drawing at scale 1
  and letting SurfaceFlinger scale the buffer down, which blurred every Linux app (#670); Chromium and Electron
  also clamp their scale to 1 and skip the viewport destination, so an announced 0.9 drew them twice scaled.
  Apps that should look smaller there can lower their own text scaling (GNOME Tweaks, Fonts, Scaling Factor).
- `wl_surface.frame` callbacks fire when SurfaceFlinger commits the frame (`setOnCommit`);
  `wp_presentation` feedback carries the present fence's time (`setOnComplete`). Windows nobody sees get
  their frame callbacks once a second.

Formats: ARGB8888, XRGB8888, ABGR8888, XBGR8888, RGB565, ABGR2101010, XBGR2101010, ABGR16161616F.
Modifiers: LINEAR for all, plus what the GPU's EGL imports (`eglQueryDmaBufModifiersEXT`) except
modifiers that add compression planes (AMD DCC, Intel CCS), which minigbm's handle cannot carry. The
feedback's main device is the render node of the GPU that drives the panel or the screen
(`vendor.pc.gpu.render_node`, set by the device's `pc-gpu-power.sh`), else the first `renderD*`: on a hybrid laptop
with the NVIDIA card kept for Linux apps (#730) Linux apps draw on the integrated GPU, and on NVIDIA with `DRI_PRIME=1`.

### Input

`WaylandView` turns MotionEvents into `wl_pointer` events (logical coordinates, hit-tested through the
window's surfaces and their input regions), buttons (`BTN_LEFT`...`BTN_EXTRA`), wheel steps
(`axis_value120`, 15 per notch), a touchpad's two-finger scroll (continuous `axis` in logical pixels,
`axis_source` finger, `axis_stop` of both axes in one frame at the end) and frames.
Key events send the kernel's scan code (evdev); the xkb keymap is built from Android's layout
(`native/core/keymap.cc`: four levels per key from `KeyCharacterMap`, a fixed table for keys that type
nothing, and the US layout as Group2 when the layout types letters but no Latin ones, the group Qt and GTK look
shortcuts up in) and compiled with the tree's libxkbcommon. A scan code the selected layout remaps with a `map key`
line (the key left of 1 on ISO keyboards, German Y and Z) gets the remapped key's characters, read from the
keyboard's `KeyCharacterMap` (`getMappedKeyOrDefault`) instead of Generic.kl. Ctrl+Space is not sent to the client:
KeyGestureController switches the language only with keys the focused window leaves unhandled, and the new
layout reaches the client as a new keymap. Key repeats are the client's (`repeat_info`), with Android's
delay and rate (Settings > Keyboard: `key_repeat_timeout`, `key_repeat_delay`, `key_repeat_enabled`). `SettingsSync`
watches them, and a change reaches the open apps at once (`NativeCompositor.nativeSetKeyRepeat`, `Seat::sendRepeatInfo`:
`repeat_info` again to every bound keyboard of version 4 or later; an input method's keyboard grab keeps what it got). Android's system keys never reach the
apps, except Menu (the context menu key) and the media keys (play/pause, next, previous, stop), which go to the
Linux client as their evdev codes and only while its window has the focus (there is no MPRIS bridge). Print Screen
stays with Android too: Android takes it for its screenshot only when the focused window leaves it
unhandled (`KeyGestureController`'s last stage), so `WindowActivity` leaves it to Android.
`CompositorService` is a foreground service (type `specialUse`, a minimum-importance "Linux apps are running"
notification) while a Linux window is open, so Android does not kill it under memory pressure and close every
Linux window. `WindowHub` enters the foreground when the first window maps and leaves it when the last one closes.
A locked pointer (`zwp_locked_pointer_v1`) becomes Android pointer capture and relative motion, and gets no absolute
motion while locked. The hover exit Android sends when capture starts (the mouse reset) is not a pointer leave.
Android also ends the hover before a touchpad's two-finger scroll or pinch and starts it again after, with the pointer
still in place; a hover exit becomes `wl_pointer.leave` only 50 ms later, if no such gesture or hover came first, so
the scroll and the gestures keep their surface.
A cursor the client names (`wp_cursor_shape_manager_v1` 2, what GTK 4 and Qt 6 use) is Android's own pointer of
that kind (`WaylandView.SHAPE_TYPES`: `PointerIcon.getSystemIcon`), so a Linux window shows the system pointer and
follows the style chosen in Settings > System > Mouse (default, white, with tail). A client that draws its own
cursor surface (`wl_pointer.set_cursor`, GTK 3 and older toolkits) still becomes a `PointerIcon` of its image.

**Touch screen.** `InputDevices` tells the compositor whether Android has a touch screen
(`SOURCE_TOUCHSCREEN`) and a stylus, at start and on every device change; the seat's capabilities
gain `touch` only then. Fingers (`TOOL_TYPE_FINGER` on a touch screen) become `wl_touch`
down/motion/up/frame with Android's pointer ids, every batched sample its own frame, in coordinates local
to the surface each finger went down on (subsurfaces included, logical: window pixels over the density, as
with fractional scale). `ACTION_CANCEL` and a window drag started by a finger send `wl_touch.cancel`. A
client that bound no `wl_touch` gets the first finger as the pointer holding the left button, as before
(`Seat::touchDown`). xwayland-satellite binds `wl_touch` once the seat has touch and passes it to
Xwayland, so X11 apps get XInput 2 touch, and Xwayland's own pointer emulation for the others.

**Touchpad gestures** (`zwp_pointer_gestures_v1` 3, `native/wl/gestures.cc`, `TouchpadGestures`):
Android's `CLASSIFICATION_PINCH` becomes a pinch (2 fingers, the scale accumulated from
`AXIS_GESTURE_PINCH_SCALE_FACTOR`, no rotation: Android gives none) and `CLASSIFICATION_MULTI_FINGER_SWIPE`
a swipe (fingers from `AXIS_GESTURE_SWIPE_FINGER_COUNT`, deltas from the fake fingers' centre). Android's
dispatcher sends multi-finger swipes only to trusted windows (the system's navigation gestures), so in
practice they do not reach a Linux window. The two-finger scroll stays `wl_pointer.axis`; its start is
also a hold (begin, then end cancelled once it scrolls), and the down and cancel Android sends when
fingers land during a fling is a hold that ends at once: GTK stops its kinetic scrolling on it.

**Pens** (`zwp_tablet_manager_v2` 1, `native/wl/tablet.cc`): while Android has a stylus, each tablet seat
gets one tablet ("Android stylus") with two tools, the pen and the eraser (`TOOL_TYPE_ERASER`), each with
pressure, tilt and distance. Hover (`ACTION_HOVER_*`) is proximity and motion, contact is down/up,
`getPressure` is pressure (0 to 65535), `AXIS_TILT` and `AXIS_ORIENTATION` become tilt x/y in degrees
(`core/StylusMapping.kt`), `AXIS_DISTANCE` over the device's range is distance, and the barrel buttons
(`BUTTON_STYLUS_PRIMARY`/`SECONDARY`) are `BTN_STYLUS`/`BTN_STYLUS2`. Every batched sample is its own
frame. A pen whose device reports no hover leaves proximity when lifted. A client without a tablet seat
gets the pen as the pointer (contact is the left button, the barrel buttons right and middle). No pad:
Android gives a pad's buttons as keys.

**Text input** (`zwp_text_input_manager_v3` 2, `native/wl/text_input.cc`, `WaylandIme`): Android's input
method (the on-screen keyboard, Gboard, CJK input methods, a hardware keyboard through an input method) types
into Linux apps that use text-input v3: GTK 3 and 4, Qt 6 (`QT_IM_MODULE=wayland` or unset), Chromium and
Electron with `--enable-wayland-ime --wayland-text-input-version=3` (without flags they use v1, below). The text-input focus follows the keyboard
focus. When the focused surface commits an enabled text input, the compositor reports it to its window
(`TextInputReport`): `WaylandView` becomes a text editor (`onCheckIsTextEditor`, `onCreateInputConnection`),
the content hint and purpose become the `EditorInfo` (`core/TextInput.kt`, `TextInputMapping`: email, URL,
numbers, PIN, password, terminal without suggestions; Enter stays a key unless the client offers the submit
action) and Android is asked for the on-screen keyboard (`showSoftInput`: Android shows it or not as for any
app, so not with a hardware keyboard unless Settings says so). The `InputConnection` sends each step of the
input method as one batch closed by `done` with the commit count: `setComposingText` is the preedit,
`commitText` and `finishComposingText` the commit string, `deleteSurroundingText` the client's own Backspace and
Delete keys, one per character (Firefox leaves `delete_surrounding_text` undone and selects the text instead; only
a deletion around a selection goes out as UTF-8 bytes), `performEditorAction` is the submit action or Enter,
`sendKeyEvent` the usual key path. `setComposingRegion` is refused: composing again a word already in the field
would take it out first. The compositor sends the keys of an edit first, any preedit leaving before them, and the
rest (a replacement's commit, the preedit again) once the client answers an `xdg_wm_base.ping` sent after them,
or after 200 ms: GTK applies a `done` at once but queues keys, so a commit sent with them would land first. On a
hardware keyboard, Backspace and Delete with nothing composed go to the client before Android's input method sees
them (`PreImeKeys`), and every key release reaches the client whatever the input method does with it: a release
it kept left the key held, and the client repeated it.
The client's surrounding text answers `getTextBeforeCursor`, `getTextAfterCursor`, `getSelectedText` and
`getExtractedText` (with the preedit inside, as in an `EditText`); its cursor rectangle (surface coordinates
to window pixels) goes to `updateCursorAnchorInfo`, which places the candidates of CJK input methods and a
floating keyboard. `show_input_panel` and `hide_input_panel` show and hide the keyboard. A disable hides it
after 150 ms, so moving from one field to the next keeps it up. One text input is served at a time.

**Text input v1** (`zwp_text_input_manager_v1` 1, `native/wl/text_input_v1.cc`): Chromium and Electron (VS Code,
Slack, Discord, Obsidian) use it with no flags, so their text fields get Android's keyboard and input methods
like the v3 apps, through the same `WaylandIme`. `activate` names the surface (and seat) itself: the text input
is served once that surface, or one inside its tree, has the keyboard, and `enter` goes out then; `deactivate`,
or the surface losing the keyboard, sends `leave`. `commit_state` plays `commit` (the serial it carries is the
one the events send back), `show_input_panel` and `hide_input_panel` show and hide the keyboard, `reset` tells
Android the text changed outside, and with no `set_content_type` the default hints (completion, correction,
capitalization) apply. v1's content purposes are mapped to v3's (date, time, datetime and terminal move up by one
for `pin`). What the input method does goes out as `delete_surrounding_text` and `commit_string`, and the
composing text as `preedit_cursor`, `preedit_styling` (underlined) and `preedit_string`. Enter and Backspace are
real keys from the keyboard (the v1 text input has no submit action, so Android sends its Enter key; the
`keysym` event is not used). `set_preferred_language`, `invoke_action` and the language, text direction and
`modifiers_map` events are accepted and ignored. v1 and v3 apps share the one served text input.

**Wayland input methods** (`zwp_input_method_manager_v2` 1 and `zwp_virtual_keyboard_manager_v1` 1,
`native/wl/input_method.cc`, `native/wl/virtual_keyboard.cc`): an input method running inside the container
(Fcitx5, IBus' Wayland frontend) can serve the Linux apps instead of Android's keyboard. Only one input
method client is served at a time; a second one gets `unavailable`. While one is bound, the enabled text input
of the focused surface goes to it (`activate`, `surrounding_text`, `text_change_cause`, `content_type`, `done`,
then `deactivate` on disable or focus loss) and its `commit_string`, `set_preedit_string` and
`delete_surrounding_text`, closed by `commit`, come back to the app as the text-input events and `done`.
`WaylandIme` and the on-screen keyboard are not used for that field (no `TextInputReport`, `show_input_panel`
is ignored); when the input method client goes away, the field moves back to Android's keyboard. With no input
method client nothing changes. `grab_keyboard`: while the input method holds the grab, the seat's keys (with the
keymap, the repeat info and the modifiers) go to it and not to the app. Keys it does not compose come back
through a `zwp_virtual_keyboard_v1`: the focused client gets the keyboard's own keymap first (Fcitx5 sends
one), then the key and modifier events; the next physical key restores the seat's keymap. Any client may create
a virtual keyboard (the apps of a container are one trust domain), and keys it holds are released when it is
destroyed. `get_input_popup_surface`: the candidate window is a node of the focused window's tree, above the xdg
popups, just below the text cursor (above it when it would leave the window, kept inside it sideways), with
`text_input_rectangle` telling the input method where the text is; it shows only while the input method is
active, never takes the keyboard focus and is hit like any other popup.

To use Fcitx5 in a container: install `fcitx5` with the engines you need (`fcitx5-mozc`, `fcitx5-chinese-addons`,
`fcitx5-hangul`...), leave `GTK_IM_MODULE` and `XMODIFIERS` unset and let apps use text-input v3 (GTK 4 does by
itself; GTK 3 with `GTK_IM_MODULE=wayland`; Qt 6 with `QT_IM_MODULE=wayland` or unset; Chromium and Electron with
`--enable-wayland-ime --wayland-text-input-version=3`), set `WAYLAND_DISPLAY` to the compositor's socket (as for
any Wayland app) and start it with `fcitx5 -d`; its Wayland input method frontend binds `zwp_input_method_v2`.
Stopping Fcitx5 gives the text fields back to Android's keyboard.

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
shortcuts are spread over `AppsActivity` and 39 activity-aliases (`LinuxApps1`...`LinuxApps39`): 600 apps.
`ShortcutSync` finds the holders by asking the package manager for the package's launcher activities, so
holding more takes only more aliases in the manifest. Launcher3 hides all of PcWayland's own launcher activities; other launchers would show them,
and `AppsActivity` is still a plain list of the Linux apps. Running windows show in the taskbar and
Overview with their own title and icon. Every window is a task of PcWayland's package, so the window's
task intent carries its Linux app in `Intent.setIdentifier` (`org.lineageos.pcwayland.app:` and the
shortcut id, matched from the Wayland app_id; the app_id itself when no entry matches). Launcher3's
taskbar keys apps by it (`quickstep/.../taskbar/TaskbarApp.kt`): each Linux app gets its own running
icon, a pinned Linux app lights up only for its own windows, and Close and Manage windows act on that
app's windows only. The list comes from pc-containerd (`list`, then `apps` and
`icon` for each container) and is published only when it changed.

The same name twice in one container (Chromium from Debian and Chromium from Flathub) shows both: the Flatpak
entry gets "(Flatpak)" after its name (`ShortcutPlan.labelOf`), the container's name is added only when the name comes
from more than one container ("Chromium (Flatpak) (arch)"). Each entry has its own id and its own icon file
(`<container>/<desktop id>`). A window finds its entry by the Wayland app_id: the desktop file id first, then
`StartupWMClass`, then the id's last part, so a distro package and its Flatpak, which often share a
`StartupWMClass`, keep their own window icon. pc-containerd looks for an icon first in the folders the entry itself
comes from (Flatpak's exports for a Flatpak entry, the others for the rest) and only then in all of them.

The service follows the desktop files with pc-containerd's `watch_apps` (its `PROTOCOL.md`), on a connection of its
own that stays open (`AppEvents`, `DaemonClient.watchApps`). After the reply every container's `apps` is read once;
then each `apps_changed` event (`files`: a `.desktop` file came, changed or went, coalesced by the daemon over 500 ms;
`started`; `stopped`) reads `apps` again for the container it names, on the shortcut thread (`core/AppWatch.kt`), and
nothing polls. A container never read yet (one created while the watch runs) is read at the next look. When the watch
ends (the daemon restarted) the service polls while it connects again every 5 s (60 s after `io`, no inotify). A daemon
without the watch answers `bad_request`; then polling stays, as before: `list` every 5 s while a container runs and
nothing while none runs (every 30 s while the daemon cannot be reached), started again when a session in a container
says hello on the bridge (`LinuxBridgeService`) or `LaunchActivity` starts a stopped container
(`CompositorService.wakeAppWatch`). Polling asks `apps` only for the running containers, for a container seen for the
first time and once more right after a container stops (stopped containers cannot install anything, so their list
is remembered). The launcher is
touched only when the list of apps differs from the last one, and a container that could not be read
keeps its entries. The app holds `UNLIMITED_SHORTCUTS_API_CALLS` (a signature permission) so these
updates are not cut by ShortcutManager's daily limit for background apps. Launching asks pc-containerd to `exec` the app's command in
its `Path=` folder with the Wayland environment (`core/Launch.kt`): `core/DesktopExec.kt` fills the Exec
template the daemon sends (`apps` version 2, `exec_args`: field codes kept) with the files to open, `%F`/`%U`
as many words, `%f`/`%u` once per file, `%i`/`%c`/`%k` from the entry; with an older daemon it falls back to
the argv without field codes. Only apps the catalog knows run: no argv travels in an intent.

The catalog (`AppCatalog`, `core/CatalogJson.kt`) keeps every entry `apps` lists with `all`: the launcher
entries and the `NoDisplay=true` ones, which have no entry but open files. A window is matched to its app by
`StartupWMClass` first, then the desktop id, then its last dotted part (`core/ShortcutPlan.kt`).
Two desktop files of one container with the same `Exec` are one app under two ids (Google Chrome's RPM ships
`com.google.Chrome.desktop`, `NoDisplay=true`, next to `google-chrome.desktop` for the portal's app id): the
catalog keeps both for matching windows, while the launcher and "Open with" list the app once
(`LinuxApp.commandKey`, `ShortcutPlan.launcherEntriesOf`, `OpenWith.handlersOf`). Two real installs of one app
(a distro package and its Flatpak) keep both entries; the Flatpak one is labelled "(Flatpak)". Labels count
the `NoDisplay` apps too, since "Open with" lists them. `Hidden`, `OnlyShowIn` and `NotShowIn` are applied by
pc-containerd (`XDG_CURRENT_DESKTOP=CapivaOS`).

**What Launcher3 shows of an app.** Each shortcut's extras carry the app's container and id, its actions
(`[Desktop Action]` ids and names), `Keywords`, `Categories` and whether a package installed it
(`ShortcutSync.extrasOf`; Launcher3's `LinuxApps.kt` reads the same keys). Launcher3 then shows the actions
as the app's jump list at the top of its menu (taskbar, All Apps, desktop), each opening through the
`LaunchAction` alias of `LaunchActivity` (permission `ACCESS_SHORTCUTS`, as launchers hold); search also
matches the keywords; the App Library puts the app in Linux apps and in the category its XDG categories name
(Game, Office, Graphics, WebBrowser...). "App info" and "Uninstall" open PcWayland's screens (below).

**Name servers.** Before it runs an app, `LaunchActivity` asks pc-containerd to `start` the container with the
current network's name servers (`NetworkInfo.findDnsServers`, the same choice as PcTerminal's), which rewrites the
container's `/etc/resolv.conf` also when it already runs: a container started by a launcher entry, or left running on
another network, keeps working on a hotspot or a new Wi-Fi. The same request carries the active VPN
(`findVpnNetwork`: netd network id and name servers, same as PcTerminal's), so the app follows the VPN exactly when the
containers' "follow the VPN" switch in Terminal says so, as for an app started from a Terminal shell. It also starts PcTerminal's `NetworkPolicyService` (exported behind the
signature permission `RUN`), which keeps applying VPN changes while the containers run.

**Opening progress.** A click does not leave the person guessing: `LaunchNotice` shows a silent notification
"Opening <app>..." with the app's icon from the click until the app's first window maps (matched by its
app_id like the window's icon, `LaunchProgress`), or for 60 seconds at most. "Starting Linux..." replaces it
while the container comes up. A second click on an app that is still opening starts nothing, unless its desktop
file says `SingleMainWindow=false` (the daemon's `multi_window`, `apps` version 2), or the launch carries files or an
action.

**An app that closes while opening.** `LaunchActivity` starts the container on one connection, then runs each command
with `exec` and `"track":true` on a connection of its own (`DaemonClient.execTracked`) and keeps it open: pc-containerd
answers with a launch id and, when the command ends within 120 s, an `exit` event on that connection with its status,
signal and the end of its stderr (`awaitExit`, PROTOCOL.md). A connection that breaks before then asks `launch_status`
on a new one (waiting up to 10 s). When the command ended with an error (a status other than 0, or a signal) and no
window of the app mapped yet, `LaunchNotice` replaces "Opening <app>..." with "<app> closed while opening", the last
lines of its stderr as the text and a Details button: `LaunchErrorActivity` shows up to 40 lines, selectable, with Copy.
A status of 0 is not an error: launchers such as VS Code's `code` hand over to another process and end at once, and an
app that is already running passes the request to its first copy; the notice then waits for the window as before. An
error after the first window mapped is the app's own business and shows nothing. A daemon that does not follow
launches (no `launch` in the reply) is not waited for.

**Terminal apps.** An entry with `Terminal=true` (htop, vim, mc) is listed too and opens in a new Terminal tab:
`LaunchActivity` starts PcTerminal's `RunActivity` (signature permission `org.lineageos.pcterminal.permission.RUN`)
with the container, the argv and the folder; the tab closes when the program ends.

### Uninstalling

"Uninstall" in Launcher3's menu (and the drop target) opens `UninstallActivity`; "App info" opens
`LinuxAppInfoActivity` (container, package, version, desktop entry, command, Open and Uninstall). Both find
the package with a script run in the container with a pty (`core/LinuxPackages.kt`): `dpkg-query -S`,
`rpm -qf` (then `dnf`, `zypper` or `rpm`), `pacman -Qoq` or `apk info --who-owns` on the desktop file; for
Flatpak apps (`X-Flatpak`) `flatpak info`. After a confirmation naming the package, `Uninstaller` runs
`apt-get remove -y`, `dnf remove -y`, `zypper --non-interactive remove`, `pacman -R --noconfirm` or
`apk del` as root, or `flatpak uninstall -y --noninteractive --system` (root) / `--user` (the container's
user, `FLATPAK_USER_DIR`), with `DEBIAN_FRONTEND=noninteractive`. The notification shows the package
manager's last line while it works; a pty gives no exit status, so success is the package no longer owning
the entry. The launcher is refreshed at once. Entries of the home (`source` `"user"`: Wine, hand-made) have
no package and offer no Uninstall.

### Installing packages

A .deb, .rpm, .flatpakref or .AppImage opened from Android (Files, Chrome's downloads) offers "Install with
Linux": `InstallActivity` takes `application/vnd.debian.binary-package`, `application/x-rpm`,
`application/x-redhat-package-manager`, `application/vnd.flatpak.ref` and `application/vnd.appimage`, and files by
extension for senders that give a generic type. It asks which container when there are several, puts the file
where the container reads it (`FileBridge`, as Open with) and reads the package in the container with a pty
(`core/LinuxInstall.kt`): `dpkg-deb -f` (needs `apt-get`), `rpm -qp` (then `dnf`, else `zypper`), the `Name=` of
the .flatpakref (needs `flatpak`). A container whose distro cannot install the file says so. After a confirmation
naming the package and the container, `Installer` runs, as root, `apt-get install -y`, `dnf install -y`,
`zypper --non-interactive --no-gpg-checks install` or `flatpak install -y --noninteractive --system`, with
`DEBIAN_FRONTEND=noninteractive` and the current name servers, and shows the manager's last line in a
notification. The exit status is printed by a wrapper (`PCEXIT`), so the notification says whether it worked and
the launcher is refreshed. An AppImage is copied to `~/Applications` of the container's user, made executable
(`chmod +x`), and a desktop entry `appimage-<file>.desktop` is written to `~/.local/share/applications`.

### Open with Linux apps

`OpenWithActivity` opens an Android file with a Linux app. Android's chooser reaches it through one
activity-alias per major type (`OpenWithText`, `OpenWithImage`, `OpenWithAudio`, `OpenWithVideo`,
`OpenWithApplication`, `OpenWithFont`, `OpenWithModel`, all disabled in the manifest): `ShortcutSync` turns on
those whose type some Linux app declares in `MimeType=`. Files lists each Linux app on its own
(`LinuxAppsProvider`, `content://org.lineageos.pcwayland.apps/handlers?type=`, permission `ACCESS_SHORTCUTS`)
and names it in `EXTRA_SHORTCUT`. Otherwise the apps for the type (`core/OpenWith.kt`: the type itself, then
`major/*`, then `text/plain` for any text) are offered in a list when there are several.

The file reaches the app as a path of its container (`FileBridge`): a file of the user's storage
(`/storage/emulated/<u>`, `/data/media/<u>`; from Android's storage provider's `primary:` document ids, a
`file://` URI, or the `_data` column Files and MediaStore give) is already `/home/<user>/<path>`. Any other
content URI (another volume, an app's own files) is copied through the storage provider into
`.cache/pc-wayland/open/<random>/` of the storage first (copies older than a week are removed); the Linux app
edits that copy. The sender must be able to read the URI itself (`ComponentCaller.checkContentUriPermission`),
as this app can open any provider; a `file://` URI outside the storage is refused, never read. The read grant
that comes with the intent is `OpenWithActivity`'s and is revoked when the activity is gone, so
`FileBridge.open` opens the file (name, type, descriptor) before the activity finishes and the copy runs
afterwards from that descriptor (#817: files of other volumes failed when the copy started after finishing).

### Games

The game hub (PcGames) lists the Linux games next to the Android ones. `LinuxGamesProvider`
(`content://org.lineageos.pcwayland.games/games`, permission `ACCESS_SHORTCUTS`) gives the launcher entries
whose desktop file has the `Game` category, Steam included, with their id, label and container, and
`content://org.lineageos.pcwayland.games/icon/<id>` gives each one's icon from the catalog. The hub opens a game
through `LaunchAction` with the id in `EXTRA_SHORTCUT`, as launchers do, and its "App info" and "Uninstall"
through `LinuxAppInfoActivity` and `UninstallActivity`.

### X11 apps

xwayland-satellite (started by pc-containerd in every container as `xwayland-satellite :0`) runs
Xwayland rootless, acts as its window manager, and is a plain Wayland client of this compositor: every
X11 toplevel is an `xdg_toplevel` (title and `WM_CLASS` as title and app id), menus and tooltips are
`xdg_popup`s, scaling goes through `wp_viewporter` and `wp_fractional_scale_v1`. It needs `xdg_wm_base`
(2 or later), `wl_compositor` (4 or later), `wl_subcompositor`, `wl_shm` and `wp_viewporter`, and it
passes `wl_seat` (touch included), `wl_output`, `zxdg_output_manager_v1`, `zwp_linux_dmabuf_v1` (Xwayland's
glamor finds the GPU from the feedback's main device), relative pointer, pointer constraints and
`zwp_tablet_manager_v2` (pens) on to Xwayland. Pointer gestures stay with Wayland clients. It
uses `zxdg_decoration_manager_v1` (server side here, so it draws no frame of its own) and
`xdg_activation_v1`: an X11 window asking for focus raises its Android task
(`WindowRequest.ACTIVATE`, `ActivityManager.AppTask.moveToFront`). Activation tokens are random, kept
for the newest 64 and work once (`native/core/activation_tokens.cc`).

Its clipboard (`CLIPBOARD`) goes through `wl_data_device_manager` (see "Clipboard"), so copy and paste work
between X11 apps, Wayland apps and Android.

Optional protocols it can use that are not offered: `zxdg_exporter_v2` (xdg-foreign: windows of
one app across clients) and `wp_linux_drm_syncobj_manager_v1`
(explicit sync), and `wl_drm` (Mesa's old buffer protocol; Xwayland's glamor is expected to take the
GPU from linux-dmabuf's feedback instead, and falls back to drawing in software when it cannot).

### Clipboard

Copy in an Android app, paste in a Linux app (Wayland or X11), and the other way round. Text, rich text (HTML)
and pictures (PNG, JPEG, WebP, GIF) travel, and so do files (see "Files on the clipboard"); anything else a Linux
app offers stays between Linux apps. `wl-copy`, `wl-paste`, CopyQ and cliphist work too (see "Data control").

```
Android ClipboardManager ◄─► ClipboardSync ◄─JNI─► Selection (native/wl/selection.cc) ◄─► wl_data_device
                                  │                                                          of the apps
                       ClipProvider (pictures)                     xwayland-satellite ◄─► X11 CLIPBOARD
```

- **Android to Linux.** `ClipboardSync` listens for primary clip changes, and also reads the clip each time a
  Linux window gets focus. Text goes as UTF-8, rich text as HTML with its plain text (`ClipData` `htmlText`), a
  picture as it is when it is PNG, JPEG, WebP or GIF (any other type is decoded and re-encoded as PNG). `Selection::setAndroidClip` replaces the selection (a Linux app that held it gets
  `cancelled`) and the keyboard-focused client's `wl_data_device` gets a `wl_data_offer` with
  `text/plain;charset=utf-8`, `text/plain`, `UTF8_STRING`, `TEXT`, `STRING` (plus `text/html` for rich text), or
  the picture's own type (`image/png`, `image/jpeg`, `image/webp`, `image/gif`). Other clients get
  it when they get focus, as the protocol wants. `wl_data_offer.receive` writes the bytes into the app's pipe
  without blocking the compositor.
- **Linux to Android.** When an app sets the selection, the compositor reads the best format it offers
  (text before picture, and `text/html` before its plain text) through a pipe on the event loop, at most 256 KiB
  of text or HTML (Android's binder carries the clip) or 16 MiB of picture, and gives up after 5 seconds. A
  copy that offers HTML and plain text is read twice, so the Android clip has both. A picture that comes with
  HTML only to show it (a browser's "copy image") stays a picture. `ClipboardSync` sets it as the primary clip;
  a picture is saved in the cache with its own extension and served by `ClipProvider` (a content URI the
  clipboard grants to the app that pastes). When the app that copied exits, its last content stays selected for the others.
- **No loops.** A clip set from Linux carries `FROM_LINUX` in its description and is skipped by the listener;
  the compositor also ignores a clip equal to what the selection already holds.
- **Permissions.** `READ_CLIPBOARD_IN_BACKGROUND` (signature|role, granted to this platform-signed app)
  lets it read the clip while an Android app has the focus; without it Android only lets the focused app
  read. `SUPPRESS_CLIPBOARD_ACCESS_NOTIFICATION` hides the "pasted from clipboard" toast for those reads.
  Writing the clip needs nothing. The compositor runs in the Android user of the app (one process per user),
  so it shares that user's clipboard.
- A Linux app may set the selection without having the focus (xclip run from a terminal); an app that
  clears it clears only its own. HTML above 512 KiB (with its plain text) is pasted as plain text.

### Data control

`ext_data_control_manager_v1` and `zwlr_data_control_manager_v1` (`native/wl/data_control.cc`; the wlr one is the older
name of the same protocol, from wlr-protocols) give clipboard access to programs with no window, which cannot take
the keyboard focus the other protocols ask for: `wl-copy` and `wl-paste` (neovim and tmux use them), CopyQ,
cliphist, KDE Connect. Their devices see the clipboard and the primary selection whoever has the focus. What they
set goes through `Selection` and `PrimarySelection` like any other app's, so a `wl-copy` text reaches Android's
clipboard and the other Linux apps, an Android copy is offered to them, and the middle-click selection is shared
both ways (the primary selection never reaches Android). One implementation serves both protocols through a
table of the generated calls; the sources of every protocol sit behind `DataSource` (`native/wl/data_source.h`).

### Primary selection

`zwp_primary_selection_device_manager_v1` (`native/wl/primary_selection.cc`, GTK and Qt's middle-click paste): what
a Linux app selects is offered to the focused Linux window, which pastes it with the middle button. It stays
between Linux windows: selecting text is not copying it, so it never reaches Android's clipboard (copy with Ctrl+C
for that). Like the clipboard, a client that clears the selection clears only its own.

### Files on the clipboard

Copy files in an Android file manager (several items, or an item of the storage, Downloads or Media documents) and
paste them in a Linux file manager, and the other way. Android to Linux: `ClipboardSync` turns each URI into its
path in the shared home (`FileBridge`: a file of the storage stays, anything else is copied into
`.cache/pc-wayland/open`), and the selection offers `text/uri-list` and `x-special/gnome-copied-files` (GTK
file managers). Which container's home: the one of the Linux window that has the focus (its app's user), else
`/home/user`. Linux to Android: a copied `text/uri-list` (`ClipKind.Files`) becomes a clip of links
(`OpenProvider`, a file of the storage at its document), which any Android app can paste; a list with no file of
the storage is pasted as text, the paths. A picture copied in an app stays a picture.

### Drag and drop

Drags run on Android's own drag and drop (`View.startDragAndDrop` with `DRAG_FLAG_GLOBAL`), so they cross windows,
displays and the Linux/Android line. `native/wl/dnd.cc` is the Wayland side (`wl_data_device.start_drag`, enter,
motion, leave, drop, `wl_data_offer.accept`, `set_actions`, `finish`, and the source's `target`, `action`,
`dnd_drop_performed`, `dnd_finished`); `LinuxDrag.kt` is Android's.

- **Android to Linux.** Every Linux window listens (`LinuxDragTarget`). Where the drag is goes to the compositor,
  which finds the surface under it and gives its client an offer: text (`text/plain;charset=utf-8` and the
  usual aliases) and, for files or `text/uri-list`, `text/uri-list`. A drag that lends its URIs
  (`DRAG_FLAG_GLOBAL_URI_READ`, read from `ACTION_DRAG_STARTED`: Files, DocumentsUI) carries files whatever their
  type says (a `.txt` is `text/plain`), so `text/uri-list` comes first and the text is the files' paths. Android
  hands the data over only at the drop: text as it is, files as paths in the shared home (as the clipboard does),
  and the compositor serves them to the app's `receive`. A `receive` made before the drop (Chromium and Electron
  read the data as soon as the drag enters) keeps its pipe open until the drop fills it; leaving the window or
  ending the drag elsewhere closes it empty. The action is the first of copy, move, ask that both sides allow (the
  app's preferred one first).
- **Linux to Android and Linux.** `start_drag` makes the compositor read the text and the file list from the app
  (as the clipboard does) and ask Android for a global drag, with a small tag under the pointer. The mouse button
  then belongs to Android: the app sees it released and the pointer gone. Over another Linux window the drag
  is the app's own (its MIME types, the data read from the source when the target asks); an Android app that
  takes the drop gets the text and the files (links through `OpenProvider`). The source hears `target`,
  `action`, `dnd_drop_performed`, `dnd_finished` or `cancelled`.
- **The drag icon.** The surface the app gives to `start_drag` (GTK's row or file icon, a thumbnail) takes the
  `wl_data_device` icon role, and its buffer is read at each commit (shm only, up to 1024 px a side) with its hotspot
  from the `attach` offsets. The drag starts once the first buffer is there (at most 250 ms after `start_drag`)
  and its shadow is that picture at the size the app drew it, scaled by the density of the window's display
  (`DragIcon`, `LinuxDragSource`). Because the Android drag begins at once and its shadow is the system's, the icon
  follows the pointer over other Linux windows, Android windows and other displays alike. An app with no icon, a
  dmabuf icon or a larger one keeps the small tag.
- Limits: an icon that changes during the drag is not redrawn; files outside the shared home are not
  offered to Android apps; an Android drag shows Linux windows only text and files; a drop's files are copied
  into the storage when they are not in it (as "Open with" does), which can take a while.

### Several displays

Each Android display is a `wl_output` of its own (and a `zxdg_output_v1`): its size, density, refresh rate, name
(`android-<id>`) and place in Android's display topology (the logical position, in dp). `DisplaySync` sends them
as displays come, change and go; a Linux window shows on the display its Activity is on (`onMovedToDisplay`:
moving the window, or its task, to another monitor moves the Linux window too). The window's surface gets
`wl_surface.enter` and `leave` for the outputs of its display, its preferred buffer scale and fractional scale,
a size in that display's logical coordinates (xdg_toplevel configure and configure_bounds), its input is
scaled by that display's density, and `wp_presentation` feedback names its output and refresh period. The
primary display is the first output; a display that goes away takes its windows to it. A dialog opens
on its parent's display. A window of an app started from the launcher, the taskbar, the apps list, "Open with" or
the app's page opens on the display it was started from: `LaunchActivity` takes the display it landed on (or
`EXTRA_DISPLAY`), `WindowHub` remembers it for 30 s (`LaunchDisplays`) and the first window of that app that maps
gets `ActivityOptions.setLaunchDisplayId`, with its size and caption from that display's density. An app started
by typing its command in Terminal has no launch to match: PcTerminal reports the display of its focused window
(`TerminalDisplayReceiver`, signature permission `TERMINAL_DISPLAY`; sent on focus, on moving to another display and
when it loses the focus) and a window that maps while a Terminal window has the focus opens there. With no Terminal
focus it opens where Android puts it (the display of the window of ours that was on top). `xdg_toplevel.set_fullscreen(output)` moves the window to the display of that
`wl_output` before it goes full screen (`onWindowDisplayRequest`, `WindowActivity.moveToDisplay`).

### Screen readers

A Linux screen reader (Orca) runs in a container, next to the apps (#258): AT-SPI is the container's session bus
(`at-spi2-core`), the sound plays through Android, and the keys come from `org.freedesktop.a11y.KeyboardMonitor`,
which `x11/pc-a11y` serves on each session bus (started by D-Bus when Orca asks for `org.freedesktop.a11y.Manager`; BRIDGE.md,
service `a11y`). What Orca grabs reaches the compositor (`native/core/key_grabs.cc`, `Seat::key`): a key press it
wants (all keys, its modifiers such as Insert or Caps Lock, its listed combinations, any key while one of its
modifiers is held) never reaches the focused app or the keyboard state, and comes back to Orca as `KeyEvent`.
While a container has a screen reader connected, TalkBack stays quiet over its windows (the window's content is not
an accessibility node, so Android says the title once when the window opens and nothing more); turn it off with
`settings put secure pc_linux_quiet_talkback 0`. Terminal's Settings page has "Screen reader for Linux apps" (off by
default; it turns on by itself once while TalkBack is on): pc-containerd then installs `orca`, `espeak-ng` and
`speech-dispatcher` with each distribution's package manager and starts Orca with each container (`screen_reader` in
pc-containerd's `features`, lineage-pc-updates#34).

### Audio

Every container has its own pair of FIFOs in `/run/pc-wayland/audio` (`/data/misc/pc-wayland/<user>/audio` on
Android, next to `wayland-0`): `<container>.out` and `<container>.in`. pc-containerd makes them (0666, owned by
this app's uid) before the container's PipeWire starts, whose pipe modules would otherwise find nothing and load
no sink (its README, "Session"), and removes them with the container. `AudioHub` watches the folder with inotify
(`FileObserver`, only for names created, deleted or moved; its parent too, for the folder pc-containerd makes at
the first container's start) and runs one `AudioOut` per `.out` and one `MicIn` per `.in`; a pipe that goes away
stops. Nothing polls, so a PC asleep with the compositor running is not woken to look (#351). The SELinux rules for
the folder and the pipes are next to the label, in PcTerminal's `containerd/sepolicy`.

- **Playback.** The container's default sink (`android`) writes raw PCM, **S16LE, 48000 Hz, stereo
  interleaved**. `AudioOut` keeps its FIFO open for reading and writing (a writer may come and go without an end
  of file, and a writer never waits for a reader; `Fifos.open`), shrinks the pipe to 16 KiB (about 85 ms) so a
  writer is never far ahead, and hands whole frames to its own `AudioPlayer`: an `AudioTrack` with
  `USAGE_MEDIA`/`CONTENT_TYPE_MUSIC`, low latency mode and a 60 ms buffer (or Android's minimum when larger). One
  track per container, so Android mixes two containers playing at once. A gap of 200 ms pauses the track (a
  silent source makes no underruns), 2 s of quiet release it, and new data starts it again (`core/AudioOut.kt`:
  format, frame cutting, idle policy). Digital silence counts as quiet: a sink that writes only zeros (an old
  PipeWire runs it with nothing playing, see "Old PipeWire") never holds Android's mixer, and so the PC, awake. One track per PipeWire stream is not possible with a pipe sink: the
  container's PipeWire mixes its own apps.
- **Microphone.** The container's default source (`android-mic`) reads raw PCM, **S16LE, 48000 Hz, mono** from
  `.in`. PipeWire's pipe source reads only while its stream runs, that is while a Linux app captures from it.
  `MicIn` keeps 5 ms of silence in the (non-blocking, one page) FIFO while idle and looks every 100 ms. The
  container's pc-audio says whether a Linux app's stream is linked to the source (`audio.source`, BRIDGE.md;
  `CaptureReports`): with nothing linked the source never counts as reading, whatever it reads (an old PipeWire
  starts it again and again, see "Old PipeWire"); with a stream linked, the first probe it takes does. Without
  pc-audio's word (an older one) the source must take the probe twice in a row (a fresh probe each time,
  `ReaderProbe`, so a source that ran for a moment does not count). Then it starts an `AudioRecord`
  (`MediaRecorder.AudioSource.MIC`, attributed to this app, which holds `RECORD_AUDIO`; Android shows its
  microphone indicator) and writes 10 ms chunks (`MicFeed`). The recording stops, and what is left in the FIFO is
  dropped, as soon as the last stream is unlinked, or when the FIFO stays full for 300 ms (the app paused or stopped
  capturing). `AudioRecord` is read without waiting: a microphone that gives nothing (a HAL whose reads fail, as a
  VM's without an input) never holds the thread, and after 200 ms without sound the source gets silence instead
  (`core/AudioDevices.kt`, `MicInFormat`). At most about 42 ms of sound wait in the pipe.
- **Every Android device in Linux.** Besides its "Android" sink and "Android microphone" source, which keep
  following the system's output and microphone (no preferred device, so a Linux app that picks nothing follows
  PcSound and quick settings), each container sees every Android output and input as a sink or source of its own:
  the speakers, headphones, each HDMI or DisplayPort monitor (by its name), USB DACs, microphones and webcams,
  Bluetooth headsets. `LinuxAudio` (the bridge's `audio` service, BRIDGE.md) watches `AudioManager.getDevices`
  with an `AudioDeviceCallback`; for each device and each connected container it makes a FIFO,
  `<container>.out.<id>` or `<container>.in.<id>`, and tells the container's `pc-audio` (x11/pc-audio, started by
  pc-portal) its name, format and pipe. pc-audio loads a `libpipewire-module-pipe-tunnel` for it in its own process,
  named `android-out-<id>` or `android-in-<id>` and described as the device ("DELL U2720Q (Display)",
  "Speakers"), with a lower priority than "Android" so the default does not change. Each pipe plays on its own
  `AudioTrack` with `setPreferredDevice` (or records on its own `AudioRecord` with `setPreferredDevice`), only while
  the Linux side writes or reads, with the same idle policy as the default pipes. Formats follow the device
  (`AudioDeviceInfo.getSampleRates`/`getChannelCounts`, `core/AudioDevices.kt`): 48 kHz when it has it, and 7.1 or
  5.1 on a monitor that takes them (channels in Android's order, FL FR FC LFE RL RR SL SR); microphones are mono
  unless they cannot be. A Bluetooth microphone records with `VOICE_COMMUNICATION` and holds the call link
  (`setCommunicationDevice`) while its source records. Devices come and go with Android's: a sink or source
  appears when a device is plugged in and goes when it is unplugged. The pipes of a container go when its
  `pc-audio` disconnects; stale ones of an earlier process are removed at the next hello.
- **Old PipeWire** (before 0.3.52, such as Ubuntu 22.04's 0.3.48, #794). `libpipewire-module-pipe-tunnel` came in
  0.3.52, so an older PipeWire skips the default "Android" sink and "Android microphone" source of pc-containerd's
  `pipewire.conf.d/pc-android.conf` (they are `nofail`). pc-audio lists PipeWire's modules when it connects; with
  no pipe tunnel among them it reads the pipe tunnels' `args` from that same file (`x11/pc-audio/tunnels.cc`) and
  loads them in its own process with the bundle's module, as it does for the other devices. The names, formats and
  priorities stay the file's, so `android` and `android-mic` are still the defaults. Such a PipeWire (before 0.3.51)
  also runs every node that wants a driver with nothing linked to it: the pipe sinks would write silence and the
  pipe sources read their FIFOs all the time, and since they never go idle WirePlumber never suspends them (Android
  kept its player and microphone open, and the PC never slept). pc-audio follows the links and the state of every
  pipe tunnel (`x11/pc-audio/idle.cc`): one that runs with nothing linked, or whose last link went, gets Pause and
  Suspend, and PipeWire starts it again when a stream is linked to it. A newer PipeWire never runs an unlinked node,
  and pc-audio leaves its nodes alone.
- **Linux apps in Android's app volume** (`Settings.Secure pc_linux_audio_per_app`, on by default; PcSound's sound
  panel turns it on with "Separate volume for each Linux app", or `settings put secure pc_linux_audio_per_app 1`). pc-audio reads each playback stream's `application.name` and
  `application.process.binary`, and a Flatpak's app id (`pipewire.access.portal.app_id`: inside the sandbox the
  binary and the pid say little); a stream that follows the default "Android" sink (the app and the person picked no
  device for it, and "Android" is the default) is moved to a pipe sink of its app's own (`android-app-<n>`,
  "<app> (Android)", through the `default` metadata's `target.object`). Android plays each app's pipe on its own
  `AudioTrack`, so PcSound can give each Linux app its own volume and output: `LinuxAudioProvider`
  (`content://org.lineageos.pcwayland.audio`, `call` only, system uid) lists the players (name, container, binary,
  `AudioPlaybackConfiguration` interface id, launcher entry) and takes `set_volume` (0 to 100, Android's per-app
  curve, applied with `AudioTrack.setVolume`) and `set_output` ("type,address", applied with `setPreferredDevice`),
  kept by container and app. Each player is named after the app's launcher entry (`AudioApps`: a Flatpak by its app
  id, any other app by its icon name, then its binary), and PcSound shows that entry's icon
  (`content://org.lineageos.pcwayland.apps/icon/<id>`). Each container's default sink (`<container>.out`) is listed
  too, under this app's name, with a volume and output of its own: the sound of the apps without a player of their
  own, all of it while the setting is off (PcSound cannot use Android's per-app volume for it: this app runs as the
  system uid). A stream the person moves to another sink in Linux stays there; an app's player stays 30 s after its
  last stream, since browsers and games open a stream per sound.
- **Microphone permission per container.** pc-containerd keeps each container's choice (`container_options`,
  `microphone`: `allow` by default, `ask` or `deny`; PcTerminal's PROTOCOL.md). `MicIn` reads it when a Linux app
  starts to capture (`MicAccess`): allow records; deny feeds silence, so the source stays silent and Android's
  microphone indicator stays off; ask feeds silence and asks once, "<container> wants to use the microphone"
  (Allow, Deny), and the answer is saved as the container's choice. Every source of the container follows it, the
  default one and each device's.

### Android's settings

`SettingsSync` sends pc-containerd's `settings` request (its PROTOCOL.md) when the service starts and whenever
one changes: the language (`Locale.toLanguageTag` as glibc's `ll_CC`), the time zone (`ACTION_TIMEZONE_CHANGED`),
dark mode (`Configuration.isNightModeActive`), the accent (`system_accent1_500`, which a theme overlay changes
through a configuration change), the pointer size (24 px times `Settings.System` `pointer_scale`, watched), the font
size (`text_scale`: `Configuration.fontScale` in percent, 50 to 300), the 24-hour clock (`clock_24h`:
`DateFormat.is24HourFormat`, `Settings.System` `time_12_24` watched) and Remove animations (`animations`: false when
`Settings.Global` `animator_duration_scale` is 0, which Remove animations sets; watched). It
runs on its own thread, skips a send equal to the last one and tries again every 10 s while the daemon cannot be
reached. The daemon writes them into the containers (`core/AndroidSettings.kt`; PcTerminal's README, "Android's
settings").

### Opening links and files

The X11 bundle's `xdg-open` (`x11/xdg-open`, a shell script at `/run/pc-x11/bin/xdg-open`; pc-containerd
also sets `BROWSER` to it, so the distro's xdg-utils and Python's `webbrowser` fall back to it) writes one
line per request into the FIFO `/run/pc-wayland/open` (`/data/misc/pc-wayland/<user>/open`, made like
`audio-out`): the caller's `$PC_STORAGE` (where Android's files are: `$HOME`, or `/mnt/android` in a container with its own
home, see PcTerminal's README, "Own home"; the portal's `home` is the same), a tab, then a URL or an absolute path with links resolved, at most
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

### Linux notifications

```
 container: app ──D-Bus──► pc-notifications ──bridge──► LinuxBridgeService ──► LinuxNotifications ──► NotificationManager
            org.freedesktop.Notifications      /run/pc-wayland/bridge        (one channel per Linux app)
            ◄── ActionInvoked, ActivationToken, NotificationClosed ◄── click, button, dismissal (NotificationActionReceiver)
```

- **pc-notifications** (`x11/pc-notifications`, in the X11 bundle; pc-containerd starts it with the
  session, piece `notifications`) is the session bus's notification server (Desktop Notifications 1.2:
  `Notify` with `replaces_id`, actions and the default action, `CloseNotification`, `GetCapabilities`:
  actions, body, body-markup, icon-static, persistence; the signals `NotificationClosed`, `ActionInvoked`
  and `ActivationToken`). It keeps each notification and its expiry: `expire_timeout` as given, critical
  ones never, transient ones without a timeout after 8 s. It reads the hints `urgency`, `category`,
  `desktop-entry`, `transient`, `resident`, `suppress-sound`, `value`, `image-data` (and the older
  `image_data`, `icon_data`) and `image-path`, finds `app_icon` and `image-path` in the container's icon
  themes and files (pc-tray's lookup, `x11/pc-tray/icon_files.cc`), and sends each one over the bridge
  with its pictures as memfds. A server the distro started first (D-Bus activation) keeps the name until
  it ends or gives it up; ours waits in the queue.
- **The bridge** (`BRIDGE.md`): `/run/pc-wayland/bridge`, JSON lines and file descriptors, served by
  `LinuxBridgeService` to the processes of this user's containers only (the peer's uid, then its
  cgroup). Each service has its handler (`BridgeHandler`); notifications are the first.
- **LinuxNotifications** posts them as this app, with the Linux app's name in the header
  (`EXTRA_SUBSTITUTE_APP_NAME`): one channel per Linux app (named as its launcher entry, the `.desktop`'s
  `Name`), in a group per container, high importance and blockable, so Settings, Do Not Disturb and the
  person's choices apply as for an Android app. Buttons are the actions (three at most), the large picture
  is the image, else the app's icon, else the launcher's. A click brings the app's newest window to the
  front and sends the `default` action with an `xdg_activation_v1` token (`nativeAddActivationToken`), so
  the app can raise the window it means; a dismissal closes it in the container. Another connection of the
  container, or its end, clears what the last one showed: the server sends what is still open again.

### Media players

```
 container: player ──D-Bus──► pc-mpris ──bridge──► LinuxBridgeService ──► LinuxMpris ──► MediaSession (one per player)
            org.mpris.MediaPlayer2.*   "mpris"                              ◄── Play, Pause, Next, Previous, Stop, Seek
```

- **pc-mpris** (`x11/pc-mpris`, in the X11 bundle; pc-containerd starts it with the session, piece `mpris`) watches
  the session bus for `org.mpris.MediaPlayer2.*` (VLC, Spotify, Rhythmbox, Firefox, mpv...), reads each player's
  `Identity`, `DesktopEntry`, `PlaybackStatus`, `Metadata` (title, artist, album, length, track id, cover),
  `Position`, `Rate` and `CanPlay`, `CanPause`, `CanGoNext`, `CanGoPrevious`, `CanSeek`, follows `PropertiesChanged`
  and `Seeked`, and sends the state over the bridge (service `mpris`, BRIDGE.md). The cover (`mpris:artUrl`) is read
  here and sent as a memfd, because Android cannot read the container's files.
- **LinuxMpris** keeps one `MediaSession` per player (title, artist, album, cover, playback state, position and
  speed, and the actions the player allows), so each shows in Android's media controls, on the lock screen and
  answers headset and Bluetooth buttons. Play, Pause, Next, Previous, Stop and Seek go back to pc-mpris, which calls
  them on the player (`SetPosition`, or `Seek` for a player without a track id). A player that leaves the bus, or the
  end of the connection, releases its session.
- Unplugging the headphones (`ACTION_AUDIO_BECOMING_NOISY`) pauses every player that is playing.
- No audio focus is requested: the containers' sound reaches Android as one stream (`AudioOut`) that holds no
  focus for any app, so a player taking it here would silence other apps for sound it does not make.

### Portals

```
 container: app ──D-Bus──► xdg-desktop-portal ──D-Bus──► pc-portal ──bridge──► LinuxPortal ──► PortalActivity
            (Flatpak, Chrome,   (the distro's)     impl.portal.*      "portal"    wake locks,    picker, dialog,
             GTK, Qt, OBS...)                      desktop.capivaos               screenshots,    print
                                                       │                          screen casts
                                                       └─► pc-screencast ◄──cast socket── ScreenCastSession
                                                           (PipeWire node)    (dmabufs)    (VirtualDisplay)
```

- **The frontend** is the distro's `xdg-desktop-portal`, one of the base packages pc-containerd installs in every
  container it knows the distribution of (PcTerminal's README, "Session"; Flatpak pulls it in too). It is not in the
  bundle: it is a GLib program that the distro's D-Bus service file starts, and it works with the distro's
  document portal and permission store. pc-containerd
  sets `XDG_CURRENT_DESKTOP=CapivaOS` and `XDG_DESKTOP_PORTAL_DIR=/run/pc-x11/share/xdg-desktop-portal/portals`, so
  it reads only the bundle's backends and `capivaos-portals.conf` there (`x11/portal`): pc-portal for everything
  it serves, and the distro's gnome-keyring, when installed, for Secret. Frontends before 1.17 (Ubuntu 22.04,
  Debian 12) have no `portals.conf` and load only backends with `UseIn`, so each `.portal` file there also says
  `UseIn=CapivaOS`; without it they had no backend, not even Settings (#794).
- **pc-portal** (`x11/pc-portal`, in the X11 bundle; pc-containerd starts it with the session, piece `portal`,
  and D-Bus can start it too through the bundle's service file) owns `org.freedesktop.impl.portal.desktop.capivaos`
  and talks to Android over the bridge (`BRIDGE.md`, service `portal`), each request answered by its id. It writes
  its messages, and those of the `pc-screencast` it starts, to `/var/tmp/pc-portal.log` in the container (cut at
  64 KiB), which reaches PcDiagnostics' log zip through pc-containerd's `base_logs`:
  - **Parent window**: every request that shows something (FileChooser, Access, Print, ScreenCast and RemoteDesktop
    `Start`, GlobalShortcuts `BindShortcuts`, AppChooser, Account, Wallpaper) passes the app's `parent_window` on
    (`parent_window` in the bridge line). `wayland:<handle>` is a window the app exported with `zxdg_exporter_v2`:
    `LinuxPortal` asks the compositor which window the handle names (`nativeAskHandleWindow`) and starts
    `PortalActivity` from that window's Activity, so the question and the document picker open in the parent's task,
    on its display, as an `xdg_toplevel.set_parent` dialog does. An unknown handle, an X11 parent (`x11:<xid>`) or
    none opens them in a task of their own, as before.
  - **FileChooser**: `OpenFile` (files or a folder, the filters' mime types) and `SaveFile` open Android's
    document picker (`PortalActivity`). Files of the person's storage are already in the shared home; other
    documents (Drive, another app) are copied into `.cache/pc-wayland/open` first (`FileBridge`). A folder and a
    saved file must be in the storage. The app gets `file://` URIs. `SaveFiles` (an app that saves several files at once) opens the picker for
    a folder of the storage and makes each name the app gave in it, all or none (a name taken gets Android's own
    suffix); `current_folder` is not used.
  - **Settings**: `org.freedesktop.appearance`: `color-scheme` (Android's dark mode: 1, else 2), `accent-color`
    (`system_accent1_500`) and `contrast` (1 for Android's high contrast level), sent after hello and on every
    configuration or contrast change, and signalled with `SettingChanged`.
  - **Notification**: forwarded as a Desktop Notification to the session bus (pc-notifications), with the
    buttons and the default action; their clicks come back as `ActionInvoked` with the app's action and target.
  - **Inhibit**: blocking idle holds a screen-bright wake lock, blocking suspend a partial one, until the app
    closes the request or the connection ends. `CreateMonitor` reports a running session that never ends.
  - **org.freedesktop.ScreenSaver** (not a portal: pc-portal also owns this name on the session bus, at
    `/org/freedesktop/ScreenSaver` and `/ScreenSaver`): `Inhibit(application, reason)` returns a cookie and holds
    the same screen-bright wake lock as the portal's Inhibit; `UnInhibit(cookie)` releases it, only for the caller
    that took it. A caller that leaves the bus loses what it held (16 cookies each at most). `GetActive` says no.
    `org.gnome.SessionManager` is not served: owning that name would make apps think a GNOME session runs.
  - **Screenshot** (version 2): a capture of the whole display (`IWindowManager.captureDisplay`, `READ_FRAME_BUFFER`;
    secure windows come out black), saved as `~/Pictures/Screenshots/Screenshot_<date>-<time>.png`. `PickColor` (the
    eyedropper of GIMP 3 and Inkscape) takes the same capture, freezes it over the desktop as an overlay of
    `PortalActivity`, and the pixel the person taps (or clicks) goes back as the color; Back cancels.
  - **ScreenCast** (version 4): a whole screen as a PipeWire video source, for OBS's "Screen Capture
    (PipeWire)", browsers' screen sharing and video calls. `AvailableSourceTypes` is 1 (monitor) and
    `AvailableCursorModes` 7 (hidden, embedded and metadata). `Start` asks Android
    (`portal.screencast_start`): a dialog asks the person, listing the displays when there are several (any of them
    can be shared, not only the default one), then `ScreenCastSession` mirrors the one picked into a private
    `VirtualDisplay` (`VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR`, `CAPTURE_VIDEO_OUTPUT`) drawn into an `ImageReader`
    (RGBX_8888, linear buffers), and answers with its size and one end of a socketpair (BRIDGE.md, "The cast
    socket"). pc-portal starts the bundle's `pc-screencast` with it: a `Video/Source` node in the container's
    PipeWire whose buffers are Android's own dmabufs (DmaBuf, LINEAR), or copies of them (MemFd) for a consumer that
    takes no dmabuf; `Start` returns that node, and the app opens it through the frontend's `OpenPipeWireRemote`.
    A notification ("Sharing the screen with ...") stays while the cast runs; its Stop ends the cast, and the app
    sees its session close. A rotation or a new resolution renegotiates the stream with the new size. OBS keeps its
    canvas and the source's place on it: after a rotation the portrait picture runs past a landscape canvas, and
    OBS stripes the part outside it (Transform > Fit to screen, or the canvas size in its Video settings).
    The pointer follows the app's `cursor_mode`. Embedded: Android's own pointer is part of the picture (the mirror
    carries the pointer layer). Hidden and metadata: the pointer must stay out of the picture, so `ScreenCastSession`
    puts a one-pixel, nearly transparent trusted overlay window on the display (`PRIVATE_FLAG_TRUSTED_OVERLAY`,
    `INPUT_FEATURE_SENSITIVE_FOR_PRIVACY`), which makes Android mark the pointer's layer to stay out of mirrors; if
    Android refuses the window, the cast is an embedded one and `Start` says so. Metadata also covers the display with
    an input spy (`INPUT_FEATURE_SPY`, takes no event) to read where the mouse is, and `pc-screencast` puts the place
    and a plain arrow (the system pointer's shape is not known) in `SPA_META_Cursor` of each buffer, sending an
    empty buffer when only the pointer moved. A `persist_mode` shows "Do not ask again for this app" in the dialog;
    when ticked, Android answers with a restore token that pc-portal returns as `restore_data` (`capivaos`, 1,
    token) and `persist_mode`. The next `Start` of that app with the token, for a display that is still there,
    shares at once without the dialog. The person revokes the shares in the app's "App info", Screen sharing
    (`ScreenCastGrantsActivity`); a mode 1 share goes with the container's session, an app without an id is not
    remembered.
  - **Print**: `PreparePrint` gives the app's settings back as they are; `Print` sends the PDF the app made, and
    Android's print dialog (`PrintManager`) chooses the printer, pages and copies. Only PDF is printed.
  - **Printing through CUPS** (LibreOffice, Qt apps, GTK without the portal): the bundle's `pc-cups-backend`
    (`x11/pc-cups-backend`) is CUPS's `android` backend, at `/run/pc-x11/lib/cups/backend/android`. pc-containerd's
    session copies it into the distro's CUPS backend folder and makes the "Android" queue (`android:/`, a description
    that passes PDF as it is; PcTerminal's README, "Printing"). Run with no arguments it lists its device
    (`direct android "Android" "Android printing"`); run by CUPS with `job user title copies options [file]` it reads
    the job's PDF (the file, else stdin, at most 512 MB) into a memfd, says hello on the bridge for the `portal` service
    and sends `portal.print` with it, the same line pc-portal's Print sends, so Android's print dialog opens. It exits 0
    once Android answers (also when the person cancels the dialog, or after an hour with the dialog still open: Android
    has the file by then) and 1 when Android does not answer within 10 s, refuses the file or goes away first. The copies
    CUPS asks for are not used: the person picks them in the dialog.
  - **Access**: xdg-desktop-portal's permission questions (a sandboxed app's screenshot, the background) in an
    Android dialog.
  - **Camera**: xdg-desktop-portal's Camera portal has no backend interface; it asks through Access with the icon
    `camera-web-symbolic`, and pc-portal sends that question to the container's camera answer
    (`portal.camera_access`, see "Cameras"). The frontend finds the cameras itself: pc-camera's PipeWire nodes.
  - **GlobalShortcuts** (version 2): an app's keys that work wherever the focus is, in Linux windows and Android apps
    alike (dictation on Alt+Space). `BindShortcuts` sends the app's shortcuts with their preferred triggers (the
    shortcuts spec's `CTRL+ALT+a`; `<Control>a` is read too); the first time, a dialog lists the keys and what each
    does, and the person allows them. Allowed bindings are kept by container, app id and shortcut id
    (`LinuxShortcuts`, per Android user); outside Flatpak the app id is usually empty, so the shortcut ids tell the
    apps apart. While a session of the app holds them (`portal.shortcuts_active`), Android takes their keys with a
    custom input gesture of type `KEY_GESTURE_TYPE_PC_LINUX_SHORTCUT` (frameworks/base, `KeyGestureController`):
    the press is `Activated` and the release of the key `Deactivated`, and the focused window gets neither. Keys
    Android or another binding uses are never taken: those shortcuts stay unbound and the dialog says so. There is
    no key picker: a shortcut without a usable preferred trigger is not bound. `ConfigureShortcuts`, and the Global
    shortcuts button of a Linux app's "App info", list the bindings (`LinuxShortcutsActivity`), where the person
    removes them; the apps' sessions get `ShortcutsChanged`.
  - **RemoteDesktop** (version 1, keyboard only: `AvailableDeviceTypes` 1): an app types into the focused Linux window
    (dictation tools paste or type their text). `Start` asks the person in a dialog, and a notification with Stop
    stays while the session runs (`LinuxRemoteInput`). `NotifyKeyboardKeycode` (evdev codes) and
    `NotifyKeyboardKeysym` go into the compositor's seat as typed keys (`Seat::injectKey`); a keysym is typed with
    the key and the Shift or AltGr level of the current layout that makes it, and one the layout has not is
    dropped. Keys reach only the focused Linux window, and only when its app runs in the same container; Android
    apps never get them (that would take injecting into Android's input, which any app of a container could then
    use to drive Android). The pointer, touch, `ConnectToEIS` and screen casts in the same session are not served.
    The session's keys are released when it ends.
  - **Background**: Linux apps may always run in the background. `NotifyBackground` answers "allow" without a dialog
    and `GetAppState` reports no apps; the frontend allows `RequestBackground` (always outside Flatpak) and writes
    the autostart file itself (`EnableAutostart`, deprecated, answers false). pc-containerd's session start runs the
    entries of `~/.config/autostart` (PcTerminal's `autostart.c`).
  - The questions (Access, ScreenCast, GlobalShortcuts, RemoteDesktop) are application overlays over the desktop: `PortalActivity` itself is a
    transparent task outside the desk, and a Linux window opened at the same time (OBS's source properties) would
    cover it.
  - **Wallpaper**: `SetWallpaperURI` takes a `file://` picture (pc-portal opens it and sends it over the bridge, so a
    document portal path works too; up to 64 MiB). Android shows it in a dialog and asks (the app's `show-preview` is
    ignored: it always asks); on yes, `WallpaperManager.setBitmap` sets the Android wallpaper for the home screen, the
    lock screen or both (`set-on`), the picture decoded no larger than twice the display.
  - **Location**: xdg-desktop-portal has no backend interface for it: it asks GeoClue2 on the container's system bus,
    and no GeoClue runs in a container, so pc-portal owns `org.freedesktop.GeoClue2` there (`system-bus.conf` lets it)
    with the calls that portal makes: `Manager.GetClient`, the client's `DesktopId`, `RequestedAccuracyLevel`,
    `DistanceThreshold` and `TimeThreshold`, `Start`, `Stop` and `LocationUpdated` with a `Location` object. `Start` asks
    Android (`portal.location_start`): `LinuxLocation` listens to `LocationManager` on the provider the accuracy fits
    (country and city: fused, network; neighborhood and up: fused, GPS, network) with the time and distance asked for,
    and sends each fix (`portal.location`) until the client stops or its connection ends. Android's location permission
    is asked when missing and location must be on in Settings; otherwise the client turns inactive (`Active`
    false) and gets no fixes. The permission to share is the frontend's own question, as for any app.
  - **Account**: `GetUserInformation` asks the person (the app's own reason is the dialog's text), then answers with
    the container's login as `id`, the Android user's name (`UserManager.getUserName`, the login when it is empty) and,
    when the user has one, the photo as a PNG at `~/.cache/pc-wayland/account/avatar.png`, made again every time.
  - **Email**: `ComposeEmail` hands the draft (`addresses`, `cc`, `bcc`, `subject`, `body`, attachments) to Android's
    chooser, as `ACTION_SENDTO` for a draft without files and `ACTION_SEND` or `ACTION_SEND_MULTIPLE` with them. The
    attachments are copied into the cache (up to 4 files of 64 MiB; a draft with more is refused, never cut; one named
    by its path keeps its name) and reach the mail app as `content://` URIs of `OpenProvider`. The app is told the
    draft was handed over, never that it was sent. A body is cut at 24 KiB.
  - **AppChooser**: Android shows the apps `OpenURI` offers, by the Name of their desktop files (in the session's
    language), the last one chosen first; the person taps one, and Back cancels. The bundle's `capivaos-android.desktop`
    ("Android", `xdg-open`) is one of them when it is offered, so a link or file can open in Android when no Linux
    app is the default. With nothing offered, or when Android does not answer the bridge, the answer is that
    entry, else the first app offered. `UpdateChoices` is ignored: the list is the one the dialog opened with.
- **Secret** needs gnome-keyring in the distro (`dnf install gnome-keyring`): its keyring is created and
  unlocked through its own prompt the first time. Apps outside Flatpak use the keyring directly
  (`org.freedesktop.secrets`), not the portal.
- GTK and Firefox outside Flatpak keep their own file dialogs unless `GTK_USE_PORTAL=1` (GTK 3, Firefox) or
  `GDK_DEBUG=portals` (GTK 4) is set, for example in `/etc/environment`. Chrome, Electron and libadwaita use
  the portal by themselves.

### Cameras

```
 container: app ──PipeWire──► pc-camera ──bridge "camera"──► LinuxCamera ──► CameraSession ──► Camera2
            (Firefox, Chrome,  one node per                  list, starts,     ImageReader
             OBS, Cheese)      Android camera                the answer        YUV_420_888
                               ◄──────────── camera socket: NV12 frames in memfds ◄──┘
```

- **pc-camera** (`x11/pc-camera`, in the X11 bundle behind a launcher like pc-screencast's; pc-containerd starts it
  with the session, piece `camera`) publishes one PipeWire node per camera Android lists (BRIDGE.md, service
  `camera`): `media.class` `Video/Source`, `media.role` `Camera`, `node.description` "Front camera", "Back camera" or
  "USB camera <product>", and every size the camera gives in NV12, I420 and YUY2, each with the usual rates up to its
  fastest. That is what xdg-desktop-portal's Camera portal (Firefox, Chrome with `WebRtcPipeWireCamera`, GNOME
  Snapshot), OBS's "Video Capture Device (PipeWire)" and GStreamer's `pipewiresrc` look for. It waits for Android and
  for the container's PipeWire, and makes the nodes again when either comes back. Its messages go to
  `/var/tmp/pc-camera.log` (cut at 64 KiB).
- **The camera opens only while a Linux app streams.** When a consumer takes a node's format and starts, pc-camera sends
  `camera.start` with that size and rate; when it stops (or takes another format), `camera.stop`. Android's camera
  indicator shows while it is open, and **LinuxCameraService** stays in the foreground (type camera) with a
  notification that names the containers and has Stop, so a call keeps its picture while its window is behind
  another app. After Stop, a node stays dark until its app stops and starts the camera again.
- **The answer**: the first time a container's apps want the camera (a stream, or the Camera portal's question),
  Android asks "Allow Linux apps in <container> to use the camera?" and keeps the button chosen for that container
  (`LinuxCameraAccess`, this Android user's preferences); a dialog dismissed without a button asks again next time. A
  Linux app's App info shows "Block camera" or "Allow camera" once the container was asked; blocking closes the
  camera its apps have open. The frontend also keeps its own answer per app id in the container's permission store
  (all apps outside Flatpak share the empty id): `flatpak permission-remove devices camera` clears it where Flatpak
  is installed.
- **CameraSession** opens the camera (`CameraManager.openCamera`, this app holding `CAMERA`) into an `ImageReader` in
  `YUV_420_888` at the asked size, with `TEMPLATE_RECORD` and the AE target range that ends at the asked rate. Each
  image is copied as NV12 (`native/android/camera.cc`; a camera whose chroma already is NV12 has its rows copied
  whole) into one of three memfds, which go to pc-camera once and are named by slot with each frame; pc-camera copies
  the frame into the stream's buffer in the format the consumer took and gives the slot back. A frame that finds every
  slot taken is dropped.
- Apps that open `/dev/video*` themselves (Zoom, Teams, older Cheese) see no camera: the containers have no V4L2
  device. PipeWire's `pw-v4l2` wrapper (the distro's `pipewire-v4l2`) gives some of them the nodes:
  `pw-v4l2 zoom`.

### Processes and the socket

The app runs as `android.uid.system` (pc-containerd only answers root and the system uid of each user),
one process per Android user (HSUM: user 10 and up; nothing runs for the headless user 0).
pc-containerd makes `/data/misc/pc-wayland/<user>` (owner: that user's system uid, 0711) and bind-mounts
it as `/run/pc-wayland` in every container. The compositor puts `wayland-0` there with mode 0666, since
container users are mapped uids (2000000000 + user * 100000 + n), and holds `wayland-0.lock`. The bridge's
socket (`bridge`, 0666), the FIFO `open` and the `audio` folder with each container's sound FIFOs are there too. Until the
folder exists the service connects to pc-containerd (which makes the folder for the connecting user)
and tries again every 5 s.

## Protocols

| Global | Version |
| --- | --- |
| wl_compositor | 6 |
| wl_subcompositor | 1 |
| wl_shm (ARGB8888, XRGB8888, ABGR8888, XBGR8888) | 1 |
| wl_seat (pointer, keyboard; touch with a touch screen) | 9 |
| wl_output | 4 |
| zxdg_output_manager_v1 | 3 |
| wl_data_device_manager (clipboard and drag and drop) | 3 |
| zwp_primary_selection_device_manager_v1 (middle-click paste between Linux windows) | 1 |
| ext_data_control_manager_v1 (clipboard managers, wl-copy and wl-paste) | 1 |
| zwlr_data_control_manager_v1 (the same, the older name) | 2 |
| xdg_wm_base | 6 |
| zxdg_decoration_manager_v1 (the client's mode until mapped, then fixed) | 1 |
| zwp_linux_dmabuf_v1 (with feedback) | 4 |
| wp_presentation | 1 |
| wp_viewporter | 1 |
| wp_fractional_scale_manager_v1 | 1 |
| zwp_relative_pointer_manager_v1 | 1 |
| zwp_pointer_constraints_v1 (locked; confined is accepted, never active) | 1 |
| zwp_pointer_gestures_v1 (swipe, pinch, hold) | 3 |
| wp_cursor_shape_manager_v1 (named cursors as Android's own pointer icons) | 2 |
| zwp_tablet_manager_v2 (a tablet, pen and eraser, while Android has a stylus; no pad) | 1 |
| zwp_text_input_manager_v3 (Android's input method; submit action, input panel) | 2 |
| zwp_text_input_manager_v1 (the same input method for Chromium and Electron without flags) | 1 |
| zwp_input_method_manager_v2 (a Wayland input method such as Fcitx5: popup surface, keyboard grab) | 1 |
| zwp_virtual_keyboard_manager_v1 (keys with a keymap of their own, as Fcitx5 forwards them) | 1 |
| xdg_activation_v1 (raises the window's task) | 1 |
| zwp_idle_inhibit_manager_v1 (the window's Activity keeps the screen on while a surface of the mapped window holds an inhibitor: `Scene::onWindowIdleInhibit`, `FLAG_KEEP_SCREEN_ON`) | 1 |
| xdg_toplevel_icon_manager_v1 (the app's own window icon: name or the largest shm buffer) | 1 |
| zwp_keyboard_shortcuts_inhibit_manager_v1 (Android keyboard capture; keyboard only, pointer confinement is separate) | 1 |
| zxdg_exporter_v2, zxdg_importer_v2 (xdg-foreign: `set_parent_of` is `xdg_toplevel.set_parent`) | 1 |
| xdg_wm_dialog_v1 (`set_modal`: the parent gets no input and focusing it raises the dialog) | 1 |
| pc_tray_manager_v1 (ours, for pc-tray) | 1 |

The XML files are in `protocol/` (wayland-protocols 1.50, wlroots 0.18.2 for the input method and virtual keyboard, wlr-protocols for
`zwlr_data_control`, see `protocol/SOURCE`; `pc-tray-v1.xml` is ours); the core protocol comes from `external/wayland`.

## Code

| Path | What |
| --- | --- |
| `native/core` | Plain C++: regions, xdg configure/ack rules, popup positioning, scale math, keymap text, text-input state, formats and modifiers, minigbm handle, dmabuf checks, shm copy damage, cursor pixels, socket, task queue |
| `native/wl` | The Wayland server: surfaces and subsurfaces, xdg-shell, decorations, xdg-foreign and xdg-dialog (`foreign.cc`, `dialog.cc`), seat (pointer, keyboard, touch), pointer gestures, tablets, text input, Wayland input methods and virtual keyboards, outputs and friends, linux-dmabuf; `Scene` is what it asks of Android |
| `native/android` | The `Scene` on Android (`Presenter`), buffer import, EGL formats, the compositor thread, JNI, the screen cast's socket (`screencast.cc`), the camera's NV12 copy and buffers (`camera.cc`) |
| `core/` | Plain Kotlin: pc-containerd client and JSON, Exec lines and templates, shortcut plan, catalog file, packages of Linux apps, open with, app watch, key layouts, pointer and stylus mapping, input method fields, launch bounds, window drags, SVG icons, audio and microphone formats and idle policy, audio devices' formats and the bridge's audio messages, the microphone choice, Android's settings for the containers, the bridge's messages and peers, Linux notifications, the portal's requests and answers, the cameras' messages, sizes and rates |
| `src/` | Android: `NativeCompositor`, `WindowHub`, `WindowActivity`, `SelfDecoratedWindowActivity`, `TaskBounds`, `TaskDrag`, `WaylandView`, `PopupOverlays`, `TouchpadGestures`, `WaylandIme`, `InputDevices`, `KeyboardLayouts`, `ShortcutSync`, `AppCatalog`, `LaunchActivity`, `AppsActivity`, `OpenWithActivity`, `FileBridge`, `LinuxAppsProvider`, `LinuxAppInfoActivity`, `UninstallActivity`, `Uninstaller`, `CompositorService`, `AudioHub`, `AudioOut`, `AudioPlayer`, `MicIn`, `LinuxAudio`, `LinuxAudioProvider`, `MicAccess`, `MicQuestionActivity`, `SettingsSync`, `TrayHub`, `TrayService`, `ClipboardSync`, `ClipProvider`, `LinuxBridgeService`, `BridgeConnection`, `BridgeHandler`, `PeerContainers`, `LinuxNotifications`, `NotificationActionReceiver`, `LinuxPortal`, `PortalActivity`, `ScreenCastSession`, `ScreenCastGrants`, `ScreenCastGrantsActivity`, `CastDisplays`, `CastChoices`, `CastPointer`, `ScreenCastStopReceiver`, `LinuxCamera`, `LinuxCameraAccess`, `CameraSession`, `LinuxCameraService`, `IconBitmaps` |
| `x11/` | The X11 bundle every container gets (`build_bundle.sh`) with `pc-tray` and `pc-tray-x11`, the tray of the container's session, `pc-notifications`, its notification server, `pc-mpris`, its media players for Android's media controls, `pc-cups-backend`, CUPS's `android` backend (`lib/cups/backend/android`), `pc-portal` with its data (`x11/portal`), the xdg-desktop-portal backend, `pc-audio`, Android's sound devices as its PipeWire sinks and sources (loads the bundle's pipe tunnel module), `pc-screencast`, its screen casts' PipeWire producer, and `pc-camera`, Android's cameras as PipeWire camera nodes (all three with the bundle's libpipewire, client modules, SPA plugins and `client.conf`, behind a launcher that sets `PIPEWIRE_MODULE_DIR`, `SPA_PLUGIN_DIR` and `PIPEWIRE_CONFIG_DIR`) |

## Tests

```sh
make -C native test         # 135 C++ tests: core units, and the server driven by a real Wayland client
make -C native memcheck     # the same under valgrind (leaks and invalid accesses fail)
make -C x11/pc-audio test   # pc-audio: the pipe tunnels read from pc-containerd's pipewire.conf.d, idle tunnels
core/run_tests.sh           # 150 JUnit tests of core/ (external/kotlinc, JUnit from prebuilts)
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
reading and writing the `open` FIFO and the FIFOs of `audio/` there and the container processes writing and reading them;
`system_app` recording audio and creating the device and app FIFOs (`<container>.out.<id>`, `.in.<id>`,
`.app.<n>`) in `audio/`, which the container processes open;
`system_app` creating the `bridge` socket there, the container processes connecting to it (`unix_stream_socket
connectto`), `fd use` of their memfds, and `system_app` reading the cgroups' `cgroup.procs`; the clipboard's pipes
(fds passed over the socket: `fd use` and `fifo_file` read and write between `system_app` and the containers'
processes) and `system_app` reading Android's clipboard in the background; for screen casts, the container
processes using `system_app`'s cast socket (`fd use`, `unix_stream_socket` read and write) and the gralloc's
dmabufs it passes on (`fd use` on `hal_graphics_allocator`, read and map of the buffers), noted in PcTerminal's
`pc_containerd.te`; for cameras, `system_app` as a camera client (`cameraserver` binder calls, as any app with
`CAMERA`), and the container processes using its camera socket and mapping its memfds (`fd use`,
`unix_stream_socket` read and write, `appdomain_tmpfs` read and map).

## Not done yet (phase 3)

Clean places to add them:

- **Older input method protocol**: the old `zwp_input_method_v1`; preedit hints and the language event of
  text-input v3 2; the cursor rectangle is applied at the text input's commit, not at the next `wl_surface.commit`.
- Touch shape and orientation (`wl_touch` 6), pinch rotation, tablet pads, `zwp_confined_pointer_v1` activation,
  `linux-drm-syncobj-v1` (explicit sync), YUV formats other than NV12 and P010 (YUYV, YV12),
  `wp_color_representation_v1` (the client's own YUV coefficients and range), `wl_surface` buffer transforms
  other than normal.
- **Sound from Steam games**: a game installed through Steam played no sound on a PC. Not reproduced yet;
  what to check on the device is in PcTerminal's README (Limits): most likely a 32-bit game without the distro's
  32-bit PulseAudio or PipeWire ALSA libraries, which then falls back to ALSA hardware the container cannot open.

## Limits

- Launcher: 600 Linux apps at most (40 holder activities times ShortcutManager's limit); 8 actions per app. The daemon
  watches only running containers: a desktop file written into a stopped container's home from Android, or a container
  renamed while stopped, shows up once the container starts.
- Opening and installing: an app is reported as closed while opening only when it ends with an error within the
  120 s pc-containerd follows it; a launcher that ends with 0 and whose real app then fails is not, and the opening
  notification just ends after 60 seconds. "Install with Linux" takes .deb, .rpm, .flatpakref and
  .AppImage only; a .rpm and a .deb need `dnf`/`zypper` and `apt-get` in the container, no update checks yet.
- Open with: Android's chooser shows one "Linux app" entry per type (a list then asks which app); a copied
  file goes back to Android only where the Linux app saves it. Subclasses of MIME types are not followed,
  except plain text for any text type.
- Decorations: the mode is fixed when a window is first mapped (the Activity, with or without a caption, is
  chosen then); a later `set_mode` is answered with the mode it has. KDE's `org_kde_kwin_server_decoration`
  is not offered: GTK 3 announces it only when a window is realized and drops it with the surface when the
  window is hidden, so a window shown again would come back with no title bar at all. GTK 3 apps keep
  drawing their own, as self-decorated windows.
- Android title bar for every window: `Settings.Secure pc_linux_android_title_bar` set to 1 (default 0) answers every
  decoration request with server-side and opens every new window with Android's caption (`TitleBarSync`,
  `Server::setAlwaysServerSide`). It gives back drag to snap from the title bar. An app that cannot drop its own title
  bar (GTK) shows both.
- xdg-open: programs that open links through GIO (`gtk_show_uri`, `g_app_info_launch_default_for_uri`)
  find the bundle's `capivaos-android.desktop` for http, https and mailto (`XDG_DATA_DIRS`); files of a type no
  Linux app takes reach Android only through the portal's `OpenURI` or `xdg-open`.
- Portals: a screenshot is always the whole display (no single window). `parent_window` is honored for
  `wayland:<handle>` (a window exported with xdg-foreign): the picker and the questions open over that window's
  task. An X11 parent (`x11:<xid>`) is not supported: those dialogs open as Android windows of their own, as
  when the app names no parent. No `DynamicLauncher`, `Usb` or `InputCapture`.
- ScreenCast: whole displays only, no single window (`AvailableSourceTypes` is 1: sharing one Linux window needs
  the compositor to stream that surface's buffers, see "Window capture" below), no Android sound. A metadata
  cast's pointer is a plain arrow, not the shape the system draws over each app. Hidden and metadata casts need
  Android to accept the trusted overlay window; without it the pointer stays in the picture. Secure windows come
  out black. DmaBuf needs the consumer to import LINEAR buffers;
  the MemFd copy needs the gralloc's buffers to be mappable. While Android's buffer pool grows (the first frames),
  the stream's buffers are negotiated again with each new one.
  Window capture, what it takes: the compositor taps a toplevel's committed buffers (its own `Scene` hook, on the
  compositor thread) and forwards the client's dmabufs on the cast socket (shm buffers need a copy); the buffer is
  not released to the client until pc-screencast releases the slot, which starves a client that triples its
  buffers, so a copy into a pool of ours is the realistic route; subsurfaces and popups have to be composited into
  that picture; the dialog lists the container's windows (`WindowHub`) and a closed window ends the cast.
- Cameras: NV12, I420 and YUY2 only (no MJPEG, no dmabufs: each frame is copied twice, once in Android and once in
  pc-camera); the frame rate is the camera's AE range, so a rate it has no range for comes out at the nearest one; one
  container at a time per camera (the newest start takes it); no `/dev/video*` in the containers; the camera's
  orientation and mirroring are Android's sensor output as it is (no rotation for a tablet held upright).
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
- A self-decorated window's own resize border (Chromium's and GTK's, drawn outside the window geometry in
  the shadow) is outside the task and gets no input: such a window is resized by the shell's edge handles, which
  every freeform window has, or by the border the app draws inside its geometry.
- Drag and drop into X11 apps: xwayland-satellite has no drag and drop (no XDND), so an Android drag shows X11
  windows nothing; Wayland apps take it.
- The work area sent to the clients (`configure_bounds`) is read when a display is added or changes; a taskbar
  that appears or goes later is not followed until the next display change.
- Audio: the default pipes' formats are fixed (playback S16LE, 48 kHz, stereo; microphone S16LE, 48 kHz, mono); a
  device's pipe takes its rate and channels, a Linux app's own pipe is 48 kHz stereo. The microphone starts up to
  100 ms after an app begins to capture (its first samples are silence) and keeps recording about 300 ms after it
  ends.
- Audio devices: explicit routing follows the audio policy's stream rule, as PcSound's per-app outputs do. Two
  devices that share one HAL stream (the speaker and the headphones of one sound card, two displays of one card,
  two USB devices) cannot play two Linux streams at once: both play on the device the stream is on. A Bluetooth
  microphone carries sound only while the call link is up, which pc-audio's source holds while it records. A Linux
  app's own sink shows in Linux's output lists as "<app> (Android)".
- Media players: covers only from `file://` URLs (a player that gives an `https` cover, as Spotify's, shows none);
  a player is one session, so its tracklist, playlists and volume are not shown; a player that does not answer on
  the bus holds pc-mpris for up to 1.5 s per call. Needs a device to validate: the session's card in Android's media
  controls.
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
- [PipeWire](https://pipewire.org), MIT license: the audio inside the containers that writes and reads the
  sound FIFOs.
- [minigbm](https://chromium.googlesource.com/chromiumos/platform/minigbm/) (ChromiumOS), the gralloc
  whose handle layout the dmabuf import follows.
- [xdg-desktop-portal](https://flatpak.github.io/xdg-desktop-portal/) (Flatpak, freedesktop.org), LGPL 2.1 or
  later: the frontend pc-portal is a backend of, and the `org.freedesktop.impl.portal` interfaces it implements
  (no code taken).
- [Android Open Source Project](https://source.android.com/) and [LineageOS](https://lineageos.org/):
  SurfaceControl, AHardwareBuffer, the desktop windowing this builds on.
- [Android-x86](https://www.android-x86.org/) and [BlissOS](https://blissos.org/), for Android on PCs.
- freedesktop's [Wayland core protocol](https://wayland.freedesktop.org/docs/html/apa.html) (`wl_data_device`)
  is what the clipboard and drag and drop speak; no code taken. `org.freedesktop.a11y.KeyboardMonitor` is the interface
of GNOME's Mutter, which Orca uses.
- [Piperella](https://github.com/Piperella/Piperella-Wayland-Compositor), another Wayland compositor
  hosted on Android (no code taken: it composes every window into one SurfaceView, this one does not).
