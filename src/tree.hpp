#pragma once
// The supersize layout tree: i3-style nested rows and columns, with supersize resizing.
// No Hyprland types here, so it can be unit-tested on its own (tests/tree_test.cpp).
// Behaviour is specified in docs/spec.md.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>
#include <functional>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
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
        // A reserved leaf is a slot of a loaded arrangement that no window has claimed yet: it
        // keeps its place and share in the tree but takes no space on screen (docs/spec.md,
        // "Saved arrangements"). `slot` is its description, opaque to the tree.
        bool                               reserved = false;
        std::string                        slot;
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

        // every leaf that holds a window (reserved slots are skipped)
        void forEachLeaf(const std::function<void(N*)>& fn) const {
            walk(m_root.get(), [&](N* n) {
                if (!n->reserved)
                    fn(n);
            });
        }

        // every reserved slot, in tree order
        void forEachSlot(const std::function<void(N*)>& fn) const {
            walk(m_root.get(), [&](N* n) {
                if (n->reserved)
                    fn(n);
            });
        }

        bool hasReserved() const {
            bool any = false;
            forEachSlot([&](N*) { any = true; });
            return any;
        }

        // true when no window is in the tree (reserved slots do not count)
        bool noWindows() const {
            return !live(m_root.get());
        }

        // Give the first reserved slot that `pred` accepts to a window. nullptr: none accepted.
        N* claimIf(const std::function<bool(const std::string& slot)>& pred, const T& payload) {
            N* found = nullptr;
            forEachSlot([&](N* n) {
                if (!found && pred(n->slot))
                    found = n;
            });
            if (!found)
                return nullptr;
            found->reserved = false;
            found->payload  = payload;
            return found;
        }

        // Forget every slot that is still reserved (the arrangement is as restored as it gets).
        void dropReserved() {
            for (;;) {
                N* slot = nullptr;
                forEachSlot([&](N* n) {
                    if (!slot)
                        slot = n;
                });
                if (!slot)
                    return;
                remove(slot);
            }
        }

        // The arrangement as text: "H[0.5*L(a) 0.5*V[0.3*L(b) 0.7*L(c)]]". `leafText` describes a
        // window's leaf; a reserved slot is written with its own description.
        std::string serialize(const std::function<std::string(const N*)>& leafText) const {
            return write(m_root.get(), leafText, true);
        }

        // Replace the whole tree by a serialized arrangement: every leaf becomes a reserved slot.
        // Returns false, and changes nothing, when the text does not parse. The caller re-adds
        // the windows it held (claimIf, then insert for the rest).
        bool load(const std::string& text) {
            size_t pos  = 0;
            auto   root = parse(text, pos, true);
            skipSpace(text, pos);
            if (!root || root->leaf || pos != text.size())
                return false;
            m_root = std::move(root);
            normalizeAll(m_root.get()); // shares of each container add up to 1
            return true;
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
            for (size_t j = i; j-- > 0;) {
                if (live(p->children[j].get()))
                    return edgeLeaf(p->children[j].get(), false);
            }
            for (size_t j = i + 1; j < p->children.size(); ++j) {
                if (live(p->children[j].get()))
                    return edgeLeaf(p->children[j].get(), true);
            }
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

        // holds a window: a leaf that is not reserved, or a container with such a leaf below it
        static bool live(const N* n) {
            if (n->leaf)
                return !n->reserved;
            for (auto& c : n->children) {
                if (live(c.get()))
                    return true;
            }
            return false;
        }

        // the first (or last) window leaf below a node; nullptr when there is none
        static N* edgeLeaf(N* n, bool first) {
            while (n && !n->leaf) {
                N*           next = nullptr;
                const size_t SIZE = n->children.size();
                for (size_t k = 0; k < SIZE && !next; ++k) {
                    N* c = n->children[first ? k : SIZE - 1 - k].get();
                    if (live(c))
                        next = c;
                }
                n = next;
            }
            return n && !n->reserved ? n : nullptr;
        }

        static void normalizeAll(N* n) {
            if (n->leaf)
                return;
            if (!n->children.empty())
                normalize(n);
            for (auto& c : n->children)
                normalizeAll(c.get());
        }

        // ---- text form ----
        static std::string escape(const std::string& in) {
            std::string out;
            for (const unsigned char c : in) {
                if (c <= ' ' || c == '%' || c == '(' || c == ')' || c == '[' || c == ']' || c == '*' || c >= 127) {
                    char buf[4];
                    std::snprintf(buf, sizeof(buf), "%%%02X", c);
                    out += buf;
                } else
                    out += static_cast<char>(c);
            }
            return out;
        }

        static std::string unescape(const std::string& in) {
            std::string out;
            for (size_t i = 0; i < in.size(); ++i) {
                if (in[i] == '%' && i + 2 < in.size() && std::isxdigit(static_cast<unsigned char>(in[i + 1])) && std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
                    out += static_cast<char>(std::strtol(in.substr(i + 1, 2).c_str(), nullptr, 16));
                    i += 2;
                } else
                    out += in[i];
            }
            return out;
        }

        static std::string write(const N* n, const std::function<std::string(const N*)>& leafText, bool isRoot) {
            std::string out;
            if (!isRoot) {
                // shortest text that reads back as the same number: six decimals drifted a pixel in a long row
                out = std::format("{}*", n->pct);
            }
            if (n->leaf)
                return out + "L(" + escape(n->reserved ? n->slot : leafText(n)) + ")";
            out += n->orient == Orient::H ? "H[" : "V[";
            for (size_t i = 0; i < n->children.size(); ++i)
                out += (i ? " " : "") + write(n->children[i].get(), leafText, false);
            return out + "]";
        }

        static void skipSpace(const std::string& t, size_t& pos) {
            while (pos < t.size() && (t[pos] == ' ' || t[pos] == '\n' || t[pos] == '\t'))
                ++pos;
        }

        // one node; nullptr on a syntax error
        static std::unique_ptr<N> parse(const std::string& t, size_t& pos, bool isRoot, int depth = 0) {
            if (depth > 64)
                return nullptr;
            skipSpace(t, pos);
            auto node = std::make_unique<N>();
            if (!isRoot) {
                const size_t star = t.find('*', pos);
                if (star == std::string::npos)
                    return nullptr;
                char*             end = nullptr;
                const std::string num = t.substr(pos, star - pos);
                node->pct             = std::strtod(num.c_str(), &end);
                if (num.empty() || *end != 0 || !(node->pct > 0) || node->pct > 1.0)
                    return nullptr;
                pos = star + 1;
            }
            if (t.compare(pos, 2, "L(") == 0) {
                const size_t close = t.find(')', pos);
                if (close == std::string::npos)
                    return nullptr;
                node->leaf     = true;
                node->reserved = true;
                node->slot     = unescape(t.substr(pos + 2, close - pos - 2));
                pos            = close + 1;
                return node;
            }
            if (t.compare(pos, 2, "H[") != 0 && t.compare(pos, 2, "V[") != 0)
                return nullptr;
            node->orient = t[pos] == 'H' ? Orient::H : Orient::V;
            pos += 2;
            for (;;) {
                skipSpace(t, pos);
                if (pos >= t.size())
                    return nullptr;
                if (t[pos] == ']') {
                    ++pos;
                    break;
                }
                auto child = parse(t, pos, false, depth + 1);
                if (!child)
                    return nullptr;
                child->parent = node.get();
                node->children.push_back(std::move(child));
            }
            if (!isRoot && node->children.empty())
                return nullptr;
            return node;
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
            // Only children that hold a window get space; they share it in proportion to their
            // saved shares, so each claimed slot moves the picture closer to the saved one.
            double total = 0;
            N*     last  = nullptr;
            for (auto& c : n->children) {
                if (live(c.get())) {
                    total += c->pct;
                    last = c.get();
                }
            }
            double cum  = 0;
            double from = start;
            for (size_t i = 0; i < n->children.size(); ++i) {
                N* c = n->children[i].get();
                if (!live(c)) {
                    c->box = h ? Box{from, n->box.y, 0, n->box.h} : Box{n->box.x, from, n->box.w, 0};
                    continue;
                }
                cum += c->pct / total;
                const double to = c == last ? start + size : std::round(start + size * cum);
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
