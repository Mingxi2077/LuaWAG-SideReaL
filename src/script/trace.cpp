// =============================================================================
//  wag/script/trace.cpp
//
//  只使用 Lua C API 的 lua_getstack / lua_getinfo，不依赖完整 debug 表。
//  参考 LuaSTG-Sub 的 StackTraceback：pcall 的 errfunc 在栈回退前抓现场。
// =============================================================================

#include "script/trace.hpp"

#include "error/error.hpp"
#include "platform/paths.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#if defined(WAG_HAVE_LUAJIT)
extern "C" {
#include <lua.h>
#include <lauxlib.h>
}
#endif

namespace wag::script {
namespace {

#if defined(WAG_HAVE_LUAJIT)
lua_State* g_lua = nullptr;
std::string g_code;
std::string g_hook;
std::string g_phase;

constexpr std::size_t kMaxFrames = 24;
constexpr std::size_t kMaxStackBytes = 8192;
constexpr std::size_t kMaxSourceLine = 300;
constexpr std::size_t kMaxFile = 240;
constexpr std::size_t kMaxFunc = 120;
constexpr std::size_t kMaxWhat = 16;

std::string_view strip_source_prefix(std::string_view source) {
    if (!source.empty() && (source.front() == '@' || source.front() == '=')) {
        source.remove_prefix(1);
    }
    return source;
}

std::string escape_json(std::string_view in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (char c : in) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += '?';
            } else {
                out += c;
            }
            break;
        }
    }
    return out;
}

std::string truncate(std::string value, std::size_t max) {
    if (value.size() > max) {
        value.resize(max);
        value += "...";
    }
    return value;
}

std::string read_source_line(std::string_view file, int line) {
    if (file.empty() || line <= 0) {
        return {};
    }
    if (wag::paths::install_root().empty() ||
        wag::paths::is_external(file)) {
        return {};
    }

    std::string full;
    full.reserve(wag::paths::install_root().size() + file.size() + 1);
    full.append(wag::paths::install_root());
    full.push_back('/');
    full.append(file);

    std::ifstream in(full, std::ios::binary);
    if (!in) {
        return {};
    }

    std::string text;
    for (int i = 0; i < line; ++i) {
        if (!std::getline(in, text)) {
            return {};
        }
    }
    if (!text.empty() && text.back() == '\r') {
        text.pop_back();
    }
    return truncate(std::move(text), kMaxSourceLine);
}

std::string_view layer_of(std::string_view file, bool external) {
    if (external) {
        return "external";
    }
    if (file.starts_with("Luminosa/Project/")) {
        return "project";
    }
    if (file.starts_with("Luminosa/WagLib/")) {
        return "waglib";
    }
    if (file.starts_with("Luminosa/Lumi/")) {
        return "lumi";
    }
    if (file.starts_with("Luminosa/Nosa/")) {
        return "nosa";
    }
    return "unknown";
}

void append_frame(std::string& json, bool& first, std::string_view file,
                  int line, std::string_view func, std::string_view what,
                  std::string_view layer, bool external) {
    if (!first) {
        json += ',';
    }
    first = false;

    json += "{\"file\":";
    if (file.empty()) {
        json += "null";
    } else {
        json += '"';
        json += escape_json(file);
        json += '"';
    }
    json += ",\"line\":";
    json += std::to_string(line > 0 ? line : 0);
    json += ",\"func\":\"";
    json += escape_json(func);
    json += "\",\"what\":\"";
    json += escape_json(what);
    json += "\",\"layer\":\"";
    json += escape_json(layer);
    json += '"';
    if (external) {
        json += ",\"external\":true";
    }
    json += '}';
}

void build_trace(lua_State* L) {
    wag::error_trace trace;
    trace.code = g_code;
    trace.hook = g_hook;
    trace.phase = g_phase;

    std::string stack_json = "[";
    bool first_frame = true;
    bool truncated = false;
    bool have_top = false;
    bool have_user = false;
    std::size_t frame_count = 0;

    for (int level = 1; level <= 64; ++level) {
        lua_Debug ar{};
        if (lua_getstack(L, level, &ar) == 0) {
            break;
        }
        if (lua_getinfo(L, "nSl", &ar) == 0) {
            continue;
        }

        // 只保留 Lua 帧；errfunc 自身是 C 帧，且这里不需要 native 栈。
        const char* what = ar.what != nullptr ? ar.what : "";
        if (what[0] == 'C') {
            continue;
        }
        if (ar.currentline <= 0) {
            continue;
        }

        std::string_view source = ar.source != nullptr
            ? strip_source_prefix(ar.source)
            : std::string_view{};
        if (source.empty()) {
            continue;
        }

        std::string file = wag::paths::relativize(source);
        file = truncate(std::move(file), kMaxFile);
        bool external = wag::paths::is_external(source);
        std::string_view layer = layer_of(file, external);

        std::string func = ar.name != nullptr ? ar.name : what;
        func = truncate(std::move(func), kMaxFunc);

        if (!have_top) {
            have_top = true;
            trace.file = file;
            trace.line = ar.currentline;
            trace.external = external;
            trace.source_line = read_source_line(file, ar.currentline);
        }

        if (!have_user && layer == "project") {
            have_user = true;
            trace.user_file = file;
            trace.user_line = ar.currentline;
            trace.user_source_line = read_source_line(file, ar.currentline);
        }

        if (frame_count >= kMaxFrames || stack_json.size() >= kMaxStackBytes) {
            truncated = true;
            break;
        }

        append_frame(stack_json, first_frame, file, ar.currentline, func,
                     what, layer, external);
        ++frame_count;
    }

    stack_json += ']';
    if (!first_frame) {
        trace.stack_json = std::move(stack_json);
    }
    trace.stack_truncated = truncated;

    try {
        wag::set_trace(std::move(trace));
    } catch (...) {
        wag::clear_trace();
    }
}
#endif

} // namespace

void install_trace(lua_State* L) noexcept {
#if defined(WAG_HAVE_LUAJIT)
    g_lua = L;
    wag::set_trace_provider(&capture_current_trace);
#else
    (void)L;
#endif
}

void detach_trace() noexcept {
#if defined(WAG_HAVE_LUAJIT)
    g_lua = nullptr;
    g_code.clear();
    g_hook.clear();
    g_phase.clear();
    wag::set_trace_provider(nullptr);
    wag::clear_trace();
#endif
}

void begin_trace(std::string_view code, std::string_view hook,
                 std::string_view phase) noexcept {
#if defined(WAG_HAVE_LUAJIT)
    try {
        g_code.assign(code.data(), code.size());
        g_hook.assign(hook.data(), hook.size());
        g_phase.assign(phase.data(), phase.size());
        wag::clear_trace();
    } catch (...) {
        g_code.clear();
        g_hook.clear();
        g_phase.clear();
    }
#else
    (void)code;
    (void)hook;
    (void)phase;
#endif
}

void end_trace() noexcept {
#if defined(WAG_HAVE_LUAJIT)
    g_code.clear();
    g_hook.clear();
    g_phase.clear();
    wag::clear_trace();
#endif
}

void capture_current_trace() noexcept {
#if defined(WAG_HAVE_LUAJIT)
    if (g_lua == nullptr) {
        return;
    }
    try {
        build_trace(g_lua);
    } catch (...) {
        wag::clear_trace();
    }
#endif
}

int traceback_handler(lua_State* L) noexcept {
#if defined(WAG_HAVE_LUAJIT)
    if (lua_gettop(L) >= 1) {
        capture_current_trace();
        lua_pushvalue(L, 1);
        return 1;
    }
    return 0;
#else
    (void)L;
    return 0;
#endif
}

} // namespace wag::script
