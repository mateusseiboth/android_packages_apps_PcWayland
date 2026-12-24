# The container bridge (version 1)

The bridge is how programs inside the Linux containers talk to Android about anything that is not a
window: notifications today, and room for more services. PcWayland serves it (`LinuxBridgeService`), one
per Android user, next to the Wayland socket. This file is the contract: the app (`src/LinuxBridgeService.kt`,
`src/BridgeConnection.kt`, `core/Bridge.kt` and each service's handler) and every client in the containers
(`x11/pc-notifications`) follow it exactly.

## Transport

- Socket: `/run/pc-wayland/bridge` inside every container, `/data/misc/pc-wayland/<user>/bridge` on
  Android (`SOCK_STREAM`). pc-containerd makes the folder (owner: the user's system uid, 0711) and
  bind-mounts it in every container of that user; PcWayland binds the socket once the folder exists, with
  mode 0666 (container users are mapped uids), and binds it again over a stale one after a restart.
- Who may connect: a process of one of this Android user's containers. The app reads the peer's uid and
  pid (`SO_PEERCRED`): the uid must be in the user's container range (pc-containerd's `ids.h`:
  `2000000000 + user * 100000`, 65536 ids), and the pid must be in a cgroup under
  `/sys/fs/cgroup/pc-containers/u<user>-<name>` (pc-containerd's `cgroup.c`), which names the container.
  `/proc/<pid>/cgroup` is read when it can be; Android's `/proc` hides other uids' processes from the system
  uid (`hidepid=2`), so the cgroups' `cgroup.procs`, readable by everyone, are searched next. Other peers are
  disconnected without a reply. **The container is never sent**: it comes from the connection.
- One JSON object per line, UTF-8, ended by `\n`, at most 65536 bytes. A longer line is dropped.
- Either side may send at any time; there are no request ids. Lines are handled in order, one at a time,
  per connection. A client that loses the connection connects again (pc-notifications every 5 s); the app
  forgets everything it held for that connection.

## File descriptors

Files travel as `SCM_RIGHTS` ancillary data on the `sendmsg` that carries the first bytes of the line
that names them. The line says how many it carries in `"fds"` (0 to 4); the receiver takes that many from
the files it received, in order, and closes them once the line is handled. A member that refers to a file
gives its index among the line's fds (`"fd":0`). Files are read with `pread` from offset 0 (a memfd shares
its offset with the sender). More than 16 files received without lines to take them closes the connection.

Both sides send files. Clients send pictures (sealed memfds) and the PDF of a print request; Android sends the
cast socket of a screen cast (`portal.response` to `portal.screencast_start`). Android sets the files on the
socket for the one write of the line (`LocalSocket.setFileDescriptorsForSend`, cleared after it); clients read
with `recvmsg` (`MSG_CMSG_CLOEXEC`) and keep the files in order until a line takes them, as Android does.

## Messages

Every line has a string `"type"`: `"hello"`, or `"<service>.<verb>"`. Unknown members are ignored. A line
of a service the connection did not get in its hello, or of an unknown verb, is logged and ignored.

### `hello`

The client's first line: the protocol version and the services it wants.

`{"type":"hello","version":1,"services":["notifications"]}`

The app answers with its version and the services it took (the ones it has):

`{"type":"hello","version":1,"services":["notifications"]}`

A client waits for that answer before it uses a service: a service missing from it is not served by this
app. The lower version applies. Saying hello again adds services.

Taking a service makes the connection that service's voice for its container: whatever an earlier
connection of the same container showed through it is cleared (see each service).

## Service `notifications`

`x11/pc-notifications`, the session bus's `org.freedesktop.Notifications` server, shows the container's
notifications in Android (`src/LinuxNotifications.kt`). The server keeps them: their ids, expiries and
actions. Android only shows them, and says what the person did.

On hello, Android removes every notification it shows for the container, and the server sends again each
one it still has (oldest first, `"replay":true`). When the connection ends, Android removes them all.

### Client to Android: `notifications.notify`

Shows a notification, or replaces the one of the same `id` (D-Bus `Notify`, `replaces_id`).

```json
{"type":"notifications.notify","id":7,"app_name":"Evolution","desktop_entry":"org.gnome.Evolution",
 "summary":"New mail","body":"<b>Ana</b>: lunch?","actions":[{"key":"reply","label":"Reply"}],
 "default":true,"urgency":1,"category":"email.arrived","transient":false,"resident":false,
 "silent":false,"replay":false,"progress":-1,
 "icon":{"format":"svg","fd":0},"image":{"format":"argb32","width":48,"height":48,"fd":1},"fds":2}
```

- `id`: the server's id (1 to 2^32 - 1), unique in the container. Android shows it with tag
  `linux:<container>` and this id (as a signed 32-bit number).
- `app_name`, `desktop_entry` (the hint, without `.desktop`): the Linux app. Android finds its launcher entry
  in that container (desktop file id, or its last dotted part) and posts on the app's channel,
  `linux:<container>/<desktop file id>` (else the desktop entry, else the app name), named as the entry
  (the `.desktop`'s `Name`) and grouped by container. The notification's header shows that name.
- `summary`, `body`: the body is the spec's markup (`b`, `i`, `u`, `a`; `img` is dropped). Line breaks count.
- `actions`: the buttons, in order (Android shows three at most). `default`: the notification has the
  `default` action, invoked by a click on it.
- `urgency` (0 low, 1 normal, 2 critical), `category` (the spec's, mapped to Android's categories),
  `transient`, `resident`: as in the spec. Expiry is the server's: Android never removes a notification by
  itself.
- `silent`: no sound or pop-up (low urgency, `suppress-sound`, or a replay). Every update of an `id` after
  the first is silent too.
- `progress`: the `value` hint, 0 to 100, or -1.
- `icon`: the app's icon (`app_icon`, found by the server in the container's icon themes or files);
  `image`: the spec's image (`image-data`, else `image-path`). Each is `format` `png` (any picture
  BitmapFactory reads), `svg` or `argb32` (with `width` and `height`; 4 bytes per pixel, A R G B), and the
  `fd` of a memfd with the bytes (at most 1 MiB; pc-notifications sends at most 512 KiB, 256 pixels a side
  for `argb32`). The image is shown large; without one, the icon; without either, the launcher entry's.

### Client to Android: `notifications.close`

`{"type":"notifications.close","id":7}`: the notification is gone (it expired, the app closed it, or an
action closed it). Android removes it.

### Android to client: `notifications.action`

`{"type":"notifications.action","id":7,"key":"default","token":"5f0c...e1"}`: a click (`key` `default`)
or a button (its `key`). On a click Android first brings the app's newest window to the front (by its
Wayland app_id; without a window and without a `default` action, it starts the app from its launcher
entry). `token` is an `xdg_activation_v1` token the compositor takes once (empty when the compositor does
not run). The server emits `ActivationToken` with it, then `ActionInvoked` when the notification has that
action, and closes the notification (`NotificationClosed`, reason 2) unless it is `resident`.

### Android to client: `notifications.closed`

`{"type":"notifications.closed","id":7}`: the person dismissed it. The server forgets it and emits
`NotificationClosed` with reason 2.

## Service `portal`

`x11/pc-portal`, the session bus's xdg-desktop-portal backend (`org.freedesktop.impl.portal.desktop.capivaos`),
asks Android for what needs it (`src/LinuxPortal.kt`, `core/Portal.kt`). Requests carry an `id`, pc-portal's,
unique on the connection; Android answers each request that waits for one with `portal.response` and the same
`id`. pc-portal fails (response 2) every request of a connection that ended.

### Android to client: `portal.settings`

Sent after hello and whenever one changes: the Settings portal's `org.freedesktop.appearance`.

`{"type":"portal.settings","color_scheme":1,"accent":"#6750a4","contrast":0}`

- `color_scheme`: 1 dark mode, 2 light. `contrast`: 1 when Android's contrast is high, else 0.
- `accent`: `#rrggbb`, Monet's `system_accent1_500` (pc-portal serves it as `(ddd)`).

### Client to Android: requests

| Type | Members | Android | Answer `paths` |
| --- | --- | --- | --- |
| `portal.open_file` | `home`, `title`, `multiple`, `directory`, `types` (mime types, `*/*` for any) | the document picker (`ACTION_OPEN_DOCUMENT`, or `ACTION_OPEN_DOCUMENT_TREE` for a folder) | the files in the shared home; a document of another provider is copied into `.cache/pc-wayland/open` first; a folder must be of the storage |
| `portal.save_file` | `home`, `title`, `name`, `mime` (may be empty), `folder` (where the picker opens: the folder of `current_file`, else `current_folder`; may be empty) | `ACTION_CREATE_DOCUMENT`, which makes the file, opened in `folder` when it is in the storage | its path; a file made outside the storage is removed and the answer is 2 |
| `portal.screenshot` | `home` | a capture of the display, saved as `Pictures/Screenshots/Screenshot_<date>-<time>.png` | that file |
| `portal.print` | `title`, `fd` 0, `fds` 1: the PDF | Android's print dialog | none (1 when nothing was printed) |
| `portal.access` | `app_id`, `title`, `subtitle`, `body`, `grant_label`, `deny_label` | a dialog; empty labels are Android's | none (0 granted, 1 denied) |
| `portal.inhibit` | `idle`, `suspend`, `app_id`, `reason` | a wake lock: the screen stays on for `idle`, the device awake for `suspend` only | no answer |
| `portal.screencast_start` | `app_id`, `display` (0; another display is refused) | a dialog; on yes, display 0 mirrored for the container (see "The cast socket") | none; `width`, `height` and the cast socket (`fds` 1) when 0 |
| `portal.screencast_stop` | the `id` of the start | ends that cast; a dialog still open for it starts nothing | no answer |
| `portal.uninhibit` | the `id` of the inhibit | releases it | no answer |
| `portal.shortcuts_bind` | `app_id`, `ids`, `descriptions`, `triggers` (side by side; a trigger is the shortcuts spec's, `CTRL+ALT+a`, or empty) | a dialog for the shortcuts it does not know for this container and app whose keys are free (none: no dialog); a "yes" keeps them | none; `ids`, `descriptions`, `triggers` of the bound ones (`triggers` as read, `Alt+Space`); a "no" answers 0 with the ones bound before |
| `portal.shortcuts_list` | `app_id` | nothing | as `shortcuts_bind`, the app's bindings |
| `portal.shortcuts_active` | `app_id`, `ids`: what the app's sessions hold now, the whole state (empty: none) | takes the keys of those bindings from every window, frees the others | no answer |
| `portal.shortcuts_configure` | `app_id` | the app's bindings, where the person removes them | no answer |
| `portal.remote_start` | `app_id`, `keyboard` (true; nothing else is offered) | a dialog; on yes, a notification with Stop while the session runs | none |
| `portal.remote_key` | the `id` of the start, `keycode` (evdev) or `keysym` (X), `pressed` | the key in the compositor's seat, for the focused Linux window when it is of the peer's container | no answer |
| `portal.remote_stop` | the `id` of the start | releases its keys, removes its notification | no answer |

`home` is the caller's `$HOME`, `/home/<user>`; anything else is refused. A connection holds 4 remote sessions at most;
a bind request names 32 shortcuts at most. pc-portal sends `shortcuts_active` again after every hello; everything held,
and every remote session, goes with the connection. Paths are absolute, inside the
container. A connection holds 32 wake locks at most; they all go when it ends, and pc-portal sends the ones
it still holds again after the next hello.

### Android to client: `portal.response`

`{"type":"portal.response","id":4,"response":0,"paths":["/home/ana/Download/a.pdf"]}`: `response` is the
portal's (0 done, 1 cancelled by the person, 2 failed).

A started screen cast: `{"type":"portal.response","id":9,"response":0,"paths":[],"width":1920,"height":1080,"fds":1}`.
The cast runs until its socket closes on either side, `portal.screencast_stop`, or the end of the connection
(Android stops every cast of the connection). A connection runs 4 casts at most.

### Android to client: shortcuts and remote control

- `{"type":"portal.shortcut","app_id":"","shortcut":"dictate","activated":true}`: the key of a held shortcut went down
  (`activated` true) or up (false). pc-portal emits `Activated` or `Deactivated` on every session of that app that
  bound that id.
- `{"type":"portal.shortcuts_changed","app_id":"","ids":[...],"descriptions":[...],"triggers":[...]}`: the person
  removed bindings of the app; these remain. Sent to the peers whose sessions of the app hold shortcuts.
- `{"type":"portal.remote_stopped","id":12}`: the person stopped the remote session (its notification's Stop). Its keys
  are released already; pc-portal closes the session.

Android takes a shortcut's keys with a custom input gesture of type `KEY_GESTURE_TYPE_PC_LINUX_SHORTCUT`
(frameworks/base): reported on the press of the key and on its release, never sent to the focused window.

### The cast socket

One `SOCK_SEQPACKET` socketpair per screen cast (`ScreenCastSession`, `native/android/screencast.cc`); its other
end goes to pc-portal, which hands it to the bundle's `pc-screencast` (`x11/pc-screencast/cast_socket.h`). Every
message is one packet of 80 bytes, little endian:

```c
struct Message {
    uint32_t type;        // 1 buffer, 2 frame (Android to client); 3 release (client to Android); 4 clear (Android)
    uint32_t slot;        // a buffer of Android's pool; never reused within a cast
    uint32_t width, height;
    uint32_t format;      // DRM fourcc (XBGR8888 for Android's RGBX_8888)
    uint32_t planes;      // buffer: one fd per plane rides on the packet (SCM_RIGHTS)
    uint64_t modifier;    // DRM format modifier (LINEAR = 0)
    uint32_t strides[4], offsets[4];
    uint64_t sequence;    // frame: counts the frames
    uint64_t time_ns;     // frame: CLOCK_MONOTONIC
};
```

- `buffer`: once per buffer of the ImageReader's pool, the first time a frame is in it: minigbm's handle of the
  `AHardwareBuffer` (`cros_gralloc_handle`: the plane fds, strides, offsets, DRM format and modifier).
- `frame`: the slot holds the newest frame; Android waited for its fence (`Image.getFence`) first. Android keeps
  the image open, so nothing draws into the slot, until the client answers `release` with that slot.
- `release`: the client is done with the slot (its consumer gave the PipeWire buffer back, or the frame was
  copied or dropped).
- `clear`: the display changed size; every slot is forgotten (Android does not wait for their releases) and
  new `buffer` messages follow with the new size.

Android ends the cast by shutting the socket down (the notification's Stop, `portal.screencast_stop`, the end of
the bridge connection); pc-screencast then ends, and pc-portal tells the app that the session closed.

## Service `a11y`

`x11/pc-a11y`, the session bus's `org.freedesktop.a11y.Manager` (`/org/freedesktop/a11y/Manager`, interface
`org.freedesktop.a11y.KeyboardMonitor`: `GrabKeyboard`, `UngrabKeyboard`, `SetKeyGrabs(au, a(uu))` and the
signal `KeyEvent(b u u u q)`), tells Android what a Linux screen reader (Orca) wants to see before the focused
app, and Android sends those keys back (`src/LinuxA11y.kt`, `core/A11y.kt`). Android passes the grabs to the
compositor, which takes the keys of the container's windows.

### Client to Android: `a11y.grabs`

`{"type":"a11y.grabs","all":false,"watch":false,"modifiers":[65379,65509],"keystrokes":[[65379,0],[107,4]]}`

The whole state each time (and after every hello): `all` is `GrabKeyboard`, `watch` is `WatchKeyboard` (every key is sent as `a11y.key` and none is taken from the app), `modifiers` the keysyms the screen
reader uses as its own modifiers, `keystrokes` its `(keysym, modifiers)` pairs, the modifiers being X11's bits
(Shift 1, Lock 2, Control 4, Mod1 8, Mod2 16, Mod4 64; Lock and Mod2 never count in a match). Nothing grabbed
gives the keys back to the apps; so does the end of the connection. A key press the screen reader takes is
one of `all`, a `modifiers` keysym, a listed combination, or any key while one of its modifiers is held; its
release goes to the screen reader too, and none of it reaches the app or changes the keyboard's state (Caps
Lock does not toggle).

### Android to client: `a11y.key`

`{"type":"a11y.key","released":false,"state":0,"keysym":65379,"unichar":0,"keycode":118}`

A key the compositor took: the members of `KeyEvent` (`keycode` is the evdev code plus 8). Key repeats are not
sent. TalkBack stays quiet over the windows of a container whose pc-a11y is connected (Settings.Secure
`pc_linux_quiet_talkback`, 1 by default).

## Adding a service

1. A `BridgeHandler` in `src/` with the service's name; `CompositorService` lists it for
   `LinuxBridgeService`. Its `onHello` and `onDisconnected` say when a connection starts and stops speaking
   for its container; `onMessage` gets each line and its files on the connection's thread.
2. Its messages here, under its own section, `"<service>.<verb>"`.
3. A client that says hello with the service and waits for it in the answer.

Planned: `open`, the requests of the bundle's `xdg-open` (today a FIFO, `/run/pc-wayland/open`, see the
README's "Opening links and files"), as `{"type":"open.request","home":"/home/u","target":"https://..."}`
handled by `OpenRequest.parse` and `LinkOpener`. The bridge would give it the container and an answer
(opened or why not) that the FIFO cannot.
