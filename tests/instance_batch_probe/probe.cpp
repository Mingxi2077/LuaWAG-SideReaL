#include <SDL3/SDL_opengl.h>
#include <SDL3/SDL_video.h>
#include <lua.hpp>

#include <algorithm>
#include <cstddef>

namespace {
GLuint query = 0;
PFNGLGENQUERIESPROC gen_queries;
PFNGLBEGINQUERYPROC begin_query;
PFNGLENDQUERYPROC end_query;
PFNGLGETQUERYOBJECTUIVPROC query_result;
PFNGLDELETEQUERIESPROC delete_queries;

void check_gl(lua_State* L, const char* action) {
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) luaL_error(L, "%s: GL error %d", action, int(error));
}

int begin(lua_State* L) {
    GLint scene = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &scene);
    if (!scene || query) return luaL_error(L, "primitive query needs a fresh scene frame");
    gen_queries(1, &query);
    begin_query(GL_PRIMITIVES_GENERATED, query);
    check_gl(L, "begin primitive query");
    return 0;
}

int finish(lua_State* L) {
    if (!query) return luaL_error(L, "no pending primitive query");
    GLuint count = 0;
    end_query(GL_PRIMITIVES_GENERATED);
    query_result(query, GL_QUERY_RESULT, &count);
    delete_queries(1, &query);
    query = 0;
    check_gl(L, "finish primitive query");
    lua_pushinteger(L, count);
    return 1;
}

int blend_enabled(lua_State* L) {
    if (lua_gettop(L)) {
        luaL_checktype(L, 1, LUA_TBOOLEAN);
        if (lua_toboolean(L, 1)) glEnable(GL_BLEND);
        else glDisable(GL_BLEND);
    }
    lua_pushboolean(L, glIsEnabled(GL_BLEND) == GL_TRUE);
    check_gl(L, "read blend enable");
    return 1;
}

int crop_rgb(lua_State* L) {
    // load_from_snapshot leaves the cropped texture bound until the next draw.
    const bool return_pixels = lua_toboolean(L, 3);
    GLint w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    if (w <= 0 || h <= 0 || w != luaL_checkint(L, 1) || h != luaL_checkint(L, 2))
        return luaL_error(L, "snapshot crop size mismatch, bound texture is %dx%d", w, h);
    auto* rgba = static_cast<GLubyte*>(lua_newuserdata(L, std::size_t(w) * h * 4));
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    check_gl(L, "read snapshot crop");
    const auto center = (std::size_t(h / 2) * w + w / 2) * 4;
    for (int channel = 0; channel < 3; ++channel) lua_pushinteger(L, rgba[center + channel]);
    GLubyte peak_red = 0;
    for (std::size_t i = 0; i < std::size_t(w) * h; ++i)
        peak_red = std::max(peak_red, rgba[4 * i]);
    lua_pushinteger(L, peak_red);
    if (return_pixels) {
        lua_pushlstring(L, reinterpret_cast<const char*>(rgba), std::size_t(w) * h * 4);
        return 5;
    }
    return 4;
}
} // namespace

extern "C"
#ifdef _WIN32
__declspec(dllexport)
#endif
int luaopen_instance_batch_probe(lua_State* L) {
    if (!SDL_GL_GetCurrentContext()) return luaL_error(L, "no current player GL context");
    gen_queries = reinterpret_cast<PFNGLGENQUERIESPROC>(SDL_GL_GetProcAddress("glGenQueries"));
    begin_query = reinterpret_cast<PFNGLBEGINQUERYPROC>(SDL_GL_GetProcAddress("glBeginQuery"));
    end_query = reinterpret_cast<PFNGLENDQUERYPROC>(SDL_GL_GetProcAddress("glEndQuery"));
    query_result = reinterpret_cast<PFNGLGETQUERYOBJECTUIVPROC>(SDL_GL_GetProcAddress("glGetQueryObjectuiv"));
    delete_queries = reinterpret_cast<PFNGLDELETEQUERIESPROC>(SDL_GL_GetProcAddress("glDeleteQueries"));
    if (!gen_queries || !begin_query || !end_query || !query_result || !delete_queries)
        return luaL_error(L, "missing desktop GL primitive query entry points");
    lua_pushcfunction(L, begin);
    lua_pushcfunction(L, finish);
    lua_pushcfunction(L, crop_rgb);
    lua_pushcfunction(L, blend_enabled);
    return 4;
}
