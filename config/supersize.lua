-- hypr-supersize: load the plugin and make "supersize" the default tiling layout.
-- Installed as ~/.config/hypr/supersize.lua by the project's install.sh and loaded from the last
-- line of hyprland.lua. install.sh overwrites this file: put your own settings elsewhere.
--
-- Safe by design: if the plugin cannot load (not built, or built for another Hyprland version
-- after a system update), nothing here touches the layout, so the session comes up on its
-- normal layout. A rebuild is then started in the background, once per Hyprland version; when
-- it succeeds it reloads the config and supersize is back.
--
-- The keys are in supersize-keys.lua, next to this file (not there when installed with
-- --no-keys).
--
-- Options, to set in your own config after this file (docs/spec.md, "Options"):
--   hl.config({ plugin = { supersize = { default_orientation = "horizontal", min_percent = 6, min_pixels = 0 } } })

local dir = os.getenv("HOME") .. "/.local/lib/hypr-supersize"
local override = os.getenv("SUPERSIZE_PLUGIN") -- tests: another build of the plugin

-- install.sh gives every build its own file name and writes it to "current": Hyprland only
-- (re)loads a plugin when the path its config asks for changes.
local function current()
  local file = io.open(dir .. "/current", "r")
  if not file then
    return nil
  end
  local name = file:read("l")
  file:close()
  return name and name ~= "" and (dir .. "/" .. name) or nil
end

local plugin = override or current()

local function exists(path)
  local file = io.open(path, "r")
  if file then
    file:close()
    return true
  end
  return false
end

-- Asked for on every (re)load: Hyprland unloads a plugin its config no longer asks for.
-- This only declares it: Hyprland loads it after reading the config and then reads the config
-- again, and on that second pass hl.plugin.supersize exists.
if plugin and exists(plugin) then
  pcall(hl.plugin.load, plugin)
end

if hl.plugin and hl.plugin.supersize then
  hl.config({ general = { layout = "supersize" } })
elseif not override and exists(dir .. "/rebuild") then
  -- Not loaded (yet). The script waits, looks again, and rebuilds only if it really is missing.
  hl.exec_cmd(dir .. "/rebuild")
end

-- The keys work with or without the plugin (they fall back), so they are always bound.
local keys = os.getenv("SUPERSIZE_KEYS") or (os.getenv("HOME") .. "/.config/hypr/supersize-keys.lua")
if exists(keys) then
  dofile(keys)
end
