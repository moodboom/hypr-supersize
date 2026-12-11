// Unit tests for src/tree.hpp. No Hyprland needed: g++ -std=c++23 tests/tree_test.cpp && ./a.out
#include "../src/tree.hpp"

#include <cstdio>
#include <string>

using namespace Supersize;
using T = Tree<int>;
using N = Node<int>;

static int g_failed = 0, g_checks = 0;

#define CHECK(cond)                                                                                                                                                                \
    do {                                                                                                                                                                           \
        ++g_checks;                                                                                                                                                                \
        if (!(cond)) {                                                                                                                                                             \
            ++g_failed;                                                                                                                                                            \
            std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);                                                                                                           \
        }                                                                                                                                                                          \
    } while (0)

static bool near(double a, double b, double eps = 1e-6) {
    return std::abs(a - b) < eps;
}

// "H[1 2 V[3 4]]"
static std::string dump(const N* n) {
    if (n->leaf)
        return std::to_string(n->payload);
    std::string s = n->orient == Orient::H ? "H[" : "V[";
    for (size_t i = 0; i < n->children.size(); ++i)
        s += (i ? " " : "") + dump(n->children[i].get());
    return s + "]";
}

static double pctSum(const N* n) {
    double s = 0;
    for (auto& c : n->children)
        s += c->pct;
    return s;
}

// every container's shares add up to 1, and parent pointers are right
static bool sane(const N* n) {
    if (n->leaf)
        return true;
    if (!n->children.empty() && !near(pctSum(n), 1.0))
        return false;
    for (auto& c : n->children) {
        if (c->parent != n || !sane(c.get()))
            return false;
    }
    return true;
}

#define TREE_IS(t, str)                                                                                                                                                            \
    do {                                                                                                                                                                           \
        CHECK(sane((t).root()));                                                                                                                                                   \
        const std::string got = dump((t).root());                                                                                                                                  \
        ++g_checks;                                                                                                                                                                \
        if (got != (str)) {                                                                                                                                                        \
            ++g_failed;                                                                                                                                                            \
            std::printf("FAIL %s:%d  tree is %s, expected %s\n", __FILE__, __LINE__, got.c_str(), str);                                                                           \
        }                                                                                                                                                                          \
    } while (0)

static T row(int n, Orient o = Orient::H) {
    T  t(o);
    N* last = nullptr;
    for (int i = 1; i <= n; ++i)
        last = t.insert(i, last);
    return t;
}

int main() {
    { // insert: equal shares, after the reference
        T t = row(3);
        TREE_IS(t, "H[1 2 3]");
        CHECK(near(t.find(1)->pct, 1.0 / 3));
        t.insert(9, t.find(1));
        TREE_IS(t, "H[1 9 2 3]");
        CHECK(near(t.find(9)->pct, 0.25));
        t.insert(8, t.find(1), false);
        TREE_IS(t, "H[8 1 9 2 3]");
    }
    { // remove: the others take over the share in proportion
        T t = row(4);
        t.resizePct(t.find(1), 0.25); // 1 = 50 %, others 1/6
        t.remove(t.find(2));
        TREE_IS(t, "H[1 3 4]");
        CHECK(near(t.find(1)->pct, 0.6));
        CHECK(near(t.find(3)->pct, 0.2));
    }
    { // supersize grow: taken equally from all siblings
        T t = row(4);
        CHECK(t.resizePct(t.find(2), 0.03));
        CHECK(near(t.find(2)->pct, 0.28));
        CHECK(near(t.find(1)->pct, 0.24));
        CHECK(near(t.find(4)->pct, 0.24));
    }
    { // supersize grow to the maximum: the others stop at the minimum, everything stays on screen
        T t = row(4);
        for (int i = 0; i < 100; ++i)
            t.resizePct(t.find(2), 0.05);
        CHECK(near(t.find(1)->pct, 0.06));
        CHECK(near(t.find(3)->pct, 0.06));
        CHECK(near(t.find(4)->pct, 0.06));
        CHECK(near(t.find(2)->pct, 0.82));
        CHECK(!t.resizePct(t.find(2), 0.05)); // already at maximum
        CHECK(sane(t.root()));
    }
    { // grow: a sibling near the minimum gives what it can, the rest comes from the others
        T t = row(3);
        t.find(1)->pct = 0.5;
        t.find(2)->pct = 0.08;
        t.find(3)->pct = 0.42;
        CHECK(t.resizePct(t.find(1), 0.10));
        CHECK(near(t.find(2)->pct, 0.06));
        CHECK(near(t.find(3)->pct, 0.34));
        CHECK(near(t.find(1)->pct, 0.60));
        CHECK(sane(t.root()));
    }
    { // shrink: stops at the minimum, the others share what is given up
        T t = row(3);
        CHECK(t.resizePct(t.find(1), -0.10));
        CHECK(near(t.find(1)->pct, 1.0 / 3 - 0.10));
        CHECK(near(t.find(2)->pct, 1.0 / 3 + 0.05));
        for (int i = 0; i < 20; ++i)
            t.resizePct(t.find(1), -0.10);
        CHECK(near(t.find(1)->pct, 0.06));
        CHECK(near(t.find(2)->pct, 0.47));
        CHECK(!t.resizePct(t.find(1), -0.10));
        CHECK(sane(t.root()));
    }
    { // resize in pixels picks the right container, and a single window cannot resize
        T t = row(2);
        t.split(t.find(2), Orient::V);
        t.insert(3, t.find(2));
        TREE_IS(t, "H[1 V[2 3]]");
        t.layout({0, 0, 1000, 500});
        CHECK(near(t.find(3)->box.y, 250) && near(t.find(3)->box.h, 250) && near(t.find(3)->box.x, 500));
        CHECK(t.resize(t.find(3), Orient::H, 100)); // widens the whole column
        CHECK(near(t.find(1)->pct, 0.4));
        CHECK(t.resize(t.find(3), Orient::V, 50)); // grows 3 inside the column
        CHECK(near(t.find(3)->pct, 0.6));
        CHECK(!t.resize(t.find(1), Orient::V, 50)); // nothing above or below 1
        T one = row(1);
        one.layout({0, 0, 1000, 500});
        CHECK(!one.resize(one.find(1), Orient::H, 50));
    }
    { // resize by share (i3 ppt) picks the container the same way as pixels
        T t = row(2);
        t.split(t.find(2), Orient::V);
        t.insert(3, t.find(2));
        CHECK(t.resizeShare(t.find(3), Orient::H, 0.03));
        CHECK(near(t.find(1)->pct, 0.47));
        CHECK(t.resizeShare(t.find(3), Orient::V, -0.03));
        CHECK(near(t.find(3)->pct, 0.47) && near(t.find(2)->pct, 0.53));
        CHECK(!t.resizeShare(t.find(1), Orient::V, 0.03));
    }
    { // layout: whole pixels, no holes, exact end
        T t = row(3);
        t.layout({10, 20, 1000, 500});
        const Box a = t.find(1)->box, b = t.find(2)->box, c = t.find(3)->box;
        CHECK(a.x == 10 && a.w == 333 && b.x == 343 && b.w == 334 && c.x == 677 && c.x + c.w == 1010);
        CHECK(a.y == 20 && a.h == 500);
    }
    { // split on an only child just turns the container; closing collapses the nesting
        T t = row(1);
        t.split(t.find(1), Orient::V);
        t.insert(2, t.find(1));
        TREE_IS(t, "V[1 2]");
        t.split(t.find(2), Orient::H);
        t.insert(3, t.find(2));
        TREE_IS(t, "V[1 H[2 3]]");
        t.remove(t.find(3));
        TREE_IS(t, "V[1 2]");
        t.split(t.find(2), Orient::H);
        t.insert(3, t.find(2));
        t.remove(t.find(1));
        TREE_IS(t, "H[2 3]");
        t.remove(t.find(2));
        t.remove(t.find(3));
        CHECK(t.empty() && t.root()->orient == Orient::H); // back to the default
    }
    { // a container merges into a parent of the same orientation, keeping sizes
        T t = row(2);
        t.split(t.find(2), Orient::V);
        t.insert(3, t.find(2));
        t.split(t.find(3), Orient::H);
        t.insert(4, t.find(3));
        TREE_IS(t, "H[1 V[2 H[3 4]]]");
        t.remove(t.find(2));
        TREE_IS(t, "H[1 3 4]");
        CHECK(near(t.find(1)->pct, 0.5) && near(t.find(3)->pct, 0.25));
    }
    { // move within a row swaps places and keeps each window's size
        T t = row(3);
        t.resizePct(t.find(1), 0.2);
        const double p1 = t.find(1)->pct;
        CHECK(t.move(t.find(1), Dir::Right) == MoveResult::Moved);
        TREE_IS(t, "H[2 1 3]");
        CHECK(near(t.find(1)->pct, p1));
        CHECK(t.move(t.find(2), Dir::Left) == MoveResult::AtEdge);
        CHECK(t.move(t.find(3), Dir::Right) == MoveResult::AtEdge);
    }
    { // move across the axis wraps the workspace
        T t = row(3);
        CHECK(t.move(t.find(2), Dir::Up) == MoveResult::Moved);
        TREE_IS(t, "V[2 H[1 3]]");
        CHECK(t.move(t.find(2), Dir::Down) == MoveResult::Moved); // into the row, at its near end
        TREE_IS(t, "H[2 1 3]");
        CHECK(t.move(t.find(3), Dir::Down) == MoveResult::Moved);
        TREE_IS(t, "V[H[2 1] 3]");
    }
    { // move out of a column into the row, and into a column from the row
        T t = row(2);
        t.split(t.find(2), Orient::V);
        t.insert(3, t.find(2));
        TREE_IS(t, "H[1 V[2 3]]");
        CHECK(t.move(t.find(3), Dir::Left) == MoveResult::Moved);
        TREE_IS(t, "H[1 3 2]");
        t.split(t.find(2), Orient::V);
        t.insert(4, t.find(2));
        TREE_IS(t, "H[1 3 V[2 4]]");
        CHECK(t.move(t.find(3), Dir::Right) == MoveResult::Moved);
        TREE_IS(t, "H[1 V[3 2 4]]");
        CHECK(t.move(t.find(4), Dir::Right) == MoveResult::Moved);
        TREE_IS(t, "H[1 V[3 2] 4]");
        CHECK(t.move(t.find(3), Dir::Up) == MoveResult::AtEdge);
    }
    { // move of a two-window column's member leaves a plain row
        T t = row(1, Orient::V);
        t.insert(2, t.find(1));
        CHECK(t.move(t.find(2), Dir::Right) == MoveResult::Moved);
        TREE_IS(t, "H[1 2]");
        CHECK(t.move(t.find(1), Dir::Down) == MoveResult::Moved);
        TREE_IS(t, "V[2 1]");
    }
    { // who gets focus when a window closes, and closest leaf
        T t = row(3);
        t.split(t.find(3), Orient::V);
        t.insert(4, t.find(3));
        TREE_IS(t, "H[1 2 V[3 4]]");
        CHECK(t.neighbourOf(t.find(2))->payload == 1);
        CHECK(t.neighbourOf(t.find(1))->payload == 2);
        CHECK(t.neighbourOf(t.find(4))->payload == 3);
        CHECK(t.neighbourOf(t.find(3))->payload == 4);
        t.layout({0, 0, 900, 600});
        CHECK(t.closestLeaf(700, 500)->payload == 4);
        CHECK(t.closestLeaf(-50, 10)->payload == 1);
        CHECK(t.closestLeaf(700, 350, t.find(4))->payload == 3);
        T one = row(1);
        CHECK(one.neighbourOf(one.find(1)) == nullptr);
    }
    { // pixel floor: the larger of the share and the pixels wins, and it never exceeds an equal share
        T t = row(3);
        t.minPx = 150;
        t.layout({0, 0, 1000, 500});
        for (int i = 0; i < 50; ++i)
            t.resize(t.find(1), Orient::H, 100);
        CHECK(near(t.find(2)->pct, 0.15) && near(t.find(3)->pct, 0.15) && near(t.find(1)->pct, 0.70));
        for (int i = 0; i < 50; ++i)
            t.resize(t.find(1), Orient::H, -100);
        CHECK(near(t.find(1)->pct, 0.15));
        t.minPx = 30; // below 6 % of 1000: the share rules
        for (int i = 0; i < 50; ++i)
            t.resize(t.find(1), Orient::H, -100);
        CHECK(near(t.find(1)->pct, 0.06));
        T small = row(3);
        small.minPx = 500;
        small.layout({0, 0, 900, 500});
        CHECK(near(small.minShare(small.root()), 1.0 / 3));
        CHECK(!small.resize(small.find(1), Orient::H, 100));
    }
    { // default orientation of an empty workspace can be changed; a used one keeps its own
        T t(Orient::V);
        t.setDefaultOrient(Orient::H);
        t.insert(1);
        t.insert(2, t.find(1));
        TREE_IS(t, "H[1 2]");
        t.setDefaultOrient(Orient::V);
        TREE_IS(t, "H[1 2]");
        t.remove(t.find(1));
        t.remove(t.find(2));
        t.insert(3);
        t.insert(4, t.find(3));
        TREE_IS(t, "V[3 4]");
    }
    { // layout toggle
        T t = row(2);
        t.toggleOrient(t.find(1));
        TREE_IS(t, "V[1 2]");
        t.setOrient(t.find(1), Orient::H);
        TREE_IS(t, "H[1 2]");
    }

    { // saved arrangements: serialize, load as reserved slots, claim
        const auto text = [](const N* n) { return std::to_string(n->payload); };
        T          t    = row(2);
        t.split(t.find(2), Orient::V);
        t.insert(3, t.find(2));
        TREE_IS(t, "H[1 V[2 3]]");
        t.resizeShare(t.find(1), Orient::H, 0.2); // 1: 70 %, the column: 30 %
        const std::string saved = t.serialize(text);
        CHECK(saved == "H[0.700000*L(1) 0.300000*V[0.500000*L(2) 0.500000*L(3)]]");

        T u(Orient::V);
        CHECK(u.load(saved));
        CHECK(u.noWindows());
        CHECK(u.hasReserved());
        CHECK(u.firstLeaf() == nullptr);
        u.layout({0, 0, 1000, 1000});

        const auto claim = [&](int w) { return u.claimIf([&](const std::string& slot) { return slot == std::to_string(w); }, w); };
        CHECK(claim(9) == nullptr);
        N* n3 = claim(3); // alone: the whole area, although its slot is the bottom right
        CHECK(n3 && n3 == u.find(3));
        u.layout({0, 0, 1000, 1000});
        CHECK(near(n3->box.x, 0) && near(n3->box.w, 1000) && near(n3->box.h, 1000));
        CHECK(u.neighbourOf(n3) == nullptr);
        CHECK(u.firstLeaf() == n3);

        N* n1 = claim(1);
        u.layout({0, 0, 1000, 1000});
        CHECK(near(n1->box.x, 0) && near(n1->box.w, 700));
        CHECK(near(n3->box.x, 700) && near(n3->box.w, 300) && near(n3->box.h, 1000));
        CHECK(u.neighbourOf(n3) == n1);
        CHECK(claim(1) == nullptr); // a slot is claimed once

        N* n2 = claim(2);
        u.layout({0, 0, 1000, 1000});
        CHECK(near(n2->box.y, 0) && near(n2->box.h, 500) && near(n3->box.y, 500) && near(n3->box.h, 500));
        CHECK(!u.hasReserved());
        TREE_IS(u, "H[1 V[2 3]]");
        CHECK(u.serialize(text) == saved);
    }
    { // slots nobody claims are dropped; a window that matches no slot is placed as usual
        T u(Orient::H);
        CHECK(u.load("H[0.5*L(a) 0.5*V[0.5*L(b) 0.5*L(c)]]"));
        u.insert(7);
        N* b = u.claimIf([](const std::string& slot) { return slot == "b"; }, 8);
        CHECK(b != nullptr);
        u.layout({0, 0, 900, 600});
        CHECK(sane(u.root()));
        u.dropReserved();
        CHECK(!u.hasReserved());
        TREE_IS(u, "H[8 7]");
        u.dropReserved(); // nothing left: no change
        TREE_IS(u, "H[8 7]");
        u.remove(u.find(8));
        u.remove(u.find(7));
        CHECK(u.empty());
    }
    { // removing the last window of a loaded tree keeps the open slots
        T u(Orient::H);
        CHECK(u.load("H[0.5*L(a) 0.5*L(b)]"));
        N* a = u.claimIf([](const std::string& slot) { return slot == "a"; }, 1);
        CHECK(u.neighbourOf(a) == nullptr);
        u.remove(a);
        CHECK(u.noWindows() && u.hasReserved() && sane(u.root()));
    }
    { // text form: odd characters survive, bad text is refused and changes nothing
        T t = row(1);
        const std::string odd = "a b(c)*[d]%e";
        const std::string s1  = t.serialize([&](const N*) { return odd; });
        T                 u(Orient::H);
        CHECK(u.load(s1));
        std::string got;
        u.forEachSlot([&](N* n) { got = n->slot; });
        CHECK(got == odd);

        T keep = row(2);
        for (const char* bad : {"", "L(a)", "H[0.5*L(a)", "H[0.5*L(a) x]", "H[1.5*L(a)]", "H[0*L(a)]", "H[0.5*V[]]", "H[0.5*L(a)] tail", "X[0.5*L(a)]"}) {
            CHECK(!keep.load(bad));
            TREE_IS(keep, "H[1 2]");
        }
        CHECK(keep.load("  H[ 1*L(a)\n 1*L(b) ] ")); // shares are normalized
        CHECK(near(pctSum(keep.root()), 1.0));
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
