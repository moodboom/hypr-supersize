#pragma once
// The supersize layout tree: i3-style nested rows and columns, with supersize resizing.
// No Hyprland types here, so it can be unit-tested on its own (tests/tree_test.cpp).
// Behaviour is specified in docs/spec.md.

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

namespace Supersize {

    enum class Orient { H, V }; // H: children side by side (a row). V: children stacked (a column).
    enum class Dir { Left, Right, Up, Down };
    enum class MoveResult { Moved, AtEdge, NotFound };

    inline Orient orientOf(Dir d) {
        return (d == Dir::Left || d == Dir::Right) ? Orient::H : Orient::V;
    }
    inline bool isForward(Dir d) {
        return d == Dir::Right || d == Dir::Down;
    }

    struct Box {
        double x = 0, y = 0, w = 0, h = 0;
    };

    template <class T>
    struct Node {
        Node*                              parent = nullptr;
        bool                               leaf   = false;
        Orient                             orient = Orient::H; // containers only
        std::vector<std::unique_ptr<Node>> children;           // containers only
        T                                  payload{};          // leaves only
        double                             pct = 1.0;          // share of the parent along the parent's orientation
        Box                                box;                // set by layout()
    };

    template <class T>
    class Tree {
      public:
        using N = Node<T>;

        // A node is never shrunk below the larger of: minPct of its container, minPx pixels.
        double minPct = 0.06;
        double minPx  = 0;

        // the orientation of an empty workspace
        void setDefaultOrient(Orient o) {
            m_default = o;
            if (m_root->children.empty())
                m_root->orient = o;
        }

        // the smallest share a child of this container may be shrunk to (uses the last layout())
        double minShare(const N* p) const {
            const double size = p->orient == Orient::H ? p->box.w : p->box.h;
            double       m    = minPct;
            if (minPx > 0 && size > 0)
                m = std::max(m, minPx / size);
            return p->children.empty() ? m : std::min(m, 1.0 / dbl(p->children.size()));
        }

        explicit Tree(Orient defaultOrient) : m_default(defaultOrient), m_root(std::make_unique<N>()) {
            m_root->orient = defaultOrient;
        }

        N* root() const {
            return m_root.get();
        }

        bool empty() const {
            return m_root->children.empty();
        }

        N* find(const T& payload) const {
            N* found = nullptr;
            forEachLeaf([&](N* n) {
                if (!found && n->payload == payload)
                    found = n;
            });
            return found;
        }

        void forEachLeaf(const std::function<void(N*)>& fn) const {
            walk(m_root.get(), fn);
        }

        N* firstLeaf() const {
            return edgeLeaf(m_root.get(), true);
        }

        // the leaf whose box is nearest to a point (inside = distance 0)
        N* closestLeaf(double x, double y, const N* skip = nullptr) const {
            N*     best     = nullptr;
            double bestDist = 0;
            forEachLeaf([&](N* n) {
                if (n == skip)
                    return;
                const double dx = std::max({n->box.x - x, 0.0, x - (n->box.x + n->box.w)});
                const double dy = std::max({n->box.y - y, 0.0, y - (n->box.y + n->box.h)});
                const double d  = dx * dx + dy * dy;
                if (!best || d < bestDist) {
                    best     = n;
                    bestDist = d;
                }
            });
            return best;
        }

        // Insert a new leaf next to `ref` in ref's container (after it, or before it).
        // ref == nullptr: append to the root container.
        N* insert(const T& payload, N* ref = nullptr, bool after = true) {
            auto node     = std::make_unique<N>();
            node->leaf    = true;
            node->payload = payload;
            N* raw        = node.get();
            if (!ref)
                addChild(m_root.get(), m_root->children.size(), std::move(node));
            else
                addChild(ref->parent, indexOf(ref) + (after ? 1 : 0), std::move(node));
            return raw;
        }

        void remove(N* leaf) {
            N* p = leaf->parent;
            take(leaf);
            cleanup(p);
        }

        // The leaf that should get focus when `leaf` goes away: previous sibling, else next.
        N* neighbourOf(N* leaf) const {
            N*           p = leaf->parent;
            const size_t i = indexOf(leaf);
            if (i > 0)
                return edgeLeaf(p->children[i - 1].get(), false);
            if (i + 1 < p->children.size())
                return edgeLeaf(p->children[i + 1].get(), true);
            // only child of a container: look outside that container
            return p->parent ? neighbourOf(p) : nullptr;
        }

        // i3 "split h" / "split v": the next window opened from this leaf shares the leaf's space
        // in the given orientation.
        void split(N* leaf, Orient o) {
            N* p = leaf->parent;
            if (p->children.size() == 1) {
                p->orient = o;
                return;
            }
            const size_t i  = indexOf(leaf);
            auto         c  = std::make_unique<N>();
            c->orient       = o;
            c->pct          = leaf->pct;
            c->parent       = p;
            auto owned      = std::move(p->children[i]);
            owned->pct      = 1.0;
            owned->parent   = c.get();
            c->children.push_back(std::move(owned));
            p->children[i] = std::move(c);
        }

        // i3 "layout splith" / "layout splitv": change the orientation of the leaf's container
        void setOrient(N* leaf, Orient o) {
            leaf->parent->orient = o;
        }

        void toggleOrient(N* leaf) {
            N* p      = leaf->parent;
            p->orient = p->orient == Orient::H ? Orient::V : Orient::H;
        }

        // Supersize resize of a leaf along an axis, by a pixel delta (> 0 grows). Uses the boxes of
        // the last layout(). Returns true when something changed.
        bool resize(N* leaf, Orient axis, double px) {
            N* n = resizeNode(leaf, axis);
            if (!n)
                return false;
            const double size = axis == Orient::H ? n->parent->box.w : n->parent->box.h;
            if (size <= 0)
                return false;
            return resizePct(n, px / size);
        }

        // The same, by a share of the container (0.03 = 3 %), as i3's "resize grow width 3 ppt".
        bool resizeShare(N* leaf, Orient axis, double share) {
            N* n = resizeNode(leaf, axis);
            return n ? resizePct(n, share) : false;
        }

        // The node a resize of this leaf along an axis applies to: the nearest one, going up,
        // whose container runs along the axis and has more than one child.
        static N* resizeNode(N* leaf, Orient axis) {
            N* n = leaf;
            while (n->parent && (n->parent->orient != axis || n->parent->children.size() < 2))
                n = n->parent;
            return n->parent ? n : nullptr;
        }

        // Supersize resize of a node among its siblings, by a share of the container.
        bool resizePct(N* n, double ppt) {
            constexpr double EPS = 1e-9;
            N*               p   = n->parent;
            if (!p || p->children.size() < 2 || std::abs(ppt) < EPS)
                return false;

            const double    MIN = minShare(p);
            std::vector<N*> others;
            for (auto& c : p->children) {
                if (c.get() != n)
                    others.push_back(c.get());
            }

            if (ppt > 0) {
                // Smallest first: a sibling that cannot give its full share passes the rest on to
                // the larger ones, so the focused node gains as much as the row can give.
                std::stable_sort(others.begin(), others.end(), [](const N* a, const N* b) { return a->pct < b->pct; });
                double remaining = ppt, collected = 0;
                for (size_t i = 0; i < others.size(); ++i) {
                    const double share = remaining / dbl(others.size() - i);
                    const double give  = std::min(share, std::max(0.0, others[i]->pct - MIN));
                    others[i]->pct -= give;
                    collected += give;
                    remaining -= give;
                }
                if (collected < EPS)
                    return false; // already at maximum size
                n->pct += collected;
                return true;
            }

            const double give = std::min(-ppt, std::max(0.0, n->pct - MIN));
            if (give < EPS)
                return false; // already at minimum size
            n->pct -= give;
            for (N* o : others)
                o->pct += give / dbl(others.size());
            return true;
        }

        // i3 "move left/right/up/down"
        MoveResult move(N* leaf, Dir dir) {
            const Orient axis = orientOf(dir);
            const bool   fwd  = isForward(dir);
            N*           p    = leaf->parent;
            const size_t i    = indexOf(leaf);

            if (p->orient == axis) {
                const bool hasNeighbour = fwd ? i + 1 < p->children.size() : i > 0;
                if (hasNeighbour) {
                    const size_t j  = fwd ? i + 1 : i - 1;
                    N*           nb = p->children[j].get();
                    if (nb->leaf) {
                        std::swap(p->children[i], p->children[j]);
                        return MoveResult::Moved;
                    }
                    // into the neighbouring container, at the end nearest to where we came from
                    auto owned = take(leaf);
                    addChild(nb, fwd ? 0 : nb->children.size(), std::move(owned));
                    cleanup(p);
                    return MoveResult::Moved;
                }
            }

            // out of this container: next to it, in the nearest ancestor that runs along the axis
            bool axisSeen = p->orient == axis;
            for (N* c = p; c->parent; c = c->parent) {
                N* a = c->parent;
                if (a->orient != axis)
                    continue;
                axisSeen = true;
                auto owned = take(leaf);
                addChild(a, indexOf(c) + (fwd ? 1 : 0), std::move(owned));
                cleanup(p);
                return MoveResult::Moved;
            }

            if (axisSeen)
                return MoveResult::AtEdge;

            // no container runs along the axis: wrap everything in a new one
            const bool pWasRoot = p == m_root.get();
            auto       owned    = take(leaf);
            auto       inner    = std::make_unique<N>();
            inner->orient = m_root->orient;
            inner->parent = m_root.get();
            inner->pct    = 1.0;
            inner->children = std::move(m_root->children);
            for (auto& c : inner->children)
                c->parent = inner.get();
            N* innerRaw = inner.get();
            m_root->children.clear();
            m_root->orient = axis;
            m_root->children.push_back(std::move(inner));
            addChild(m_root.get(), fwd ? 1 : 0, std::move(owned));
            cleanup(pWasRoot ? innerRaw : p);
            return MoveResult::Moved;
        }

        // Assign boxes. Edges are rounded to whole pixels and shared by neighbours, so there are
        // no holes and the last child ends exactly at the container's edge.
        void layout(const Box& area) {
            m_root->box = area;
            layoutNode(m_root.get());
        }

      private:
        Orient             m_default;
        std::unique_ptr<N> m_root;

        static double dbl(size_t v) {
            return static_cast<double>(v);
        }

        static size_t indexOf(const N* n) {
            const auto& ch = n->parent->children;
            for (size_t i = 0; i < ch.size(); ++i) {
                if (ch[i].get() == n)
                    return i;
            }
            return 0;
        }

        static N* edgeLeaf(N* n, bool first) {
            while (n && !n->leaf) {
                if (n->children.empty())
                    return nullptr;
                n = first ? n->children.front().get() : n->children.back().get();
            }
            return n;
        }

        static void walk(N* n, const std::function<void(N*)>& fn) {
            if (n->leaf) {
                fn(n);
                return;
            }
            for (auto& c : n->children)
                walk(c.get(), fn);
        }

        static void normalize(N* p) {
            double sum = 0;
            for (auto& c : p->children)
                sum += c->pct;
            for (auto& c : p->children)
                c->pct = sum > 0 ? c->pct / sum : 1.0 / dbl(p->children.size());
        }

        // a new child gets an equal share (1/n); the others shrink in proportion
        static void addChild(N* p, size_t index, std::unique_ptr<N> node) {
            const size_t n = p->children.size();
            for (auto& c : p->children)
                c->pct *= dbl(n) / dbl(n + 1);
            node->pct    = 1.0 / dbl(n + 1);
            node->parent = p;
            p->children.insert(p->children.begin() + std::min(index, n), std::move(node));
            normalize(p);
        }

        // detach a node; its siblings take over its share in proportion. No structural cleanup.
        static std::unique_ptr<N> take(N* n) {
            N*           p     = n->parent;
            const size_t i     = indexOf(n);
            auto         owned = std::move(p->children[i]);
            p->children.erase(p->children.begin() + i);
            owned->parent = nullptr;
            normalize(p);
            return owned;
        }

        // After a removal: drop empty containers, replace a container that holds a single node by
        // that node, and merge a container into a parent of the same orientation.
        void cleanup(N* p) {
            while (p) {
                if (p->children.empty()) {
                    if (p == m_root.get()) {
                        p->orient = m_default;
                        return;
                    }
                    N* gp = p->parent;
                    take(p);
                    p = gp;
                    continue;
                }
                if (p->children.size() > 1)
                    return;

                if (p == m_root.get()) {
                    if (p->children[0]->leaf)
                        return;
                    auto owned  = std::move(p->children[0]);
                    p->orient   = owned->orient;
                    p->children = std::move(owned->children);
                    for (auto& c : p->children)
                        c->parent = p;
                    continue;
                }

                N*           gp    = p->parent;
                const size_t i     = indexOf(p);
                const double share = p->pct;
                auto         owned = std::move(p->children[0]);
                if (!owned->leaf && owned->orient == gp->orient) {
                    auto kids = std::move(owned->children);
                    gp->children.erase(gp->children.begin() + i); // destroys p
                    for (size_t k = 0; k < kids.size(); ++k) {
                        kids[k]->pct *= share;
                        kids[k]->parent = gp;
                        gp->children.insert(gp->children.begin() + i + k, std::move(kids[k]));
                    }
                } else {
                    owned->pct      = share;
                    owned->parent   = gp;
                    gp->children[i] = std::move(owned); // destroys p
                }
                p = gp;
            }
        }

        static void layoutNode(N* n) {
            if (n->leaf || n->children.empty())
                return;
            const bool   h     = n->orient == Orient::H;
            const double start = h ? n->box.x : n->box.y;
            const double size  = h ? n->box.w : n->box.h;
            double       cum   = 0;
            double       from  = start;
            for (size_t i = 0; i < n->children.size(); ++i) {
                N* c = n->children[i].get();
                cum += c->pct;
                const double to = i + 1 == n->children.size() ? start + size : std::round(start + size * cum);
                if (h)
                    c->box = Box{from, n->box.y, std::max(0.0, to - from), n->box.h};
                else
                    c->box = Box{n->box.x, from, n->box.w, std::max(0.0, to - from)};
                from = to;
                layoutNode(c);
            }
        }
    };
}
