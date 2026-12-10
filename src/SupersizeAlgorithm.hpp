#pragma once

#include <hyprland/src/layout/algorithm/TiledAlgorithm.hpp>
#include <hyprland/src/layout/target/Target.hpp>
#include <hyprland/src/helpers/signal/Signal.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>

#include "tree.hpp"

// What a leaf of the tree holds. Compared by address; always locked before use.
struct STargetRef {
    WP<Layout::ITarget> target;
    Layout::ITarget*    raw = nullptr;

    bool operator==(const STargetRef& other) const {
        return raw == other.raw;
    }
};

// Options, registered in main.cpp; docs/spec.md, "Options".
namespace SupersizeConfig {
    inline SP<Config::Values::CFloatValue>  minPercent;
    inline SP<Config::Values::CIntValue>    minPixels;
    inline SP<Config::Values::CStringValue> defaultOrientation;
}

class CSupersizeAlgorithm : public Layout::ITiledAlgorithm {
  public:
    CSupersizeAlgorithm();
    virtual ~CSupersizeAlgorithm();

    virtual void                       newTarget(SP<Layout::ITarget> target);
    virtual void                       movedTarget(SP<Layout::ITarget> target, std::optional<Vector2D> focalPoint = std::nullopt);
    virtual void                       removeTarget(SP<Layout::ITarget> target);

    virtual void                       resizeTarget(const Vector2D& delta, SP<Layout::ITarget> target, Layout::eRectCorner corner = Layout::CORNER_NONE);
    virtual void                       recalculate(Layout::eRecalculateReason reason = Layout::RECALCULATE_REASON_UNKNOWN);

    virtual SP<Layout::ITarget>        getNextCandidate(SP<Layout::ITarget> old);

    virtual Config::ErrorResult        layoutMsg(const std::string_view& sv);

    virtual void                       swapTargets(SP<Layout::ITarget> a, SP<Layout::ITarget> b);
    virtual void                       moveTargetInDirection(SP<Layout::ITarget> t, Math::eDirection dir, bool silent);

    // For the Lua functions (main.cpp). The algorithm of the focused tiled window, if it is ours.
    static CSupersizeAlgorithm*        focused();
    // i3 "resize grow/shrink width/height N ppt" on the focused window: percent of its container.
    void                               resizeFocusedPercent(double x, double y);

    virtual std::optional<std::string> layoutName() const {
        return "supersize";
    }

  private:
    using Tree = Supersize::Tree<STargetRef>;
    using Node = Supersize::Node<STargetRef>;

    Tree                m_tree;
    WP<Layout::ITarget> m_lastFocused;   // last focused target of this workspace: new windows open next to it
    WP<Layout::ITarget> m_nextCandidate; // who gets focus after the last removal
    CHyprSignalListener m_focusCallback;

    Node*               nodeFor(const SP<Layout::ITarget>& t);
    Node*               focusedNode();
    void                apply();
    void                syncConfig();
};
