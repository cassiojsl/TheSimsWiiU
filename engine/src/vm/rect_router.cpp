#include "vm/rect_router.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <cstdlib>

static const bool kTrace = std::getenv("TS_RECT_TRACE") != nullptr;   // debug: every growth and pop

namespace ts::vm {

// ---- intervals ------------------------------------------------------------------------------

// Takes (a, b) out of the list: a part left of a or right of b survives; a point interval
// (a side of the start's point) goes when strictly inside, stays when only touched.
void RectRouter::FreeList::subtract(int a, int b)
{
    if (b <= a)
        return;
    for (size_t i = 0; i < v.size();) {
        const Interval it = v[i];
        if (b <= it.a || a >= it.b) {
            i++;
            continue;
        }
        v.erase(v.begin() + long(i));
        if (a > it.a)
            v.insert(v.begin() + long(i++), Interval{ it.a, a });
        if (b < it.b)
            v.insert(v.begin() + long(i++), Interval{ b, it.b });
    }
}

// ---- the set-up -----------------------------------------------------------------------------

// The bucket grid over an area: tiles, one more on each side.
static void grid_of(const RRect &b, int &bx0, int &by0, int &bw, int &bh)
{
    bx0 = (b.x0 >> 4) - 1;
    by0 = (b.y0 >> 4) - 1;
    bw = ((b.x1 + 15) >> 4) + 2 - bx0;
    bh = ((b.y1 + 15) >> 4) + 2 - by0;
}

// The tiles of the grid a rectangle touches (a zero-width or zero-height one, a line: the tile it
// lies in, so a touching test can find it; it never overlaps anything strictly).
static void tiles_of(const RRect &r, int bx0, int by0, int bw, int bh, int &tx0, int &ty0, int &tx1, int &ty1)
{
    tx0 = std::clamp((r.x0 >> 4) - bx0, 0, bw - 1), tx1 = std::clamp((std::max(r.x1 - 1, r.x0) >> 4) - bx0, 0, bw - 1);
    ty0 = std::clamp((r.y0 >> 4) - by0, 0, bh - 1), ty1 = std::clamp((std::max(r.y1 - 1, r.y0) >> 4) - by0, 0, bh - 1);
}

void RectLayer::build(const RRect &area, const std::vector<std::pair<RRect, char>> &list)
{
    bounds = area;
    grid_of(area, bx0, by0, bw, bh);
    rects.clear();
    kinds.clear();
    buckets.assign(size_t(bw) * size_t(bh), {});
    for (const auto &[r, kind] : list) {
        if (r.x1 <= r.x0 || r.y1 <= r.y0)
            continue;
        int tx0, ty0, tx1, ty1;
        tiles_of(r, bx0, by0, bw, bh, tx0, ty0, tx1, ty1);
        for (int ty = ty0; ty <= ty1; ty++)
            for (int tx = tx0; tx <= tx1; tx++)
                buckets[size_t(tx + ty * bw)].push_back(int(rects.size()));
        rects.push_back(r);
        kinds.push_back(kind);
    }
}

void RectRouter::begin(const RRect &bounds, const RectLayer *fixed)
{
    bounds_ = bounds;
    rects_.clear();
    kinds_.clear();
    obstacles_ = 0;
    nodes_.clear();
    grid_of(bounds, bx0_, by0_, bw_, bh_);
    // (A layer is only for the bounds it was built over: the same grid.)
    fixed_ = fixed && fixed->bx0 == bx0_ && fixed->by0 == by0_ && fixed->bw == bw_ && fixed->bh == bh_ ? fixed : nullptr;
    if (buckets_.size() != size_t(bw_) * size_t(bh_)) {
        buckets_.assign(size_t(bw_) * size_t(bh_), {});
        touched_.clear();
    }
    for (int b : touched_)
        buckets_[size_t(b)].clear();
    touched_.clear();
    seen_.clear();
    stamp_ = 0;
    if (fixed_) {
        seen_fixed_.assign(fixed_->rects.size(), 0u);
        if (excluded_.size() < fixed_->rects.size())
            excluded_.resize(fixed_->rects.size(), 0u);
    }
    if (++plan_ == 0) {
        std::fill(excluded_.begin(), excluded_.end(), 0u);
        plan_ = 1;
    }
    expanded_ = 0;
    last_path_.clear();
}

bool RectRouter::clear_point(RRect &r, int x, int y, int margin)
{
    if (!r.inside(x, y))
        return true;
    const int d[4] = { x - r.x0, r.x1 - x, y - r.y0, r.y1 - y };
    int side = 0;
    for (int k = 1; k < 4; k++)
        if (d[k] < d[side])
            side = k;
    if (d[side] > margin)
        return false;
    switch (side) {
    case 0: r.x0 = x; break;
    case 1: r.x1 = x; break;
    case 2: r.y0 = y; break;
    default: r.y1 = y; break;
    }
    return true;
}

void RectRouter::clear_fixed_at(int sx, int sy, int gx, int gy, int margin)
{
    if (!fixed_)
        return;
    for (const auto &[x, y] : { std::pair<int, int>{ sx, sy }, std::pair<int, int>{ gx, gy } }) {
        const int tx = std::clamp((x >> 4) - bx0_, 0, bw_ - 1), ty = std::clamp((y >> 4) - by0_, 0, bh_ - 1);
        for (int i : fixed_->buckets[size_t(tx + ty * bw_)]) {
            const RRect &f = fixed_->rects[size_t(i)];
            if (excluded_[size_t(i)] == plan_ || !(f.inside(sx, sy) || f.inside(gx, gy)))
                continue;
            excluded_[size_t(i)] = plan_;
            RRect cut = f;   // (the part that stays, as one of this plan's own)
            if (clear_point(cut, sx, sy, margin) && clear_point(cut, gx, gy, margin))
                add_obstacle(cut, fixed_->kinds[size_t(i)]);
        }
    }
}

void RectRouter::add_obstacle(const RRect &r, char kind)
{
    if (r.x1 <= r.x0 || r.y1 <= r.y0)
        return;
    rects_.push_back(r);
    kinds_.push_back(kind);
    obstacles_++;
    index_add(r, int(rects_.size() - 1) | kObstacle);
}

void RectRouter::index_add(const RRect &r, int id)
{
    int tx0, ty0, tx1, ty1;
    tiles_of(r, bx0_, by0_, bw_, bh_, tx0, ty0, tx1, ty1);
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++) {
            auto &bucket = buckets_[size_t(tx + ty * bw_)];
            if (bucket.empty())
                touched_.push_back(tx + ty * bw_);
            bucket.push_back(id);
        }
}

// Every rectangle in the buckets the query touches (the caller filters by its own test), once each.
void RectRouter::gather(const RRect &q, std::vector<int> &ids)
{
    ids.clear();
    if (++stamp_ == 0) {
        std::fill(seen_.begin(), seen_.end(), 0u);
        std::fill(seen_fixed_.begin(), seen_fixed_.end(), 0u);
        stamp_ = 1;
    }
    const size_t need = rects_.size() + nodes_.size();
    if (seen_.size() < need)
        seen_.resize(need + 64, 0u);
    const int tx0 = std::clamp((q.x0 >> 4) - bx0_, 0, bw_ - 1), tx1 = std::clamp((q.x1 >> 4) - bx0_, 0, bw_ - 1);
    const int ty0 = std::clamp((q.y0 >> 4) - by0_, 0, bh_ - 1), ty1 = std::clamp((q.y1 >> 4) - by0_, 0, bh_ - 1);
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++) {
            for (int id : buckets_[size_t(tx + ty * bw_)]) {
                const size_t key = id & kObstacle ? size_t(id & ~kObstacle) : rects_.size() + size_t(id);
                if (seen_[key] == stamp_)
                    continue;
                seen_[key] = stamp_;
                ids.push_back(id);
            }
            if (fixed_)
                for (int i : fixed_->buckets[size_t(tx + ty * bw_)]) {
                    if (seen_fixed_[size_t(i)] == stamp_ || excluded_[size_t(i)] == plan_)
                        continue;
                    seen_fixed_[size_t(i)] = stamp_;
                    ids.push_back(i | kObstacle | kFixed);
                }
        }
}

int RectRouter::new_node(const RRect &r)
{
    nodes_.emplace_back();
    nodes_.back().r = r;
    const int id = int(nodes_.size() - 1);
    index_add(r, id);
    return id;
}

void RectRouter::link(int a, int b)
{
    if (a == b)
        return;
    Node &na = nodes_[size_t(a)];
    if (std::find(na.adj.begin(), na.adj.end(), b) == na.adj.end())
        na.adj.push_back(b);
    Node &nb = nodes_[size_t(b)];
    if (std::find(nb.adj.begin(), nb.adj.end(), a) == nb.adj.end())
        nb.adj.push_back(a);
}

float RectRouter::dist(int ax, int ay, int bx, int by)
{
    return std::sqrt(float((ax - bx) * (ax - bx) + (ay - by) * (ay - by)));
}

// ---- growing the cover -----------------------------------------------------------------------

// The start is a point: each side one point interval (a growth from it is a line, whose long sides
// then grow proper rectangles).
void RectRouter::first_free(int node)
{
    Node &n = nodes_[size_t(node)];
    n.free[0].v = { { n.r.x0, n.r.x1 } };
    n.free[2].v = { { n.r.x0, n.r.x1 } };
    n.free[1].v = { { n.r.y0, n.r.y1 } };
    n.free[3].v = { { n.r.y0, n.r.y1 } };
}

void RectRouter::extend_from(int node, int dir)
{
    std::vector<Interval> lines = nodes_[size_t(node)].free[dir].v;   // (a copy: extend() changes lists)
    nodes_[size_t(node)].free[dir].v.clear();
    for (const Interval &line : lines)
        extend(node, dir, line);
}

// One free interval of a side grown across until the nearest face: a new rectangle from the side
// to that face, as wide as the interval. Whatever it meets on its far side, and whatever touches
// its two other sides, is linked when it is a free rectangle and taken off the free lists either
// way. Returns the new node, or -1 (nothing across: outside the fence).
int RectRouter::extend(int node, int dir, Interval line)
{
    const RRect src = nodes_[size_t(node)].r;
    const bool along_x = dir == 0 || dir == 2;   // the side runs along x (top, bottom)
    const int p = dir == 0 ? src.y0 : dir == 2 ? src.y1 : dir == 1 ? src.x1 : src.x0;
    const int a = line.a, b = line.b;
    // The strip beyond the side, over the interval: query the buckets, then filter by the exact test
    // (the interval overlapped strictly, or containing the point of a point interval).
    RRect q;
    if (along_x)
        q = dir == 0 ? RRect{ a, bounds_.y0, b, p } : RRect{ a, p, b, bounds_.y1 };
    else
        q = dir == 3 ? RRect{ bounds_.x0, a, p, b } : RRect{ p, a, bounds_.x1, b };
    gather(q, scratch_);
    auto spans = [&](int id, const RRect &c) {   // the candidate covers (part of) the interval: a face to stop at
        if (!(id & kObstacle) && id == node)
            return false;   // (not the source itself)
        if (c.x1 <= c.x0 || c.y1 <= c.y0)
            return false;   // (a line, the start's ray: nothing to stop at)
        const int c0 = along_x ? c.x0 : c.y0, c1 = along_x ? c.x1 : c.y1;
        return a < b ? (c0 < b && c1 > a) : (c0 < a && c1 > a);
    };
    int best = dir == 0 || dir == 3 ? std::numeric_limits<int>::min() : std::numeric_limits<int>::max();
    for (int id : scratch_) {
        const RRect &c = rect_of(id);
        if (!spans(id, c))
            continue;
        switch (dir) {
        case 0: if (c.y1 <= p && c.y1 > best) best = c.y1; break;
        case 2: if (c.y0 >= p && c.y0 < best) best = c.y0; break;
        case 1: if (c.x0 >= p && c.x0 < best) best = c.x0; break;
        default: if (c.x1 <= p && c.x1 > best) best = c.x1; break;
        }
    }
    if (kTrace)
        std::printf("    grow node %d side %d [%d, %d] at %d: %lu candidates, face %d\n", node, dir, a, b, p, (unsigned long)scratch_.size(), best);
    if (best == std::numeric_limits<int>::min() || best == std::numeric_limits<int>::max())
        return -1;
    if (best == p) {
        // Something lies against the side here already: the parts of the interval it doesn't cover
        // grow on their own (each then meets a farther face).
        FreeList rest;
        rest.v = { { a, b } };
        for (int id : scratch_) {
            const RRect &c = rect_of(id);
            if (!spans(id, c))
                continue;
            const int face = dir == 0 ? c.y1 : dir == 2 ? c.y0 : dir == 1 ? c.x0 : c.x1;
            if (face == p)
                rest.subtract(along_x ? c.x0 : c.y0, along_x ? c.x1 : c.y1);
        }
        int last = -1;
        for (const Interval &part : rest.v)
            if (part.a < part.b)
                last = extend(node, dir, part);
        return last;
    }
    RRect nr;
    switch (dir) {
    case 0: nr = { a, best, b, p }; break;
    case 2: nr = { a, p, b, best }; break;
    case 1: nr = { p, a, best, b }; break;
    default: nr = { best, a, p, b }; break;
    }
    // (The far-side faces, before the new node joins the index: the same gather serves.)
    std::vector<int> faces;
    for (int id : scratch_) {
        const RRect &c = rect_of(id);
        if (!spans(id, c))
            continue;
        const int face = dir == 0 ? c.y1 : dir == 2 ? c.y0 : dir == 1 ? c.x0 : c.x1;
        if (face == best)
            faces.push_back(id);
    }
    const int n = new_node(nr);
    link(node, n);
    Node &nn = nodes_[size_t(n)];
    const int from_side = (dir + 2) & 3;
    nn.free[from_side].v.clear();   // the side it came from: against its source
    nn.free[dir].v = { { a, b } };  // the far side: free but for the faces met
    for (int id : faces) {
        const RRect &c = rect_of(id);
        const int c0 = along_x ? c.x0 : c.y0, c1 = along_x ? c.x1 : c.y1;
        nodes_[size_t(n)].free[dir].subtract(c0, c1);
        if (!(id & kObstacle)) {
            link(n, id);
            nodes_[size_t(id)].free[from_side].subtract(a, b);
        }
    }
    construct_free(n, dir);
    return n;
}

// The two sides of a new rectangle beside its growth direction: free along their whole length,
// less whatever lies exactly against them (an obstacle, or a free rectangle, which is linked and
// loses our span from its facing side).
void RectRouter::construct_free(int node, int dir)
{
    const RRect r = nodes_[size_t(node)].r;
    const bool along_x = dir == 0 || dir == 2;
    const int sides[2] = { along_x ? 1 : 0, along_x ? 3 : 2 };
    for (int side : sides) {
        const int lo = side == 1 || side == 3 ? r.y0 : r.x0, hi = side == 1 || side == 3 ? r.y1 : r.x1;
        nodes_[size_t(node)].free[side].v = lo < hi ? std::vector<Interval>{ { lo, hi } } : std::vector<Interval>{};
        if (lo >= hi)
            continue;
        RRect q;
        switch (side) {
        case 0: q = { r.x0, r.y0, r.x1, r.y0 }; break;
        case 2: q = { r.x0, r.y1, r.x1, r.y1 }; break;
        case 1: q = { r.x1, r.y0, r.x1, r.y1 }; break;
        default: q = { r.x0, r.y0, r.x0, r.y1 }; break;
        }
        gather(q, scratch_);
        for (int id : scratch_) {
            if (!(id & kObstacle) && id == node)
                continue;
            const RRect &c = rect_of(id);
            if (c.x1 <= c.x0 || c.y1 <= c.y0)
                continue;   // (a line)
            bool touching;
            int c0, c1;
            switch (side) {
            case 0: touching = c.y1 == r.y0; c0 = c.x0; c1 = c.x1; break;
            case 2: touching = c.y0 == r.y1; c0 = c.x0; c1 = c.x1; break;
            case 1: touching = c.x0 == r.x1; c0 = c.y0; c1 = c.y1; break;
            default: touching = c.x1 == r.x0; c0 = c.y0; c1 = c.y1; break;
            }
            if (!touching || c0 >= hi || c1 <= lo)
                continue;
            nodes_[size_t(node)].free[side].subtract(c0, c1);
            if (!(id & kObstacle)) {
                link(node, id);
                nodes_[size_t(id)].free[(side + 2) & 3].subtract(lo, hi);
            }
        }
    }
}

// ---- the search -------------------------------------------------------------------------------

void RectRouter::closest(const RRect &r, int x, int y, int &cx, int &cy) const
{
    cx = std::clamp(x, r.x0, r.x1);
    cy = std::clamp(y, r.y0, r.y1);
}

// Where the two share an edge: the point of that edge nearest (sx, sy). A shared x edge, else a
// shared y edge (FreeSO: the y match overrides).
void RectRouter::portal(int a, int b, int &px0, int &py0, int &px1, int &py1) const
{
    const RRect &ra = nodes_[size_t(a)].r, &rb = nodes_[size_t(b)].r;
    px0 = px1 = py0 = py1 = 0;
    bool found = false;
    if (rb.x0 == ra.x1 || rb.x1 == ra.x0) {
        const int x = rb.x0 == ra.x1 ? ra.x1 : ra.x0;
        px0 = px1 = x;
        py0 = std::max(ra.y0, rb.y0);
        py1 = std::min(ra.y1, rb.y1);
        found = py0 <= py1;
    }
    if (rb.y0 == ra.y1 || rb.y1 == ra.y0) {
        const int y = rb.y0 == ra.y1 ? ra.y1 : ra.y0;
        const int x0 = std::max(ra.x0, rb.x0), x1 = std::min(ra.x1, rb.x1);
        if (!found || x0 <= x1) {
            py0 = py1 = y;
            px0 = x0;
            px1 = x1;
            found = true;
        }
    }
    if (!found) {   // (a line node touching at a corner: the corner)
        px0 = px1 = std::clamp(rb.x0, ra.x0, ra.x1);
        py0 = py1 = std::clamp(rb.y0, ra.y0, ra.y1);
    }
}

void RectRouter::entry_point(int from, int to, int sx, int sy, int &ex, int &ey) const
{
    int px0, py0, px1, py1;
    portal(from, to, px0, py0, px1, py1);
    ex = std::clamp(sx, std::min(px0, px1), std::max(px0, px1));
    ey = std::clamp(sy, std::min(py0, py1), std::max(py0, py1));
}

RectRouter::Result RectRouter::route(int sx, int sy, int gx, int gy, int facing, int budget,
                                     std::vector<std::pair<int16_t, int16_t>> &out)
{
    out.clear();
    nodes_.clear();
    last_path_.clear();
    last_sx_ = sx, last_sy_ = sy, last_gx_ = gx, last_gy_ = gy;
    // (The index holds the previous plan's nodes, if route ran since begin: drop them.)
    for (int b : touched_) {
        auto &bucket = buckets_[size_t(b)];
        bucket.erase(std::remove_if(bucket.begin(), bucket.end(), [](int id) { return !(id & kObstacle); }), bucket.end());
    }
    expanded_ = 0;
    if (sx == gx && sy == gy) {
        out.emplace_back(int16_t(gx), int16_t(gy));
        return Result::Found;
    }
    // The start: a point, grown first along the way the Sim faces (FreeSO's ray), the ray becoming
    // the start node, so the first move keeps its direction when it can.
    const int point = new_node({ sx, sy, sx, sy });
    first_free(point);
    nodes_[size_t(point)].start = true;
    const int ray_dir = ((facing + 1) & 7) >> 1;   // 7,0 top; 1,2 right; 3,4 bottom; 5,6 left
    extend_from(point, ray_dir);
    int start = point;
    if (!nodes_[size_t(point)].adj.empty()) {
        start = nodes_[size_t(point)].adj.front();
        nodes_[size_t(start)].adj.clear();   // (not back to the point)
    }
    Node &s = nodes_[size_t(start)];
    s.start = true;
    s.sx = sx;
    s.sy = sy;
    s.g = 0;
    s.state = 1;
    std::vector<int> open{ start };
    int reached = -1;
    while (!open.empty()) {
        size_t at = 0;
        for (size_t i = 1; i < open.size(); i++)
            if (nodes_[size_t(open[i])].f < nodes_[size_t(open[at])].f)
                at = i;
        const int cur = open[at];
        open.erase(open.begin() + long(at));
        if (kTrace) {
            const Node &c = nodes_[size_t(cur)];
            std::printf("  pop node %d [%d,%d-%d,%d] entry (%d,%d) g %.1f f %.1f adj %lu free %lu/%lu/%lu/%lu\n", cur, c.r.x0, c.r.y0, c.r.x1, c.r.y1,
                        c.sx, c.sy, c.g, c.f, (unsigned long)c.adj.size(), (unsigned long)c.free[0].v.size(), (unsigned long)c.free[1].v.size(),
                        (unsigned long)c.free[2].v.size(), (unsigned long)c.free[3].v.size());
        }
        if (nodes_[size_t(cur)].r.contains(gx, gy)) {
            reached = cur;
            break;
        }
        if (++expanded_ > budget)
            return Result::Budget;
        nodes_[size_t(cur)].state = 2;
        for (int d = 0; d < 4; d++)
            extend_from(cur, d);
        const std::vector<int> adj = nodes_[size_t(cur)].adj;   // (a copy: links change under extension)
        for (int nb : adj) {
            if (nodes_[size_t(nb)].state == 2)
                continue;
            const Node &c = nodes_[size_t(cur)];
            int ex, ey;
            entry_point(cur, nb, c.sx, c.sy, ex, ey);
            const float g = c.g + dist(c.sx, c.sy, ex, ey);
            Node &n = nodes_[size_t(nb)];
            if (n.state == 1 && g >= n.g)
                continue;
            int cx, cy;
            closest(n.r, gx, gy, cx, cy);
            n.parent = cur;
            n.sx = ex;
            n.sy = ey;
            n.g = g;
            n.f = g + dist(ex, ey, cx, cy) + dist(cx, cy, gx, gy);
            if (n.state != 1) {
                n.state = 1;
                open.push_back(nb);
            }
        }
    }
    if (reached < 0)
        return Result::NoPath;
    std::vector<int> path;
    for (int n = reached; n >= 0 && n != start; n = nodes_[size_t(n)].parent)
        path.push_back(n);
    path.push_back(start);
    std::reverse(path.begin(), path.end());
    int steps_left = std::max(50, budget - expanded_);
    smooth(path, gx, gy, steps_left);
    last_path_ = path;
    int lx = sx, ly = sy;
    for (size_t i = 1; i < path.size(); i++) {
        const Node &n = nodes_[size_t(path[i])];
        if (n.sx == lx && n.sy == ly)
            continue;
        out.emplace_back(int16_t(n.sx), int16_t(n.sy));
        lx = n.sx, ly = n.sy;
    }
    if (out.empty() || out.back().first != gx || out.back().second != gy)
        out.emplace_back(int16_t(gx), int16_t(gy));
    return Result::Found;
}

// The exe's smoothing: each interior waypoint slid along the gap it sits in by ±s,
// s = 100/(k+1)^2 down to 1, whenever that shortens the two legs through it; a pass that bettered
// anything runs again at the same s, else k goes up; done when s = 1 betters nothing.
void RectRouter::smooth(std::vector<int> &path, int gx, int gy, int &steps_left)
{
    if (path.size() < 2)
        return;
    int k = 0;
    while (steps_left-- > 0) {
        const int s = std::max(1, 100 / ((k + 1) * (k + 1)));
        bool bettered = false;
        for (size_t i = 1; i < path.size(); i++) {
            Node &n = nodes_[size_t(path[i])];
            const Node &prev = nodes_[size_t(path[i - 1])];
            const int nx = i + 1 < path.size() ? nodes_[size_t(path[i + 1])].sx : gx;
            const int ny = i + 1 < path.size() ? nodes_[size_t(path[i + 1])].sy : gy;
            int px0, py0, px1, py1;
            portal(path[i - 1], path[i], px0, py0, px1, py1);
            const bool vertical = px0 == px1;
            const int lo = vertical ? std::min(py0, py1) : std::min(px0, px1), hi = vertical ? std::max(py0, py1) : std::max(px0, px1);
            if (hi - lo <= 2)
                continue;   // (a gap too narrow to slide in)
            float now = dist(prev.sx, prev.sy, n.sx, n.sy) + dist(n.sx, n.sy, nx, ny);
            for (int sign : { -1, 1 }) {
                const int at = std::clamp((vertical ? n.sy : n.sx) + sign * s, lo, hi);
                const int tx = vertical ? n.sx : at, ty = vertical ? at : n.sy;
                const float d = dist(prev.sx, prev.sy, tx, ty) + dist(tx, ty, nx, ny);
                if (d + 0.01f < now) {
                    n.sx = tx, n.sy = ty;
                    now = d;
                    bettered = true;
                }
            }
        }
        if (bettered)
            continue;
        if (s == 1)
            return;
        k++;
    }
}

// ---- debug -------------------------------------------------------------------------------------

std::string RectRouter::dump(const RRect &window, int step) const
{
    std::string out;
    step = std::max(1, step);
    for (int y = window.y0; y < window.y1; y += step) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%4d ", y);
        out += buf;
        for (int x = window.x0; x < window.x1; x += step) {
            char c = '.';
            for (size_t i = 0; i < nodes_.size() && c == '.'; i++)
                if (nodes_[i].r.inside(x, y) || (nodes_[i].r.contains(x, y) && (nodes_[i].r.x0 == nodes_[i].r.x1 || nodes_[i].r.y0 == nodes_[i].r.y1)))
                    c = char('a' + int(i % 26));
            for (size_t i = 0; i < obstacles_ && c == '.'; i++)
                if (rects_[i].contains(x, y) && !(rects_[i].x1 == x) && !(rects_[i].y1 == y))
                    c = kinds_[i];
            for (size_t i = 0; fixed_ && i < fixed_->rects.size() && c == '.'; i++) {
                const RRect &f = fixed_->rects[i];
                if (excluded_[i] != plan_ && f.contains(x, y) && f.x1 != x && f.y1 != y)
                    c = fixed_->kinds[i];
            }
            for (int n : last_path_)
                if (nodes_[size_t(n)].sx / step == x / step && nodes_[size_t(n)].sy / step == y / step)
                    c = '*';
            if (last_sx_ / step == x / step && last_sy_ / step == y / step)
                c = 'S';
            if (last_gx_ / step == x / step && last_gy_ / step == y / step)
                c = 'G';
            out += c;
        }
        out += '\n';
    }
    return out;
}

} // namespace ts::vm
