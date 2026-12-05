#include "script/reload_preflight.hpp"

#if defined(WAG_HAVE_LUAJIT)
#include "script/state.hpp"
#include "platform/utf8_path.hpp"

#include <lua.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#endif

namespace wag::script {
#if defined(WAG_HAVE_LUAJIT)
namespace {

namespace fs = std::filesystem;

void add_error(preflight_result& out, std::string path, std::string message) {
    out.errors.push_back(reload_error{std::move(path), std::move(message)});
}

#ifdef _WIN32
std::string windows_fold(std::wstring text) {
    const int len = static_cast<int>(text.size());
    const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
                                   text.data(), len, nullptr, 0, nullptr, nullptr, 0);
    if (size > 0) {
        std::wstring upper(size, L'\0');
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
                          text.data(), len, upper.data(), size, nullptr, nullptr, 0)) {
            return wag::paths::narrow_utf8(upper);
        }
    }
    return wag::paths::narrow_utf8(text);
}
#endif

bool lua_source_extension(const fs::path& path) {
#ifdef _WIN32
    return windows_fold(path.extension().wstring()) == ".LUA";
#else
    return path.extension() == ".lua";
#endif
}

bool record_directory_mode(preflight_result& out, const fs::path& directory,
                           std::set<std::string, std::less<>>& modes,
                           std::string_view key, const std::string& display) {
#ifdef _WIN32
    const auto handle = CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        add_error(out, display, std::system_category().message(static_cast<int>(GetLastError())));
        return false;
    }
    // The Win32 structure is a single ULONG; older SDK targets omit its typedef.
    ULONG flags = 0;
    const bool queried = GetFileInformationByHandleEx(
        handle, FileCaseSensitiveInfo, &flags, sizeof(flags)) != 0;
    const auto error = queried ? ERROR_SUCCESS : GetLastError();
    CloseHandle(handle);
    if (queried && (flags & FILE_CS_FLAG_CASE_SENSITIVE_DIR)) {
        modes.emplace(key);
    } else if (!queried && error != ERROR_INVALID_PARAMETER &&
               error != ERROR_NOT_SUPPORTED && error != ERROR_INVALID_FUNCTION) {
        add_error(out, display, std::system_category().message(static_cast<int>(error)));
        return false;
    }
#else
    (void)out;
    (void)directory;
    (void)modes;
    (void)key;
    (void)display;
#endif
    return true;
}

template<class CaseSensitive>
std::string file_key(const fs::path& path, CaseSensitive is_case_sensitive) {
#ifdef _WIN32
    std::string result = path.has_root_path() ? windows_fold(path.root_path().generic_wstring()) : "";
    for (const auto& component : path.relative_path()) {
        std::wstring name = component.wstring();
        if (name.empty()) continue;
        const auto part = is_case_sensitive(result)
            ? wag::paths::narrow_utf8(name) : windows_fold(std::move(name));
        if (!result.empty() && result.back() != '/') result.push_back('/');
        result += part;
    }
    return result;
#else
    (void)is_case_sensitive;
    return path.generic_string();
#endif
}

bool is_exact(lua_State* L, int modes, const std::string& parent) {
    lua_getfield(L, modes, parent.c_str());
    const bool exact = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return exact;
}

// Only the engine's two built-in Luminosa templates belong to this capture.
int load_candidate(lua_State* L, std::string_view pattern, const char* filename) {
    const std::string_view root(lua_tostring(L, lua_upvalueindex(3)));
    if (pattern.starts_with(root)) {
        const auto tail = pattern.substr(root.size());
        if (tail == "?.lua" || tail == "?/init.lua") {
            const auto relative = wag::paths::path_from_utf8(filename + root.size());
            const auto key = file_key(relative, [L](const auto& parent) {
                return is_exact(L, lua_upvalueindex(4), parent);
            });
            lua_getfield(L, lua_upvalueindex(2), key.c_str());
            if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                return -1;
            }
            lua_rawgeti(L, -1, 1);
            lua_rawgeti(L, -2, 2);
            size_t size = 0;
            const char* bytes = lua_tolstring(L, -2, &size);
            return luaL_loadbuffer(L, bytes, size, lua_tostring(L, -1));
        }
    }
    auto* file = std::fopen(filename, "r");
    if (!file) return -1;
    std::fclose(file);
    return luaL_loadfile(L, filename);
}

int cached_module_searcher(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    lua_getfield(L, lua_upvalueindex(1), "path");
    const char* path = lua_tostring(L, -1);
    if (!path) return luaL_error(L, "'package.path' must be a string");
    const char* module_path = luaL_gsub(L, name, ".", LUA_DIRSEP);
    luaL_Buffer misses;
    luaL_buffinit(L, &misses);
    while (*path) {
        if (*path == *LUA_PATHSEP) {
            ++path;
            continue;
        }
        const char* end = std::strchr(path, *LUA_PATHSEP);
        if (!end) end = path + std::strlen(path);
        const int top = lua_gettop(L);
        lua_pushlstring(L, path, static_cast<size_t>(end - path));
        const char* filename = luaL_gsub(L, lua_tostring(L, -1), LUA_PATH_MARK, module_path);
        const int status = load_candidate(L, std::string_view(path, end - path), filename);
        if (status == 0) return 1;
        if (status > 0) {
            return luaL_error(L, "error loading module '%s' from file '%s':\n\t%s",
                              name, filename, lua_tostring(L, -1));
        }
        lua_pushfstring(L, "\n\tno file '%s'", filename);
        lua_replace(L, top + 1);
        lua_settop(L, top + 1);
        luaL_addvalue(&misses);
        path = end;
    }
    luaL_pushresult(&misses);
    return 1;
}

} // namespace
#endif

bool parse_reload_scope(std::string_view text, reload_scope& out) noexcept {
    if (text == "scripts") {
        out = reload_scope::scripts;
        return true;
    }
    return false;
}

#if defined(WAG_HAVE_LUAJIT)
preflight_result preflight_scripts(state& script_state,
                                   const std::string& install_root) {
    preflight_result out;
    out.scope = reload_scope::scripts;

    const fs::path base = wag::paths::path_from_utf8(install_root) / "Luminosa";
    std::error_code ec;
    if (!fs::is_directory(base, ec)) {
        add_error(out, "Luminosa",
                  "Luminosa 目录不存在或不可读：" +
                      wag::paths::utf8_from_path(base));
        return out;
    }

    if (!record_directory_mode(out, base, out.case_sensitive_dirs, "", "Luminosa")) return out;

    std::vector<std::pair<std::string, fs::path>> files;

    fs::recursive_directory_iterator it(
        base, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    if (ec) {
        add_error(out, "Luminosa", "目录扫描失败：" + ec.message());
        return out;
    }

    for (; it != end; it.increment(ec)) {
        if (ec) {
            add_error(out, "Luminosa", "目录扫描中断：" + ec.message());
            break;
        }

        const fs::directory_entry& entry = *it;
        if (entry.is_symlink(ec)) {
            if (entry.is_directory(ec)) {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (entry.is_directory(ec)) {
#ifdef _WIN32
            const auto rel = entry.path().lexically_relative(base);
            const auto key = file_key(rel, [&out](const auto& parent) {
                return out.case_sensitive_dirs.contains(parent);
            });
            if (!record_directory_mode(out, entry.path(), out.case_sensitive_dirs, key,
                                       wag::paths::utf8_from_path(rel))) return out;
#endif
            continue;
        }
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        if (!lua_source_extension(entry.path())) {
            continue;
        }

        std::error_code rel_ec;
        const fs::path rel = fs::relative(entry.path(), base, rel_ec);
        if (rel_ec) {
            add_error(out, wag::paths::utf8_from_path(entry.path()),
                      "无法计算相对路径：" + rel_ec.message());
            continue;
        }
        std::string rel_text = wag::paths::utf8_from_path(rel);
        std::replace(rel_text.begin(), rel_text.end(), '\\', '/');
        files.emplace_back(std::move(rel_text), entry.path());
    }

    std::sort(files.begin(), files.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    const auto source_key = [&out](const fs::path& path) {
        return file_key(path, [&out](const auto& parent) {
            return out.case_sensitive_dirs.contains(parent);
        });
    };
    const auto bootstrap_key = source_key(fs::path("WagLib/init.lua"));
    lua_State* const L = script_state.raw();
    if (L == nullptr) {
        add_error(out, "Luminosa", "Lua 状态未建立，无法预检");
        return out;
    }

    for (const auto& [rel, full] : files) {
        if (source_key(wag::paths::path_from_utf8(rel)) == bootstrap_key) {
            out.bootstrap_path = rel;
        }

        std::ifstream in(full, std::ios::binary);
        if (!in) {
            add_error(out, rel, "文件无法打开");
            continue;
        }
        std::string source((std::istreambuf_iterator<char>(in)),
                           std::istreambuf_iterator<char>());
        if (in.bad()) {
            add_error(out, rel, "文件读取失败");
            continue;
        }
        // 与 state::do_file 一致：剥掉 UTF-8 BOM。
        if (source.size() >= 3 &&
            static_cast<unsigned char>(source[0]) == 0xEF &&
            static_cast<unsigned char>(source[1]) == 0xBB &&
            static_cast<unsigned char>(source[2]) == 0xBF) {
            source.erase(0, 3);
        }

        out.sources.push_back(reload_source{rel, source});
        ++out.checked;

        const int top = lua_gettop(L);
        const std::string chunk = "@" + wag::paths::utf8_from_path(full);
        const int rc = luaL_loadbuffer(L, source.data(), source.size(),
                                       chunk.c_str());
        if (rc != 0) {
            const char* const message = lua_tostring(L, -1);
            add_error(out, rel,
                      message != nullptr ? message : "Lua 编译失败");
        }
        lua_settop(L, top);
    }

    if (out.bootstrap_path.empty()) {
        add_error(out, "WagLib/init.lua", "引导脚本缺失");
    }

    out.ok = out.errors.empty();
    return out;
}

void install_cached_modules(state& script_state,
                            const preflight_result& candidate, const std::string& managed_dir) {
    lua_State* L = script_state.raw();
    lua_getglobal(L, "package");
    lua_getfield(L, -1, "loaders");
    lua_pushvalue(L, -2);
    lua_newtable(L);
    for (const auto& s : candidate.sources) {
        const auto key = file_key(wag::paths::path_from_utf8(s.path), [&candidate](const auto& parent) {
            return candidate.case_sensitive_dirs.contains(parent);
        });
        const std::string chunk = "@Luminosa/" + s.path;
        lua_createtable(L, 2, 0);
        lua_pushlstring(L, s.source.data(), s.source.size());
        lua_rawseti(L, -2, 1);
        lua_pushlstring(L, chunk.data(), chunk.size());
        lua_rawseti(L, -2, 2);
        lua_setfield(L, -2, key.c_str());
    }
    const auto prefix = managed_dir + "/";
    lua_pushlstring(L, prefix.data(), prefix.size());
    lua_newtable(L);
    for (const auto& dir : candidate.case_sensitive_dirs) {
        lua_pushboolean(L, 1);
        lua_setfield(L, -2, dir.c_str());
    }
    lua_pushcclosure(L, cached_module_searcher, 4);
    lua_rawseti(L, -2, 2);  // Standard Lua file searcher; preload stays first.
    lua_pop(L, 2);
}
#else
preflight_result preflight_scripts(state&, const std::string&) {
    preflight_result out;
    out.errors.push_back({"Luminosa", "无 LuaJIT 构建，无法预检脚本"});
    return out;
}

void install_cached_modules(state&, const preflight_result&, const std::string&) {}
#endif

bool reload_root_is_case_sensitive(const preflight_result& candidate) {
#ifdef _WIN32
    return candidate.case_sensitive_dirs.contains("");
#else
    (void)candidate;
    return true;
#endif
}

} // namespace wag::script
