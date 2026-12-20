// The Wii U's side of the viewer: the GPU (gfx/gx2gl.h) in place of SDL's window and OpenGL
// context, the Home button's way out (ProcUI, through WHBProc), the log on the SD card.
//
// main.cpp includes this after SDL on the Wii U only. The SDL_GL_* calls it makes, and
// SDL_CreateWindow, become this file's: SDL there runs input and sound alone (its video would
// take the GPU for itself).
#pragma once

#if defined(__WIIU__)

#include <SDL.h>

struct VPADStatus;

namespace ts::wiiu {

// The SD card's folders, ProcUI, the log (TS_CARD_APP/log.txt). Call first.
void start();
// Starts the GPU with a default framebuffer of w x h. False with a message to show.
bool start_gpu(int w, int h, const char **error);
// The frame shown on the TV and the GamePad; once the Home menu asks the app to close, an
// SDL_QUIT is queued.
void swap();
void drawable_size(int *w, int *h);
void stop();
// The system has asked the title to end (HOME's Close).
bool exiting();
// The Nunchuk's stick (the right stick's work: the view), added to x and y.
void remote_stick(float &x, float &y);
void trace(const char *what);
void keyboard_show();
void keyboard_hide();
bool keyboard_shown();
void keyboard_pad(::VPADStatus *buffers, int32_t n);

SDL_Window *window();
SDL_GLContext context();
void *no_proc(const char *);

} // namespace ts::wiiu

// The calls main.cpp makes, the Wii U's way.
#define SDL_CreateWindow(...) ts::wiiu::window()
#define SDL_GL_CreateContext(w) ts::wiiu::context()
#define SDL_GL_DeleteContext(c) ((void)0)
#define SDL_GL_SetAttribute(a, v) 0
#define SDL_GL_SetSwapInterval(n) 0
#define SDL_GL_MakeCurrent(w, c) 0
#define SDL_GL_SwapWindow(w) ts::wiiu::swap()
#define SDL_GL_GetDrawableSize(w, pw, ph) ts::wiiu::drawable_size(pw, ph)
#define SDL_GL_GetProcAddress ts::wiiu::no_proc
#define SDL_DestroyWindow(w) ((void)0)
// The system keyboard (SDL's needs its video, not started here): the game's own.
#define SDL_StartTextInput() ts::wiiu::keyboard_show()
#define SDL_StopTextInput() ts::wiiu::keyboard_hide()
#define SDL_IsScreenKeyboardShown(w) (ts::wiiu::keyboard_shown() ? SDL_TRUE : SDL_FALSE)

#endif
