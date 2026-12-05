// =============================================================================
//  wag/script/trace.hpp
//
//  脚本错误现场：把 Lua 调用栈 + 源码行交给 error 层。
//
//  【为什么在 script 层】只有这里持有 lua_State；error 层只负责落盘。
//  【为什么不是完整 debug】seal_environment 只保留 debug.traceback；
//  本模块直接使用 Lua C API 的 lua_getstack/lua_getinfo，不依赖 debug 表。
// =============================================================================

#pragma once

#include <string_view>

struct lua_State;

namespace wag::script {

/// state::create 安装 / destroy 拆除。
void install_trace(lua_State* L) noexcept;
void detach_trace() noexcept;

/// 进入一次脚本边界前设置现场基础信息。
void begin_trace(std::string_view code, std::string_view hook,
                 std::string_view phase) noexcept;

/// 离开脚本边界时清掉现场。
void end_trace() noexcept;

/// 从当前 Lua 栈抓一次现场（error 层的 trace provider）。
void capture_current_trace() noexcept;

/// lua_pcall 的 errfunc：抓现场并原样返回错误对象。
int traceback_handler(lua_State* L) noexcept;

} // namespace wag::script
