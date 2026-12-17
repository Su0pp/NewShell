# NewShell

A Wayland desktop shell for **Hyprland** and **niri**, written from scratch in C++20. It draws everything
itself with OpenGL ES (no Qt, GTK or Quickshell) in a Tokyo Night take on Material 3 Expressive:
floating pills, spring motion and shapes that morph into one another.

It is one program that replaces a bar, a notification daemon, a launcher, a lock screen, a wallpaper
picker, a screenshot tool and a handful of small helpers.

![The desktop with the bar](docs/screenshots/desktop.webp)

| | |
|---|---|
| ![Control centre](docs/screenshots/control-center.webp) | ![Lock screen](docs/screenshots/lock-screen.webp) |
| Control centre | Lock screen |
| ![Calendar and weather](docs/screenshots/calendar-weather.webp) | ![Media popup](docs/screenshots/media-popup.webp) |
| Calendar and weather | Media popup |
| ![Launcher](docs/screenshots/launcher.webp) | ![Screenshot tool](docs/screenshots/screenshot-tool.webp) |
| Launcher | Screenshot tool |
| ![Recording](docs/screenshots/recording.webp) | |
| Recording | |

## Features

**Bar**
- Workspaces as dots (numbers on hover), the focused window's icon and title, a clock pill that turns
  into a calendar, a media pill with cover, controls, a [cava](https://github.com/karlstav/cava)
  visualizer and an optional synced-lyrics line.
- System tray (StatusNotifierItem, with menus), volume, battery, and a red timer while recording.
- Top or bottom of the screen, one bar per monitor, fractional scaling, monitor hotplug.

**Popups**
- Calendar with ISO week numbers, and a weather chip that opens a six-day forecast with hourly detail
  ([Open-Meteo](https://open-meteo.com), no account or key).
- Media popup: large cover, player switcher, seek bar, shuffle and repeat, and a scrolling lyrics column
  with per-word highlighting when the player provides timed lyrics.
- Audio popup: output and input devices, per-app volume with icons.
- Battery popup: charge, time left, health, power profiles (power-profiles-daemon), and the batteries of
  mice, headsets and controllers.

**Control centre** (a side panel)
- Uptime, lock, wallpapers and a power menu (log out, restart, power off).
- Volume and brightness sliders; tiles for Wi-Fi, Bluetooth, Do Not Disturb, night mode, game mode and
  caffeine.
- Wi-Fi through NetworkManager: scanning, connecting, passwords, forgetting networks.
- Bluetooth through BlueZ: scanning, pairing (including PIN, passkey and code confirmation), battery levels.
- A system monitor card (CPU, memory and GPU load and temperature, with graphs).
- A player card and the notification list.

**Notifications**
- A full `org.freedesktop.Notifications` server: toasts with actions, grouping by app, history,
  per-app mute, Do Not Disturb, critical notifications.

**Launcher**
- Apps from `.desktop` files, ranked by use, with favourites and hidden apps.
- Calculator and unit converter, open windows, quick actions and web search.
- An emoji and symbol picker: search by name or keyword, recent picks first, a skin tone setting, and
  arrows, maths, currency, Greek letters and other symbols alongside the emoji. A pick is copied and typed
  into the window you were in.
- Pages: clipboard history (text and pictures), word tools (anagrams, fill-in-the-blanks, reverse),
  `:settings`, `:location`, `:backup` and more (`:help` lists them).

**Window overview**
- Every window at a glance with live previews (Hyprland), search, Alt+Tab-style cycling, dragging windows
  between workspaces and closing them.

**Lock screen**
- `ext-session-lock-v1` with PAM, the blurred wallpaper, clock, weather, a player card with lyrics,
  notifications that arrived while locked, and power buttons. Locks on `loginctl lock-session`, the lid and
  before sleep.

**Wallpapers**
- A carousel switcher with search and per-monitor choice. Still pictures, videos (mpvpaper), GIFs and
  animated WebP. Moving wallpapers pause while locked, on battery and in game mode.
- An optional colour theme generated from the wallpaper (Material 3 style, contrast-checked).

**Screenshots and recording**
- Region, window or screen from a frozen frame, with a delay, copy and save, recent captures, marking up
  (pen, arrow, box, highlight, and blur and pixelate brushes for hiding things, each in four widths, in six
  colours including black) and
  text recognition (tesseract).
- Screen recording through wf-recorder, wl-screenrec or gpu-screen-recorder, with system sound and mic.

**And also**
- On-screen displays for volume, Caps/Num Lock and devices that connect.
- Night mode, by hand or from sunset to sunrise for your location.
- Game mode: turns on for fullscreen windows, freezes moving wallpapers, stops the visualizer, removes
  animations and holds notifications until you are done.
- Caffeine: keeps the screen from dimming, locking or sleeping.
- Backup and restore of your setup to one JSON file.

## Requirements

- A Wayland compositor with `wlr-layer-shell`: **Hyprland** or **niri** for the full feature set. Other
  wlroots compositors (sway, for example) run the shell, but without workspaces, windows or the overview.
- A C++20 compiler (GCC 13 or later, or Clang 17 or later), Meson 1.1 or later, Ninja.
- OpenGL ES 2 through EGL. Mesa and the NVIDIA proprietary driver both work.

## Dependencies

On Arch Linux and its derivatives:

```sh
sudo pacman -S --needed base-devel meson ninja wayland wayland-protocols libglvnd mesa libdrm \
    pango cairo nlohmann-json systemd-libs curl gdk-pixbuf2 librsvg libpulse libxkbcommon pam
```

| Build dependency | Used for |
|---|---|
| wayland, wayland-protocols (1.32 or later) | the Wayland connection and protocols |
| EGL, GLES 2, wayland-egl, gbm, libdrm | drawing; window previews in GPU memory |
| pango, cairo | text and icons |
| gdk-pixbuf2, librsvg | pictures, covers and SVG icons |
| nlohmann-json | settings, IPC and state files |
| libsystemd (sd-bus) | D-Bus: MPRIS, tray, notifications, BlueZ, NetworkManager, logind |
| libpulse | volume (works on PipeWire through `pipewire-pulse`) |
| libcurl (7.85 or later) | cover art and the weather |
| libxkbcommon | typing in every keyboard layout |
| PAM | checking the password on the lock screen |

### Runtime programs

Everything here is optional; a feature whose program is missing is hidden or says what is needed.

| Program | For |
|---|---|
| `pipewire-pulse` (or PulseAudio) | volume control |
| `networkmanager` | the Wi-Fi tile and page |
| `bluez` | the Bluetooth tile and page |
| `power-profiles-daemon` | power profiles in the battery popup |
| `cava` | the visualizer |
| `wl-clipboard` | clipboard history, copying results and screenshots |
| `xdg-utils` | web search from the launcher |
| `wtype` | typing a picked emoji into the window (without it, the emoji is only copied) |
| `brightnessctl` | the brightness slider |
| `hyprpaper` (Hyprland) or `swaybg` (niri) | still wallpapers |
| `mpvpaper`, `awww` (or `swww`), `ffmpeg` | video and GIF wallpapers, and their thumbnails |
| `hyprsunset` (Hyprland) or `gammastep` (niri) | night mode |
| `wf-recorder`, `wl-screenrec` or `gpu-screen-recorder` | screen recording |
| `tesseract` and its language data | reading text from screenshots |
| `words` | dictionary for the launcher's word tools |
| `hypridle` (or another idle daemon) | locking when idle |

### Fonts

The shell uses **Google Sans** (Google Sans Flex works) for text and **JetBrainsMono Nerd Font** for icons.
It runs without them, but looks wrong, and the log says which is missing.
The emoji picker draws emoji with a colour emoji font, such as **Noto Color Emoji** (`noto-fonts-emoji`).

## Building

```sh
git clone https://github.com/Su0pp/NewShell.git
cd NewShell
meson setup build --buildtype=release
meson compile -C build
```

Run it from the build folder to try it out (`--bottom` puts the bar at the bottom):

```sh
./build/NewShell
```

To install it into `/usr/local` (the program, plus a `shell-new` link to it, its old name):

```sh
sudo meson install -C build
```

## Setup

Only one notification daemon can run at a time, so stop `mako`, `dunst`, `swaync` or whatever else you use,
and take it out of your autostart. The same goes for another bar, and for `swaybg` on niri if your config
starts one.

### Hyprland

In `~/.config/hypr/hyprland.conf`:

```ini
exec-once = NewShell

bind = SUPER, SPACE, exec, NewShell toggle launcher
bind = SUPER, TAB, exec, NewShell toggle overview
bind = SUPER, V, exec, NewShell toggle clipboard
bind = SUPER, PERIOD, exec, NewShell toggle emoji
bind = SUPER, W, exec, NewShell toggle wallpapers
bind = SUPER, L, exec, NewShell lock
bind = , Print, exec, NewShell toggle screenshot
bind = SUPER SHIFT, R, exec, NewShell toggle recording
bind = SUPER, G, exec, NewShell toggle game-mode

# Keep the screenshot overlay out of the picture it takes.
layerrule = noanim, capture
```

Switching workspaces uses Hyprland's Lua dispatchers, so it needs a Lua Hyprland config.

### niri

In `~/.config/niri/config.kdl`:

```kdl
spawn-at-startup "NewShell"

binds {
    Mod+Space { spawn "NewShell" "toggle" "launcher"; }
    Mod+Tab { spawn "NewShell" "toggle" "overview"; }
    Mod+V { spawn "NewShell" "toggle" "clipboard"; }
    Mod+Period { spawn "NewShell" "toggle" "emoji"; }
    Mod+W { spawn "NewShell" "toggle" "wallpapers"; }
    Mod+L { spawn "NewShell" "lock"; }
    Print { spawn "NewShell" "toggle" "screenshot"; }
    Mod+Shift+R { spawn "NewShell" "toggle" "recording"; }
    Mod+G { spawn "NewShell" "toggle" "game-mode"; }
}
```

On niri, the overview shows app icons instead of live window previews (niri has no protocol for capturing a
single window), still wallpapers go through `swaybg`, and night mode uses `gammastep`.

### Locking when idle

The lock screen reacts to logind, so an idle daemon only has to ask logind. With hypridle:

```ini
general {
    lock_cmd = loginctl lock-session
    before_sleep_cmd = loginctl lock-session
}
```

The password is checked with PAM, using the first of `newshell`, `system-auth` and `login` in `/etc/pam.d`.
To use a service of its own, create `/etc/pam.d/newshell`:

```
auth    include system-auth
account include system-auth
```

## Commands

A running shell is controlled with `NewShell <command>`:

| Command | Does |
|---|---|
| `NewShell toggle launcher` | opens or closes the launcher |
| `NewShell toggle clipboard` | opens or closes the clipboard history |
| `NewShell toggle emoji` | opens or closes the emoji and symbol picker |
| `NewShell toggle overview` | opens or closes the window overview |
| `NewShell cycle windows` | opens the overview, or moves to the next window |
| `NewShell toggle screenshot` | opens or closes the screenshot overlay |
| `NewShell toggle recording` | starts or stops recording the screen |
| `NewShell toggle wallpapers` | opens the wallpaper switcher |
| `NewShell toggle game-mode` | switches game mode on or off |
| `NewShell toggle caffeine` | keeps the screen awake, or stops |
| `NewShell lock` | locks the screen |
| `NewShell backup [file]` | saves your setup to a JSON file |
| `NewShell restore <file>` | puts a saved setup back |
| `NewShell icon <class> [pid]` | explains how a window's icon is looked up |
| `NewShell help` | lists the commands |

The command exits with status 1 when no shell is running.

## Configuration

Most things are set in the launcher: type `:settings`, filter by typing, and change values with the arrows,
the mouse, or by clicking a number to type it. Changes apply at once.

Other launcher pages:

| Page | What it does |
|---|---|
| `:location Helsinki` | sets your location (by name or as `lat lon`) for night mode and the weather |
| `:clip` | clipboard history |
| `:emoji smile`, `:symbols arrow` | emoji and symbols; Enter copies one |
| `:backup` | saves and restores backups |
| `:calc` | recent calculator answers |
| `:hidden` | apps you have hidden |
| `:un`, `:fill`, `:reverse` | word tools |
| `:help` | lists every page |

Things fixed at build time (colours, sizes, fonts, spring motion, the visualizer, ignored media players)
live in `src/theme.hpp` and `src/config.hpp`.

### Files

| Path | Holds |
|---|---|
| `~/.local/state/newshell/settings.json` | settings that differ from the defaults |
| `~/.local/state/newshell/launcher.json` | favourites, hidden apps, usage and calculator history |
| `~/.local/state/newshell/clipboard.json`, `clipboard-images/` | clipboard history (readable only by you) |
| `~/.local/state/newshell/notifications` | muted apps and Do Not Disturb |
| `~/.local/state/newshell/wallpapers` | the wallpaper of each monitor |
| `~/.local/state/newshell/weather.json`, `place.json` | the last forecast and the location's name |
| `~/.local/share/newshell/backups/` | backups |
| `~/.cache/newshell/` | thumbnails, posters, logs |
| `~/Pictures/Wallpapers`, `~/Pictures/Screenshots`, `~/Videos/Recordings` | wallpapers, screenshots and recordings |

### Environment variables

| Variable | Effect |
|---|---|
| `NEWSHELL_WALLPAPERS` | another wallpaper folder |
| `NEWSHELL_SHOTS`, `NEWSHELL_RECORDINGS` | other folders for screenshots and recordings |
| `NEWSHELL_OCR_LANG` | tesseract languages for reading text, e.g. `eng+fin` |
| `NEWSHELL_PAM_SERVICE` | the PAM service for the lock screen |
| `NEWSHELL_NO_SONG_CARD` | no "now playing" card when a song starts |
| `NEWSHELL_TRACE=1` | writes every Wayland message to `~/.cache/newshell/wayland-trace.log`, for crash reports |

Coming from **shell-new**, the old name: its folders are moved to the `newshell` ones on the first start,
`SHELL_NEW_*` variables still count, and the `shell-new` command still works.

## Optional integrations

- **Lyrics** come from the [Kaiku](https://github.com/Su0pp/Kaiku) music player through `kaiku --ctl`. Without
  it, the media pill and popups show the artist instead.
- **Browser media** is ignored unless it comes through Plasma Browser Integration, since browsers' own
  MPRIS players are unreliable.
- **Settings from [NewBar](https://github.com/Su0pp/NewBar)** (the Quickshell bar this replaces) are imported the first time, when found.

## Troubleshooting

- **No notifications:** another daemon owns `org.freedesktop.Notifications`. The log says which; stop it.
- **No workspaces in the bar:** the shell did not find Hyprland or niri. The log says
  `window manager: Hyprland` or `window manager: niri` when it does.
- **A protocol error crash:** run with `NEWSHELL_TRACE=1` and attach the end of
  `~/.cache/newshell/wayland-trace.log` to the report.
- **A window shows a letter instead of an icon:** run `NewShell icon <class> <pid>` to see why; usually a
  `.desktop` file with `StartupWMClass=<class>` fixes it.
- **Wallpaper player problems:** see `~/.local/state/newshell/wallpaper-player.log`. On NVIDIA, try
  "Video wallpaper: decoding" → Software in `:settings` if a video stutters.

## Project layout

| Path | Contents |
|---|---|
| `src/app.*` | Wayland connection, globals, monitors and the event loop |
| `src/bar.*`, `src/panel.*`, `src/launcher.*`, `src/lock.*`, `src/overview.*`, `src/switcher.*` | the shell's surfaces |
| `src/scene.*`, `src/renderer.*`, `src/text.*`, `src/egl.*` | layout, OpenGL drawing and text |
| `src/spring.*`, `src/ui.*`, `src/theme.hpp` | motion and the visual theme |
| `src/wm.*`, `src/hyprland.*`, `src/niri.*` | compositor IPC |
| `src/media.*`, `src/tray.*`, `src/notifications.*`, `src/bluetooth.*`, `src/wifi.*`, `src/logind.*` | D-Bus services |
| `src/audio.*`, `src/cava.*`, `src/lyrics.*` | sound, the visualizer and lyrics |
| `src/wallpapers.*`, `src/animated.*`, `src/palette.*` | wallpapers and the generated colour theme |
| `src/capture*.*`, `src/recorder.*`, `src/dmabuf.*` | screenshots, recording and window previews |
| `src/weather.*`, `src/sun.*`, `src/sysmon.*`, `src/power.*` | weather, sun times, system monitor, batteries |
| `src/emoji.*`, `src/emoji_data.inc`, `tools/gen-emoji.py` | the emoji picker and the script that makes its table |
| `protocols/` | Wayland protocol definitions not shipped in `wayland-protocols` |

## Contributing

Issues and pull requests are welcome. Please describe what you saw (and your compositor and GPU), and keep
pull requests focused on one change. Build with `warning_level=2` and keep the build free of warnings.

## License

NewShell is free software: you can redistribute it and/or modify it under the terms of the GNU General
Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
option) any later version. See [LICENSE](LICENSE).

The protocol definitions in `protocols/` keep their own licenses, given at the top of each file.
