#include "gfx/lot_layer.h"

#include "gfx/sprite_renderer.h"

#include <cstdio>

namespace ts {

LotLayer::~LotLayer()
{
    release();
}

void LotLayer::release()
{
    for (int i = 0; i < 2; i++) {
        if (fbo_[i])
            gl::DeleteFramebuffers(1, &fbo_[i]);
        if (texture_[i])
            glDeleteTextures(1, &texture_[i]);
        if (depth_[i])
            gl::DeleteRenderbuffers(1, &depth_[i]);
        fbo_[i] = texture_[i] = depth_[i] = 0;
    }
    w_ = h_ = 0;
}

bool LotLayer::ensure(int w, int h)
{
    if (failed_)
        return false;
    if (w == w_ && h == h_ && fbo_[0])
        return true;
    gl_check("the kept picture made");
    release();
    for (int i = 0; i < 2; i++) {
        glGenTextures(1, &texture_[i]);
        glBindTexture(GL_TEXTURE_2D, texture_[i]);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        gl::GenRenderbuffers(1, &depth_[i]);
        gl::BindRenderbuffer(GL_RENDERBUFFER, depth_[i]);
        // As deep as the screen's (24 bits), so a Sim's parts at nearly the same depth come
        // out in the same order as drawn straight to it.
        gl::RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        gl::GenFramebuffers(1, &fbo_[i]);
        gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_[i]);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture_[i], 0);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth_[i]);
        if (const GLenum status = gl::CheckFramebufferStatus(GL_FRAMEBUFFER); status != GL_FRAMEBUFFER_COMPLETE) {
            std::printf("lot layer off: framebuffer status %x (the lot is drawn whole every frame)\n", unsigned(status));
            gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
            release();
            failed_ = true;
            return false;
        }
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    w_ = w;
    h_ = h;
    current_ = 0;
    made_++;
    return true;
}

void LotLayer::bind() const
{
    gl_check("the kept picture bound");
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_[current_]);
    glViewport(0, 0, w_, h_);
}

void LotLayer::scroll(SpriteRenderer &renderer, int dx, int dy)
{
    const int next = 1 - current_;
    gl::BindFramebuffer(GL_FRAMEBUFFER, fbo_[next]);
    renderer.blit(texture_[current_], w_, h_, w_, h_, dx, dy, false);
    current_ = next;
}

} // namespace ts
