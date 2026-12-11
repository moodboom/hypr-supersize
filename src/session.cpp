#define WLR_USE_UNSTABLE

#include "session.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowMetadata.hpp>
#include <hyprland/src/protocols/XDGShell.hpp>

extern "C" {
#include "xx-session.h"
}

#include <dlfcn.h>

#include <algorithm>
#include <ctime>
#include <format>
#include <vector>

namespace {
    // What is known about one window (xdg toplevel) of a client.
    struct SRecord {
        WP<CXDGToplevelResource> toplevel;
        std::string              restored; // the name it was restored under
        std::string              current;  // the name it has now
    };

    // What a xx_toplevel_session_v1 object stands for.
    struct SToplevelSession {
        WP<CXDGToplevelResource> toplevel;
        std::string              name;
    };

    wl_global*           global  = nullptr;
    bool                 pinned  = false;
    bool                 retired = false; // the plugin was unloaded: answer, remember nothing
    int                  counter = 0;
    std::vector<SRecord> records;

    // Objects of this protocol live as long as their client wants, and their requests are
    // handled by code of this library. Hyprland unmaps a plugin it unloads (a new build is a new
    // file), and the next request of a running client would then jump into nothing. So the
    // library keeps itself mapped from the moment a client uses the protocol.
    void pin() {
        if (pinned)
            return;
        Dl_info info;
        if (dladdr(reinterpret_cast<void*>(&pin), &info) && info.dli_fname)
            pinned = dlopen(info.dli_fname, RTLD_NOW | RTLD_NODELETE) != nullptr;
    }

    SRecord* recordFor(const SP<CXDGToplevelResource>& toplevel, bool create) {
        std::erase_if(records, [](const SRecord& r) { return r.toplevel.expired(); });
        if (!toplevel)
            return nullptr;
        for (auto& r : records) {
            if (r.toplevel.lock() == toplevel)
                return &r;
        }
        if (!create)
            return nullptr;
        records.push_back(SRecord{toplevel, "", ""});
        return &records.back();
    }

    const SRecord* recordOf(const PHLWINDOW& window) {
        if (!window)
            return nullptr;
        for (const auto& r : records) {
            const auto TL = r.toplevel.lock();
            if (TL && TL->m_window.lock() == window)
                return &r;
        }
        return nullptr;
    }

    // ---- xx_toplevel_session_v1 ----
    void toplevelSessionDestroy(wl_client*, wl_resource* resource) {
        wl_resource_destroy(resource); // the object goes, the name stays
    }

    void toplevelSessionRemove(wl_client*, wl_resource* resource) {
        const auto DATA = static_cast<SToplevelSession*>(wl_resource_get_user_data(resource));
        if (DATA && !retired) {
            if (const auto RECORD = recordFor(DATA->toplevel.lock(), false); RECORD && RECORD->current == DATA->name)
                RECORD->current.clear();
        }
        wl_resource_destroy(resource);
    }

    const struct xx_toplevel_session_v1_interface TOPLEVEL_SESSION_IMPL = {.destroy = toplevelSessionDestroy, .remove = toplevelSessionRemove};

    void toplevelSessionFree(wl_resource* resource) {
        delete static_cast<SToplevelSession*>(wl_resource_get_user_data(resource));
    }

    wl_resource* makeToplevelSession(wl_client* client, uint32_t id, wl_resource* toplevel, const char* name, bool restore) {
        const auto RESOURCE = wl_resource_create(client, &xx_toplevel_session_v1_interface, 1, id);
        if (!RESOURCE) {
            wl_client_post_no_memory(client);
            return nullptr;
        }
        const auto TL = retired ? nullptr : CXDGToplevelResource::fromResource(toplevel);
        wl_resource_set_implementation(RESOURCE, &TOPLEVEL_SESSION_IMPL, new SToplevelSession{TL, name ? name : ""}, toplevelSessionFree);
        if (const auto RECORD = recordFor(TL, true); RECORD && name) {
            RECORD->current = name;
            if (restore)
                RECORD->restored = name;
        }
        return RESOURCE;
    }

    // ---- xx_session_v1 ----
    void sessionDestroy(wl_client*, wl_resource* resource) {
        wl_resource_destroy(resource);
    }

    void sessionAddToplevel(wl_client* client, wl_resource*, uint32_t id, wl_resource* toplevel, const char* name) {
        makeToplevelSession(client, id, toplevel, name, false);
    }

    void sessionRestoreToplevel(wl_client* client, wl_resource*, uint32_t id, wl_resource* toplevel, const char* name) {
        // Always "restored": where the window goes is the layout's business (a slot of a loaded
        // arrangement, or the usual place), the client only has to carry on.
        if (const auto RESOURCE = makeToplevelSession(client, id, toplevel, name, true); RESOURCE)
            xx_toplevel_session_v1_send_restored(RESOURCE, toplevel);
    }

    const struct xx_session_v1_interface SESSION_IMPL = {
        .destroy = sessionDestroy, .remove = sessionDestroy, .add_toplevel = sessionAddToplevel, .restore_toplevel = sessionRestoreToplevel};

    // ---- xx_session_manager_v1 ----
    void managerDestroy(wl_client*, wl_resource* resource) {
        wl_resource_destroy(resource);
    }

    void managerGetSession(wl_client* client, wl_resource*, uint32_t id, uint32_t reason, const char* session) {
        const auto RESOURCE = wl_resource_create(client, &xx_session_v1_interface, 1, id);
        if (!RESOURCE) {
            wl_client_post_no_memory(client);
            return;
        }
        wl_resource_set_implementation(RESOURCE, &SESSION_IMPL, nullptr, nullptr);
        // Nothing is stored per session: the names live with the windows and in the saved
        // arrangement. So a session id a client brings back is taken at its word, also after a
        // restart of the compositor, and the client goes on to name its windows as before.
        if (session && *session) {
            xx_session_v1_send_restored(RESOURCE);
            return;
        }
        pid_t pid = 0;
        wl_client_get_credentials(client, &pid, nullptr, nullptr);
        xx_session_v1_send_created(RESOURCE, std::format("supersize-{}-{}-{}", sc<long>(time(nullptr)), sc<long>(pid), ++counter).c_str());
    }

    const struct xx_session_manager_v1_interface MANAGER_IMPL = {.destroy = managerDestroy, .get_session = managerGetSession};

    void bindManager(wl_client* client, void*, uint32_t version, uint32_t id) {
        pin();
        const auto RESOURCE = wl_resource_create(client, &xx_session_manager_v1_interface, 1, id);
        if (!RESOURCE) {
            wl_client_post_no_memory(client);
            return;
        }
        wl_resource_set_implementation(RESOURCE, &MANAGER_IMPL, nullptr, nullptr);
    }
}

void Session::init() {
    if (!global)
        global = wl_global_create(g_pCompositor->m_wlDisplay, &xx_session_manager_v1_interface, 1, nullptr, bindManager);
}

void Session::exit() {
    if (global)
        wl_global_destroy(global);
    global  = nullptr;
    retired = true;
    records.clear();
}

std::string Session::currentName(const PHLWINDOW& window) {
    const auto RECORD = recordOf(window);
    return RECORD ? RECORD->current : "";
}

std::string Session::restoredName(const PHLWINDOW& window) {
    const auto RECORD = recordOf(window);
    return RECORD ? RECORD->restored : "";
}

std::string Session::list() {
    std::string out;
    for (const auto& r : records) {
        const auto TL     = r.toplevel.lock();
        const auto WINDOW = TL ? TL->m_window.lock() : nullptr;
        if (WINDOW && !r.current.empty())
            out += std::format("0x{:x}\t{}\t{}\t{}\n", rc<uintptr_t>(WINDOW.get()), WINDOW->metadata().appID(), r.current, r.restored);
    }
    return out;
}
