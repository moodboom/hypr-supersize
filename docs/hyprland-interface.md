# Hyprland 0.57.2: layout plugin interface, and why built-in layouts fail

Read from the installed headers (`/usr/include/hyprland`) and from the monocle and dwindle
sources at tag v0.57.2.

## Found while building the plugin (2026-12-09)

- Gaps and borders are applied by the target (`WindowTarget.cpp`), from the box the layout sets:
  the layout tiles the work area edge to edge and never looks at `gaps_in`.
- `eRectCorner` is `Layout::eRectCorner` (bit flags TOP/BOTTOM/LEFT/RIGHT, in
  `LayoutManager.hpp`); a mouse resize passes the pointer's movement as the delta.
- `CAlgorithm::getNextCandidate` asks the layout unless the closed window floated or
  `input:focus_on_close` is 2.
- Config: `hl.plugin.load(path)` then `hl.config({ general = { layout = "supersize" } })` in the
  same file works; `hyprctl plugin list` shows it.
- A plugin must compare `__hyprland_api_get_hash()` with `__hyprland_api_get_client_hash()` in
  `pluginInit` and refuse to load on a mismatch (`src/main.cpp` does).
- A nested Hyprland takes its size from the window it gets and inherits nothing from Omarchy's
  config: scale and gaps are set in the nested config (`tools/nested.sh`).

## Interface

- A tiling layout derives `Layout::ITiledAlgorithm` (`layout/algorithm/TiledAlgorithm.hpp`,
  base `IModeAlgorithm` in `ModeAlgorithm.hpp`).
- Required: `newTarget`, `movedTarget(target, focalPoint)`, `removeTarget`,
  `resizeTarget(delta, target, corner)` (corner NONE = keyboard), `recalculate(reason)`,
  `swapTargets(a, b)`, `moveTargetInDirection(target, dir, silent)`, `getNextCandidate(old)`.
- Optional: `layoutMsg(string_view)` (for split right/below and other commands),
  `predictSizeForNewTarget`, `layoutName`, a custom fullscreen handler.
- Register: `HyprlandAPI::addTiledAlgo(handle, "name", &typeid(T), factory)`; `removeAlgo`.
  `addLayout(IHyprLayout*)` is deprecated. `addLuaFunction(handle, ns, name, fn)` exposes
  `hl.plugin.<ns>.<name>` to the Lua config; `addConfigValueV2` adds options;
  `addDispatcherV2` adds dispatchers. (`plugins/PluginAPI.hpp`)
- One algorithm instance per workspace: `CSpace` (`layout/space/Space.hpp`) owns a `CAlgorithm`.
  Work area: `m_parent->space()->workArea()`. Place a window:
  `target->setPositionGlobal(CBox)`. `ITarget` (`layout/target/Target.hpp`) also has
  `minSize()`, `maxSize()`, `window()`, `position()`; a target is a window or a window group.
- Header sizes of the built-ins: dwindle 77 lines, master 84, monocle 52, scrolling 166.
- Omarchy switches layout per workspace with `omarchy-hyprland-workspace-layout-toggle
  [dwindle|floating|scrolling]` (no argument cycles dwindle -> floating -> scrolling); how a
  plugin layout is selected per workspace there is still to be found
  (`/usr/share/omarchy/default/hypr/workspace-layouts.lua`, `workspace-modes.lua`).

## Measured on Hyprland 0.57.2 (four terminals on one workspace, 1650x1100 logical)

Dwindle, row A | B | C (made with `layout("togglesplit")`), 100 px steps:

- `+x` on right-most C shrank it (392 -> 92 px): a resize moves a divider, it does not grow.
- Only the window across that divider changed; A stayed at 799 px whatever B and C did.
- No usable minimum: B reached 21 px, C 27 px, and growing A pushed B to -16 px wide.

Scrolling, columns A B C D:

- Each window is a 49 %-wide column; the strip is wider than the screen, two of four windows
  were off-screen.
- Growing a column keeps the neighbours' widths and pushes them off-screen; cap = screen width
  (1606 px), minimum 61 px. Height resize did nothing. `layout("colresize 0.25")` sets a width.

Neither redistributes space among all siblings, which is the whole point of supersize.
