#pragma once

#include <hyprland/src/desktop/DesktopTypes.hpp>

#include <string>

// Window names over the Wayland session-management protocol (docs/spec.md, "Window names").
// A client that speaks xx_session_manager_v1 gives each of its windows a name and repeats the
// name after a restart; a saved arrangement uses it to tell windows of one class apart.
namespace Session {
    void        init(); // offer the protocol to clients
    void        exit(); // stop offering it

    // The name the window has now ("" when its client gave none).
    std::string currentName(const PHLWINDOW& window);
    // The name its client asked to restore it under, i.e. the one it had before the restart.
    std::string restoredName(const PHLWINDOW& window);
    // Every named window as "0x<address>\t<class>\t<name>" lines.
    std::string list();
}
