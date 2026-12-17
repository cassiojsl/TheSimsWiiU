// Draws a DrawList with OpenGL (ES 2 subset). Sprites are packed into a few
// large atlas textures so a frame is a handful of draw calls; flat diamonds
// use a white texel of the first atlas page with a vertex colour. Textures
// that repeat across triangles (roofs) get textures of their own.
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "gfx/gl.h"
#include "render/draw_list.h"

namespace ts {

// (sprite_renderer.cpp: the vertex data sent in a frame, the draws sent in pieces.)
extern std::atomic<size_t> g_vertex_bytes_frame, g_vertex_bytes_peak;
extern std::atomic<unsigned> g_draws_split;
void vertex_frame_done();

// Set by a program that draws on a thread of its own: whether the calling thread may call the GL now. The
// renderer's and the kept picture's entry points say so in the log when it may not (the first few): gl_check.
inline std::atomic<bool (*)()> g_gl_mine{ nullptr };
void gl_check(const char *what);

class SpriteRenderer {
public:
    ~SpriteRenderer();

    bool init(std::string &error);

    // Puts every sprite of `list` in the atlas (uploading new ones). Call when
    // the list changes; draw() skips sprites that aren't in the atlas.
    void prepare(const DrawList &list)
    {
        const DrawList *one = &list;
        prepare(&one, 1);
    }
    // Several lists as one (a frame's: the lot, the heads, the interface): an atlas found full and started
    // over starts over with all of them, so every one's sprites are in it afterwards. After this the draws
    // below read nothing of a picture's own memory (its size is kept with its place): a list drawn on
    // another thread than the one that makes and frees pictures needs only the places to stay (forget(),
    // reset_atlas() and prepare() itself not called meanwhile).
    void prepare(const DrawList *const *lists, size_t count) { prepare(lists, count, 0); }
    // The first list from its draw `first` on (the draws before it prepared already, with neither a forget() nor
    // an atlas reset since: the caller's to know); an atlas found full and started over takes them all.
    void prepare(const DrawList *const *lists, size_t count, size_t first);
    // Forgets the atlas contents, e.g. when the sprites a list points at are freed.
    void reset_atlas();
    // Images freed elsewhere: their places in the atlas forgotten (left empty until the next
    // reset), and their own textures (a sprite cut into triangles has one) deleted. Both are found
    // by the image's address, which a later image may be given.
    void forget(const std::vector<const Image *> &images);
    // Counts the images forgotten (and the atlas's resets, below): a draw list kept from an earlier frame
    // is good while both are the same (the interface's cache, 2026-11-07).
    unsigned forgets() const { return forgets_; }
    // Counts the atlas's resets: a picture kept from earlier draws (the lot layer) is to be made
    // whole again after one, as some of what it showed may not have been drawn into it.
    unsigned atlas_resets() const { return atlas_resets_; }
    // The atlas's pixels since it was last started over: placed in all, those still pointed at (the rest are
    // holes left by pictures let go), and of the live ones those decoded from a palette.
    void atlas_pixels(size_t &placed, size_t &live, size_t &palette) const
    {
        placed = placed_px_;
        live = live_px_;
        palette = palette_px_;
    }
    int atlas_pages() const { return int(pages_.size()); }
    unsigned atlas_reused() const { return reused_; }
    // Sends a prepared sprite's pixels again, changed in place (the same size): a video's frames.
    void update(const Image &img);

    // Draws `list` into a viewport of view_w x view_h pixels, with list pixel
    // (cam_x, cam_y) at the viewport's top-left, scaled by `scale`.
    void draw(const DrawList &list, int view_w, int view_h, float cam_x, float cam_y, float scale);
    // A whole texture of tex_w x tex_h drawn rendered-into (rows bottom-up, as a framebuffer's)
    // with its top-left at (x, y) of a view_w x view_h viewport, blended or not.
    void blit(GLuint texture, int tex_w, int tex_h, int view_w, int view_h, int x, int y, bool blend);

    // The game's depth compositing between what moves (a Sim, what a Sim holds) and the lot
    // around it, after `list` was drawn in painter's order (as draw() was called): within
    // each group's box (and each of `clips`, list pixels), the group drawn again, then the list's
    // sprites in that box that are nearer than it, pixel by pixel by their own depth (SPR2
    // z-buffers, walls' planes) as the game's software renderer has it. `bounds` are the
    // list's draws' (bounds_of). False if the GL can't (no depth output): painter's only.
    struct DepthGroup {
        std::vector<uint32_t> cmds;   // its draws in `list`
        DrawBounds box;
        // Flat squares drawn over its own pixels only (where it shows), before what's nearer
        // covers it: the censor's blocks on a Sim, so furniture in front covers them too.
        std::vector<DrawCmd> overlay;   // Rect draws, list pixels
        // Sims overlapping on screen, their triangles merged back to front (one depth among them:
        // a hug's two bodies interleave, the 2026-11-05 report): drawn instead of the group's meshes.
        const DrawMesh *merged = nullptr;
        // Several Sims in one group (those touching one redrawn area, the viewer's composite_depth):
        // drawn instead of the group's meshes, each a Sim's own mesh or an overlapping set's merged
        // one. Their pixels never meet (those that would were merged), so their order is free.
        std::vector<const DrawMesh *> meshes;
        // For each of `meshes`: 1 if it overlaps another on screen (a hug: the two bodies sort
        // pixel by pixel, their depths written once more keeping the nearer), else 0. Only those:
        // a lone Sim's own triangles keep their back-to-front order, the same wherever it is drawn.
        std::vector<char> nearest;
    };
    bool can_composite_depth() const { return depth_program_ != 0; }
    // `clip_hits` (optional, as many as the list's draws): whether each draw meets any of `clips`, worked out by the
    // caller with the same test; the grid then reads it instead of testing every draw again.
    bool composite_depth(const DrawList &list, const std::vector<DrawBounds> &bounds,
                         const std::vector<DepthGroup> &groups, const std::vector<DrawBounds> &clips, int view_w, int view_h,
                         float cam_x, float cam_y, const std::vector<uint8_t> *clip_hits = nullptr);

    struct Stats {
        int sprites = 0, culled = 0, batches = 0, pages = 0, atlas_images = 0;
    };
    const Stats &stats() const { return stats_; }
    // The depth compositing's work since last taken (the Vita's log: where its time goes).
    // Debug: the depth pass's groups scissored to one pixel each (the remote's "tiny 1").
    static bool &depth_tiny();
    // Debug (the remote's "nearer 0"): the depth pass's step 3 left out, the lot's sprites nearer than a
    // group not drawn over it again (Sims in front of everything): what that step costs, by the difference.
    static bool &depth_no_nearer();
    // The grid of step 3 filled everywhere, as before 2026-11-17 (TS_GRID_ALL=1; the remote's "depthold 1").
    static bool &depth_grid_all();
    // The grid's first test on the bounds against the few boxes step 3 reads (TS_PREFILTER_OFF=1, the remote's
    // "prefilter 0": off).
    static bool &depth_prefilter();
    // prepare(): a draw with the same picture as the draw before it (a line of text: the font) not looked up again.
    static bool &prepare_last();
    // At most this many boxes for it (2; TS_PREFILTER_MAX, the remote's "prefiltermax <n>").
    static int &depth_prefilter_max();
    // The depth pass's clear of a group's depth as a quad drawn at the nearest depth instead of
    // glClear (the remote's "qclear 0|1").
    static bool &depth_quad_clear();
    void nearest_quad(float x, float y, float w, float h);
    struct CompositeStats {
        int calls = 0, groups = 0, nearer = 0, draws = 0, clears = 0;
        double grid_ms = 0, own_ms = 0, nearer_ms = 0;   // CPU: the grid, steps 1-2b, step 3
        // Finer (2026-11-07, what a group costs on the Vita): program switches asked for, the
        // clears' own time, step 1 (depth), step 2 (colour) and the gathering of the nearer sprites
        // (CPU, before their draws).
        int programs = 0;
        double clear_ms = 0, step1_ms = 0, step2_ms = 0, gather_ms = 0;
        int sprite_groups = 0, mesh_groups = 0;         // groups without a Sim (held things, roofs) and with
        double sprite_own_ms = 0, mesh_own_ms = 0;      // their steps 1-2b
        double grid_setup_ms = 0, grid_loop_ms = 0;     // of the grid: its cells and boxes made, the draws gone over
    };
    // Debug (the remote's "glbench"): what the GL calls the depth pass leans on cost here, each
    // timed over a few hundred: a program switch, a scissored depth clear, a small draw, the
    // state changes a group makes. The report, one line each.
    std::string gl_bench(int view_w, int view_h);
    CompositeStats take_composite_stats()
    {
        CompositeStats c = composite_stats_;
        composite_stats_ = {};
        return c;
    }
    // Sprites sent to the atlas, and the time it took, since last asked (the log's timing).
    void take_uploads(int &count, double &ms)
    {
        count = uploads_;
        ms = upload_ms_;
        uploads_ = 0;
        upload_ms_ = 0;
    }

private:
    struct Slot {
        int page, x, y;
        int pixels = 0;             // its size, for the atlas's count below
        bool from_palette = false;
        int w = 0;                  // the width it holds on its shelf (its picture's, or the freed place's it took)
        int rows = -1;              // its shelf's height class (place(): -1 with the old packing)
        int iw = 0, ih = 0;         // the picture's own size (the draws go by these, not by the picture)
    };
    // A picture with a texture of its own (repeating()): the texture and the picture's size.
    struct Repeat {
        GLuint texture = 0;
        int w = 0, h = 0;
    };
    // A place on a shelf no picture holds: one let go (forget()), usable once the frames that may still
    // be drawing from it are done, or the end of a shelf closed for a new one (usable at once).
    struct FreePlace {
        int page, x, y, w;
        unsigned freed;   // the frame it was let go in (0: never drawn from)
    };
    struct Shelf {
        int page = -1, x = 0, y = 0;
    };
    struct Page {
        GLuint texture = 0;
        GLuint depth = 0;   // the sprites' z-buffers, one byte a pixel, laid out as `texture`
        int shelf_x = 0, shelf_y = 0, shelf_h = 0;
    };
    using Vertex = GpuVertex;   // (draw_list.h: z is the clip-space depth, only tested for DepthMode::Own triangles)

    bool place(const Image &img, Slot &slot);
    static bool sane(const Image &img);   // a size that can be right (see prepare)
    int insane_ = 0;                      // pictures skipped for an impossible size
    void upload_depth(const Image &img, const Slot &slot);
    // Pixels into an atlas page at a slot (on the Vita straight into its memory: see the .cpp).
    void write_page(GLuint texture, const Slot &slot, int w, int h, const void *pixels, int bytes_per_pixel, GLenum format);
    // One sprite or wall of the list as a quad with its depth (composite_depth).
    void depth_quad(const DrawCmd &c, const Slot &s);
    void flush_depth(const Page &page);
    void new_page();
    void flush(GLuint texture);
    void flush_range(const GpuVertex *v, size_t n, GLuint texture);   // `n` vertices from elsewhere (a mesh's kept ones)
    GLuint repeating(const Image &img);

    GLuint program_ = 0;
    GLint xform_ = -1, sampler_ = -1;
    GLuint depth_program_ = 0;   // 0: the GL can't write depth from a shader
    GLint depth_xform_ = -1, depth_tex_ = -1, depth_ztex_ = -1, depth_params_ = -1;
    std::vector<Page> pages_;
    std::unordered_map<const Image *, Slot> slots_;
    int uploads_ = 0;
    double upload_ms_ = 0;
    std::unordered_map<const Image *, Repeat> repeat_;
    // Debug (TS_CHECK_ATLAS): each uploaded image's fingerprint, checked when it's prepared again;
    // a different one means the address now holds another picture than the one uploaded.
    std::unordered_map<const Image *, uint64_t> sums_;
    bool check_ = false;
    int mismatches_ = 0;
    void remember(const Image &img);
    void check(const Image &img);
    std::vector<Vertex> verts_;
    Stats stats_;
    CompositeStats composite_stats_;
    // The depth pass's scratch, kept between frames (made afresh each frame, the grid's map and
    // the vectors were 3 ms of the Vita's frame, the 2026-10-27 log).
    std::vector<std::vector<uint32_t>> grid_cells_;
    std::vector<uint8_t> grid_wanted_;   // the cells a group's step 3 will look in (only those are filled)
    std::vector<DrawBounds> pre_boxes_;  // each group's box within each clip, where step 3 runs (the prefilter's)
    std::vector<uint8_t> pre_pass_;      // each draw: 1 if it meets one of them
    std::vector<uint32_t> seen_, nearer_, run_, tri_list_, spr_list_, need_s_, need_t_;
    std::vector<char> in_group_;
    std::vector<std::vector<uint32_t>> mesh_buckets_;   // a Sim's triangles by texture (the depth pass's colour step), kept
    unsigned atlas_resets_ = 0;
    size_t placed_px_ = 0, live_px_ = 0, palette_px_ = 0;
    static constexpr int kRowClasses = 37;
    std::vector<FreePlace> free_[kRowClasses];   // by height class
    Shelf open_[kRowClasses];                    // each class's shelf being filled
    unsigned reused_ = 0;                        // places taken again since the atlas was started over
    bool place_old(const Image &img, Slot &slot);
    void filled(const Image &img, const Slot &slot);
    void verify_atlas();   // debug (TS_ATLAS_VERIFY=1): no two places, held or free, may share a pixel
    unsigned forgets_ = 0;
};

} // namespace ts
