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
