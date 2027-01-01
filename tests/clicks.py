#!/usr/bin/env python3
"""Uses the shell like a person: in a sway without a screen, with a mouse and a keyboard, looking at screenshots.

Usage: clicks.py <NewShell> <mouse>. Needs sway, grim, wtype and wl-paste; notifications need dbus-run-session.
Where NEWSHELL_TEST_PICTURES names a folder, every step's screenshot is kept there.
"""
import json, os, shutil, signal, subprocess, sys, tempfile, time

WIDTH, HEIGHT = 1280, 900
shell_path, mouse_path = (os.path.abspath(p) for p in sys.argv[1:3])
NEEDED = ["sway", "swaymsg", "grim", "wtype", "wl-paste"]
missing = [p for p in NEEDED if not shutil.which(p)]
if missing:
    print("skipped: no", ", ".join(missing))
    sys.exit(77)
if shutil.which("dbus-run-session") and "NEWSHELL_TEST_BUS" not in os.environ:
    os.environ["NEWSHELL_TEST_BUS"] = "1"
    os.execvp("dbus-run-session", ["dbus-run-session", "--", sys.executable] + sys.argv)

work = tempfile.mkdtemp(prefix="newshell-clicks-")
home, run = work + "/home", work + "/run"
os.makedirs(home)
os.mkdir(run, 0o700)
env = {k: v for k, v in os.environ.items() if k not in ("WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "NIRI_SOCKET", "SWAYSOCK", "GDK_PIXBUF_MODULE_FILE") and not k.startswith("XDG_")}
env |= {"HOME": home, "XDG_RUNTIME_DIR": run, "WLR_BACKENDS": "headless", "WLR_LIBINPUT_NO_DEVICES": "1", "WLR_RENDERER": "pixman",
        "LIBGL_ALWAYS_SOFTWARE": "1", "TZ": "Europe/Helsinki", "NEWSHELL_SHOTS": work + "/shots", "NEWSHELL_PAM_CONFDIR": work + "/pam",
        "NEWSHELL_PAM_SERVICE": "open", "NEWSHELL_WEATHER_URL": "http://127.0.0.1:9/"}
os.makedirs(work + "/pam")
open(work + "/pam/open", "w").write("auth required pam_permit.so\n")
open(work + "/sway.conf", "w").write(f"output HEADLESS-1 mode {WIDTH}x{HEIGHT}\noutput HEADLESS-1 bg #203040 solid_color\n")

sway = subprocess.Popen(["sway", "-c", work + "/sway.conf"], env=env, stdout=subprocess.DEVNULL, stderr=open(work + "/sway.log", "w"))
shell = mouse = None
failures = []
step = 0


class Stop(Exception):
    pass


def wait(what, condition, seconds=10):
    end = time.time() + seconds
    while time.time() < end:
        if shell and shell.poll() is not None:
            raise Stop(f"the shell ended with {shell.returncode} while waiting: {what}")
        if condition():
            return True
        time.sleep(0.1)
    return False


def check(what, good):
    print("ok  " if good else "FAIL", what, flush=True)
    if not good:
        failures.append(what)


def expect(what, condition, seconds=10):
    check(what, wait(what, condition, seconds))


class Shot:
    def __init__(self):
        data = subprocess.run(["grim", "-t", "ppm", "-"], env=env, capture_output=True, check=True).stdout
        kind, size, _, self.pixels = data.split(b"\n", 3)
        assert kind == b"P6" and size == f"{WIDTH} {HEIGHT}".encode(), size

    def at(self, x, y):
        i = (y * WIDTH + x) * 3
        return tuple(self.pixels[i:i + 3])

    def differs(self, other, box):
        """The share of a box (x, y, width, height) that is not the same."""
        x, y, w, h = box
        off = sum(self.at(i, j) != other.at(i, j) for j in range(y, y + h, 4) for i in range(x, x + w, 4))
        return off / (len(range(0, w, 4)) * len(range(0, h, 4)))


def settled():
    """A screenshot once nothing moves any more."""
    global step
    last = Shot()
    for _ in range(60):
        time.sleep(0.15)
        now = Shot()
        if now.pixels == last.pixels:
            break
        last = now
    if folder := os.environ.get("NEWSHELL_TEST_PICTURES"):
        step += 1
        os.makedirs(folder, exist_ok=True)
        open(f"{folder}/{step:02}.ppm", "wb").write(f"P6\n{WIDTH} {HEIGHT}\n255\n".encode() + last.pixels)
    return last


def hand(line):
    mouse.stdin.write(line + "\n")
    mouse.stdin.flush()
    if mouse.stdout.readline() != "ok\n":
        raise Stop("the mouse is gone")
    time.sleep(0.08)


def click(x, y):
    hand(f"move {x} {y}")
    time.sleep(0.15)
    hand("down")
    hand("up")


def drag(a, b):
    hand(f"move {a[0]} {a[1]}")
    time.sleep(0.15)
    hand("down")
    for i in range(1, 6):
        hand(f"move {a[0] + (b[0] - a[0]) * i // 5} {a[1] + (b[1] - a[1]) * i // 5}")
    hand("up")


def keys(*what):
    # Its keyboard is there only while it types: the shell needs a moment to see it. The first key has the code of Escape on a
    # real keyboard, whatever it types, so this also checks that the shell goes by the layout.
    subprocess.run(["wtype", "-s", "300", "-d", "20", *what, "-s", "100"], env=env, check=True)
    time.sleep(0.1)


def tell(*words):
    subprocess.run([shell_path, *words], env=env, check=True, stdout=subprocess.DEVNULL)


def windows():
    tree = json.loads(subprocess.run(["swaymsg", "-t", "get_tree", "-r"], env=env, capture_output=True).stdout or "{}")
    found = []

    def walk(node):
        if node.get("pid"):
            found.append(node)
        for child in node.get("nodes", []) + node.get("floating_nodes", []):
            walk(child)

    walk(tree)
    return found


def state():
    found = {}
    for folder, _, files in os.walk(home + "/.local/state"):
        for name in files:
            if name.endswith(".json"):
                try:
                    found[name] = json.load(open(os.path.join(folder, name)))
                except ValueError:
                    pass
    return found


SWITCH = (1100, 400)
MIDDLE = (390, 250, 500, 400)
BELOW_BAR = (400, 90, 480, 200)
RIGHT = (900, 100, 340, 700)
TILES = (900, 230, 340, 180)


def everything():
    # The shell says that the bar is there just before it draws it for the first time.
    def pills(shot):
        return len({shot.at(x, 27) for x in range(0, WIDTH, 2)}) > 5

    expect("the bar is at the top, with pills on it", lambda: pills(Shot()), 30)
    empty = settled()

    # The launcher, by keyboard.
    tell("toggle", "launcher")
    expect("the launcher opens", lambda: Shot().differs(empty, MIDDLE) > 0.9)
    keys("6*7")
    settled()
    keys("-k", "Return")
    expect("enter closes it", lambda: Shot().differs(empty, MIDDLE) == 0)
    expect("and copies the answer", lambda: subprocess.run(["wl-paste", "-n"], env=env, capture_output=True, timeout=5).stdout == b"42")
    tell("toggle", "launcher")
    wait("open", lambda: Shot().differs(empty, MIDDLE) > 0.9)
    settled()
    keys("-k", "Escape")
    expect("escape closes it too", lambda: Shot().differs(empty, MIDDLE) == 0)

    # The clock's popup.
    click(WIDTH // 2, 27)
    expect("a click on the clock opens the calendar", lambda: Shot().differs(empty, BELOW_BAR) > 0.3)
    month = settled()
    hand(f"move {WIDTH // 2} 200")
    hand("wheel 1")
    expect("the wheel changes the month", lambda: Shot().differs(month, BELOW_BAR) > 0.02)
    settled()
    click(60, 700)
    expect("a click elsewhere closes it", lambda: Shot().differs(empty, BELOW_BAR) == 0)

    # The control centre, and a tile in it.
    click(WIDTH - 30, 27)
    expect("the button at the right opens the control centre", lambda: Shot().differs(empty, RIGHT) > 0.9)
    before = settled()
    tile = (950, 374)
    click(*tile)
    expect("a click on game mode switches it on", lambda: before.at(tile[0] - 60, tile[1] - 20) != Shot().at(tile[0] - 60, tile[1] - 20))
    settled()
    click(*tile)
    hand("move 700 700")
    expect("and another one off", lambda: Shot().differs(before, TILES) == 0)
    click(WIDTH - 30, 27)
    expect("the button closes it again", lambda: Shot().differs(empty, RIGHT) == 0)

    # The settings window, with a page and a switch on it.
    tell("toggle", "settings")
    expect("the settings window opens", lambda: any("ewshell" in (w.get("app_id") or "").lower() or "etting" in (w.get("name") or "") for w in windows()))
    first = settled()
    click(105, 372)
    expect("a click on a page opens it", lambda: Shot().differs(first, (400, 150, 800, 500)) > 0.05)
    settled()
    saved = state()
    click(*SWITCH)
    expect("a click on a switch saves it", lambda: state() != saved)
    settled()
    click(1156, 111)
    expect("the settings window closes", lambda: not windows() and Shot().differs(empty, (100, 100, 1000, 600)) == 0)
    return empty


def more(empty):
    # A screenshot of an area.
    tell("toggle", "screenshot")
    expect("the screenshot overlay opens", lambda: Shot().differs(empty, (100, 300, 200, 200)) > 0.9)
    settled()
    drag((200, 200), (500, 400))
    settled()
    keys("-k", "Return")
    shots = lambda: [f for f in (os.listdir(work + "/shots") if os.path.isdir(work + "/shots") else []) if f.endswith(".png")]
    expect("enter saves the area", lambda: len(shots()) == 1)
    if shots():
        header = open(f"{work}/shots/{shots()[0]}", "rb").read(24)
        check("of the size that was dragged", (int.from_bytes(header[16:20]), int.from_bytes(header[20:24])) == (300, 200))
    expect("the overlay goes away", lambda: Shot().differs(empty, (100, 500, 200, 200)) == 0)

    hand("move 700 700")  # the pointer is in the pictures: back to where it was in the first

    # The wallpaper switcher. (The overview needs a compositor that tells it about windows.)
    box = (100, 400, 1000, 400)
    tell("toggle", "wallpapers")
    expect("the wallpaper switcher opens", lambda: Shot().differs(empty, box) > 0.1)
    settled()
    keys("-k", "Escape")
    expect("and escape closes it", lambda: Shot().differs(empty, box) == 0)

    # A notification.
    if "NEWSHELL_TEST_BUS" in os.environ and shutil.which("busctl"):
        sent = subprocess.run(["busctl", "--user", "call", "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                               "Notify", "susssasa{sv}i", "Test", "0", "", "A title", "Some words", "0", "0", "4000"], env=os.environ | {"XDG_RUNTIME_DIR": run}, capture_output=True, text=True)
        check("a notification is taken " + sent.stderr.strip(), sent.returncode == 0)
        corner = (880, 70, 380, 70)
        expect("and shown", lambda: Shot().differs(empty, corner) > 0.3)
        expect("and goes away", lambda: Shot().differs(empty, corner) == 0, 15)

    # The lock screen, with a PAM service that takes any password.
    tell("lock")
    expect("the screen locks", lambda: Shot().differs(empty, (100, 100, 1000, 700)) > 0.9)
    settled()
    keys("secret")
    settled()
    keys("-k", "Return")
    expect("the right password unlocks it", lambda: Shot().differs(empty, (100, 100, 1000, 700)) == 0)


try:
    socket = lambda: [f for f in os.listdir(run) if f.startswith("wayland-") and not f.endswith(".lock")]
    if not wait("sway", socket):
        raise Stop("sway did not start")
    env["WAYLAND_DISPLAY"] = socket()[0]
    wait("sway's own socket", lambda: [f for f in os.listdir(run) if f.startswith("sway-ipc")])
    env["SWAYSOCK"] = run + "/" + next(f for f in os.listdir(run) if f.startswith("sway-ipc"))
    mouse = subprocess.Popen([mouse_path, str(WIDTH), str(HEIGHT)], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    hand("move 700 700")
    shell = subprocess.Popen(["stdbuf", "-oL", shell_path], env=env, stdout=open(work + "/shell.log", "w"), stderr=subprocess.STDOUT)
    if not wait("the bar", lambda: "bar is" in open(work + "/shell.log").read(), 30):
        raise Stop("the bar never came up")
    more(everything())
    shell.send_signal(signal.SIGTERM)
    try:
        code = shell.wait(10)
        check(f"it ends when it is told to, by that signal ({code})", code == -signal.SIGTERM)  # it passes it on once it is done
    except subprocess.TimeoutExpired:
        check("it ends when it is told to", False)
except (Stop, subprocess.SubprocessError, OSError) as problem:
    check(str(problem), False)
finally:
    for program in (shell, mouse, sway):
        if program and program.poll() is None:
            program.kill() if program is not sway else program.terminate()
            program.wait(10)
    if failures:
        print("--- the shell said\n" + (open(work + "/shell.log").read() if os.path.exists(work + "/shell.log") else ""))
        print("--- sway said\n" + "".join(open(work + "/sway.log").readlines()[-20:]))
    shutil.rmtree(work, ignore_errors=True)
print(f"clicks: {len(failures)} failed")
sys.exit(1 if failures else 0)
