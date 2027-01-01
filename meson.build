project('NewShell', ['cpp', 'c'],
  version: '0.74.0',
  license: 'GPL-3.0-or-later',
  license_files: ['LICENSE'],
  meson_version: '>=1.1',
  default_options: ['cpp_std=c++20', 'warning_level=2', 'buildtype=debugoptimized'])

add_project_arguments('-DNEWSHELL_VERSION="' + meson.project_version() + '"', language: 'cpp')

if get_option('pixbuf_loaders') != ''
  add_project_arguments('-DNEWSHELL_PIXBUF_LOADERS="' + get_option('pixbuf_loaders') + '"', language: 'cpp')
endif

wayland_client = dependency('wayland-client', version: '>=1.22')
wayland_egl = dependency('wayland-egl')
egl = dependency('egl')
gles = dependency('glesv2')
pangocairo = dependency('pangocairo')
json = dependency('nlohmann_json')
systemd = dependency('libsystemd')  # for sd-bus
curl = dependency('libcurl', version: '>=7.85')
pixbuf = dependency('gdk-pixbuf-2.0')
gio = dependency('gio-unix-2.0')  # the desktop's files: their kinds, and the trash
threads = dependency('threads')
gbm = dependency('gbm')  # GPU buffers for window pictures
drm = dependency('libdrm')  # finding the render node of the compositor's GPU
xkbcommon = dependency('xkbcommon')  # typing into the control centre's password field
cc = meson.get_compiler('c')
pam_dep = cc.find_library('pam')  # checking the password on the lock screen
pulse = dependency('libpulse', version: '>=15')  # volume; PipeWire speaks it too
protocols_dir = dependency('wayland-protocols', version: '>=1.32').get_variable('pkgdatadir')
scanner = find_program('wayland-scanner')

# Turn each protocol XML into a C header and the matching glue code.
protocol_xml = {
  'xdg-shell': protocols_dir / 'stable/xdg-shell/xdg-shell.xml',
  'viewporter': protocols_dir / 'stable/viewporter/viewporter.xml',
  'fractional-scale-v1': protocols_dir / 'staging/fractional-scale/fractional-scale-v1.xml',
  'cursor-shape-v1': protocols_dir / 'staging/cursor-shape/cursor-shape-v1.xml',
  # cursor-shape references tablet tools, so their definitions are needed too.
  'tablet-unstable-v2': protocols_dir / 'unstable/tablet/tablet-unstable-v2.xml',
  # layer-shell references xdg_popup, which is why xdg-shell is listed too.
  'wlr-layer-shell-unstable-v1': meson.project_source_root() / 'protocols/wlr-layer-shell-unstable-v1.xml',
  # Hyprland's way to hear about clicks outside a popup.
  'hyprland-focus-grab-v1': meson.project_source_root() / 'protocols/hyprland-focus-grab-v1.xml',
  # Dimming, locking and switching the screens off when nobody is there.
  'ext-idle-notify-v1': protocols_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml',
  'wlr-output-management-unstable-v1': meson.project_source_root() / 'protocols/wlr-output-management-unstable-v1.xml',
  'wlr-output-power-management-unstable-v1': meson.project_source_root() / 'protocols/wlr-output-power-management-unstable-v1.xml',
  # The lock screen.
  'ext-session-lock-v1': meson.project_source_root() / 'protocols/ext-session-lock-v1.xml',
  # The overview: a picture of each window, and of the screen behind it. The export's newer
  # request names a foreign-toplevel handle, so that protocol's definitions are needed too.
  'hyprland-toplevel-export-v1': meson.project_source_root() / 'protocols/hyprland-toplevel-export-v1.xml',
  'wlr-foreign-toplevel-management-unstable-v1': meson.project_source_root() / 'protocols/wlr-foreign-toplevel-management-unstable-v1.xml',
  # Turning the wheel for a screenshot of a whole page.
  'wlr-virtual-pointer-unstable-v1': meson.project_source_root() / 'protocols/wlr-virtual-pointer-unstable-v1.xml',
  'wlr-screencopy-unstable-v1': meson.project_source_root() / 'protocols/wlr-screencopy-unstable-v1.xml',
  # GPU buffers for the window pictures, so a frame never goes through the CPU.
  'linux-dmabuf-unstable-v1': meson.project_source_root() / 'protocols/linux-dmabuf-unstable-v1.xml',
}

protocol_headers = []
protocol_code = []
foreach name, xml : protocol_xml
  protocol_headers += custom_target(name + '-header',
    input: xml,
    output: name + '-client-protocol.h',
    command: [scanner, 'client-header', '@INPUT@', '@OUTPUT@'])
  protocol_code += custom_target(name + '-code',
    input: xml,
    output: name + '-protocol.c',
    command: [scanner, 'private-code', '@INPUT@', '@OUTPUT@'])
endforeach

# What a program with windows is made of: the connection to the compositor, drawing and the event loop. The login screen
# needs only this, so that it has few libraries and comes up also when one of the shell's is broken.
base_sources = files(
  'src/backdrop.cpp', 'src/clock.cpp', 'src/egl.cpp', 'src/greeter/accounts.cpp', 'src/greeter/look.cpp', 'src/host.cpp',
  'src/image.cpp', 'src/input.cpp', 'src/layer.cpp', 'src/loaders.cpp', 'src/loop.cpp', 'src/renderer.cpp',
  'src/scene/builder.cpp', 'src/scene/controls.cpp', 'src/scene/lock.cpp', 'src/scene/player.cpp', 'src/spring.cpp',
  'src/system.cpp', 'src/text.cpp', 'src/ui.cpp', 'src/window.cpp')

# The shell. Everything but main() is a library of its own, so that the tests can use it too.
sources = files(
  'src/app/capture.cpp', 'src/app/day.cpp', 'src/app/desktop.cpp', 'src/app/devices.cpp', 'src/app/look.cpp', 'src/app/modes.cpp',
  'src/app/music.cpp', 'src/app/popups.cpp', 'src/app/security.cpp',
  'src/scene/bar.cpp', 'src/scene/bar_popups.cpp', 'src/scene/calendar.cpp', 'src/scene/player_popup.cpp', 'src/scene/capture.cpp', 'src/scene/dock.cpp',
  'src/scene/covers.cpp', 'src/scene/hub.cpp', 'src/scene/hub_pages.cpp', 'src/scene/launcher.cpp', 'src/scene/layout.cpp',
  'src/scene/notes.cpp', 'src/scene/osd.cpp', 'src/scene/overview.cpp', 'src/scene/picker.cpp',
  'src/scene/prompt.cpp', 'src/scene/song.cpp', 'src/scene/switcher.cpp', 'src/scene/widgets.cpp',
  'src/agenda.cpp', 'src/animated.cpp', 'src/app.cpp', 'src/art.cpp', 'src/audio.cpp', 'src/auth.cpp',
  'src/backup.cpp', 'src/bar.cpp', 'src/bluetooth.cpp', 'src/calc.cpp', 'src/calendar.cpp', 'src/camera.cpp',
  'src/capture.cpp', 'src/capture_overlay.cpp', 'src/catcher.cpp', 'src/cava.cpp', 'src/clipboard.cpp',
  'src/colour.cpp', 'src/control.cpp', 'src/ddc.cpp', 'src/desk.cpp', 'src/deskfiles.cpp', 'src/desktop.cpp',
  'src/displays.cpp', 'src/dmabuf.cpp', 'src/dock.cpp', 'src/drives.cpp', 'src/emoji.cpp', 'src/files.cpp',
  'src/gamehold.cpp', 'src/greeter/setup.cpp', 'src/hyprland.cpp', 'src/ical.cpp', 'src/icons.cpp',
  'src/idle.cpp', 'src/launcher.cpp', 'src/links.cpp', 'src/lock.cpp', 'src/logind.cpp',
  'src/lyrics.cpp', 'src/media.cpp', 'src/menu.cpp', 'src/niri.cpp', 'src/notifications.cpp', 'src/osd.cpp',
  'src/overview.cpp', 'src/palette.cpp', 'src/panel.cpp', 'src/phone.cpp', 'src/picker.cpp', 'src/polkit.cpp',
  'src/power.cpp', 'src/prompt.cpp', 'src/recorder.cpp', 'src/resting.cpp', 'src/scroll.cpp',
  'src/settings.cpp', 'src/settings_page.cpp', 'src/settings_window.cpp', 'src/share.cpp', 'src/shell_window.cpp', 'src/songcard.cpp',
  'src/steamicons.cpp', 'src/stitch.cpp', 'src/sun.cpp', 'src/switcher.cpp', 'src/sysmon.cpp',
  'src/toast.cpp', 'src/tray.cpp', 'src/wallpapers.cpp', 'src/watch.cpp',
  'src/weather.cpp', 'src/when.cpp', 'src/wifi.cpp', 'src/wm.cpp', 'src/words.cpp')

base_dependencies = [wayland_client, wayland_egl, egl, gles, pangocairo, json, pixbuf, gio, threads, xkbcommon]
shell_dependencies = base_dependencies + [systemd, curl, pulse, pam_dep, gbm, drm]
# The headers of the shell's parts say what they look like to scene.hpp, which needs no more than their own headers.
shell_headers = []
foreach dependency : [systemd, curl, pulse, gbm, drm]
  shell_headers += dependency.partial_dependency(compile_args: true, includes: true)
endforeach

base = static_library('newshell-base', base_sources, protocol_headers, protocol_code, dependencies: base_dependencies + shell_headers)
library = static_library('newshell', sources, protocol_headers, link_with: base, dependencies: shell_dependencies)
shell = declare_dependency(link_with: [library, base], sources: protocol_headers, dependencies: shell_dependencies,
  include_directories: include_directories('src'))

newshell = executable('NewShell', 'src/main.cpp', dependencies: shell, install: true)

# The login screen (see src/greeter/). Something in it that needs more than the base does not link.
newshell_greeter = executable('newshell-greeter', 'src/greeter/main.cpp', 'src/greeter/greeter.cpp', 'src/greeter/greetd.cpp', protocol_headers,
  link_with: base, dependencies: base_dependencies + shell_headers, install: true)

# shell-new was its name before: the old name keeps working in existing configs.
install_symlink('shell-new', install_dir: get_option('bindir'), pointing_to: 'NewShell')

# What the desktop portal starts to ask which window or screen an app may see (see share.hpp).
install_symlink('newshell-share-picker', install_dir: get_option('bindir'), pointing_to: 'NewShell')

subdir('tests')
