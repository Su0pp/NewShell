#!/usr/bin/env python3
"""Uses the shell like a person: in a sway without a screen, with a mouse and a keyboard, looking at screenshots.

Usage: clicks.py <NewShell> <mouse> <peer>. Needs sway, grim, wtype, wl-paste and dbus-run-session.
sway has no window list the shell can read, so this also plays niri, with three windows that are not there.
Where NEWSHELL_TEST_PICTURES names a folder, every step's screenshot is kept there.
"""
import json, os, pwd, re, shutil, signal, socket, subprocess, sys, tempfile, threading, time

WIDTH, HEIGHT = 1280, 900
shell_path, mouse_path, peer_path = (os.path.abspath(p) for p in sys.argv[1:4])
NEEDED = ["sway", "swaymsg", "grim", "wtype", "wl-paste", "dbus-run-session"]
missing = [p for p in NEEDED if not shutil.which(p)]
if missing:
    print("skipped: no", ", ".join(missing))
    sys.exit(77)
if "NEWSHELL_TEST_BUS" not in os.environ:
    os.environ["NEWSHELL_TEST_BUS"] = "1"
    os.execvp("dbus-run-session", ["dbus-run-session", "--", sys.executable] + sys.argv)

work = tempfile.mkdtemp(prefix="newshell-clicks-")
home, run = work + "/home", work + "/run"
os.makedirs(home)
os.mkdir(run, 0o700)
env = {k: v for k, v in os.environ.items() if k not in ("WAYLAND_DISPLAY", "DISPLAY", "HYPRLAND_INSTANCE_SIGNATURE", "NIRI_SOCKET", "SWAYSOCK", "GDK_PIXBUF_MODULE_FILE") and not k.startswith("XDG_")}
env |= {"HOME": home, "XDG_RUNTIME_DIR": run, "WLR_BACKENDS": "headless", "WLR_LIBINPUT_NO_DEVICES": "1", "WLR_RENDERER": "pixman",
        "LIBGL_ALWAYS_SOFTWARE": "1", "TZ": "Europe/Helsinki", "NEWSHELL_SHOTS": work + "/shots", "NEWSHELL_PAM_CONFDIR": work + "/pam",
        "NEWSHELL_PAM_SERVICE": "open", "NEWSHELL_WEATHER_URL": "http://127.0.0.1:9/",
        "NEWSHELL_LEDS": work + "/leds", "NEWSHELL_POLKIT_HELPER": work + "/helper", "XDG_SESSION_ID": "1",
        "DBUS_SYSTEM_BUS_ADDRESS": os.environ["DBUS_SESSION_BUS_ADDRESS"], "NIRI_SOCKET": run + "/niri"}
os.makedirs(work + "/pam")
open(work + "/pam/open", "w").write("auth required pam_permit.so\n")
# A visualizer that does nothing, so that the pill is as wide everywhere.
os.makedirs(work + "/bin")
open(work + "/bin/cava", "w").write("#!/bin/sh\nexit 1\n")
os.chmod(work + "/bin/cava", 0o755)
env["PATH"] = work + "/bin:" + env["PATH"]
os.makedirs(work + "/leds/input1::capslock")
light = work + "/leds/input1::capslock/brightness"
open(light, "w").write("0\n")
# polkit's helper, which checks the password: here it has to be "secret".
open(work + "/helper", "w").write('#!/bin/sh\nread cookie\necho "PAM_PROMPT_ECHO_OFF Password: "\nread word\n[ "$word" = secret ] && echo SUCCESS || echo FAILURE\n')
os.chmod(work + "/helper", 0o755)
open(work + "/sway.conf", "w").write(f"output HEADLESS-1 mode {WIDTH}x{HEIGHT}\noutput HEADLESS-1 bg #203040 solid_color\n")

sway = subprocess.Popen(["sway", "-c", work + "/sway.conf"], env=env, stdout=subprocess.DEVNULL, stderr=open(work + "/sway.log", "w"))
shell = mouse = peer = None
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


class Niri(threading.Thread):
    """As much of niri as the shell asks for: its lists, and a note of what it is told to do."""

    windows = [{"id": i, "title": f"Window {i}", "app_id": "foot", "pid": 1, "workspace_id": 1 if i < 3 else 2, "is_focused": i == 1, "is_floating": False,
                "layout": {"window_size": [600, 400], "tile_pos_in_workspace_view": [10, 60], "window_offset_in_tile": [0, 0]}} for i in (1, 2, 3)]
    workspaces = [{"id": i, "idx": i, "name": None, "output": "HEADLESS-1", "is_active": i == 1, "is_focused": i == 1} for i in (1, 2)]

    def __init__(self, path):
        super().__init__(daemon=True)
        self.told, self.kept = [], []
        self.server = socket.socket(socket.AF_UNIX)
        self.server.bind(path)
        self.server.listen(8)

    def run(self):
        while True:
            client, _ = self.server.accept()
            asked = json.loads(client.makefile().readline() or "null")
            if asked == "EventStream":
                self.kept.append(client)
                client.sendall(b'{"Ok":"Handled"}\n')
                continue
            if isinstance(asked, dict):
                self.told.append(asked.get("Action"))
            answer = {"Workspaces": {"Workspaces": self.workspaces}, "Windows": {"Windows": self.windows},
                      "Outputs": {"Outputs": {"HEADLESS-1": {"logical": {"x": 0, "y": 0, "width": WIDTH, "height": HEIGHT}}}}}.get(asked if isinstance(asked, str) else "", "Handled")
            client.sendall(json.dumps({"Ok": answer}).encode() + b"\n")
            client.close()


class Peer:
    def __init__(self):
        self.process = subprocess.Popen([peer_path], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.said = []
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        for line in self.process.stdout:
            self.said.append(line.strip())

    def tell(self, line):
        self.process.stdin.write(line + "\n")
        self.process.stdin.flush()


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


def frames():
    """How many pictures the shell has shown so far, by the protocol's own log."""
    return len(re.findall(rb"-> wl_surface[@#]\d+\.commit\(\)", open(work + "/shell.log", "rb").read()))


def rests(what, most=0):
    """Nothing is drawn while nothing moves. `most` allows for a cursor that blinks."""
    settled()
    time.sleep(0.5)
    # The clock in the bar is allowed its frame when the minute changes.
    if (left := 60 - time.time() % 60) < 3:
        time.sleep(left + 1)
    before = frames()
    time.sleep(2)
    drawn = frames() - before
    check(f"{what}: {drawn} frames in 2 seconds at rest", drawn <= most)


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
PLAY = (845, 28)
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
    rests("the bar", 1)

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
    rests("the launcher", 6)
    keys("-k", "Escape")
    expect("escape closes it too", lambda: Shot().differs(empty, MIDDLE) == 0)

    # The clock's popup.
    click(WIDTH // 2, 27)
    expect("a click on the clock opens the calendar", lambda: Shot().differs(empty, BELOW_BAR) > 0.3)
    rests("the calendar", 1)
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
    rests("the control centre", 8)  # it measures the processor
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
    rests("the settings window", 1)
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
    rests("the screenshot overlay")
    keys("-k", "Return")
    shots = lambda: [f for f in (os.listdir(work + "/shots") if os.path.isdir(work + "/shots") else []) if f.endswith(".png")]
    expect("enter saves the area", lambda: len(shots()) == 1)
    if shots():
        header = open(f"{work}/shots/{shots()[0]}", "rb").read(24)
        check("of the size that was dragged", (int.from_bytes(header[16:20]), int.from_bytes(header[20:24])) == (300, 200))
    expect("the overlay goes away", lambda: Shot().differs(empty, (100, 500, 200, 200)) == 0)

    hand("move 700 700")  # the pointer is in the pictures: back to where it was in the first

    # What it says at the foot of the screen goes first. Then the wallpaper switcher.
    expect("a message about it comes and goes", lambda: Shot().differs(empty, (540, 730, 200, 70)) == 0)
    box = (100, 400, 1000, 400)
    tell("toggle", "wallpapers")
    expect("the wallpaper switcher opens", lambda: Shot().differs(empty, box) > 0.1)
    rests("the wallpaper switcher")
    keys("-k", "Escape")
    expect("and escape closes it", lambda: Shot().differs(empty, box) == 0)

    # A notification. It stays for longer than the look at it takes, also when that waits for the minute to change.
    if shutil.which("busctl"):
        sent = subprocess.run(["busctl", "--user", "call", "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications",
                               "Notify", "susssasa{sv}i", "Test", "0", "", "A title", "Some words", "0", "0", "10000"], env=os.environ | {"XDG_RUNTIME_DIR": run}, capture_output=True, text=True)
        check("a notification is taken " + sent.stderr.strip(), sent.returncode == 0)
        corner = (880, 70, 380, 70)
        expect("and shown", lambda: Shot().differs(empty, corner) > 0.3)
        rests("the notification")
        expect("and goes away", lambda: Shot().differs(empty, corner) == 0, 15)

    # The overview, with the windows niri says it has.
    grid = (100, 300, 1000, 300)
    tell("toggle", "overview")
    expect("the overview opens", lambda: Shot().differs(empty, grid) > 0.9)
    rests("the overview", 8)  # it looks at the windows now and then
    keys("-k", "Escape")
    expect("escape closes it", lambda: Shot().differs(empty, grid) == 0)
    tell("toggle", "overview")
    wait("open", lambda: Shot().differs(empty, grid) > 0.9)
    settled()
    keys("-k", "Return")
    expect("enter goes to a window", lambda: any("FocusWindow" in (told or {}) for told in niri.told))
    expect("and closes it", lambda: Shot().differs(empty, grid) == 0)

    # The colour picker.
    tell("pick", "color")
    wait("open", lambda: Shot().differs(empty, (480, 480, 200, 200)) > 0)
    hand("move 500 500")
    expect("the colour picker shows its magnifier", lambda: Shot().differs(empty, (520, 520, 160, 160)) > 0.05)
    rests("the colour picker")
    keys("-k", "Return")
    expect("enter copies the colour", lambda: subprocess.run(["wl-paste", "-n"], env=env, capture_output=True, timeout=5).stdout.lower() == b"#203040")
    hand("move 700 700")
    expect("and closes it", lambda: Shot().differs(empty, (480, 480, 200, 200)) == 0)

    # The on-screen display, by the keyboard's Caps Lock light.
    low = (540, 730, 200, 70)
    wait("nothing there", lambda: Shot().differs(empty, low) == 0)
    open(light, "w").write("1\n")
    expect("caps lock shows the on-screen display", lambda: Shot().differs(empty, low) > 0.5)
    expect("and it goes away", lambda: Shot().differs(empty, low) == 0)

    # A song, and its card.
    card = (420, 66, 440, 70)
    peer.tell("play First")
    expect("a player shows in the bar", lambda: Shot().differs(empty, (400, 10, 480, 36)) > 0.2)
    settled()
    click(*PLAY)
    expect("its button starts the music", lambda: "player PlayPause" in peer.said)
    hand("move 700 700")
    wait("its card goes", lambda: Shot().differs(empty, card) == 0)
    peer.tell("play Second")
    expect("a new song shows its card", lambda: Shot().differs(empty, card) > 0.9)
    click(845, 106)
    expect("its button asks for the next song", lambda: "player Next" in peer.said)
    time.sleep(3.5)
    check("it stays under the pointer", Shot().differs(empty, card) > 0.9)
    hand("move 700 700")
    click(*PLAY)
    hand("move 700 700")
    expect("and goes once the pointer has left", lambda: Shot().differs(empty, card) == 0)
    peer.tell("stop")
    settled()

    # polkit asks for a password.
    expect("the shell offers to ask for passwords", lambda: "agent registered" in peer.said)
    everywhere = (100, 100, 1000, 700)
    peer.tell("ask")
    expect("a program that needs a password gets the prompt", lambda: Shot().differs(empty, everywhere) > 0.9)
    rests("the password prompt")
    keys("wrong")
    keys("-k", "Return")
    settled()
    check("a wrong password leaves it open", Shot().differs(empty, everywhere) > 0.9 and "answer yes" not in peer.said)
    keys("secret")
    keys("-k", "Return")
    expect("the right one is passed on", lambda: "answer yes" in peer.said)
    expect("and closes it", lambda: Shot().differs(empty, everywhere) == 0)

    # The lock screen, with a PAM service that takes any password.
    tell("lock")
    expect("the screen locks", lambda: Shot().differs(empty, (100, 100, 1000, 700)) > 0.9)
    rests("the lock screen")
    keys("secret")
    settled()
    keys("-k", "Return")
    expect("the right password unlocks it", lambda: Shot().differs(empty, (100, 100, 1000, 700)) == 0)


def desktop(empty):
    # The dock and a file on the desktop, which are off until asked for. The shell reads its settings again when a backup was put back.
    path = next(os.path.join(folder, name) for folder, _, files in os.walk(home + "/.local/state") for name in files if name == "settings.json")
    chosen = json.load(open(path))
    os.makedirs(home + "/Desktop", exist_ok=True)
    open(home + "/Desktop/Notes.txt", "w").write("words\n")
    json.dump(chosen | {"dock": 1, "desktopIcons": 1, "dockPinned": []}, open(path, "w"))
    shell.send_signal(signal.SIGRTMIN + 6)
    foot, corner = (440, 820, 400, 76), (16, 60, 130, 130)
    expect("the dock shows", lambda: Shot().differs(empty, foot) > 0.1)
    expect("and a file on the desktop", lambda: Shot().differs(empty, corner) > 0.05)
    rests("the dock and the desktop")
    plain = settled()
    over = (300, 620, 300, 180)  # clear of the pointer, before and after
    hand("move 675 858")
    expect("an app in the dock shows its windows", lambda: Shot().differs(plain, over) > 0.5)
    rests("the windows over the dock")
    hand("move 600 400")
    expect("which go once the pointer has left", lambda: Shot().differs(plain, over) == 0)
    hand("right")
    menu = (610, 410, 120, 60)
    expect("a right click on the desktop opens its menu", lambda: Shot().differs(plain, menu) > 0.9)
    rests("the menu")
    keys("-k", "Escape")
    hand("move 700 700")
    expect("and escape closes it", lambda: Shot().differs(plain, menu) == 0)
    click(75, 110)
    expect("a click chooses the file", lambda: Shot().differs(plain, corner) > 0.1)
    rests("the chosen file")
    click(600, 400)
    hand("move 700 700")
    expect("one beside it lets go", lambda: Shot().differs(plain, corner) == 0)

    # What an app may see of the screen, as the desktop portal asks it.
    everywhere = (300, 200, 680, 400)
    def share():
        return subprocess.Popen([shell_path, "share-picker"], env=env | {"XDPH_OUTPUT_SHARING_LIST": "", "XDPH_WINDOW_SHARING_LIST": ""}, stdout=subprocess.PIPE, text=True)

    asked = share()
    expect("an app that wants to see the screen gets the question", lambda: Shot().differs(plain, everywhere) > 0.9)
    rests("the question what to share")
    keys("-k", "Escape")
    check("escape is a no", asked.wait(10) != 0)
    expect("and closes it", lambda: Shot().differs(plain, everywhere) == 0)


class Greetd(threading.Thread):
    """greetd's side of a login: it asks for a password, which has to be "secret", and would start the session."""

    def __init__(self, path):
        super().__init__(daemon=True)
        self.heard = []
        self.server = socket.socket(socket.AF_UNIX)
        self.server.bind(path)
        self.server.listen(1)

    def run(self):
        client, _ = self.server.accept()
        stream = client.makefile("rb")
        while head := stream.read(4):
            message = json.loads(stream.read(int.from_bytes(head, sys.byteorder)))
            self.heard.append(message)
            answer = {"type": "success"}
            if message["type"] == "create_session":
                answer = {"type": "auth_message", "auth_message_type": "secret", "auth_message": "Password: "}
            elif message["type"] == "post_auth_message_response" and message.get("response") != "secret":
                answer = {"type": "error", "error_type": "auth_error", "description": "wrong"}
            text = json.dumps(answer).encode()
            client.sendall(len(text).to_bytes(4, sys.byteorder) + text)


def login(empty):
    global shell
    everywhere = (100, 100, 1000, 700)

    def start(words, more):
        return subprocess.Popen([shell_path, "greeter", *words], env=env | {"WAYLAND_DEBUG": "client"} | more, stdout=open(work + "/shell.log", "w"), stderr=subprocess.STDOUT)

    # The login screen, as it can be looked at from within a session.
    shell = start(["preview"], {})
    expect("the login screen shows", lambda: Shot().differs(empty, everywhere) > 0.9, 30)
    rests("the login screen", 4)
    before = settled()
    keys("secret")
    expect("it takes a password", lambda: Shot().differs(before, everywhere) > 0)
    settled()
    shell.send_signal(signal.SIGTERM)
    shell.wait(10)
    shell = None
    expect("and ends when it is told to", lambda: Shot().differs(empty, everywhere) == 0)

    # As greetd starts it, all the way to the session.
    os.makedirs(work + "/greeter/state")
    os.makedirs(work + "/sessions")
    open(work + "/sessions/test.desktop", "w").write("[Desktop Entry]\nName=Test\nExec=the-session --now\nDesktopNames=Test\n")
    greetd = Greetd(run + "/greetd")
    greetd.start()
    shell = start([], {"GREETD_SOCK": run + "/greetd", "NEWSHELL_GREETER_DIR": work + "/greeter", "NEWSHELL_SESSION_DIRS": work + "/sessions"})
    expect("greetd's login screen shows", lambda: Shot().differs(empty, everywhere) > 0.9, 30)
    settled()
    people = [p for p in pwd.getpwall() if 1000 <= p.pw_uid < 60000 and not p.pw_shell.endswith(("nologin", "/false"))]
    if not people:  # then it asks for a name first
        keys("somebody")
        keys("-k", "Return")
    answers = lambda: [m.get("response") for m in greetd.heard if m["type"] == "post_auth_message_response"]
    keys("wrong")
    keys("-k", "Return")
    expect("it asks greetd about a password", lambda: answers() == ["wrong"])
    settled()
    check("a wrong one starts nothing", shell.poll() is None and not any(m["type"] == "start_session" for m in greetd.heard))
    keys("secret")
    keys("-k", "Return")
    code = shell.wait(10)
    shell = None
    check("the right one starts the session", code == 0 and answers()[-1] == "secret" and greetd.heard[-1].get("cmd") == ["the-session --now"])
    check("for who was named", any(m.get("username") == (min(p.pw_name for p in people) if people else "somebody") for m in greetd.heard))
    check("which it remembers", json.load(open(work + "/greeter/state/last.json"))["sessions"][""] == "test")
    check("and the compositor goes, to make room for it", sway.wait(10) is not None)


try:
    sockets = lambda: [f for f in os.listdir(run) if f.startswith("wayland-") and not f.endswith(".lock")]
    if not wait("sway", sockets):
        raise Stop("sway did not start")
    env["WAYLAND_DISPLAY"] = sockets()[0]
    wait("sway's own socket", lambda: [f for f in os.listdir(run) if f.startswith("sway-ipc")])
    env["SWAYSOCK"] = run + "/" + next(f for f in os.listdir(run) if f.startswith("sway-ipc"))
    mouse = subprocess.Popen([mouse_path, str(WIDTH), str(HEIGHT)], env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
    hand("move 700 700")
    niri = Niri(run + "/niri")
    niri.start()
    peer = Peer()
    wait("the peer", lambda: "ready" in peer.said)
    shell = subprocess.Popen(["stdbuf", "-oL", shell_path], env=env | {"WAYLAND_DEBUG": "client"}, stdout=open(work + "/shell.log", "w"), stderr=subprocess.STDOUT)
    if not wait("the bar", lambda: b"bar is" in open(work + "/shell.log", "rb").read(), 30):
        raise Stop("the bar never came up")
    empty = everything()
    more(empty)
    desktop(empty)
    shell.send_signal(signal.SIGTERM)
    try:
        code = shell.wait(10)
        check(f"it ends when it is told to, by that signal ({code})", code == -signal.SIGTERM)  # it passes it on once it is done
    except subprocess.TimeoutExpired:
        check("it ends when it is told to", False)
    login(Shot())
except (Stop, subprocess.SubprocessError, OSError) as problem:
    check(str(problem), False)
finally:
    for program in (shell, mouse, peer and peer.process, sway):
        if program and program.poll() is None:
            program.kill() if program is not sway else program.terminate()
            program.wait(10)
    if failures:
        said = open(work + "/shell.log", errors="replace").read().splitlines() if os.path.exists(work + "/shell.log") else []
        print("--- the shell said\n" + "\n".join(line for line in said if not re.match(r"\[ *\d+\.\d+\]", line)))
        print("--- sway said\n" + "".join(open(work + "/sway.log").readlines()[-20:]))
    shutil.rmtree(work, ignore_errors=True)
print(f"clicks: {len(failures)} failed")
sys.exit(1 if failures else 0)
