#!/usr/bin/env python3
"""hypr_session.py - save and restore the whole Hyprland desktop .

Every window back in its exact place after a restart. Needs the supersize plugin
with saved arrangements (dump/load/place/drop/names).

  watch              keep the snapshot current (runs for the life of the session)
  save               write one snapshot now
  restore [file]     put the last session back (default: the newest snapshot of
                     an earlier Hyprland instance); --dry-run prints the plan
  start              restore, then watch (the autostart entry)
  move [from] <to>   every window of a workspace (default: the active one) onto
                     another, in the same arrangement
  status             which snapshots exist and what they hold

State: ~/.local/state/hypr-session/ (HYPR_SESSION_DIR)
  snapshot.json      the running session, rewritten after window events
  last-session.json  the previous Hyprland instance's last snapshot
  history/           the last distinct snapshots, newest name last
Config (optional): ~/.config/hypr-session.json (HYPR_SESSION_CONFIG)
  {"launch":    {"<class glob>": "<command, {class} is replaced>"},   one start per class, e.g.
                 {"brave-browser": "brave --restore-last-session"}
   "skip":      ["<class glob>", ...],                                 never restored
   "terminals": ["<class>", ...]}                                      come back in their folder

How a snapshot stays good: it is written 2 s after a window opens or moves and
every 30 s (sizes, folders), but after a window CLOSES nothing is written for
15 s. A shutdown closes the windows and ends Hyprland within that time, so the
half-closed desktop is never saved; the watcher just ends with the compositor.
"""
import fnmatch, glob, json, os, re, shlex, socket, subprocess, sys, time

HOME = os.path.expanduser("~")
RUNTIME = os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}"
STATE = os.environ.get("HYPR_SESSION_DIR") or f"{HOME}/.local/state/hypr-session"
CONFIG = os.environ.get("HYPR_SESSION_CONFIG") or f"{HOME}/.config/hypr-session.json"

SETTLE_OPEN, SETTLE_CLOSE, TICK = 2.0, 15.0, 30.0
HISTORY_KEEP = 20
RESTORE_QUIET, RESTORE_MAX = 20.0, 120.0   # give up after this long without / in total

DEFAULTS = {
    # A program whose one start brings back all of its windows (a browser restoring its last
    # session) is started once per class, by the command given for it in the config file.
    "launch": {},
    "skip": [],
    "terminals": ["foot", "footclient", "Alacritty", "kitty", "com.mitchellh.ghostty", "org.wezfurlong.wezterm"],
}


LOGFILE = None  # a restore also writes its lines to restore.log in the state folder


def log(*a):
    print(time.strftime("%H:%M:%S"), *a, file=sys.stderr, flush=True)
    if LOGFILE:
        with open(LOGFILE, "a") as f:
            print(time.strftime("%Y-%m-%d %H:%M:%S"), *a, file=f)


def config():
    c = {k: (dict(v) if isinstance(v, dict) else list(v)) for k, v in DEFAULTS.items()}
    try:
        with open(CONFIG) as f:
            user = json.load(f)
        c["launch"].update(user.get("launch", {}))
        c["skip"] += user.get("skip", [])
        c["terminals"] += user.get("terminals", [])
    except FileNotFoundError:
        pass
    return c


def matches(cls, globs):
    return next((g for g in globs if fnmatch.fnmatchcase(cls, g)), None)


# ---------------------------------------------------------------- Hyprland

def instance():
    sig = os.environ.get("HYPRLAND_INSTANCE_SIGNATURE")
    if not sig:  # from ssh or a timer: the newest instance
        dirs = sorted(glob.glob(f"{RUNTIME}/hypr/*/"), key=os.path.getmtime, reverse=True)
        if not dirs:
            sys.exit("hypr_session: no Hyprland instance")
        sig = os.path.basename(dirs[0].rstrip("/"))
        os.environ["HYPRLAND_INSTANCE_SIGNATURE"] = sig
    return sig


def hyprctl(*args, check=True):
    r = subprocess.run(["hyprctl", "-i", instance(), *args], capture_output=True, text=True, timeout=5)
    if check and r.returncode != 0:
        raise RuntimeError(f"hyprctl {args[0]}: {(r.stdout + r.stderr).strip()[:200]}")
    return r.stdout


def lua_str(s):
    return json.dumps(s, ensure_ascii=False)


def lua(code):
    return hyprctl("eval", code)


def dispatch(code):
    return hyprctl("dispatch", code, check=False)


def clients():
    return [c for c in json.loads(hyprctl("clients", "-j")) if c.get("mapped", True) and c.get("class")]


def plugin_text(fn):
    """dump() and names() return their text to Lua; hyprctl only prints 'ok', so read the file."""
    path = f"{RUNTIME}/hypr/{instance()}/hypr-session.{fn}"
    try:
        os.unlink(path)
    except FileNotFoundError:
        pass
    lua(f"hl.plugin.supersize.{fn}({lua_str(path)})")
    with open(path) as f:
        return f.read()


def names():
    """address -> (current name, name it was restored under)"""
    out = {}
    for line in plugin_text("names").splitlines():
        f = line.split("\t")
        if len(f) >= 3:
            out[f[0]] = (f[2], f[3] if len(f) > 3 else "")
    return out


# ---------------------------------------------------------------- snapshot

def proc_info(pid, terminal):
    """launch command and folder of a window's process; a terminal comes back in its shell's folder"""
    try:
        with open(f"/proc/{pid}/cmdline", "rb") as f:
            argv = [a.decode(errors="replace") for a in f.read().split(b"\0") if a]
        cwd = os.readlink(f"/proc/{pid}/cwd")
    except OSError:
        return None, None
    if terminal:
        try:
            with open(f"/proc/{pid}/task/{pid}/children") as f:
                kids = f.read().split()
            if kids:
                cwd = os.readlink(f"/proc/{kids[0]}/cwd")
        except OSError:
            pass
        clean, skip = [], False
        for a in argv:  # the folder it was started in is not the folder it is in now
            if skip:
                skip = False
            elif a in ("-D", "--working-directory", "--directory"):
                skip = True
            elif not a.startswith(("--working-directory=", "--directory=")):
                clean.append(a)
        argv = clean
    return argv, cwd.removesuffix(" (deleted)")


LEAF = re.compile(r"L\(([^()#]*)#((?:0x)?[0-9a-f]+|@[^()]*)\)")  # the address comes without 0x


def hexaddr(a):
    return a if a.startswith("0x") else "0x" + a


def snapshot(carry=None):
    """One consistent picture: windows, arrangement per workspace, window names.
    carry: (address, pid) -> name from this session's last snapshot. A plugin swap makes the
    plugin forget the names of running windows until their program restarts; the program still
    restores them under those names, so they are kept."""
    carry = carry or {}
    cfg = config()
    for _ in range(3):
        cl = clients()
        dump = plugin_text("dump")
        named = names()
        by_addr = {c["address"]: c for c in cl}
        if all(hexaddr(m.group(2)) in by_addr for m in LEAF.finditer(dump) if m.group(2)[0] != "@"):
            break
        time.sleep(0.3)  # a window opened or closed in between
    else:
        raise RuntimeError("windows kept changing")

    wins, n = {}, 0
    for c in cl:
        term = c["class"] in cfg["terminals"]
        argv, cwd = proc_info(c["pid"], term)
        wins[c["address"]] = {
            "class": c["class"], "title": c["title"], "pid": c["pid"],
            "workspace": c["workspace"]["id"], "workspace_name": c["workspace"]["name"],
            "floating": c["floating"], "at": c["at"], "size": c["size"],
            "argv": argv, "cwd": cwd, "slot": None, "address": c["address"],
            "name": named.get(c["address"], ("", ""))[0] or carry.get((c["address"], c["pid"]), ""),
        }

    def leaf(m):  # an address means nothing after a restart: give the slot a name of our own
        nonlocal n
        cls, ident = m.group(1), m.group(2)
        if ident.startswith("@"):
            slot = f"{cls}#{ident}"
            for w in wins.values():
                if w["name"] == ident[1:] and not w["slot"]:
                    w["slot"] = slot
                    break
        elif wins[hexaddr(ident)]["name"]:  # a name the plugin forgot (see carry)
            slot = f"{cls}#@{wins[hexaddr(ident)]['name']}"
            wins[hexaddr(ident)]["slot"] = slot
        else:
            n += 1
            slot = f"{cls}#s{n}"
            wins[hexaddr(ident)]["slot"] = slot
        return f"L({slot})"

    trees = {}
    for line in dump.splitlines():
        ws, _, tree = line.partition("\t")
        if tree:
            trees[ws] = LEAF.sub(leaf, tree)
    active = json.loads(hyprctl("activeworkspace", "-j"))
    return {"instance": instance(), "active_workspace": active["id"], "trees": trees,
            "windows": sorted(wins.values(), key=lambda w: (w["workspace"], w["at"]))}


def read_json(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def write_atomic(path, text):
    tmp = f"{path}.tmp"
    with open(tmp, "w") as f:
        f.write(text)
        f.flush()
        os.fsync(f.fileno())
    os.replace(tmp, path)


def restoring():
    """true while a restore runs in this instance: the desktop is half built, do not save it"""
    try:
        with open(f"{RUNTIME}/hypr/{instance()}/hypr-session.restoring") as f:
            return os.path.exists(f"/proc/{int(f.read())}")
    except (OSError, ValueError):
        return False


def save(quiet=False):
    """write snapshot.json if the desktop changed; returns True when written"""
    if restoring():
        return False
    os.makedirs(f"{STATE}/history", exist_ok=True)
    path = f"{STATE}/snapshot.json"
    old = read_json(path)
    if old and old.get("instance") != instance():
        os.replace(path, f"{STATE}/last-session.json")  # the previous session stays restorable
        old = None
    carry = {(w.get("address"), w["pid"]): w["name"] for w in (old or {}).get("windows", []) if w.get("name")}
    snap = snapshot(carry)
    if old and {k: v for k, v in old.items() if k != "saved"} == snap:
        return False
    snap["saved"] = time.strftime("%Y-%m-%d %H:%M:%S")
    text = json.dumps(snap, indent=1, ensure_ascii=False)
    write_atomic(path, text)
    write_atomic(f"{STATE}/history/{time.strftime('%Y%m%d-%H%M%S')}.json", text)
    for stale in sorted(glob.glob(f"{STATE}/history/*.json"))[:-HISTORY_KEEP]:
        os.unlink(stale)
    if not quiet:
        log(f"saved {len(snap['windows'])} windows on {len(snap['trees'])} workspaces")
    return True


def watch():
    sig = instance()
    s = socket.socket(socket.AF_UNIX)
    s.connect(f"{RUNTIME}/hypr/{sig}/.socket2.sock")
    log(f"watching {sig[:12]}")
    due, hold, buf = time.monotonic() + SETTLE_OPEN, 0.0, b""
    while True:
        now = time.monotonic()
        s.settimeout(max(0.05, max(due, hold) - now))
        try:
            data = s.recv(65536)
            if not data:
                log("Hyprland ended; the last snapshot stands")
                return
            buf += data
            *lines, buf = buf.split(b"\n")
            for ev in (l.split(b">>")[0] for l in lines):
                if ev == b"closewindow":
                    hold = time.monotonic() + SETTLE_CLOSE
                    due = min(due, hold)
                elif ev in (b"openwindow", b"movewindowv2", b"changefloatingmode"):
                    due = min(due, time.monotonic() + SETTLE_OPEN)
            continue
        except socket.timeout:
            pass
        try:
            save()
        except Exception as e:  # compositor busy or going down: try again at the next tick
            log(f"not saved: {e}")
        due = time.monotonic() + TICK


# ---------------------------------------------------------------- restore

def pick_snapshot(path=None):
    if path:
        snap = read_json(path)
        if not snap:
            sys.exit(f"hypr_session: cannot read {path}")
        return snap, path
    for p in (f"{STATE}/snapshot.json", f"{STATE}/last-session.json"):
        snap = read_json(p)
        if snap and snap.get("instance") != instance():
            return snap, p
    return None, None


def ws_target(w):
    return w["workspace_name"] if w["workspace"] < 0 else str(w["workspace"])


def restore(path=None, dry=False):
    global LOGFILE
    cfg = config()
    if not dry:
        os.makedirs(STATE, exist_ok=True)
        LOGFILE = f"{STATE}/restore.log"
        open(LOGFILE, "w").close()
    snap, src = pick_snapshot(path)
    if not snap:
        log("no snapshot of an earlier session: nothing to restore")
        return False
    wanted = [w for w in snap["windows"] if not matches(w["class"], cfg["skip"])]
    log(f"restoring {len(wanted)} windows from {src} (saved {snap.get('saved')})")

    # what to start: one command per launcher class, else one per process
    starts, seen_pid = [], set()
    for cls in sorted({w["class"] for w in wanted}):
        g = matches(cls, cfg["launch"])
        if g:
            starts.append({"cmd": cfg["launch"][g].replace("{class}", shlex.quote(cls)), "class": cls, "ws": None, "pid": None})
    for w in wanted:
        if matches(w["class"], cfg["launch"]) or w["pid"] in seen_pid:
            continue
        seen_pid.add(w["pid"])
        if not w["argv"]:
            log(f"  cannot restart {w['class']} '{w['title'][:40]}': its command was not readable")
            continue
        starts.append({"cmd": shlex.join(w["argv"]), "cwd": w["cwd"], "class": w["class"], "ws": ws_target(w), "pid": w["pid"]})

    if dry:
        for ws, tree in snap["trees"].items():
            print(f"load {ws}\t{tree}")
        for st in starts:
            print(f"start on {st['ws'] or 'its slots'}\t{st['cmd']}" + (f"\t(in {st['cwd']})" if st.get("cwd") else ""))
        return True

    flag = f"{RUNTIME}/hypr/{instance()}/hypr-session.restoring"
    write_atomic(flag, str(os.getpid()))
    try:
        return _restore(snap, wanted, starts, cfg)
    finally:
        os.unlink(flag)


def _restore(snap, wanted, starts, cfg):
    piddir = f"{RUNTIME}/hypr/{instance()}/hypr-session.pids"
    os.makedirs(piddir, exist_ok=True)
    for f in glob.glob(f"{piddir}/*"):
        os.unlink(f)
    before = {c["address"] for c in clients()}

    for ws, tree in snap["trees"].items():
        lua(f"if not hl.plugin.supersize.load({int(ws)}, {lua_str(tree)}) then error('arrangement of workspace {ws} does not parse') end")

    for st in starts:
        if st["pid"] is None:
            dispatch(f"hl.dsp.exec_cmd({lua_str(st['cmd'])})")
            continue
        # the wrapper notes the new process id, so each window is told apart from its class mates
        cd = f"cd {shlex.quote(st['cwd'])} 2>/dev/null; " if st.get("cwd") else ""
        sh = f"echo $$ > {shlex.quote(piddir)}/{st['pid']}; {cd}exec {st['cmd']}"
        dispatch(f"hl.dsp.exec_cmd({lua_str('sh -c ' + shlex.quote(sh))}, {{ workspace = {lua_str(st['ws'] + ' silent')} }})")

    todo = list(wanted)          # saved windows still waiting for their window
    moved = []                   # windows that opened on another workspace than their own
    handled = set(before)
    first_seen = {}
    start = last = time.monotonic()

    def settle(c, w):
        """the live window c is the saved window w: workspace, slot, floating"""
        addr = c["address"]
        if c["workspace"]["id"] != w["workspace"]:
            moved.append(w["class"])
            dispatch(f"hl.dsp.window.move({{ workspace = {lua_str(ws_target(w))}, follow = false, window = \"address:{addr}\" }})")
        if w["floating"]:
            win = f'window = "address:{addr}"'
            if not c["floating"]:
                dispatch(f'hl.dsp.window.float({{ action = "on", {win} }})')
            dispatch(f'hl.dsp.window.resize({{ x = {w["size"][0]}, y = {w["size"][1]}, {win} }})')
            dispatch(f'hl.dsp.window.move({{ x = {w["at"][0]}, y = {w["at"][1]}, {win} }})')
        elif w["slot"] and not c["floating"]:
            # a named slot is claimed by the window itself once it is on the workspace; ask anyway,
            # it covers our own slots and a browser whose saved names were one restart behind
            lua(f"hl.plugin.supersize.place({lua_str(addr)}, {lua_str(w['slot'])})")
        todo.remove(w)
        handled.add(addr)

    while todo:
        now = time.monotonic()
        if now - last > RESTORE_QUIET or now - start > RESTORE_MAX:
            break
        time.sleep(0.3)
        try:
            cl, named = clients(), names()
        except Exception:
            continue
        newpid = {}
        for f in glob.glob(f"{piddir}/*"):
            try:
                newpid[int(open(f).read())] = int(os.path.basename(f))
            except ValueError:
                pass
        for c in cl:
            addr = c["address"]
            if addr in handled:
                continue
            first_seen.setdefault(addr, time.monotonic())
            same = [w for w in todo if w["class"] == c["class"]]
            if not same:
                handled.add(addr)  # not part of the saved session
                continue
            w = None
            restored = named.get(addr, ("", ""))[1]
            if restored:  # the client itself says which window this is
                w = next((x for x in same if x["name"] == restored), None)
            if not w and c["pid"] in newpid:  # we started this process
                mine = [x for x in same if x["pid"] == newpid[c["pid"]]]
                w = next((x for x in mine if x["title"] == c["title"]), mine[0] if mine else None)
            if not w and time.monotonic() - first_seen[addr] > 2.0:
                # last resort (a program that names nothing and forks): title, then order.
                # Waits a moment: a browser window gets its title after it is mapped.
                w = next((x for x in same if x["title"] == c["title"]), None) \
                    or next((x for x in same if x["workspace"] == c["workspace"]["id"]), same[0])
            if w:
                settle(c, w)
                last = time.monotonic()

    lua("hl.plugin.supersize.drop()")
    if snap.get("active_workspace", 0) > 0:
        dispatch(f"hl.dsp.focus({{ workspace = {lua_str(str(snap['active_workspace']))} }})")
    for w in todo:
        log(f"  did not come back: {w['class']} '{w['title'][:40]}' (workspace {ws_target(w)})")
    log(f"restored {len(wanted) - len(todo)} of {len(wanted)} windows in {time.monotonic() - start:.1f} s; "
        f"{len(moved)} opened on another workspace and were moved" + (f" ({', '.join(sorted(set(moved)))})" if moved else ""))
    return not todo


def notify(text):
    log(text)
    try:
        subprocess.run(["notify-send", "-t", "4000", "Session", text], timeout=3)
    except (OSError, subprocess.SubprocessError):
        pass


def move(src, dst):
    """every window of workspace src onto workspace dst, in the same arrangement"""
    snap = snapshot()
    here = [w for w in snap["windows"] if w["workspace"] == src]
    if src == dst or not here:
        return False
    if any(w["workspace"] == dst and not w["floating"] for w in snap["windows"]):
        notify(f"Workspace {dst} already has tiled windows: nothing moved")
        return False
    tree = snap["trees"].get(str(src))
    flag = f"{RUNTIME}/hypr/{instance()}/hypr-session.restoring"
    write_atomic(flag, str(os.getpid()))  # the watcher must not save the half-moved desktop
    try:
        if tree:
            lua(f"if not hl.plugin.supersize.load({dst}, {lua_str(tree)}) then error('arrangement of workspace {src} does not parse') end")
        for w in here:
            addr = w["address"]
            dispatch(f"hl.dsp.window.move({{ workspace = {lua_str(str(dst))}, follow = false, window = \"address:{addr}\" }})")
            if w["slot"] and not w["floating"]:
                lua(f"hl.plugin.supersize.place({lua_str(addr)}, {lua_str(w['slot'])})")
        lua(f"hl.plugin.supersize.drop({dst})")
        dispatch(f"hl.dsp.focus({{ workspace = {lua_str(str(dst))} }})")
    finally:
        os.unlink(flag)
    log(f"moved {len(here)} windows from workspace {src} to workspace {dst}")
    return True


def status():
    for name in ("snapshot.json", "last-session.json"):
        snap = read_json(f"{STATE}/{name}")
        if not snap:
            print(f"{name}: none")
            continue
        per = {}
        for w in snap["windows"]:
            per.setdefault(ws_target(w), []).append(w["class"])
        mine = " (this session)" if snap.get("instance") == instance() else ""
        print(f"{name}: saved {snap.get('saved')}{mine}, {len(snap['windows'])} windows")
        for ws in sorted(per, key=lambda x: (not x.isdigit(), int(x) if x.isdigit() else 0, x)):
            print(f"  workspace {ws}: {', '.join(sorted(per[ws]))}")
    print(f"history: {len(glob.glob(f'{STATE}/history/*.json'))} snapshots in {STATE}/history")


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    cmd = args[0] if args else "status"
    if cmd == "watch":
        watch()
    elif cmd == "save":
        save()
    elif cmd == "restore":
        sys.exit(0 if restore(args[1] if len(args) > 1 else None, dry="--dry-run" in sys.argv) else 1)
    elif cmd == "start":
        try:
            restore()
        except Exception as e:
            log(f"restore failed: {e}")
        watch()
    elif cmd == "move" and len(args) in (2, 3) and all(a.isdigit() for a in args[1:]):
        src = int(args[1]) if len(args) == 3 else json.loads(hyprctl("activeworkspace", "-j"))["id"]
        sys.exit(0 if move(src, int(args[-1])) else 1)
    elif cmd == "status":
        status()
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
