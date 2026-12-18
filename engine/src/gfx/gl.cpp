#include "gfx/gl.h"

namespace ts::gl {

#define TS_GL_DEFINE(type, name, real) TS_GL_TYPE(type, real) name = nullptr;
TS_GL_FUNCTIONS(TS_GL_DEFINE)
#undef TS_GL_DEFINE

const char *load(void *(*get)(const char *name))
{
#if defined(__vita__) || defined(__WIIU__)
    (void)get;
#define TS_GL_LOAD(type, name, real) name = &::real;
#else
#define TS_GL_LOAD(type, name, real)                                                                                   \
    name = reinterpret_cast<type>(get(#real));                                                                         \
    if (!name)                                                                                                         \
        return #real;
#endif
    TS_GL_FUNCTIONS(TS_GL_LOAD)
#undef TS_GL_LOAD
    return nullptr;
}

} // namespace ts::gl
