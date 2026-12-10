# What i3-supersize changes

Source: [i3-supersize](https://github.com/moodboom/i3-supersize), commits 8957a62a and 10019a70, `src/commands.c`
(resize of a tiled container).
Demo: `docs/i3-supersize.gif` and `.mp4` in that repo.

Stock i3 refuses a resize if any sibling would drop below 1 px, and takes the change equally from
every sibling without limits handling. The patch replaces that, working in percentages of the
parent container (`ppt`), among the `children` of the focused container's parent:

- **Minimum:** `min_pct = 0.06` of the parent for every child (a constant; a comment considers
  making it configurable or computed).
- **Grow** (ppt > 0): sort the siblings; each sibling in turn gives
  `remaining / siblings_left`; a sibling already at `min_pct` gives nothing; one that would cross
  it gives only down to `min_pct` (partial); what it could not give is spread over the siblings
  still to come. The focused window gains exactly what was collected. If nothing was collected,
  the resize is a no-op ("already at maximum size").
- **Shrink** (ppt < 0): the focused window stops at `min_pct` (partial shrink allowed); what it
  gives up is divided equally among the other siblings.
- Net effect: in a row of N windows the focused one can grow until all others are at 6 %, and
  everything stays on screen.

Note for the port: the sort comparator returns `second->percent - first->percent` cast to int, so
on fractional percents it mostly returns 0; the intended order (per the comment "ascending") and
the effective order should be decided in the spec, not copied.
