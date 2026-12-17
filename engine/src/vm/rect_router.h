// The route planner in sixteenths of a tile, as the original's (FreeSO's VMRectRouter is the
// same idea): the free space of a room is cut
// into axis-aligned rectangles as the search goes (each grown out of a free edge of the rectangle
// being expanded until it meets an obstacle or another free rectangle), A* runs over those
// rectangles with the entry point into each as its position, and the waypoints are then slid
// along the gaps between rectangles to shorten the path. Obstacles are rectangles: objects'
// footprints and other Sims' boxes grown by the Sim's half-width, walls as lines on tile edges
// grown, with gaps at doors (built by the caller, routing.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ts::vm {

struct RRect {
    int x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // half-open [x0, x1) x [y0, y1); a zero-width one is a line
    bool overlaps(const RRect &o) const { return o.x0 < x1 && x0 < o.x1 && o.y0 < y1 && y0 < o.y1; }   // strictly
    bool contains(int x, int y) const { return x0 <= x && x <= x1 && y0 <= y && y <= y1; }           // inclusive
    bool inside(int x, int y) const { return x0 < x && x < x1 && y0 < y && y < y1; }                 // strictly
};

// Obstacles indexed once and shared by many plans (a room's walls, fence, other rooms' tiles and
// water, which only build/buy mode changes): the per-plan setup indexed some 400 of them for every
// plan, three quarters of its time, where a search touches a handful.
struct RectLayer {
    RRect bounds;
    int bx0 = 0, by0 = 0, bw = 0, bh = 0;
    std::vector<RRect> rects;
    std::vector<char> kinds;
    std::vector<std::vector<int>> buckets;   // indices into rects, per tile
    void build(const RRect &area, const std::vector<std::pair<RRect, char>> &list);
};

class RectRouter {
public:
    // The area the search may use (sixteenths), the lot's tiles for the bucket index. Obstacles added
    // after `begin` belong to this plan; `begin` again starts afresh (the storage is kept). `fixed`:
    // a layer built over the same bounds, its obstacles in the way too (kept by the caller).
    void begin(const RRect &bounds, const RectLayer *fixed = nullptr);
    void add_obstacle(const RRect &r, char kind = '#');   // kind: a letter for the dump (W wall, R room, A water, O object, P person, D shut door, F fence)
    // For this plan, the fixed layer's obstacles strictly containing the start or the goal: each cut
    // back by at most `margin` so the point is on its edge (clear_point), else left out.
    void clear_fixed_at(int sx, int sy, int gx, int gy, int margin);
    // An obstacle strictly containing (x, y): its nearest side moved to the point if that's no more
    // than `margin` in (only the grown margin given up: the thing itself still stands); false if the
    // point is deeper than that (inside the thing itself: then it's left out of the plan).
    static bool clear_point(RRect &r, int x, int y, int margin);
    size_t obstacles() const { return obstacles_ + (fixed_ ? fixed_->rects.size() : 0); }

    enum class Result : uint8_t { Found, NoPath, Budget };
    // From (sx, sy) to (gx, gy), facing 0-7 (north 0) for the first move; at most `budget` rectangles
    // expanded. `out` gets the waypoints after the start, the last being the goal itself.
    Result route(int sx, int sy, int gx, int gy, int facing, int budget, std::vector<std::pair<int16_t, int16_t>> &out);

    int expanded() const { return expanded_; }
    size_t free_rects() const { return nodes_.size(); }
    // Debug: the window [x0, x1) x [y0, y1) in sixteenths, one character each: '#' an obstacle, a
    // letter a free rectangle (by its number), '*' the path, 'S' start, 'G' goal; every `step`th
    // sixteenth (1 = full size).
    std::string dump(const RRect &window, int step = 1) const;

private:
    struct Interval {
        int a, b;
    };
    struct FreeList {   // the parts of a rectangle's side not yet against anything
        std::vector<Interval> v;
        void subtract(int a, int b);
    };
    struct Node {
        RRect r;
        FreeList free[4];   // 0 top (-y), 1 right (+x), 2 bottom (+y), 3 left (-x)
        std::vector<int> adj;
        int parent = -1;
        int sx = 0, sy = 0;   // where the path enters it (on the edge shared with the parent)
        float g = 0, f = 0;
        uint8_t state = 0;    // 0 new, 1 open, 2 closed
        bool start = false;
    };
    static constexpr int kObstacle = 0x40000000;   // an index entry: an obstacle (else a node)
    static constexpr int kFixed = 0x20000000;      // with kObstacle: one of the fixed layer's

    // The bucket index over tiles: every rectangle (obstacle or free) in each tile it touches.
    void index_add(const RRect &r, int id);
    void gather(const RRect &q, std::vector<int> &ids);   // every rectangle overlapping q strictly, once each
    const RRect &rect_of(int id) const
    {
        if (!(id & kObstacle))
            return nodes_[size_t(id)].r;
        return id & kFixed ? fixed_->rects[size_t(id & ~(kObstacle | kFixed))] : rects_[size_t(id & ~kObstacle)];
    }
    int new_node(const RRect &r);
    void first_free(int node);                  // a point's four sides
    void extend_from(int node, int dir);        // every free interval of a side grown into a rectangle
    int extend(int node, int dir, Interval line);
    void construct_free(int node, int dir);     // the two sides beside the growth direction
    void link(int a, int b);
    static float dist(int ax, int ay, int bx, int by);
    void entry_point(int from, int to, int sx, int sy, int &ex, int &ey) const;   // on the shared edge, nearest (sx, sy)
    void closest(const RRect &r, int x, int y, int &cx, int &cy) const;
    void smooth(std::vector<int> &path, int gx, int gy, int &steps_left);
    void portal(int a, int b, int &px0, int &py0, int &px1, int &py1) const;   // the segment the two share

    RRect bounds_;
    std::vector<RRect> rects_;   // obstacles
    std::vector<char> kinds_;    // their kinds (dump)
    size_t obstacles_ = 0;
    std::vector<Node> nodes_;
    int bx0_ = 0, by0_ = 0, bw_ = 0, bh_ = 0;   // the bucket grid in tiles
    std::vector<std::vector<int>> buckets_;
    std::vector<int> touched_;     // the buckets holding anything (cleared at begin, not the whole grid)
    std::vector<uint32_t> seen_;   // per rectangle id, the gather's stamp (obstacles, then nodes)
    std::vector<uint32_t> seen_fixed_;   // the same for the fixed layer's
    uint32_t stamp_ = 0;
    const RectLayer *fixed_ = nullptr;
    std::vector<uint32_t> excluded_;   // per fixed obstacle: left out when equal to plan_
    uint32_t plan_ = 0;
    std::vector<int> scratch_;
    int expanded_ = 0;
    std::vector<int> last_path_;   // debug: the nodes of the last path
    int last_sx_ = -1, last_sy_ = -1, last_gx_ = -1, last_gy_ = -1;
};

} // namespace ts::vm
