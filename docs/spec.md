# Layout spec

What the `supersize` layout does. The logic lives in `src/tree.hpp` (no Hyprland types) and every
rule below has a test in `tests/tree_test.cpp`. `src/SupersizeAlgorithm.cpp` connects it to
Hyprland.

## The tree

- One tree per workspace. A node is a **window** (leaf) or a **container** with an orientation:
  **H** = children side by side (a row), **V** = children stacked (a column). Containers nest.
- Every child has a **share** (`pct`) of its container along the container's orientation; the
  shares of a container add up to 1.
- Boxes: the root gets the workspace's work area; each container cuts its box by the shares.
  Edges are rounded to whole pixels and shared by neighbours (no holes; the last child ends
  exactly at the container's edge). Gaps and borders are applied by Hyprland per window
  (`general:gaps_in`, `gaps_out`), not by the layout.

## Options

| Option | Default | Meaning |
|---|---|---|
| `plugin:supersize:default_orientation` | `horizontal` | How an empty workspace lays out its windows: `horizontal` (side by side) or `vertical`. A workspace in use keeps its own; it goes back to the default when it empties. |
| `plugin:supersize:min_percent` | `6` | Smallest share of its container a window can be shrunk to, in percent (the i3 patch's 6 %). |
| `plugin:supersize:min_pixels` | `0` | Smallest size in pixels, 0 = off. |

- The **larger** of the two minimums applies, and never more than an equal share (1/n), so a
  crowded container is not locked.
- The minimum is measured on the window's box, which includes its gaps and border (with gaps 6
  and border 4, a 150 px box shows a 136 px window).
- In the config: `hl.config({ plugin = { supersize = { min_pixels = 150 } } })`, after
  `hl.plugin.load`. To try a value in a running session (applies at the next resize):
  `hyprctl eval 'hl.config({ plugin = { supersize = { min_pixels = 150, min_percent = 6 } } })'`;
  read one with `hyprctl getoption plugin:supersize:min_pixels`. (`hyprctl keyword` does not
  exist with the Lua config.) The best values are still to be found by testing.

## Opening and closing windows

- A new window opens **after the last focused window, in that window's container**, and gets an
  equal share (1/n); the others shrink in proportion. No focused window: appended to the root.
- A window moved in from another workspace or monitor with a focal point goes next to the window
  nearest to that point, on the side the point is on.
- Closing: the siblings take over the share in proportion. Then, going up from the container:
  an empty container is removed; a container left with one node is replaced by that node; a
  container that ends up inside a container of the same orientation is merged into it (sizes
  kept). So the tree never keeps useless nesting.
- Focus after a close: the previous sibling (its last window), else the next sibling (its first
  window), else the same rule one level up.

## Split and layout (layout messages)

Sent with `hl.dsp.layout("<message>")`; they act on the focused window.

| Message | i3 | Effect |
|---|---|---|
| `split h` / `split v` / `split toggle` | `split h` / `split v` | The window is wrapped in a new container of that orientation, so the next window opens beside (h) or below (v) it and shares only its space. If the window is alone in its container, the container is turned instead. |
| `layout splith` / `layout splitv` / `layout toggle` | `layout splith` ... | Changes the orientation of the window's container. |
| `move left` / `right` / `up` / `down` | `move left` ... | Moves the window as described under "Move" (the same as `hl.dsp.window.move({ direction = ... })`). |
| `togglesplit` | | Same as `layout toggle` (keeps the existing dwindle bindings working). |

## Supersize resize

`resizeTarget(delta)`: positive grows, per axis (x: width, y: height); this is what
`hl.dsp.window.resize({x, y, relative = true})` sends. With the mouse, the delta is the pointer's
movement, so it is negated on a left or top edge.

- The resize applies to the nearest node, going up from the window, whose container runs along
  that axis and has more than one child (width: an H container; height: a V container). No such
  container: nothing happens. The pixel delta becomes a share of that container's size.
- **Grow:** the siblings are taken smallest first; each gives `remaining / siblings left`, but
  never goes below the minimum; what one cannot give is asked of the larger ones. The window
  gains exactly what was collected; nothing collected = already at maximum, no change.
  (The i3 patch's sort comparator is broken for fractional percents; smallest first is the order
  that makes its "give what you can, pass the rest on" rule exact, so that is what is specified.)
- **Shrink:** the window stops at the minimum; what it gives up is divided equally among the
  siblings.
- Result: in a row of N windows, one can grow until the others are at 6 % each, and everything
  stays on screen.

## Lua functions (for key bindings)

Both act on the focused window and return `false`, doing nothing, when it is not a tiled window
on a supersize workspace, so a binding can fall back to something else. They exist only while
the plugin is loaded: test `hl.plugin.supersize` first.

- `hl.plugin.supersize.resize(x, y)`: grow (> 0) or shrink by a **percentage of the window's
  container**, per axis; i3's `resize grow width 3 ppt` is `resize(3, 0)`. Same rules as above.
  The default keys (`config/keys.lua`) use 3 % per tap.
- `hl.plugin.supersize.msg("split h")`: any layout message from the table above.

## Move (`moveTargetInDirection`, i3 `move left/right/up/down`)

1. The window's container runs along the direction and there is a neighbour on that side: a
   window neighbour swaps places with it (each keeps its own size); a container neighbour takes
   the window in, at its near end.
2. Otherwise the window leaves its container: it is placed next to it, in the nearest ancestor
   that runs along the direction.
3. No container runs along the direction at all: the whole workspace is wrapped in a new one, and
   the window goes to that side (a row `1 2 3`, move 2 up: 2 on top, `1 3` below).
4. Already at the edge: the window goes to the monitor in that direction, if there is one
   (`binds:window_direction_monitor_fallback`).

`swapTargets` exchanges two windows in place.

## Not done yet

- Focus parent / child (needs a selected container, not just a focused window).
- Tabbed / stacking containers.
- Window min/max size hints are not taken into account; only the 6 % rule.

## Saved arrangements

An arrangement can be written out as text and loaded again, so a session-restore tool can put
every window back where it was. The plugin does not start programs or store anything itself.

- Text form: `H[0.258333*L(foot) 0.741667*V[0.3*L(code) 0.7*L(foot#w2)]]`. `H[...]` is a row,
  `V[...]` a column, the number before `*` a node's share of its container, `L(...)` a window.
  Characters that would break the form are written `%XX`.
- `hl.plugin.supersize.dump([path])` returns every supersize workspace as
  `<workspace number>\t<tree>` lines (and writes them to `path` when given). A window is written
  as `L(<class>#@<name>)` when its client named it (see "Window names"), else as
  `L(<class>#<window address>)`. Special workspaces are left out.
- `hl.plugin.supersize.load(workspace, tree)` keeps an arrangement for a workspace. Each leaf
  becomes a **reserved slot**: it has its place and share in the tree but takes no screen space
  until a window claims it, so the windows that are there always fill the screen, and each
  claimed slot brings the picture closer to the saved one. When every slot is claimed the
  arrangement is pixel-identical to the saved one. On a workspace that does not exist yet, or
  that another layout manages, the arrangement waits for supersize's first window there.
  Windows already on the workspace take slots too. Returns false when the text does not parse.
- Who gets a slot: a slot written `L(<class>)` goes to the next window of that class that opens
  on the workspace (in tree order when several are open). A slot written `L(<class>#@<name>)`
  goes to the window of that class whose client names it so, when it opens on the workspace or
  is moved there. Any other slot written `L(<class>#<id>)` is only given out by hand: `hl.plugin.supersize.place("0x<window address>", "<class>#<id>")` moves
  an open window of that workspace into it. A window that matches no slot is placed as usual,
  next to the focused window.
- Slots nobody claimed are given up when the user rearranges the workspace (resize, move, swap,
  split, layout change) or by `hl.plugin.supersize.drop([workspace])` (no argument: everywhere).
- Tested in a nested Hyprland (2026-12-10): four windows saved, closed, reopened in another
  order with an extra window in between; after the extra window closed, positions and sizes
  were identical to the saved ones. Two windows of one class were put into named slots by
  `place`.

## Window names

Windows of one class cannot be told apart by class or title, and a window address is new at
every start. The plugin therefore offers clients the experimental Wayland session-management
protocol (`xx_session_manager_v1`, `protocols/`): a client that speaks it gives each window a
name and, after a restart, says which old name each new window continues. Chromium-based
browsers do so when started with `--enable-features=WaylandSessionManagement` (seen with
Brave 158).

- A window its client restores under a name opens directly on the workspace whose arrangement
  holds the slot of that name, wherever the focus is: the plugin sets the workspace while the
  window is being mapped, before any layout gets it, so it is never drawn on the focused
  workspace first and the focus does not follow it. (Hyprland's `openwindow` socket event is
  sent just before and still names the focused workspace.)
- A named window is dumped as `L(<class>#@<name>)`. Load that text before the program starts
  again and each of its windows goes back into its own slot, with no help from a script.
- The client gives a restored window a new name right away, so a dump made after the restart
  carries the new names: always restore from the latest dump.
- `hl.plugin.supersize.names([path])` returns the named windows as
  `0x<address>\t<class>\t<name>\t<restored name>` lines (and writes them to `path` when given).
  The last field is the name the window was restored under (empty for a new window): a restore
  tool uses it to move a window that opened elsewhere to the workspace that holds its slot.
- The plugin stores nothing: a session id a client brings back is accepted as it is, also after
  a restart of Hyprland. Names are only compared within one class.
- From the first client that uses the protocol, the plugin library stays mapped until Hyprland
  exits, also when the plugin is unloaded or replaced by a new build: the objects a running
  client holds keep being answered (and ignored), instead of crashing Hyprland or the client.
  Windows named before a plugin swap are known by name again once their program restarts.
- Tested in a nested Hyprland (2026-12-10) with three Brave windows in an arrangement of their
  own: after a restart of Brave, and after a restart of Hyprland and Brave, every window had
  the position and size it had before; unloading the plugin under a running Brave, then opening
  and closing windows, harmed neither.
