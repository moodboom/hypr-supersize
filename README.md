# hypr-supersize

A tiling layout for [Hyprland](https://hyprland.org) with the window handling of i3: rows and
columns that nest, and the resizing of [i3-supersize](https://github.com/moodboom/i3-supersize).

**Supersize** means the focused window can always grow and shrink. Growing takes the space from
*all* the other windows in its row or column, not just from the one across a divider, and keeps
going until every other window is at a minimum size. Nothing is pushed off the screen and no
window disappears. Shrinking gives the space back to all the others.

Hyprland's own layouts do not do this: in dwindle a resize moves one divider, and scrolling
keeps the neighbours' sizes and pushes them off-screen (`docs/hyprland-interface.md` has the
measurements).

## What you get

- A layout named `supersize`, made the default for all workspaces.
- An i3-style tree: every workspace is a row or a column of windows, and any window can be split
  into a nested row or column.
- Keys, the same as in i3 with i3-supersize (Super is i3's `$mod`):

| Keys | Action |
|---|---|
| Super + Ctrl + Left / Right | shrink / grow width |
| Super + Ctrl + Up / Down | grow / shrink height |
| Super + Ctrl + Shift + Up / Down | grow / shrink both |
| Super + Shift + arrows | move the window: swap with a neighbour, into a neighbouring container, or out of its container |
| Super + A | split: the next window opens beside this one |
| Super + Q | split: the next window opens below this one |
| Super + Shift + A / Q | lay the window's container out side by side / stacked |
| Super + Ctrl + E | toggle the container's direction |

A tap resizes by 3 % of the container. Holding the key speeds up to 8 % per repeat.

These keys replace whatever your config bound to them (on many setups Super + Q closes a window
and Super + A selects all). Install with `--no-keys` to bind your own; `config/keys.lua` shows
how.

## Install

Needs Hyprland with a **Lua** config (built and tested with Hyprland 0.57.2; `~/.config/hypr/hyprland.lua`), the Hyprland
headers (`pkg-config hyprland`), cmake, ninja and g++. No root.

    git clone https://github.com/moodboom/hypr-supersize.git
    cd hypr-supersize
    ./install.sh

Keep the clone: the plugin is rebuilt from it when Hyprland is updated.

`install.sh` builds the plugin for your Hyprland, runs the unit tests, installs the plugin under
`~/.local/lib/hypr-supersize/`, puts `supersize.lua` and `supersize-keys.lua` in `~/.config/hypr/`,
adds one line at the end of `hyprland.lua` to load them, and reloads the running session. Run it
again to update. `./install.sh --off` takes it out of the config.

### Hyprland updates

A Hyprland plugin only works with the exact Hyprland version it was built for, and a plugin that
crashes takes the session with it. So:

- The plugin refuses to load into a Hyprland it was not built for.
- When it is not loaded, the config leaves your layout alone: the session starts on its normal
  layout (dwindle), and the keys fall back to a plain resize and swap.
- A rebuild then starts in the background (a notification tells you), once per Hyprland version,
  and switches the session to supersize when it is done.

## Options

Set them in your own config, after the line `install.sh` added:

    hl.config({ plugin = { supersize = {
      default_orientation = "horizontal", -- or "vertical": how an empty workspace starts
      min_percent = 6,                    -- smallest share of its container a window is shrunk to
      min_pixels = 0,                     -- smallest size in pixels (0 = off); the larger limit wins
    } } })

To try a value in the running session:

    hyprctl eval 'hl.config({ plugin = { supersize = { min_pixels = 150 } } })'

The resize speed is set by the constants at the top of `config/keys.lua`.

Per workspace, another layout can be chosen with a workspace rule, as with any Hyprland layout:
`hl.workspace_rule({ workspace = "3", layout = "dwindle" })`.

## Session restore

Optional: every window back in its place after a restart. `install.sh` puts the tool at
`~/.local/lib/hypr-supersize/hypr_session.py` (python 3, no other dependency); nothing runs
until you start it.

    hypr_session.py start      # restore the last session, then keep saving: run this at login
    hypr_session.py watch      # only keep the snapshot current
    hypr_session.py restore    # put the last session back now (--dry-run prints the plan)
    hypr_session.py status     # what is saved
    hypr_session.py move 3     # every window of this workspace to workspace 3, same arrangement
                               # (Super + Ctrl + Shift + 1 .. 0 with the keys; move 1 3 names the source)

- **Saving** is continuous: the arrangement of every supersize workspace plus each window's
  class, workspace, command line and folder, written a moment after a window opens or moves and
  every 30 s. After a window closes nothing is written for 15 s, so the half-closed desktop of a
  shutdown is never saved. State is in `~/.local/state/hypr-session/` (the running session, the
  previous one, and a short history).
- **Restoring** loads each workspace's arrangement as reserved slots, starts every program again
  on its workspace (a terminal in the folder its shell was in, not with its contents) and puts
  each window into its slot. `restore.log` in the state folder says what came back.
- **Browsers and other programs that restore their own windows** are started once per window
  class, by a command you give in `~/.config/hypr-session.json`:

      {"launch": {"brave-browser": "brave --restore-last-session"},
       "skip": ["some-class-never-to-restore"]}

  A Chromium-based browser started with `--enable-features=WaylandSessionManagement` (Brave: add
  it to the `--enable-features` line of `~/.config/brave-flags.conf`) names each of its windows
  to the plugin, and each then opens directly on its own workspace, in its own slot, also when
  several have the same title. Without the flag its windows are matched by title. A browser with
  several profiles may need one start per profile (`--profile-directory=...`): point `launch` at
  a small script of your own that does that.
- Limits: floating windows and special workspaces are little tested; a program is restarted from
  its command line, so what it reopens is up to the program.

The plugin side of this (`dump`, `load`, `place`, `drop`, `names`) is described in
`docs/spec.md`, "Saved arrangements" and "Window names", for anyone writing a restore tool of
their own.

## For your own key bindings

    hl.plugin.supersize.resize(3, 0)      -- grow the width by 3 % of the container; (0, -3) shrinks the height
    hl.plugin.supersize.msg("split v")    -- split h | split v | split toggle
    hl.plugin.supersize.msg("layout toggle")  -- layout splith | layout splitv | layout toggle
    hl.plugin.supersize.msg("move left")  -- move left | right | up | down

Both return `false`, and do nothing, when the focused window is not on a supersize workspace.
Hyprland's own dispatchers work too: `hl.dsp.window.resize` (pixels), `hl.dsp.window.move`,
`hl.dsp.window.swap`, `hl.dsp.layout("split v")`.

## How it behaves, exactly

`docs/spec.md` states every rule: where a new window opens, what closing does to the tree, how a
resize is shared out, what a move does. Each rule has a unit test.

Not there yet: focus parent / child, tabbed and stacked containers (Hyprland's window groups
work as usual), and window minimum-size hints.

## Development

- `src/tree.hpp` is the whole layout logic, with no Hyprland types; `tests/tree_test.cpp` tests
  it. `src/SupersizeAlgorithm.cpp` connects it to Hyprland; `src/main.cpp` registers it.
- Build and test: `cmake -S . -B build -G Ninja && ninja -C build && ./build/tree_test`
  (`-DSUPERSIZE_TESTS_ONLY=ON` builds the tests without Hyprland).
- `tools/nested.sh start` runs a nested Hyprland with the fresh build, in a window; a crash in
  there does not touch your session. `tools/measure.sh` drives the layout in it and prints every
  window's geometry. `tools/nested.sh stop` ends it.

## License

BSD 3-Clause, see `LICENSE`.
