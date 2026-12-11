#define WLR_USE_UNSTABLE

#include <hyprland/src/plugins/PluginAPI.hpp>

#include "SupersizeAlgorithm.hpp"
#include "session.hpp"

#include <hyprland/src/event/EventBus.hpp>

#include <lua.hpp>

#include <cstdio>
#include <cstdlib>
#include <stdexcept>

static HANDLE PHANDLE = nullptr;
static CHyprSignalListener g_openEarly;

// Lua: hl.plugin.supersize.resize(x, y) - grow (> 0) or shrink the focused window by a percentage
// of its container, per axis. Returns false, and does nothing, when the focused window is not on
// a supersize workspace, so a binding can fall back to another resize.
static int luaResize(lua_State* L) {
    const double X    = luaL_optnumber(L, 1, 0);
    const double Y    = luaL_optnumber(L, 2, 0);
    const auto   ALGO = CSupersizeAlgorithm::focused();
    if (ALGO)
        ALGO->resizeFocusedPercent(X, Y);
    lua_pushboolean(L, ALGO != nullptr);
    return 1;
}

// Lua: hl.plugin.supersize.msg("split h") - a layout message (docs/spec.md) for the focused
// window. Returns false, and does nothing, when it is not on a supersize workspace.
static int luaMsg(lua_State* L) {
    const std::string MSG  = luaL_optstring(L, 1, "");
    const auto        ALGO = CSupersizeAlgorithm::focused();
    if (ALGO)
        (void)ALGO->layoutMsg(MSG);
    lua_pushboolean(L, ALGO != nullptr);
    return 1;
}

// Lua: hl.plugin.supersize.dump([path]) - every supersize workspace as "<id>\t<tree>" lines
// (docs/spec.md, "Saved arrangements"). Returns the text; with a path, also writes it there.
static int luaDump(lua_State* L) {
    const std::string TEXT = CSupersizeAlgorithm::dumpAll();
    if (const char* PATH = luaL_optstring(L, 1, nullptr); PATH && *PATH) {
        if (FILE* f = fopen(PATH, "w"); f) {
            fputs(TEXT.c_str(), f);
            fclose(f);
        }
    }
    lua_pushstring(L, TEXT.c_str());
    return 1;
}

// Lua: hl.plugin.supersize.load(workspace, tree) - keep an arrangement for a workspace; its
// leaves are slots the windows opening there claim. Returns false when the text does not parse.
static int luaLoad(lua_State* L) {
    const auto        WS   = luaL_checkinteger(L, 1);
    const std::string TEXT = luaL_checkstring(L, 2);
    lua_pushboolean(L, CSupersizeAlgorithm::loadFor(WS, TEXT));
    return 1;
}

// Lua: hl.plugin.supersize.drop([workspace]) - give up the slots nobody claimed.
static int luaDrop(lua_State* L) {
    CSupersizeAlgorithm::dropFor(luaL_optinteger(L, 1, -1));
    return 0;
}

// Lua: hl.plugin.supersize.place("0x<window address>", slot) - put an open window into one
// reserved slot of its workspace. Returns false when the window or the slot is not there.
static int luaPlace(lua_State* L) {
    const std::string ADDR = luaL_checkstring(L, 1);
    const std::string SLOT = luaL_checkstring(L, 2);
    lua_pushboolean(L, CSupersizeAlgorithm::place(std::strtoull(ADDR.c_str(), nullptr, 16), SLOT));
    return 1;
}

// Lua: hl.plugin.supersize.names([path]) - the windows their client named (docs/spec.md, "Window
// names") as "0x<address>\t<class>\t<name>\t<restored name>" lines. Returns the text; with a path, also writes it.
static int luaNames(lua_State* L) {
    const std::string TEXT = Session::list();
    if (const char* PATH = luaL_optstring(L, 1, nullptr); PATH && *PATH) {
        if (FILE* f = fopen(PATH, "w"); f) {
            fputs(TEXT.c_str(), f);
            fclose(f);
        }
    }
    lua_pushstring(L, TEXT.c_str());
    return 1;
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    PHANDLE = handle;

    // Built against other Hyprland headers than the running compositor: refuse to load, the ABI
    // does not match and the session would crash.
    const std::string RUNNING = __hyprland_api_get_hash();
    const std::string BUILT   = __hyprland_api_get_client_hash();
    if (RUNNING != BUILT) {
        HyprlandAPI::addNotification(PHANDLE, "[supersize] built for another Hyprland version, not loaded: rebuild the plugin", CHyprColor{1.0, 0.2, 0.2, 1.0}, 10000);
        throw std::runtime_error("[supersize] version mismatch");
    }

    using namespace SupersizeConfig;
    minPercent = makeShared<Config::Values::CFloatValue>("plugin:supersize:min_percent", "smallest share of its container a window can be shrunk to, in percent", 6.0);
    minPixels  = makeShared<Config::Values::CIntValue>("plugin:supersize:min_pixels", "smallest size a window can be shrunk to, in pixels (0 = off); the larger of the two limits applies", 0);
    defaultOrientation =
        makeShared<Config::Values::CStringValue>("plugin:supersize:default_orientation", "how an empty workspace lays out its windows: horizontal (side by side) or vertical", "horizontal");
    HyprlandAPI::addConfigValueV2(PHANDLE, minPercent);
    HyprlandAPI::addConfigValueV2(PHANDLE, minPixels);
    HyprlandAPI::addConfigValueV2(PHANDLE, defaultOrientation);

    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "resize", luaResize);
    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "msg", luaMsg);
    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "dump", luaDump);
    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "load", luaLoad);
    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "drop", luaDrop);
    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "place", luaPlace);
    HyprlandAPI::addLuaFunction(PHANDLE, "supersize", "names", luaNames);

    Session::init();
    g_openEarly = Event::bus()->m_events.window.openEarly.listen([](PHLWINDOW window) { CSupersizeAlgorithm::sendHome(window); });

    HyprlandAPI::addTiledAlgo(PHANDLE, "supersize", &typeid(CSupersizeAlgorithm), [] { return makeUnique<CSupersizeAlgorithm>(); });

    return {"supersize", "i3-style rows and columns with supersize resizing", "Michael D. Miller", "0.1"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_openEarly.reset();
    Session::exit();
    HyprlandAPI::removeAlgo(PHANDLE, "supersize");
    HyprlandAPI::removeLuaFunction(PHANDLE, "supersize", "resize");
    HyprlandAPI::removeLuaFunction(PHANDLE, "supersize", "msg");
    for (const char* fn : {"dump", "load", "drop", "place", "names"})
        HyprlandAPI::removeLuaFunction(PHANDLE, "supersize", fn);
    SupersizeConfig::minPercent.reset();
    SupersizeConfig::minPixels.reset();
    SupersizeConfig::defaultOrientation.reset();
}
