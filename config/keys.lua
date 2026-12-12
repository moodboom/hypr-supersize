-- hypr-supersize: the i3 keys for the supersize layout (Super = i3's $mod).
-- Installed as ~/.config/hypr/supersize-keys.lua by install.sh and loaded by supersize.lua.
-- install.sh overwrites this file. To use your own keys: install with --no-keys, copy this file
-- into your config and change it there.
--
--   Super + Ctrl + Left / Right        shrink / grow width
--   Super + Ctrl + Up / Down           grow / shrink height
--   Super + Ctrl + Shift + Up / Down   grow / shrink both
--   Super + Shift + arrows             move the window (swap, into or out of a container)
--   Super + A / Super + Q              split: the next window opens beside / below this one
--   Super + Shift + A / Q              lay the window's container out side by side / stacked
--   Super + Ctrl + E                   toggle the container's direction
--   Super + Ctrl + Shift + 1 .. 0      move every window of this workspace to workspace 1 .. 10,
--                                      in the same arrangement (needs the session tool)
--
-- Every key replaces whatever was bound to it. On a workspace that uses another layout the keys
-- fall back to a plain pixel resize, a swap and "togglesplit"; split does nothing there.

-- One press resizes by RESIZE_TAP percent of the window's container (i3: "resize grow width
-- 3 ppt"). Held, it stays at that for the first repeats, then ramps up to RESIZE_HOLD_MAX
-- percent per repeat; releasing the key resets it.
local RESIZE_TAP = 3             -- percent of the container per press
local RESIZE_HOLD_MAX = 8        -- percent per repeat at full speed
local RESIZE_HOLD_REPEATS = 3    -- repeats at RESIZE_TAP before the ramp starts
local RESIZE_HOLD_RAMP = 2       -- repeats per extra percent
local RESIZE_PX_PER_PERCENT = 16 -- other layouts: pixels for one percent

-- The plugin's functions return false, and do nothing, when the focused window is not on a
-- supersize workspace. The plugin can be missing (not loaded yet, or failed to load).
local function supersize()
  return hl.plugin and hl.plugin.supersize
end

local function rebind(keys, description, action, options)
  local opts = options or {}
  opts.description = description
  pcall(hl.unbind, keys)
  hl.bind(keys, action, opts)
end

local function bind_resize(keys, description, dx, dy)
  local count = 0
  rebind(keys, description, function()
    count = count + 1
    local step = RESIZE_TAP
    if count > RESIZE_HOLD_REPEATS then
      step = math.min(RESIZE_HOLD_MAX, RESIZE_TAP + math.floor((count - RESIZE_HOLD_REPEATS) / RESIZE_HOLD_RAMP))
    end
    local ss = supersize()
    if ss and ss.resize(dx * step, dy * step) then
      return
    end
    local px = step * RESIZE_PX_PER_PERCENT
    hl.dispatch(hl.dsp.window.resize({ x = dx * px, y = dy * px, relative = true }))
  end, { repeating = true })
  -- the release half: start again from a tap
  hl.bind(keys, function()
    count = 0
  end, { release = true, transparent = true, ignore_mods = true, non_consuming = true })
end

bind_resize("SUPER + CTRL + LEFT", "Shrink width", -1, 0)
bind_resize("SUPER + CTRL + RIGHT", "Grow width", 1, 0)
bind_resize("SUPER + CTRL + UP", "Grow height", 0, 1)
bind_resize("SUPER + CTRL + DOWN", "Shrink height", 0, -1)
bind_resize("SUPER + SHIFT + CTRL + UP", "Grow width and height", 1, 1)
bind_resize("SUPER + SHIFT + CTRL + DOWN", "Shrink width and height", -1, -1)

-- A layout message for the supersize layout, or the fallback dispatcher on another layout.
local function layout_msg(message, fallback)
  return function()
    local ss = supersize()
    if ss and ss.msg(message) then
      return
    end
    if fallback then
      hl.dispatch(fallback)
    end
  end
end

for direction, key in pairs({ left = "LEFT", right = "RIGHT", up = "UP", down = "DOWN" }) do
  rebind("SUPER + SHIFT + " .. key, "Move window " .. direction,
    layout_msg("move " .. direction, hl.dsp.window.swap({ direction = direction:sub(1, 1) })))
end

local togglesplit = hl.dsp.layout("togglesplit")
rebind("SUPER + A", "Split: next window beside", layout_msg("split h"))
rebind("SUPER + Q", "Split: next window below", layout_msg("split v"))
rebind("SUPER + SHIFT + A", "Lay out side by side", layout_msg("layout splith", togglesplit))
rebind("SUPER + SHIFT + Q", "Lay out stacked", layout_msg("layout splitv", togglesplit))
rebind("SUPER + CTRL + E", "Toggle split direction", layout_msg("layout toggle", togglesplit))

-- The whole workspace to another one, arrangement included (tools/hypr_session.py move).
for n = 1, 10 do
  rebind("SUPER + CTRL + SHIFT + code:" .. (9 + n), "Move all windows to workspace " .. n,
    hl.dsp.exec_cmd(os.getenv("HOME") .. "/.local/lib/hypr-supersize/hypr_session.py move " .. n))
end
