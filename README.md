# NewShell

[![Build](https://github.com/Su0pp/NewShell/actions/workflows/build.yml/badge.svg)](https://github.com/Su0pp/NewShell/actions/workflows/build.yml)

A Wayland desktop shell for **Hyprland** and **niri**, written from scratch in C++20. It draws everything
itself with OpenGL ES (no Qt, GTK or Quickshell) in a Tokyo Night take on Material 3 Expressive:
floating pills, spring motion and shapes that morph into one another.

It is one program that replaces a bar, a notification daemon, a launcher, a lock screen, a wallpaper
picker, a screenshot tool and a handful of small helpers.

![The desktop with the bar, icons and dock](docs/screenshots/desktop.webp)

| | |
|---|---|
| ![Overview](docs/screenshots/overview.webp) | ![Control centre](docs/screenshots/control-center.webp) |
| Overview | Control centre |
| ![Launcher](docs/screenshots/launcher.webp) | ![Media popup](docs/screenshots/media-popup.webp) |
| Launcher | Media popup |
| ![Lock screen](docs/screenshots/lock-screen.webp) | ![Login screen](docs/screenshots/login-screen.webp) |
| Lock screen | Login screen |
| ![Screenshot tool](docs/screenshots/screenshot-tool.webp) | ![Recording](docs/screenshots/recording.webp) |
| Screenshot tool | Recording |
| ![Calendar and weather](docs/screenshots/calendar-weather.webp) |  |
| Calendar and weather |  |

## Features

**Bar**
- Workspaces as dots (numbers on hover), the focused window's icon and title, a clock pill that turns
  into a calendar, a media pill with cover, controls, a [cava](https://github.com/karlstav/cava)
  visualizer and an optional synced-lyrics line.
- System tray (StatusNotifierItem, with menus), volume, battery, and a red timer while recording.
- A mark while an app listens to a microphone or has a camera open. Pointing at it shows which.
- Top or bottom of the screen, one bar per monitor, fractional scaling, monitor hotplug.

**Popups**
- Calendar with ISO week numbers, and a weather chip that opens a six-day forecast with hourly detail
  ([Open-Meteo](https://open-meteo.com), no account or key).
- Events in the calendar: dots on the days that have some, a click on a day lists them, and a notification comes before
  they start. They are written as text in the launcher, or come from subscribed calendars and `.ics` files.
- Media popup: large cover, player switcher, seek bar, shuffle and repeat, and a scrolling lyrics column
  with per-word highlighting when the player provides timed lyrics. Scroll it to read ahead; *Resync* goes back
  to the line being sung. Lyrics in other scripts get a romanized line under each line when Kaiku has one,
  highlighted word by word too.
- Audio popup: output and input devices, per-app volume with icons.
- Battery popup: charge, time left, health, power profiles (power-profiles-daemon), and the batteries of
  mice, headsets and controllers.

**Control centre** (a side panel)
- Uptime, lock, wallpapers and a power menu (log out, restart, power off).
- Volume and brightness sliders (laptop panels, and monitors over DDC/CI); tiles for Wi-Fi, Bluetooth, Do Not Disturb, night mode, game mode and
  caffeine.
- Wi-Fi through NetworkManager: scanning, connecting, passwords, forgetting networks. Cables and VPNs are on the same page.
- USB sticks and memory cards: open them, and eject them safely. A notification appears when one is plugged in.
- Bluetooth through BlueZ: scanning, pairing (including PIN, passkey and code confirmation), battery levels.
- Your phone through [KDE Connect](https://kdeconnect.kde.org): its battery and network, ringing it, sending it files and the
  clipboard, and opening its storage in the file manager. Its notifications come with the others. Files can also be sent from
  the launcher and the desktop.
- A system monitor card (CPU, memory and GPU load and temperature, with graphs).
- A player card and the notification list.

**Notifications**
- A full `org.freedesktop.Notifications` server: toasts with actions, grouping by app, history,
  per-app mute, Do Not Disturb, critical notifications.

**Dock**
- Pinned apps and running ones on the edge opposite the bar. It shows on an empty workspace and hides when a window
  opens; the screen's edge brings it out. It can also stay on screen, or show only at the edge.
- A click starts an app, goes to its window, or to its next one. A middle click opens another window, the wheel goes
  through them, a right click has the menu, and dragging reorders and pins.
- Pointing at a running app shows its windows, live on Hyprland, with titles and app icons on niri.

**Desktop**
- The files of the desktop folder as icons, on every monitor, with small previews of pictures. Positions are remembered.
- Drag to arrange, between monitors, into folders, and to and from other programs. Rubber band and keyboard selection,
  rename (F2), copy and paste, trash (Delete).
- A right click has a menu: new folder, paste, sorting, wallpaper and settings.

**Launcher**
- Apps from `.desktop` files, ranked by use, with favourites and hidden apps. A right click pins one to the dock or puts
  it on the desktop, and takes it off again.
- Calculator and unit converter, open windows, quick actions and web search.
- Files and folders in your home folder, by any part of their names (`:files` lists more). Enter opens one, Ctrl+Enter
  its folder. Hidden folders and what programs generate (`node_modules` and the like) are left out, and nothing is
  indexed while you are not searching.
- An emoji and symbol picker: search by name or keyword, recent picks first, a skin tone setting, and
  arrows, maths, currency, Greek letters and other symbols alongside the emoji. A pick is copied and typed
  into the window you were in.
- Pages: clipboard history (text and pictures), word tools (anagrams, fill-in-the-blanks, reverse),
  `:event`, `:settings`, `:location`, `:backup` and more (`:help` lists them).

**Window overview**
- Every window at a glance with live previews (Hyprland), search, Alt+Tab-style cycling, dragging windows
  between workspaces and closing them.

**Settings window**
- Every setting on a page of its own part, with a search over all of them. It opens from the gear in the
  control centre, the launcher or a key.
- Monitors: arrange them by dragging, and set resolution, refresh rate, scale and rotation. A new setup goes
  back by itself after 15 seconds unless you keep it.

**Lock screen**
- `ext-session-lock-v1` with PAM, the blurred wallpaper, clock, weather, a player card with lyrics,
  notifications that arrived while locked, and power buttons. Locks on `loginctl lock-session`, the lid and
  before sleep.

**Login screen**
- A greeter for [greetd](https://git.sr.ht/~kennylevinsen/greetd) with the wallpaper and colours of your desktop: who
  logs in, which Wayland session starts, sleep, restart and shut down. It remembers the last choice, and asks whatever PAM
  asks, so a code after the password works too.

**Wallpapers**
- A carousel switcher with search and per-monitor choice. Still pictures, videos (mpvpaper), GIFs and
  animated WebP. Moving wallpapers pause while locked, on battery and in game mode.
- An optional colour theme generated from the wallpaper (Material 3 style, contrast-checked).

**Screenshots and recording**
- Region, window or screen from a frozen frame, with a delay, copy and save, recent captures, marking up
  (pen, arrow, box, highlight, and blur and pixelate brushes for hiding things, each in four widths, in six
  colours including black) and
  text recognition (tesseract).
- Whole pages: scroll an area by hand, or let it scroll by itself, and everything that passes becomes one tall picture.
- Screen recording through wf-recorder, wl-screenrec or gpu-screen-recorder, with system sound and mic. The same bar
  ends a recording that is running.

**Screen sharing**
- The dialog that asks what an app may see: windows and workspaces with live previews, screens, or an area you draw. For
  xdg-desktop-portal-hyprland, and screens for xdg-desktop-portal-wlr.

**And also**
- On-screen displays for volume, Caps/Num Lock and devices that connect.
- Night mode, by hand or from sunset to sunrise for your location.
- Game mode: turns on for fullscreen windows, and for games started from
  [Pelihalli](https://github.com/Su0pp/Pelihalli) also in a window. It freezes moving wallpapers, stops the
  visualizer, removes animations and holds notifications until you are done.
- A colour picker with a magnifier, which copies `#rrggbb`, `rgb()` or `hsl()` and remembers earlier colours.
- Password prompts: the session's polkit agent, for programs that need administrator rights.
- Idle handling: the screens dim, lock and switch off, and the computer sleeps, each after its own time.
  Videos, games, recordings and programs that ask to stay awake hold it.
- Caffeine: keeps the screen from dimming, locking or sleeping.
- Backup and restore of your setup to one JSON file.

## Requirements

- A Wayland compositor with `wlr-layer-shell`: **Hyprland** or **niri** for the full feature set. Other
  wlroots compositors (sway, for example) run the shell, but without workspaces, windows or the overview.
- A C++20 compiler (GCC 13 or later, or Clang 17 or later), Meson 1.1 or later, Ninja.
- OpenGL ES 2 through EGL. Mesa and the NVIDIA proprietary driver both work.

## Dependencies

On NixOS, skip to [NixOS](#nixos): its module installs what follows by itself.

The package names are for Arch Linux and its derivatives. Install either the basics or everything: the second command
includes the first.

**The basics**, to build the shell and run it. Features whose programs are missing are hidden or say what they need, and
those programs can be added later:

```sh
sudo pacman -S --needed git base-devel meson ninja wayland wayland-protocols libglvnd mesa libdrm \
    pango cairo nlohmann-json systemd-libs curl gdk-pixbuf2 glib2 librsvg libpulse libxkbcommon pam \
    ttf-jetbrains-mono-nerd
```

**Everything**, for all of the features:

```sh
sudo pacman -S --needed git base-devel meson ninja wayland wayland-protocols libglvnd mesa libdrm \
    pango cairo nlohmann-json systemd-libs curl gdk-pixbuf2 glib2 librsvg libpulse libxkbcommon pam \
    ttf-jetbrains-mono-nerd noto-fonts-emoji \
    pipewire-pulse networkmanager bluez power-profiles-daemon udisks2 polkit greetd \
    cava wl-clipboard xdg-utils wtype brightnessctl ddcutil awww ffmpeg \
    gpu-screen-recorder tesseract tesseract-data-eng words \
    kdeconnect sshfs xdg-desktop-portal-gtk
```

Then the programs for your compositor:

```sh
sudo pacman -S --needed hyprpaper hyprsunset xdg-desktop-portal-hyprland    # Hyprland
sudo pacman -S --needed swaybg gammastep xdg-desktop-portal-gnome           # niri
```

Two things are not in Arch's own repositories:

- `mpvpaper`, for video wallpapers, is in the AUR: `paru -S mpvpaper`, or with the AUR helper you use.
- **Google Sans**, the text font: see [Fonts](#fonts).

Bluetooth has to be switched on once with `sudo systemctl enable --now bluetooth.service`. If something else manages your
network, leave out `networkmanager`. For text recognition in other languages, add their data, such as `tesseract-data-fin`.

What each package is for:

| Build dependency | Used for |
|---|---|
| wayland, wayland-protocols (1.32 or later) | the Wayland connection and protocols |
| EGL, GLES 2, wayland-egl, gbm, libdrm | drawing; window previews in GPU memory |
| pango, cairo | text and icons |
| gdk-pixbuf2, librsvg | pictures, covers and SVG icons |
| glib2 (gio) | the desktop's files: their kinds, and the trash |
| nlohmann-json | settings, IPC and state files |
| libsystemd (sd-bus) | D-Bus: MPRIS, tray, notifications, BlueZ, NetworkManager, logind |
| libpulse | volume (works on PipeWire through `pipewire-pulse`) |
| libcurl (7.85 or later) | cover art, the weather and subscribed calendars |
| libxkbcommon | typing in every keyboard layout |
| PAM | checking the password on the lock screen |

### Runtime programs

Everything here is optional; a feature whose program is missing is hidden or says what is needed.

| Program | For |
|---|---|
| `pipewire-pulse` (or PulseAudio) | volume control |
| `networkmanager` | the network tile and page (Wi-Fi, cables, VPNs) |
| `bluez` | the Bluetooth tile and page |
| `power-profiles-daemon` | power profiles in the battery popup |
| `cava` | the visualizer |
| `wl-clipboard` | clipboard history, copying results and screenshots |
| `xdg-utils` | opening files, and web search from the launcher |
| `wtype` | typing a picked emoji into the window (without it, the emoji is only copied) |
| `brightnessctl` | the brightness slider on a laptop |
| `ddcutil` | permission to set a monitor's brightness (see below) |
| `udisks2` | USB sticks and memory cards |
| `hyprpaper` (Hyprland) or `swaybg` (niri) | still wallpapers |
| `mpvpaper`, `awww` (or `swww`), `ffmpeg` | video and GIF wallpapers, and their thumbnails |
| `hyprsunset` (Hyprland) or `gammastep` (niri) | night mode |
| `wf-recorder`, `wl-screenrec` or `gpu-screen-recorder` | screen recording |
| `tesseract` and its language data | reading text from screenshots |
| `kdeconnect` | the phone card and page (see [Phone](#phone)) |
| `sshfs` | opening the phone's storage |
| `xdg-desktop-portal-gtk`, or another portal with a file dialog | choosing the files to send to the phone |
| `words` | dictionary for the launcher's word tools |
| `polkit` | password prompts |
| `greetd` | the login screen |

### Fonts

The shell uses **Google Sans** for text and **JetBrainsMono Nerd Font** for icons.
It runs without them, but looks wrong, and the log says which is missing. The icon font is in both commands above;
[Google Sans](https://fonts.google.com/specimen/Google+Sans) is on Google Fonts. Unpack it into
`~/.local/share/fonts` and run `fc-cache`. Google Sans Flex has another name, so it is not found in its place.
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

To install it into `/usr/local` (the program, plus links to it: `newshell-share-picker` for [screen sharing](#screen-sharing),
and `shell-new`, its old name):

```sh
sudo meson install -C build
```

## NixOS

The flake has the package and a module that sets up what the shell needs. In the `flake.nix` of your system:

```nix
{
  inputs = {
    nixpkgs.url = "github:NixOS/nixpkgs/nixos-unstable";
    newshell.url = "https://github.com/Su0pp/NewShell/archive/main.tar.gz";
    newshell.inputs.nixpkgs.follows = "nixpkgs";
  };

  outputs = { nixpkgs, newshell, ... }: {
    nixosConfigurations.my-computer = nixpkgs.lib.nixosSystem {
      modules = [
        ./configuration.nix
        newshell.nixosModules.default
      ];
    };
  };
}
```

`github:Su0pp/NewShell` and `git+https://…` do not work: this repository uses SHA-256 commit IDs, which Nix cannot read yet.
The address above has no such limit. For one particular version, put its commit in place of `main`.

Then in `configuration.nix`:

```nix
programs.hyprland.enable = true; # or programs.niri.enable
programs.newshell.enable = true;
```

After `sudo nixos-rebuild switch`, go on with [Setup](#setup). The shell itself is started by the compositor's config, as
everywhere else. `nix flake update newshell` and another rebuild bring a newer version. If a rebuild says that the hash of
NewShell does not match, `main` has moved on since your `flake.lock` was written, and the same command helps.

| Option of `programs.newshell` | Does |
|---|---|
| `enable` | the shell, its fonts (Google Sans too), the lock screen's PAM service and polkit |
| `everything` (on) | the programs and services for all of the features; `false` leaves them to you |
| `ocrLanguages` (`[ "eng" ]`) | languages for reading text from screenshots, such as `[ "eng" "fin" ]` |
| `greeter.enable`, `greeter.user` | the [login screen](#the-login-screen), and whose wallpaper and colours it has |
| `greeter.configFile` | a compositor config for it, instead of the one the module makes |
| `greeter.environment` | variables for it, such as `AQ_DRM_DEVICES` |

`everything` switches on Bluetooth, KDE Connect (which opens ports 1714 to 1764), gpu-screen-recorder, udisks2, access to
monitors over DDC/CI, and power-profiles-daemon unless TLP is on. Each can be switched off by its own option, for example
`programs.kdeconnect.enable = false;`. Sound and the network are left to your configuration: the shell needs
`services.pipewire` with `pulse.enable`, and `networking.networkmanager.enable` for the network page.

Where the sections below say something else for other distributions:

- **Screen sharing:** the program is `/run/current-system/sw/bin/newshell-share-picker`.
- **Login screen:** `NewShell greeter setup` is not for NixOS. Use the options:

  ```nix
  programs.newshell.greeter = {
    enable = true;
    user = "alice";
  };
  ```

  Switch off the display manager you have now, such as `services.displayManager.sddm.enable`. The keyboard is that of
  `services.xserver.xkb`, and monitors get their preferred modes. To have them as in your session, save them with
  `NewShell greeter config > greeter.lua` (`greeter.kdl` on niri) and set `greeter.configFile = ./greeter.lua;`.
- **Sleep with an NVIDIA card:** `hardware.nvidia.powerManagement.enable = true;`.

To try it without installing it: `nix run https://github.com/Su0pp/NewShell/archive/main.tar.gz`. In a clone of the
repository the address is `path:.`, as in `nix build path:.` and `nix develop path:.`; without `path:` Nix reads the commit IDs
and stops.

## Setup

Only one notification daemon can run at a time, so stop `mako`, `dunst`, `swaync` or whatever else you use,
and take it out of your autostart. The same goes for another bar, and for `swaybg` on niri if your config
starts one.

### Hyprland

In `~/.config/hypr/hyprland.lua` (Hyprland 0.55 or later; switching workspaces uses its Lua dispatchers):

```lua
hl.on("hyprland.start", function()
    hl.exec_cmd("NewShell")
end)

hl.bind("SUPER + SPACE", hl.dsp.exec_cmd("NewShell toggle launcher"))
hl.bind("SUPER + TAB", hl.dsp.exec_cmd("NewShell toggle overview"))
hl.bind("SUPER + V", hl.dsp.exec_cmd("NewShell toggle clipboard"))
hl.bind("SUPER + PERIOD", hl.dsp.exec_cmd("NewShell toggle emoji"))
hl.bind("SUPER + SHIFT + C", hl.dsp.exec_cmd("NewShell pick color"))
hl.bind("XF86MonBrightnessUp", hl.dsp.exec_cmd("NewShell brightness up"))
hl.bind("XF86MonBrightnessDown", hl.dsp.exec_cmd("NewShell brightness down"))
hl.bind("SUPER + W", hl.dsp.exec_cmd("NewShell toggle wallpapers"))
hl.bind("SUPER + I", hl.dsp.exec_cmd("NewShell toggle settings"))
hl.bind("SUPER + L", hl.dsp.exec_cmd("NewShell lock"))
hl.bind("Print", hl.dsp.exec_cmd("NewShell toggle screenshot"))
hl.bind("SUPER + SHIFT + R", hl.dsp.exec_cmd("NewShell toggle recording"))
hl.bind("SUPER + G", hl.dsp.exec_cmd("NewShell toggle game-mode"))

-- Keep the screenshot overlay out of the picture it takes.
hl.layer_rule({ match = { namespace = "capture" }, no_anim = true })
-- The settings window floats instead of being tiled.
hl.window_rule({ match = { class = "newshell-settings" }, float = true })
```

### niri

In `~/.config/niri/config.kdl`:

```kdl
spawn-at-startup "NewShell"

binds {
    Mod+Space { spawn "NewShell" "toggle" "launcher"; }
    Mod+Tab { spawn "NewShell" "toggle" "overview"; }
    Mod+V { spawn "NewShell" "toggle" "clipboard"; }
    Mod+Period { spawn "NewShell" "toggle" "emoji"; }
    Mod+Shift+C { spawn "NewShell" "pick" "color"; }
    XF86MonBrightnessUp { spawn "NewShell" "brightness" "up"; }
    XF86MonBrightnessDown { spawn "NewShell" "brightness" "down"; }
    Mod+W { spawn "NewShell" "toggle" "wallpapers"; }
    Mod+I { spawn "NewShell" "toggle" "settings"; }
    Mod+L { spawn "NewShell" "lock"; }
    Print { spawn "NewShell" "toggle" "screenshot"; }
    Mod+Shift+R { spawn "NewShell" "toggle" "recording"; }
    Mod+G { spawn "NewShell" "toggle" "game-mode"; }
}
```

On niri, the overview shows app icons instead of live window previews (niri has no protocol for capturing a
single window), still wallpapers go through `swaybg`, and night mode uses `gammastep`.

### Password prompts

NewShell is a polkit agent, and a session can only have one. Take `hyprpolkitagent`, `polkit-gnome` or
`polkit-kde-agent` out of your autostart. The log says `password prompts: ready` when it is in charge.

### Screen sharing

On **Hyprland**, xdg-desktop-portal-hyprland asks what to share with a program of its own unless it is told otherwise. In
`~/.config/hypr/xdph.conf`:

```
screencopy {
    custom_picker_binary = /usr/local/bin/newshell-share-picker
}
```

Then restart the portal: `systemctl --user restart xdg-desktop-portal-hyprland`. When NewShell is not running, the
portal's own dialog comes up instead. *Let it share this again without asking* gives the app a token for next time;
`allow_token_by_default = true` in the same section has the switch on from the start.

On **niri**, sharing goes through xdg-desktop-portal-gnome, which has its own dialog and cannot use another.

Where xdg-desktop-portal-wlr does the sharing (sway, for example), whole screens can be picked. In
`~/.config/xdg-desktop-portal-wlr/config`:

```ini
[screencast]
chooser_type=simple
chooser_cmd=/usr/local/bin/newshell-share-picker
```

### Calendars

Type an event into the launcher's `:event` page the way you would say it, or use the plus on a day in the calendar:

| Typed | Becomes |
|---|---|
| `dentist tomorrow 14:30 for 45 min @ Main Street 5` | an appointment with a place |
| `lunch fri 12-13` | an hour on Friday |
| `gym every monday 18:00` | every week |
| `trip 3.7. - 10.7.` | whole days |

The day comes before the month (`3.7.`, `3/7`). These events are in `~/.local/share/newshell/calendar.ics`, an ordinary
iCalendar file.

`:calendars` shows other calendars beside them:

- **By address:** paste the iCal address. In Google Calendar it is *Settings → the calendar → Secret address in iCal
  format*; Nextcloud, Outlook and others have a similar link. It is fetched every hour, and is for reading only.
- **From files:** the path of an `.ics` file, or of a folder of them. With [vdirsyncer](https://github.com/pimutils/vdirsyncer)
  that covers CalDAV accounts.

Reminders come when the event says so, and otherwise 10 minutes before it (*Settings → Calendar*).

### Screenshots of whole pages

Open the screenshot overlay, choose an area or a window, and press *Scroll* (or S) instead of *Capture*. Then either

- scroll in the area as you always do, up, down or both, and press *Done*, or the screenshot key again, at the end, or
- press *Auto*: it turns the wheel until the page ends, and saves by itself. From the end of a page it goes up instead.
  Moving the pointer out of the area pauses it.

When the frame turns red, it moved too far at once: scroll back until it is blue again, and go on. Headers, sidebars
and buttons that stay in place appear once. A page can be up to 32,000 pixels tall, or less when it is very wide.

### Phone

Install KDE Connect here and on the phone, with both on the same network. Open the phone card in the control centre,
press *Pair*, and accept on the phone after comparing the code. The other way round works too.

- If the phone does not show up, a firewall may be in the way. KDE Connect uses the ports 1714 to 1764, TCP and UDP: with
  ufw `sudo ufw allow 1714:1764/tcp` and `sudo ufw allow 1714:1764/udp`, with firewalld
  `sudo firewall-cmd --permanent --add-service=kdeconnect` and `sudo firewall-cmd --reload`.
- What the phone shares is chosen in its own app: notifications, storage and the rest each need a permission there.
- `kdeconnect-app` has the settings of KDE Connect itself, such as where received files go.
- The shell starts KDE Connect when something is paired, or when the phone page is opened. *Settings → Control centre →
  Phone* turns all of it off.

### Idle, locking and sleep

By default the screens dim after 10 minutes, lock after 15 and switch off after 20, or 5 minutes after
locking. Sleep is off. Change the times in the settings window, under *Power and games*; 0 turns one off.

If `hypridle` or `swayidle` is running, NewShell leaves all of this to it, so take it out of your autostart
to use this instead. The compositor needs `ext-idle-notify-v1`, and `wlr-output-power-management-v1` for the
screens (Hyprland and niri have both).

**Sleep with an NVIDIA card:** try `systemctl suspend` by hand before you turn it on. If windows come back
corrupted or the screen stays black, the driver is not saving its video memory:

- Drivers from 595 on, with the open kernel modules: set `NVreg_UseKernelSuspendNotifiers=1`.
- Older drivers, or the proprietary modules: set `NVreg_PreserveVideoMemoryAllocations=1` and
  `NVreg_TemporaryFilePath=/var/tmp`, and enable `nvidia-suspend.service` and `nvidia-resume.service`.

These are options of the `nvidia` module, set in a file in `/etc/modprobe.d`. `/proc/driver/nvidia/params`
shows what is in use.

### Monitor brightness

A monitor on a cable is set over DDC/CI, through `/dev/i2c-*`. NewShell speaks to it directly, but needs the
`i2c-dev` module and permission. The `ddcutil` package sets up both: install it and restart the computer. DDC/CI
may also have to be switched on in the monitor's own menu. The log lines that start with `brightness:` say what
was found.

### The dock and the desktop

*Settings → Bar, dock and desktop* says when the dock shows, how large the desktop icons are, and switches them off. The dock starts out with the
launcher's favourites; pin others from their right-click menu in the dock or in the launcher.

The desktop is the folder `XDG_DESKTOP_DIR` names in `~/.config/user-dirs.dirs`, or `~/Desktop`. Another program that
draws the desktop (or the wallpaper on the *bottom* layer) should not run beside it. Files dragged in from other programs are
copied. A `.desktop` file starts its program only when it is marked as executable; *Allow launching* in its menu does that.

Steam's shortcuts often carry Steam's own icon. The game's is then taken from Steam's files, or fetched once from Steam's
server by the number of the game. An icon you chose in the shortcut stays.

Folders open in the file manager that is the default for them (`xdg-mime default kansio.desktop inode/directory`). Without
one, or when the default is not a file manager, the installed one started most from the launcher is used.

### Monitors

The *Displays* page of the settings window needs `wlr-output-management`, which Hyprland, niri and sway have. A
setup you keep is remembered for that set of monitors, and put back when the shell starts, when the same
monitors are connected again and after Hyprland or niri has read its config again. It therefore wins over the
monitor lines in the compositor's config; *Forget* on that page gives those the say again,
on Hyprland at once and on niri when it next reads its config.

The settings window is an ordinary window with the class `newshell-settings`, for a rule that makes it float.

### VPNs

The network page lists the VPNs NetworkManager knows. Add them with `nm-connection-editor` or `nmcli`, and save
the password there: NewShell does not ask for VPN passwords.

### The lock screen's password

The password is checked with PAM, using the first of `newshell`, `system-auth` and `login` in `/etc/pam.d`.
To use a service of its own, create `/etc/pam.d/newshell`:

```
auth    include system-auth
account include system-auth
```

### The login screen

It needs `greetd`, and runs on the Hyprland or niri you have. Install NewShell first (`sudo ninja -C build install`), then
from your session:

```sh
NewShell greeter preview    # a look at it; nothing is changed
NewShell greeter setup      # asks before it writes anything, and for sudo
```

`setup` takes the keyboard layout and the monitors from the running session and has the compositor check the config it
makes. It keeps the `config.toml` greetd had as `config.toml.before-newshell`. Run it again when the monitors or the layout
have changed; the wallpaper and colours follow by themselves.

The login screen is a program of its own, `newshell-greeter`, with only the libraries it takes to draw a window and ask for a
password: an update that breaks one of the shell's other libraries does not keep you from logging in. A setup made before
0.68 starts it through `NewShell`, which works but needs all of them; run `setup` again to change that.

It does not switch the login screen on. It prints the commands for that, which depend on the display manager in use now:

```sh
sudo systemctl disable sddm.service && sudo systemctl enable greetd.service
```

Should the login screen ever not come up, Ctrl+Alt+F3 has a plain login where the same commands, the other way round, bring the
old one back. `/var/lib/newshell-greeter/state/log` says what went wrong. `NewShell greeter remove` undoes the setup.

| Key | Does |
|---|---|
| Enter | logs in |
| Up, Down | the list of people; *Someone else* takes any user name |
| Tab | the list of sessions |
| Esc | closes a list, empties the field or calls off a try |

The list has the Wayland sessions of `/usr/share/wayland-sessions`; X11 sessions are not started. With one login screen
for several people, it looks like the desktop of the one who ran `setup`.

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
| `NewShell toggle settings` | opens the settings window, or closes it when it has the keyboard |
| `NewShell toggle game-mode` | switches game mode on or off |
| `NewShell game-mode hold <pid>` | keeps game mode on while that program runs, for game launchers |
| `NewShell toggle caffeine` | keeps the screen awake, or stops |
| `NewShell pick color` | picks a colour from the screen |
| `NewShell brightness up`, `NewShell brightness down` | changes the brightness by 5% |
| `NewShell lock` | locks the screen |
| `NewShell backup [file]` | saves your setup to a JSON file |
| `NewShell restore <file>` | puts a saved setup back |
| `NewShell icon <class> [pid]` | explains how a window's icon is looked up |
| `NewShell greeter preview`, `setup`, `remove`, `config` | the login screen (see above); `config` prints a compositor config for it |
| `NewShell help` | lists the commands |

The command exits with status 1 when no shell is running.

## Configuration

Everything is set in the settings window (`NewShell toggle settings`, or the gear in the control centre). Type to
search, and click a number to type another. Changes apply at once. The same settings are on the launcher's
`:settings` page.

Other launcher pages:

| Page | What it does |
|---|---|
| `:location Helsinki` | sets your location (by name or as `lat lon`) for night mode and the weather |
| `:event dentist tomorrow 14:30` | adds an event; alone it lists what is coming up |
| `:calendars` | the calendars that are shown; an address or a path adds one |
| `:clip` | clipboard history |
| `:emoji smile`, `:symbols arrow` | emoji and symbols; Enter copies one |
| `:colors`, `:colors #7aa2f7` | the colour picker and earlier colours; a colour in other formats |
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
| `~/.local/state/newshell/displays.json` | the monitor setups you kept |
| `~/.local/state/newshell/launcher.json` | favourites, hidden apps, usage and calculator history |
| `~/.local/state/newshell/dock.json` | the apps pinned to the dock |
| `~/.local/state/newshell/desktop.json` | where the icons on the desktop lie |
| `~/.local/state/newshell/clipboard.json`, `clipboard-images/` | clipboard history (readable only by you) |
| `~/.local/state/newshell/notifications` | muted apps and Do Not Disturb |
| `~/.local/state/newshell/wallpapers` | the wallpaper of each monitor |
| `~/.local/state/newshell/weather.json`, `place.json` | the last forecast and the location's name |
| `~/.local/state/newshell/calendars.json` | subscribed calendars (readable only by you: an address can be a key to a calendar) |
| `~/.local/share/newshell/calendar.ics` | the events you added |
| `~/.local/share/newshell/backups/` | backups (these hold the calendars' addresses too) |
| `~/.cache/newshell/` | thumbnails, posters, icons of games, subscribed calendars, logs |
| `~/Pictures/Wallpapers`, `~/Pictures/Screenshots`, `~/Videos/Recordings` | wallpapers, screenshots and recordings |
| `/etc/greetd/newshell-hyprland.lua` or `newshell-niri.kdl` | the compositor's config for the login screen |
| `/var/lib/newshell-greeter/` | the login screen's wallpaper and colours, and who logged in last |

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

- **Lyrics** come from the [Kaiku](https://github.com/Su0pp/Kaiku) music player: through `kaiku --ctl`, or directly from the Flatpak version
  when that one runs. Without
  it, the media pill and popups show the artist instead.
- **Browser media** is ignored unless it comes through Plasma Browser Integration, since browsers' own
  MPRIS players are unreliable.
- **Settings from [NewBar](https://github.com/Su0pp/NewBar)** (the Quickshell bar this replaces) are imported the first time, when found.

## Troubleshooting

- **No notifications:** another daemon owns `org.freedesktop.Notifications`. The log says which; stop it.
- **No workspaces in the bar:** the shell did not find Hyprland or niri. The log says
  `window manager: Hyprland` or `window manager: niri` when it does.
- **No password prompt:** another polkit agent is running, or the shell was not started in a login session.
  The log line that starts with `password prompts:` says which.
- **The screen never dims or locks:** the log says what holds it (`idle: held by ...`).
- **A protocol error crash:** run with `NEWSHELL_TRACE=1` and attach the end of
  `~/.cache/newshell/wayland-trace.log` to the report.
- **A game's icon is blurry on the desktop or in the dock:** `NewShell icon steam_app_<id>` lists the pictures that were found
  for it and their sizes, and what Steam's server answered.
- **Sharing the screen still opens the old dialog:** check the path in `xdph.conf` and restart the portal.
- **A window shows a letter instead of an icon:** run `NewShell icon <class> <pid>` to see why; usually a
  `.desktop` file with `StartupWMClass=<class>` fixes it.
- **Wallpaper player problems:** see `~/.local/state/newshell/wallpaper-player.log`. On NVIDIA, try
  "Video wallpaper: decoding" → Software in `:settings` if a video stutters.

## Project layout

| Path | Contents |
|---|---|
| `flake.nix`, `nix/` | the package and the NixOS module |
| `src/app.*`, `src/loop.*` | the shell itself, its monitors, and the event loop |
| `src/app/` | what the shell does with its parts, by subject: devices, music, popups, pictures of the screen, and so on |
| `src/links.*`, `src/drives.*`, `src/ddc.*`, `src/picker.*` | cables and VPNs, USB drives, monitor brightness, the colour picker |
| `src/polkit.*`, `src/prompt.*`, `src/idle.*` | password prompts, and what happens when nobody is there |
| `src/bar.*`, `src/panel.*`, `src/launcher.*`, `src/lock.*`, `src/overview.*`, `src/switcher.*` | the shell's surfaces |
| `src/files.*`, `src/camera.*` | the launcher's file search, and who has a camera open |
| `src/scroll.*`, `src/stitch.*` | screenshots of whole pages, and putting their pieces together |
| `src/phone.*` | the phone, through KDE Connect |
| `src/greeter/` | the login screen, `newshell-greeter`, which is a program of its own, and its setup |
| `src/share.*` | what an app may see of the screen, asked by the desktop portal |
| `src/agenda.*`, `src/ical.*`, `src/when.*` | calendars: fetching and reminders, iCalendar files, and events written as text |
| `src/host.*`, `src/window.*`, `src/layer.*` | what a program with windows is made of, and every surface: its scale, its frames and the control under the pointer |
| `src/dock.*`, `src/desk*.*`, `src/menu.*` | the dock, the desktop and their menus |
| `src/scene.hpp`, `src/scene/` | what each surface shows and where: one file for each, `builder.*` with what they share, and `layout.*`, the rows and columns the control centre, the notifications and two of the bar's popups are made of |
| `src/renderer.*`, `src/text.*`, `src/egl.*` | OpenGL drawing and text |
| `src/spring.*`, `src/ui.*`, `src/theme.hpp` | motion and the visual theme |
| `src/wm.*`, `src/hyprland.*`, `src/niri.*` | compositor IPC |
| `src/media.*`, `src/tray.*`, `src/notifications.*`, `src/bluetooth.*`, `src/wifi.*`, `src/logind.*` | D-Bus services |
| `src/settings_window.*`, `src/settings_page.*`, `src/displays.*` | the settings window and the monitors |
| `src/audio.*`, `src/cava.*`, `src/lyrics.*` | sound, the visualizer and lyrics |
| `src/wallpapers.*`, `src/animated.*`, `src/palette.*` | wallpapers and the generated colour theme |
| `src/capture*.*`, `src/recorder.*`, `src/dmabuf.*` | screenshots, recording and window previews |
| `src/weather.*`, `src/sun.*`, `src/sysmon.*`, `src/power.*` | weather, sun times, system monitor, batteries |
| `tests/` | the [tests](#tests) |
| `src/emoji.*`, `src/emoji_data.inc`, `tools/gen-emoji.py` | the emoji picker and the script that makes its table |
| `.github/` | the build checks on Arch Linux, Fedora and Ubuntu |
| `protocols/` | Wayland protocol definitions not shipped in `wayland-protocols` |

## Tests

```sh
meson test -C build
```

| Test | Checks |
|---|---|
| `scenes` | lays out every surface in about 290 states, and checks that nothing that can be clicked lies outside its surface |
| `logic` | the event loop, the layout of rows and columns, the calculator, events and calendars, stitching, lyrics, colours, file search, settings and backups |
| `clicks` | uses nearly every surface with a mouse and a keyboard in a sway without a screen, and looks at screenshots |

`clicks` needs `sway`, `grim`, `wtype`, `wl-clipboard` and `dbus-run-session`, and is skipped without them. It also checks
that nothing is drawn while nothing moves. Set `NEWSHELL_TEST_PICTURES` to a
folder to keep its screenshots. None of the tests touch your own settings.

To see whether a change to drawing code changed anything it draws, compare what the surfaces are made of before and after:

```sh
meson compile -C build scene-tests
./build/tests/scene-tests --dump before.txt
# make the change and compile again
./build/tests/scene-tests --dump after.txt
diff before.txt after.txt
```

## Contributing

Issues and pull requests are welcome. Please describe what you saw (and your compositor and GPU), and keep
pull requests focused on one change. Build with `warning_level=2` and keep the build free of warnings.

## License

NewShell is free software: you can redistribute it and/or modify it under the terms of the GNU General
Public License as published by the Free Software Foundation, either version 3 of the License, or (at your
option) any later version. See [LICENSE](LICENSE).

The protocol definitions in `protocols/` keep their own licenses, given at the top of each file.
