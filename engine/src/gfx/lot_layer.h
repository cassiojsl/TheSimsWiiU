// The lot as last drawn, kept in a texture from frame to frame (two, taking turns), so a
// frame redraws only where something changed and a pan only the strip that comes into
// view (the original game redraws its dirty rectangles the same way).
#pragma once

#include "gfx/gl.h"

namespace ts {

class SpriteRenderer;

class LotLayer {
public:
    ~LotLayer();
    LotLayer() = default;
    LotLayer(const LotLayer &) = delete;
    LotLayer &operator=(const LotLayer &) = delete;

    // Two w x h pictures with depth (for the Sims' parts); false if the GL can't make them.
    bool ensure(int w, int h);
    // Drawing goes into the kept picture (its size in pixels, like the screen).
    void bind() const;
    // The kept picture moved by (dx, dy) pixels into the other one, which is then kept: the
    // strips it leaves are the caller's to draw. The framebuffer stays bound.
    void scroll(SpriteRenderer &renderer, int dx, int dy);
    GLuint texture() const { return texture_[current_]; }
    int width() const { return w_; }
    int height() const { return h_; }
    // Counts the times the pictures were made: made again, they hold nothing of the lot.
    int made() const { return made_; }
    // The pictures are there at this size (ensure() would do nothing), or can't be made at all: asked without the GL.
    bool ready(int w, int h) const { return !failed_ && w == w_ && h == h_ && fbo_[0] != 0; }
    bool failed() const { return failed_; }

private:
    void release();
    GLuint fbo_[2] = {}, texture_[2] = {}, depth_[2] = {};
    int current_ = 0;
    int w_ = 0, h_ = 0;
    bool failed_ = false;
    int made_ = 0;
};

} // namespace ts
