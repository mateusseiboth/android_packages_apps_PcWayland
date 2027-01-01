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

Both sides send files. Clients send pictures (sealed memfds), the PDF of a print request and the attachments of an email draft; Android sends the
cast socket of a screen cast (`portal.response` to `portal.screencast_start`) and the camera socket of a camera
stream (`camera.started`). Android sets the files on the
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
`id`. pc-portal fails (response 2) every request of a connection that ended. CUPS's `android` backend
(`x11/pc-cups-backend`) is a second client of this service: one connection per print job, with only `portal.print`
(id 1), held until Android answers it, since Android drops a request whose connection ends.

### Android to client: `portal.settings`

Sent after hello and whenever one changes: the Settings portal's `org.freedesktop.appearance`.

`{"type":"portal.settings","color_scheme":1,"accent":"#6750a4","contrast":0}`

- `color_scheme`: 1 dark mode, 2 light. `contrast`: 1 when Android's contrast is high, else 0.
- `accent`: `#rrggbb`, Monet's `system_accent1_500` (pc-portal serves it as `(ddd)`).

### Client to Android: requests

| Type | Members | Android | Answer `paths` |
| --- | --- | --- | --- |
| `portal.open_file` | `home`, `title`, `multiple`, `directory`, `types` (mime types, `*/*` for any) | the document picker (`ACTION_OPEN_DOCUMENT`, or `ACTION_OPEN_DOCUMENT_TREE` for a folder) | the files in the shared home; a document of another provider is copied into `.cache/pc-wayland/open` first; a folder must be of the storage |
| `portal.save_file` | `home`, `title`, `name`, `mime` (may be empty) | `ACTION_CREATE_DOCUMENT`, which makes the file | its path; a file made outside the storage is removed and the answer is 2 |
| `portal.save_files` | `home`, `title`, `names` (at most 64) | `ACTION_OPEN_DOCUMENT_TREE`, then each name made in that folder | their paths in the order of `names`; none when the folder is not of the storage (2) |
| `portal.screenshot` | `home` | a capture of the display, saved as `Pictures/Screenshots/Screenshot_<date>-<time>.png` | that file |
| `portal.account` | `home`, `app_id`, `reason` | a dialog; on yes, the Android user's name and photo (saved in the home as `.cache/pc-wayland/account/avatar.png`) | `name` (may be empty) and `paths` with the photo, none without one (1 when denied) |
| `portal.location_start` | `app_id`, `accuracy` (GeoClue's level, 0 to 5), `distance` (meters), `time` (seconds) | `LocationManager` updates for that client (asks Android's permission first when missing) | no answer: fixes (`portal.location`), or `portal.location_stopped` when it cannot run |
| `portal.location_stop` | the `id` of the start | removes its updates | no answer |
| `portal.wallpaper` | `app_id`, `set_on` (`background`, `lockscreen` or `both`), `fd` 0, `fds` 1: the picture | a dialog with the picture; on yes, the Android wallpaper | none (1 when refused, 2 when not an image) |
| `portal.email` | `app_id`, `addresses`, `cc`, `bcc`, `subject`, `body`, `names` (file names, may be empty strings), `fds` 0 to 4: the attachments | Android's chooser for a draft: `ACTION_SENDTO`, or `ACTION_SEND` with the files as content URIs | none (2 when no app opened it) |
| `portal.choose_app` | `app_id`, `uri`, `choices` (desktop file ids), `names` (side by side), `last_choice` | a dialog listing the names, the last choice first | none; `choice`, the id picked (1 when cancelled) |
| `portal.pick_color` | `app_id` | the display's capture frozen over the desktop; the person taps a pixel | none; `color`, `#rrggbb` (1 when cancelled) |
| `portal.print` | `title`, `fd` 0, `fds` 1: the PDF | Android's print dialog | none (1 when nothing was printed) |
| `portal.access` | `app_id`, `title`, `subtitle`, `body`, `grant_label`, `deny_label` | a dialog; empty labels are Android's | none (0 granted, 1 denied) |
| `portal.camera_access` | `app_id` | the container's camera answer (service `camera`): kept, or asked once in a dialog and kept | none (0 allowed, 1 not) |
| `portal.inhibit` | `idle`, `suspend`, `app_id`, `reason` | a wake lock: the screen stays on for `idle`, the device awake for `suspend` only | no answer |
| `portal.screencast_start` | `app_id`, `display` (optional: a display id the app named; without it the dialog lists the displays), `cursor_mode` (`hidden` when absent, `embedded`, `metadata`), `persist_mode` (0, 1 or 2), `restore_token` (what Android answered last time, may be empty) | a dialog (display to pick, "do not ask again" when `persist_mode` is above 0 and `app_id` is not empty); on yes, the display mirrored for the container (see "The cast socket"). A `restore_token` that is the app's remembered share, for a display that is still there, skips the dialog | none; `width`, `height`, `cursor_mode`, `restore_token`, `persist_mode` and the cast socket (`fds` 1) when 0 |
| `portal.screencast_stop` | the `id` of the start | ends that cast; a dialog still open for it starts nothing | no answer |
| `portal.uninhibit` | the `id` of the inhibit | releases it | no answer |
| `portal.shortcuts_bind` | `app_id`, `ids`, `descriptions`, `triggers` (side by side; a trigger is the shortcuts spec's, `CTRL+ALT+a`, or empty) | a dialog for the shortcuts it does not know for this container and app whose keys are free (none: no dialog); a "yes" keeps them | none; `ids`, `descriptions`, `triggers` of the bound ones (`triggers` as read, `Alt+Space`); a "no" answers 0 with the ones bound before |
| `portal.shortcuts_list` | `app_id` | nothing | as `shortcuts_bind`, the app's bindings |
| `portal.shortcuts_active` | `app_id`, `ids`: what the app's sessions hold now, the whole state (empty: none) | takes the keys of those bindings from every window, frees the others | no answer |
| `portal.shortcuts_configure` | `app_id` | the app's bindings, where the person removes them | no answer |
| `portal.remote_start` | `app_id`, `keyboard` (true; nothing else is offered) | a dialog; on yes, a notification with Stop while the session runs | none |
| `portal.remote_key` | the `id` of the start, `keycode` (evdev) or `keysym` (X), `pressed` | the key in the compositor's seat, for the focused Linux window when it is of the peer's container | no answer |
| `portal.remote_stop` | the `id` of the start | releases its keys, removes its notification | no answer |

Every request that shows something (`open_file`, `save_file`, `save_files`, `print`, `access`, `screencast_start`,
`shortcuts_bind`, `remote_start`, `choose_app`, `account`, `wallpaper`) also carries `parent_window`, the portal's own
string: `wayland:<handle>` is a window exported with xdg-foreign, and Android starts `PortalActivity` over that
window's task; `x11:<xid>`, empty or unknown opens it alone.

`home` is the caller's `$HOME`, `/home/<user>`; anything else is refused. A connection holds 4 remote sessions at most;
a bind request names 32 shortcuts at most. pc-portal sends `shortcuts_active` again after every hello; everything held,
and every remote session, goes with the connection. Paths are absolute, inside the
container. A connection holds 32 wake locks at most; they all go when it ends, and pc-portal sends the ones
it still holds again after the next hello.

### Android to client: `portal.response`

`{"type":"portal.response","id":4,"response":0,"paths":["/home/ana/Download/a.pdf"]}`: `response` is the
portal's (0 done, 1 cancelled by the person, 2 failed).

A started screen cast: `{"type":"portal.response","id":9,"response":0,"paths":[],"width":1920,"height":1080,"cursor_mode":"embedded","restore_token":"","persist_mode":0,"fds":1}`.
`cursor_mode` is what the cast really does with the pointer: `hidden` and `metadata` casts keep Android's pointer
out of the picture with a trusted overlay window, and when Android refuses that window the cast is an `embedded` one.
`restore_token` is empty and `persist_mode` 0 unless the person asked to remember the share (and the app has an id);
`persist_mode` 2 lasts until the person revokes it (App info of a Linux app, Screen sharing), 1 until the container's
session ends. Android keeps the token with the app's id and the display's unique id; apps without an id are not
remembered. The cast runs until its socket closes on either side, `portal.screencast_stop`, or the end of the connection
(Android stops every cast of the connection). A connection runs 4 casts at most.

### Android to client: location

- `{"type":"portal.location","id":3,"latitude":-15.78,"longitude":-47.93,"time":1766000000000,"accuracy":20.0}`: a fix of
  the `portal.location_start` with that `id`; `altitude`, `speed` (m/s) and `heading` (degrees) only when Android knows them.
- `{"type":"portal.location_stopped","id":3}`: Android cannot give that client fixes. pc-portal sends the started clients'
  lines again after every hello.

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
    uint32_t type;        // 1 buffer, 2 frame (Android to client); 3 release (client to Android); 4 clear (Android);
                          // 5 cursor image, 6 cursor move (Android, metadata casts only)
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

- `cursor image` (metadata casts): the pointer's picture, `width` by `height` pixels (64 at most), `format` DRM
  ABGR8888 (RGBA bytes), `strides[0]` its row size, `offsets[0]` and `offsets[1]` the hotspot; one memfd with the pixels
  rides on the packet (`planes` 1). It is a plain arrow: the shape the system pointer takes over an app is not known.
- `cursor move` (metadata casts): the pointer is at (`width`, `height`), two signed pixels on the cast's display; `format`
  is 1 while a mouse pointer is on it. Android sends at most one every 16 ms and may drop one when the container
  reads slowly. pc-screencast writes the newest into `SPA_META_Cursor` of every buffer, and sends an empty buffer
  (`SPA_CHUNK_FLAG_CORRUPTED`) with it when the pointer moved and the screen did not.

Android ends the cast by shutting the socket down (the notification's Stop, `portal.screencast_stop`, the end of
the bridge connection); pc-screencast then ends, and pc-portal tells the app that the session closed.

## Service `camera`

`x11/pc-camera` publishes Android's cameras as PipeWire camera nodes in the container's PipeWire (`src/LinuxCamera.kt`,
`src/CameraSession.kt`, `core/Camera.kt`). Android lists its cameras; pc-camera asks for one while a consumer streams
its node, and Android opens it only then, once the container may use the camera.

### Android to client: `camera.added`, `camera.removed`

`{"type":"camera.added","camera":"0","name":"Front camera","widths":[1280,1920,640],"heights":[720,1080,480],"rates":[30,30,30]}`

- Sent for every camera after hello, then for each camera that comes or changes (a USB camera plugged in).
  `camera` is Camera2's id. `name` is what the apps show: "Front camera", "Back camera", "USB camera <product>" (the
  USB product name when there is one USB camera), numbered when two share a name; in Android's language.
- `widths`, `heights`, `rates`, side by side: the sizes the camera gives in YUV_420_888 and the fastest rate of each
  (from its minimum frame duration, within its AE target ranges), at most 16, the one nearest 1280x720 first and those
  above 1920x1080 last.
- `{"type":"camera.removed","camera":"0"}`: the camera went (unplugged). Its stream, if one runs, has ended already.

### Client to Android: `camera.start`, `camera.stop`

`{"type":"camera.start","camera":"0","stream":3,"width":1280,"height":720,"fps":30}`: open the camera at a listed
size. `stream` is pc-camera's, above 0 and unique on the connection. `fps` is held to the size's fastest; Android sets
the AE target range that ends at it (the steadiest), else the lowest that reaches it.

`{"type":"camera.stop","stream":3}`: the stream is over; the camera closes. A stop that comes while its start waits
for the person's answer cancels it.

Before the first start of a container, Android asks the person whether its Linux apps may use the camera, and keeps
the answer for the container (`LinuxCameraAccess`, per Android user; the Camera portal's question, `portal.camera_access`,
is the same answer). A connection runs 4 streams at most, and one per camera: a newer start of the same camera
replaces the older. Another container that opens the same camera takes it (Camera2 gives it to the newest).

### Android to client: `camera.started`, `camera.failed`

- `{"type":"camera.started","camera":"0","stream":3,"width":1280,"height":720,"fps":30,"fds":1}`: the camera opens,
  and the line carries the camera socket.
- `{"type":"camera.failed","camera":"0","stream":3}`: refused by the person, an unknown camera or size, or too many
  streams. pc-camera asks again only when its consumer stops and starts again, or takes another format.

### The camera socket

A `SOCK_SEQPACKET` socketpair per stream; the messages are the cast socket's (the same 80 bytes, the same types), with
NV12 buffers in memfds:

- `buffer`: once per buffer of Android's pool (3 at most), before its first frame: one fd (a memfd of one frame),
  `format` DRM's NV12, `planes` 2 (both in that fd), `strides[0]` and `strides[1]` the width rounded up to even,
  `offsets[0]` 0 and `offsets[1]` the stride times the height, `modifier` 0.
- `frame`: the slot holds the newest frame, `time_ns` its CLOCK_MONOTONIC when Android copied it.
- `release`: the client is done with the slot (it copied the frame or dropped it). A frame that finds every slot with
  the client is dropped by Android.

Android ends the stream by shutting the socket down: `camera.stop`, the camera's notification's Stop, the person
blocking the camera for the container, the camera unplugged, taken by another app or failing, the end of the bridge
connection. The client closing its end stops the camera too.

## Service `mpris`

`x11/pc-mpris`, a client of the session bus's `org.mpris.MediaPlayer2.*` players (`src/LinuxMpris.kt`,
`core/Mpris.kt`), shows each player as a MediaSession in Android's media controls. Players are told by their bus
name (`id`), unique in the container.

On hello, Android releases every session it holds for the container, and pc-mpris sends each player again. When
the connection ends, Android releases them all.

### Client to Android: `mpris.player`

The player's whole state, sent again when anything of it changes (and its position with it).

```json
{"type":"mpris.player","id":"org.mpris.MediaPlayer2.vlc","identity":"VLC media player","desktop_entry":"vlc",
 "title":"Song","artist":"Ana, Bia","album":"Album","status":"Playing","length_ms":200000,"position_ms":5000,
 "rate_milli":1000,"can_play":true,"can_pause":true,"can_next":true,"can_previous":false,"can_seek":true,
 "art":{"format":"png","fd":0},"fds":1}
```

- `status`: `Playing`, `Paused` or `Stopped` (`PlaybackStatus`). `length_ms` is 0 when unknown. `rate_milli` is the
  speed times 1000. The `can_*` members are the player's `CanPlay`, `CanPause`, `CanGoNext`, `CanGoPrevious`,
  `CanSeek`. Android takes `position_ms` as read at the moment of the line and runs it forward at the speed while
  `Playing`.
- `art`: absent when the cover is the one Android already has; `null` when there is none (or it could not be read);
  else the picture, as the notifications' `image`: `format` `png` (any picture BitmapFactory reads) and the `fd` of a
  memfd with the bytes (at most 8 MiB). Only `file://` covers are read.

### Client to Android: `mpris.gone`

`{"type":"mpris.gone","id":"org.mpris.MediaPlayer2.vlc"}`: the player left the bus. Android releases its session.

### Android to client: `mpris.control`

`{"type":"mpris.control","id":"org.mpris.MediaPlayer2.vlc","action":"seek","position_ms":42000}`

- `action`: `play`, `pause`, `next`, `previous`, `stop` or `seek` (`position_ms`, absolute). pc-mpris calls the
  player's `Play`, `Pause`, `Next`, `Previous`, `Stop` and `SetPosition` (`Seek` by the distance when the player
  gave no track id). An unknown player or action is ignored.
- Android sends `pause` to every playing player when the audio output becomes noisy (headphones unplugged).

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

## Service `audio`

`x11/pc-audio`, started by pc-portal with the session, makes the container's PipeWire sinks and sources for Android's
own outputs and inputs, and (when the person turned it on) a sink per Linux app that Android plays on a player of its
own (`src/LinuxAudio.kt`, `core/AudioDevices.kt`). Every pipe is a FIFO Android makes in the audio folder
(`/run/pc-wayland/audio`) before it names it; pc-audio loads `libpipewire-module-pipe-tunnel` on it. On hello, Android
removes every pipe an earlier connection of the container had and announces every device again; when the connection
ends it removes them all, and pc-audio unloads their modules.

### Android to client

- `{"type":"audio.settings","per_app":false}`: after hello and whenever `pc_linux_audio_per_app` changes. With
  `per_app` false pc-audio moves no stream and lets every app sink go.
- `{"type":"audio.device_added","kind":"sink","id":12,"node":"android-out-12","fifo":"/run/pc-wayland/audio/debian.out.12","description":"DELL U2720Q (Display)","rate":48000,"channels":6,"position":"FL,FR,FC,LFE,RL,RR"}`:
  an Android output (`kind` `sink`: pc-audio writes S16LE of that rate and channels, interleaved in `position`'s
  order) or input (`source`: Android writes, while the source reads). `id` is `AudioDeviceInfo.getId`.
- `{"type":"audio.device_removed","kind":"sink","id":12,"node":"android-out-12"}`: the device is gone; so is its FIFO.
- `{"type":"audio.app_ready","app":"firefox","node":"android-app-3","fifo":"/run/pc-wayland/audio/debian.app.3","rate":48000,"channels":2,"position":"FL,FR"}`:
  the answer to `app_open`: the app's player waits on that FIFO.
- `{"type":"audio.app_refused","app":"firefox"}`: no player (per-app players are off, or the container holds 32).

### Client to Android

- `{"type":"audio.app_open","app":"firefox","name":"Firefox","binary":"firefox","app_id":"","icon":"firefox"}`: a
  Linux app plays through the default sink. `app` is pc-audio's key for it (a Flatpak's app id, else the binary, else
  `application.name`, else the node's name), `name` what Android shows when no launcher entry matches
  (`application.name`, else the binary), `binary` `application.process.binary`, `app_id` the Flatpak's app id
  (`pipewire.access.portal.app_id`, which PipeWire reads from the sandbox; empty outside Flatpak) and `icon`
  `application.icon_name` (or PipeWire's `application.icon-name`). Android names the player after the launcher entry
  `app_id` (a Flatpak), else `icon`, else `binary` points to (`AudioApps`), whose icon PcSound shows.
- `{"type":"audio.app_close","app":"firefox"}`: the app's sink is gone (no stream for 30 s, per-app players turned
  off, or "Android" is no longer the default sink); Android stops its player and removes its FIFO.
- `{"type":"audio.source","node":"android-mic","linked":true}`: whether a stream is linked to one of the sources
  Android feeds (`android-mic`, the container's own `<container>.in`, or `android-in-<id>`), after hello for each
  one, whenever its first stream is linked or its last one goes, and `false` for all when PipeWire goes away. Android
  records into the source's FIFO only while it is `true` and the source reads (`MicIn`). A node's state is not used:
  PipeWire before 0.3.51 runs a source with nothing linked. Without these (an older pc-audio) Android guesses from
  the FIFO's reads alone.

## Adding a service

1. A `BridgeHandler` in `src/` with the service's name; `CompositorService` lists it for
   `LinuxBridgeService`. Its `onHello` and `onDisconnected` say when a connection starts and stops speaking
   for its container; `onMessage` gets each line and its files on the connection's thread.
2. Its messages here, under its own section, `"<service>.<verb>"`.
3. A client that says hello with the service and waits for it in the answer.

Clients today: `pc-notifications` (`notifications`), `pc-portal` and `pc-cups-backend` (`portal`), `pc-a11y` (`a11y`),
`pc-mpris` (`mpris`), `pc-audio` (`audio`), `pc-camera` (`camera`).

Planned: `open`, the requests of the bundle's `xdg-open` (today a FIFO, `/run/pc-wayland/open`, see the
README's "Opening links and files"), as `{"type":"open.request","home":"/home/u","target":"https://..."}`
handled by `OpenRequest.parse` and `LinkOpener`. The bridge would give it the container and an answer
(opened or why not) that the FIFO cannot.
