#include "SupersizeAlgorithm.hpp"
#include "session.hpp"

#include <hyprland/src/Compositor.hpp>
#include <hyprland/src/config/ConfigValue.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/layout/LayoutManager.hpp>
#include <hyprland/src/layout/algorithm/Algorithm.hpp>
#include <hyprland/src/layout/space/Space.hpp>
#include <hyprland/src/layout/supplementary/DragController.hpp>
#include <hyprland/src/layout/target/WindowTarget.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/fullscreen/handler/FullscreenHandler.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/state/MonitorState.hpp>
#include <hyprland/src/state/workspace/Resolver.hpp>
#include <hyprland/src/state/workspace/State.hpp>

#include <hyprland/src/desktop/view/window/WindowMetadata.hpp>
#include <hyprland/src/workspace/HLWorkspace.hpp>

#include <map>
#include <set>
#include <sstream>

using namespace Layout;
using Supersize::Dir;
using Supersize::MoveResult;
using Supersize::Orient;


static STargetRef refOf(const SP<ITarget>& t) {
    return STargetRef{t, t.get()};
}

// Every live algorithm (one per workspace), and the arrangements still waiting for theirs.
static std::set<CSupersizeAlgorithm*>& instances() {
    static std::set<CSupersizeAlgorithm*> set;
    return set;
}
static std::map<int64_t, std::string>& pending() {
    static std::map<int64_t, std::string> map;
    return map;
}

static std::string classOf(const SP<ITarget>& t) {
    const auto WINDOW = t ? t->window() : nullptr;
    return WINDOW ? WINDOW->metadata().appID() : "";
}

// A slot is "<class>", "<class>#<id>" or "<class>#@<name>". A new window takes the slot that
// carries the name its client gave it (session.hpp), else the first open slot of its class
// without an id; a slot with any other id is only given out by place().
static bool slotIsFor(const std::string& slot, const std::string& cls) {
    return !cls.empty() && slot == cls;
}
static std::string namedSlot(const std::string& cls, const std::string& name) {
    return cls + "#@" + name;
}

CSupersizeAlgorithm::CSupersizeAlgorithm() : m_tree(Orient::H) {
    instances().insert(this);
    syncConfig();
    m_focusCallback = Event::bus()->m_events.window.active.listen([this](PHLWINDOW window, Desktop::eFocusReason) {
        if (!window)
            return;
        const auto TARGET = window->layoutTarget();
        if (TARGET && nodeFor(TARGET))
            m_lastFocused = TARGET;
    });
}

CSupersizeAlgorithm::~CSupersizeAlgorithm() {
    instances().erase(this);
    m_focusCallback.reset();
}

int64_t CSupersizeAlgorithm::workspaceId() const {
    if (!m_parent || !m_parent->space() || !m_parent->space()->workspace())
        return -1;
    // numbered workspaces only; a special workspace has no number and is left out
    const auto ID = m_parent->space()->workspace()->id();
    if (const auto NUMBERED = std::get_if<Workspace::SWorkspaceNumberedID>(&ID); NUMBERED)
        return NUMBERED->value;
    return -1;
}

// Load the arrangement kept for this workspace, if there is one. Windows already here take
// their slots, the rest are added at the end.
void CSupersizeAlgorithm::applyPending() {
    const auto IT = pending().find(workspaceId());
    if (IT == pending().end())
        return;
    const std::string TEXT = IT->second;
    pending().erase(IT);

    std::vector<STargetRef> present;
    m_tree.forEachLeaf([&](Node* n) { present.push_back(n->payload); });
    if (!m_tree.load(TEXT))
        return;
    for (const auto& REF : present) {
        const auto T = REF.target.lock();
        if (!T)
            continue;
        if (!claimSlot(T))
            m_tree.insert(REF);
    }
}

bool CSupersizeAlgorithm::claimNamedSlot(const SP<ITarget>& target) {
    const auto WINDOW = target ? target->window() : nullptr;
    if (!WINDOW || !m_tree.hasReserved())
        return false;
    // the name it was restored under is the one a saved arrangement knows it by
    const std::string CLS = classOf(target);
    for (const auto& NAME : {Session::restoredName(WINDOW), Session::currentName(WINDOW)}) {
        if (NAME.empty())
            continue;
        const std::string SLOT = namedSlot(CLS, NAME);
        if (m_tree.claimIf([&](const std::string& slot) { return slot == SLOT; }, refOf(target)))
            return true;
    }
    return false;
}

bool CSupersizeAlgorithm::claimSlot(const SP<ITarget>& target) {
    if (claimNamedSlot(target))
        return true;
    const std::string CLS = classOf(target);
    return m_tree.claimIf([&](const std::string& slot) { return slotIsFor(slot, CLS); }, refOf(target)) != nullptr;
}

void CSupersizeAlgorithm::userChange() {
    pending().erase(workspaceId());
    m_tree.dropReserved();
}

std::string CSupersizeAlgorithm::dumpAll() {
    std::string out;
    for (const auto ALGO : instances()) {
        const int64_t ID = ALGO->workspaceId();
        if (ID < 0 || ALGO->m_tree.empty())
            continue;
        out += std::format("{}\t{}\n", ID, ALGO->m_tree.serialize([](const Node* n) {
            const auto T = n->payload.target.lock();
            const auto W = T ? T->window() : nullptr;
            const std::string NAME = Session::currentName(W);
            return NAME.empty() ? std::format("{}#{:x}", classOf(T), rc<uintptr_t>(W.get())) : namedSlot(classOf(T), NAME);
        }));
    }
    return out;
}

bool CSupersizeAlgorithm::loadFor(int64_t workspace, const std::string& text) {
    Tree probe(Orient::H);
    if (workspace < 0 || !probe.load(text))
        return false;
    pending()[workspace] = text;
    for (const auto ALGO : instances()) {
        if (ALGO->workspaceId() != workspace)
            continue;
        ALGO->applyPending();
        ALGO->recalculate();
    }
    return true;
}

void CSupersizeAlgorithm::dropFor(int64_t workspace) {
    if (workspace < 0)
        pending().clear();
    else
        pending().erase(workspace);
    for (const auto ALGO : instances()) {
        if (workspace >= 0 && ALGO->workspaceId() != workspace)
            continue;
        if (!ALGO->m_tree.hasReserved())
            continue;
        ALGO->m_tree.dropReserved();
        ALGO->recalculate();
    }
}

void CSupersizeAlgorithm::sendHome(const PHLWINDOW& window) {
    if (!window || !window->m_workspace)
        return;
    const std::string NAME = Session::restoredName(window);
    if (NAME.empty())
        return;
    const std::string SLOT = namedSlot(window->metadata().appID(), NAME);
    int64_t           home = -1;
    for (const auto ALGO : instances())
        ALGO->m_tree.forEachSlot([&](Node* n) {
            if (n->slot == SLOT)
                home = ALGO->workspaceId();
        });
    for (const auto& [ws, text] : pending()) {
        Tree probe(Orient::H);
        if (home >= 0 || !probe.load(text))
            continue;
        probe.forEachSlot([&](Node* n) {
            if (n->slot == SLOT)
                home = ws;
        });
    }
    if (home < 0)
        return;
    const auto ID = window->m_workspace->id();
    if (const auto NUMBERED = std::get_if<Workspace::SWorkspaceNumberedID>(&ID); NUMBERED && NUMBERED->value == home)
        return;

    // what Hyprland does itself for a "workspace <n> silent" window rule
    const auto TARGET = State::Workspace::resolver()->getWorkspaceTargetFromString(std::to_string(home));
    if (!TARGET.valid())
        return;
    auto workspace = State::Workspace::state()->find(TARGET);
    if (!workspace)
        workspace = State::Workspace::state()->create(TARGET, window->m_monitor.lock(), false);
    if (!workspace)
        return;
    window->m_workspace = workspace;
    if (workspace->m_monitor)
        window->m_monitor = workspace->m_monitor;
    window->m_state |= Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS; // or the focus would follow it there
}

bool CSupersizeAlgorithm::place(uintptr_t windowAddress, const std::string& slot) {
    for (const auto ALGO : instances()) {
        Node* node = nullptr;
        ALGO->m_tree.forEachLeaf([&](Node* n) {
            const auto T = n->payload.target.lock();
            if (T && T->window() && rc<uintptr_t>(T->window().get()) == windowAddress)
                node = n;
        });
        if (!node)
            continue;
        bool open = false;
        ALGO->m_tree.forEachSlot([&](Node* n) { open |= n->slot == slot; });
        if (!open)
            return false;
        const STargetRef REF = node->payload;
        ALGO->m_tree.remove(node);
        ALGO->m_tree.claimIf([&](const std::string& s) { return s == slot; }, REF);
        ALGO->recalculate();
        return true;
    }
    return false;
}

// Options are read every time they matter, so a change applies at once.
void CSupersizeAlgorithm::syncConfig() {
    using namespace SupersizeConfig;
    if (minPercent)
        m_tree.minPct = std::clamp(sc<double>(minPercent->value()), 0.0, 50.0) / 100.0;
    if (minPixels)
        m_tree.minPx = std::max<double>(0, minPixels->value());
    if (defaultOrientation) {
        const std::string V = defaultOrientation->value();
        m_tree.setDefaultOrient(!V.empty() && (V[0] == 'v' || V[0] == 'V') ? Orient::V : Orient::H);
    }
}

CSupersizeAlgorithm::Node* CSupersizeAlgorithm::nodeFor(const SP<ITarget>& t) {
    return t ? m_tree.find(refOf(t)) : nullptr;
}

CSupersizeAlgorithm::Node* CSupersizeAlgorithm::focusedNode() {
    const auto WINDOW = Desktop::focusState()->window();
    if (WINDOW) {
        if (const auto NODE = nodeFor(WINDOW->layoutTarget()); NODE)
            return NODE;
    }
    return nodeFor(m_lastFocused.lock());
}

void CSupersizeAlgorithm::newTarget(SP<ITarget> target) {
    if (!target || nodeFor(target))
        return;

    syncConfig();

    // a saved arrangement: the window takes its slot
    applyPending();
    if (m_tree.hasReserved() && claimSlot(target)) {
        recalculate();
        return;
    }

    Node* ref = nullptr;
    if (const auto LAST = m_lastFocused.lock(); LAST && LAST != target)
        ref = nodeFor(LAST);

    m_tree.insert(refOf(target), ref, true);
    recalculate();
}

void CSupersizeAlgorithm::movedTarget(SP<ITarget> target, std::optional<Vector2D> focalPoint) {
    if (!target || nodeFor(target))
        return;

    syncConfig();

    if (!focalPoint || m_tree.empty()) {
        newTarget(target);
        return;
    }

    // a window moved here whose name has a slot waiting takes it
    if (claimNamedSlot(target)) {
        recalculate();
        return;
    }

    // next to the window nearest to the focal point, on the side the point is on
    Node* ref   = m_tree.closestLeaf(focalPoint->x, focalPoint->y);
    bool  after = true;
    if (ref) {
        const auto& B = ref->box;
        after         = ref->parent->orient == Orient::H ? focalPoint->x >= B.x + B.w / 2.0 : focalPoint->y >= B.y + B.h / 2.0;
    }
    m_tree.insert(refOf(target), ref, after);
    recalculate();
}

void CSupersizeAlgorithm::removeTarget(SP<ITarget> target) {
    const auto NODE = nodeFor(target);
    if (!NODE)
        return;

    if (const auto WINDOW = target->window(); WINDOW && Fullscreen::controller()->isFullscreen(WINDOW))
        Fullscreen::controller()->setFullscreenMode(WINDOW, Fullscreen::FSMODE_NONE);

    const auto NEIGHBOUR = m_tree.neighbourOf(NODE);
    m_nextCandidate      = NEIGHBOUR ? NEIGHBOUR->payload.target : WP<ITarget>{};

    m_tree.remove(NODE);
    recalculate();
}

void CSupersizeAlgorithm::resizeTarget(const Vector2D& delta, SP<ITarget> target, Layout::eRectCorner corner) {
    const auto NODE = nodeFor(target);
    if (!NODE)
        return;

    syncConfig();
    userChange();

    // Keyboard (corner none): positive grows. Mouse: the delta is the pointer's movement, so on a
    // left or top edge moving towards negative grows the window.
    double dx = delta.x, dy = delta.y;
    if (corner & Layout::CORNER_LEFT)
        dx = -dx;
    if (corner & Layout::CORNER_TOP)
        dy = -dy;

    bool changed = false;
    if (dx != 0)
        changed |= m_tree.resize(NODE, Orient::H, dx);
    if (dy != 0)
        changed |= m_tree.resize(NODE, Orient::V, dy);

    if (!changed)
        return;

    recalculate();

    // a mouse drag must not animate
    if (target == g_layoutManager->dragController()->target()) {
        m_tree.forEachLeaf([](Node* n) {
            if (const auto T = n->payload.target.lock(); T)
                T->warpPositionSize();
        });
    }
}

CSupersizeAlgorithm* CSupersizeAlgorithm::focused() {
    const auto WINDOW = Desktop::focusState()->window();
    if (!WINDOW)
        return nullptr;
    const auto TARGET = WINDOW->layoutTarget();
    if (!TARGET || TARGET->floating() || !TARGET->space() || !TARGET->space()->algorithm())
        return nullptr;
    const auto ALGO = dynamic_cast<CSupersizeAlgorithm*>(TARGET->space()->algorithm()->tiledAlgo().get());
    return ALGO && ALGO->nodeFor(TARGET) ? ALGO : nullptr;
}

void CSupersizeAlgorithm::resizeFocusedPercent(double x, double y) {
    const auto NODE = focusedNode();
    if (!NODE)
        return;

    syncConfig();
    userChange();

    bool changed = false;
    if (x != 0)
        changed |= m_tree.resizeShare(NODE, Orient::H, x / 100.0);
    if (y != 0)
        changed |= m_tree.resizeShare(NODE, Orient::V, y / 100.0);

    if (changed)
        recalculate();
}

void CSupersizeAlgorithm::recalculate(eRecalculateReason reason) {
    if (!m_parent || !m_parent->space())
        return;

    if (Fullscreen::controller()->hasFullscreen(m_parent->space()->workspace(), true)) {
        m_defaultFullscreenHandler->syncTargetSizeAndPosition();
        return;
    }

    apply();
}

void CSupersizeAlgorithm::apply() {
    const auto& AREA = m_parent->space()->workArea();
    m_tree.layout({AREA.x, AREA.y, AREA.w, AREA.h});
    m_tree.forEachLeaf([](Node* n) {
        if (const auto T = n->payload.target.lock(); T)
            T->setPositionGlobal(CBox{n->box.x, n->box.y, n->box.w, n->box.h});
    });
}

SP<ITarget> CSupersizeAlgorithm::getNextCandidate(SP<ITarget> old) {
    if (const auto NEXT = m_nextCandidate.lock(); NEXT && NEXT != old && nodeFor(NEXT))
        return NEXT;

    if (old) {
        const auto MIDDLE = old->position().middle();
        if (const auto NODE = m_tree.closestLeaf(MIDDLE.x, MIDDLE.y, nodeFor(old)); NODE)
            return NODE->payload.target.lock();
    }

    if (const auto NODE = m_tree.firstLeaf(); NODE)
        return NODE->payload.target.lock();

    return nullptr;
}

void CSupersizeAlgorithm::swapTargets(SP<ITarget> a, SP<ITarget> b) {
    userChange();
    const auto NODE_A = nodeFor(a);
    const auto NODE_B = nodeFor(b);

    if (NODE_A)
        NODE_A->payload = refOf(b);
    if (NODE_B)
        NODE_B->payload = refOf(a);

    recalculate();
}

void CSupersizeAlgorithm::moveTargetInDirection(SP<ITarget> t, Math::eDirection dir, bool silent) {
    if (!nodeFor(t) || !t->window())
        return;
    userChange(); // may free nodes: look the window's node up afterwards
    const auto NODE = nodeFor(t);

    Dir d;
    switch (dir) {
        case Math::DIRECTION_LEFT: d = Dir::Left; break;
        case Math::DIRECTION_RIGHT: d = Dir::Right; break;
        case Math::DIRECTION_UP: d = Dir::Up; break;
        case Math::DIRECTION_DOWN: d = Dir::Down; break;
        default: return;
    }

    const auto ORIGINAL_MIDDLE = t->position().middle();
    const auto RESULT          = m_tree.move(NODE, d);

    if (RESULT == MoveResult::Moved) {
        t->window()->presentation().setAnimationsToMove();
        recalculate();

        if (silent) {
            // focus stays where the window was
            const auto STAY = m_tree.closestLeaf(ORIGINAL_MIDDLE.x, ORIGINAL_MIDDLE.y, NODE);
            if (const auto T = STAY ? STAY->payload.target.lock() : nullptr; T && T->window())
                Desktop::focusState()->fullWindowFocus(T->window(), Desktop::FOCUS_REASON_KEYBIND);
        }
        return;
    }

    // at the edge of the workspace: on to the monitor in that direction, if there is one
    static auto PMONITORFALLBACK = CConfigValue<Config::INTEGER>("binds:window_direction_monitor_fallback");
    if (!*PMONITORFALLBACK || !t->space() || !t->space()->workspace())
        return;

    const auto PMONITOR  = t->space()->workspace()->m_monitor.lock();
    const auto PMONINDIR = State::monitorState()->query().relativeTo(PMONITOR).inDirection(dir).run();
    if (PMONINDIR && PMONINDIR != PMONITOR && PMONINDIR->m_activeWorkspace) {
        t->window()->presentation().setAnimationsToMove();
        t->assignToSpace(PMONINDIR->m_activeWorkspace->space(), focalPointForDir(t, dir));
    }
}

// Layout messages (docs/spec.md, "Layout messages"):
//   split h | split v | split toggle            where the next window opens (i3 "split")
//   layout splith | splitv | toggle             orientation of the focused window's container
//   move left | right | up | down               i3 "move": swap, or break out of / into a container
//   togglesplit                                 = layout toggle (so dwindle bindings keep working)
Config::ErrorResult CSupersizeAlgorithm::layoutMsg(const std::string_view& sv) {
    std::istringstream       stream{std::string{sv}};
    std::vector<std::string> words;
    for (std::string w; stream >> w;)
        words.push_back(w);

    const auto ERR = [](const std::string& msg) { return Config::configError(msg, Config::eConfigErrorLevel::ERROR, Config::eConfigErrorCode::INVALID_ARGUMENT); };

    if (words.empty())
        return ERR("supersize: layoutmsg needs a command");

    if (!focusedNode())
        return {}; // nothing tiled is focused: nothing to do
    userChange(); // may free nodes: look the focused node up afterwards
    const auto NODE = focusedNode();

    const std::string& CMD = words[0];
    const std::string  ARG = words.size() > 1 ? words[1] : "";

    if (CMD == "togglesplit" || (CMD == "layout" && ARG == "toggle"))
        m_tree.toggleOrient(NODE);
    else if (CMD == "layout" && (ARG == "splith" || ARG == "h"))
        m_tree.setOrient(NODE, Orient::H);
    else if (CMD == "layout" && (ARG == "splitv" || ARG == "v"))
        m_tree.setOrient(NODE, Orient::V);
    else if (CMD == "split" && ARG == "h")
        m_tree.split(NODE, Orient::H);
    else if (CMD == "split" && ARG == "v")
        m_tree.split(NODE, Orient::V);
    else if (CMD == "move") {
        // i3 "move left/right/up/down" of the focused window
        const auto DIR    = ARG.empty() ? Math::DIRECTION_DEFAULT : Math::fromChar(ARG[0]);
        const auto TARGET = NODE->payload.target.lock();
        if (DIR == Math::DIRECTION_DEFAULT || !TARGET)
            return ERR(std::format("supersize: move needs left, right, up or down: {}", sv));
        moveTargetInDirection(TARGET, DIR, false);
        return {};
    } else if (CMD == "split" && ARG == "toggle")
        m_tree.split(NODE, NODE->parent->orient == Orient::H ? Orient::V : Orient::H);
    else
        return ERR(std::format("supersize: unknown layoutmsg: {}", sv));

    recalculate();
    return {};
}
