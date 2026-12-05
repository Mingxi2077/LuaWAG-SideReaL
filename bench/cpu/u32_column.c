/* Optional benchmark module for the stock Lua 5.1 C interface. */
#include <float.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#if LUA_VERSION_NUM != 501 || !defined(LUA_NUMBER_DOUBLE)
#error "column needs the player's Lua 5.1 double-number API"
#endif

static const char column_type[] = "SideReaL.cpu-bench.u32";

typedef struct {
    uint32_t *values;
    int count;
} Column;

static Column check_column(lua_State *L, int arg)
{
    uint32_t *values = luaL_checkudata(L, arg, column_type);
    int count = (int)(lua_objlen(L, arg) / sizeof(*values));
    return (Column){values, count};
}

static Column check_operand(lua_State *L, int arg, int count)
{
    Column operand = check_column(L, arg);
    luaL_argcheck(L, operand.count == count, arg, "column length mismatch");
    return operand;
}

static bool is_u32(lua_Number value)
{
    // This range check also rejects NaN and infinities before the integer cast.
    return value >= 0 && value <= UINT32_MAX && (lua_Number)(uint32_t)value == value;
}

static uint32_t check_u32(lua_State *L, int arg)
{
    luaL_checktype(L, arg, LUA_TNUMBER);
    lua_Number value = lua_tonumber(L, arg);
    luaL_argcheck(L, is_u32(value), arg, "expected an integer in [0, 4294967295]");
    return (uint32_t)value;
}

static int check_index(lua_State *L, int arg, int count)
{
    uint32_t index = check_u32(L, arg);
    luaL_argcheck(L, index >= 1 && index <= (uint32_t)count, arg,
                  "column index out of range");
    return (int)index - 1;
}

static int column_new(lua_State *L)
{
    uint32_t count = check_u32(L, 1);
    // Lua 5.1 raw table indexing uses int keys.
    luaL_argcheck(L, count <= INT_MAX, 1, "column too long");
    uint64_t bytes = (uint64_t)count * sizeof(uint32_t);
    luaL_argcheck(L, bytes <= SIZE_MAX, 1, "column too large");
    void *values = lua_newuserdata(L, (size_t)bytes);
    memset(values, 0, (size_t)bytes);
    luaL_getmetatable(L, column_type);
    lua_setmetatable(L, -2);
    return 1;
}

static int column_get(lua_State *L)
{
    Column col = check_column(L, 1);
    int i = check_index(L, 2, col.count);
    lua_pushnumber(L, (lua_Number)col.values[i]);
    return 1;
}

static int column_set(lua_State *L)
{
    Column col = check_column(L, 1);
    int i = check_index(L, 2, col.count);
    col.values[i] = check_u32(L, 3);
    return 0;
}

static int column_upload(lua_State *L)
{
    Column col = check_column(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    // Scratch belongs to this module instance in this Lua state. Allocate before
    // reading any inputs; a failed conversion leaves the live column untouched.
    size_t bytes = (size_t)col.count * sizeof(uint32_t);
    if (!bytes) return 0;
    lua_rawgeti(L, lua_upvalueindex(1), 1);
    if (!lua_isuserdata(L, -1) || lua_objlen(L, -1) < bytes) {
        lua_pop(L, 1);
        lua_newuserdata(L, bytes);
        lua_pushvalue(L, -1);
        lua_rawseti(L, lua_upvalueindex(1), 1);
    }
    uint32_t *scratch = lua_touserdata(L, -1);
    for (int i = 0; i < col.count; ++i) {
        lua_rawgeti(L, 2, i + 1);
        lua_Number v = lua_tonumber(L, -1);
        if (lua_type(L, -1) != LUA_TNUMBER || !is_u32(v))
            return luaL_error(L, "column.upload: expected uint32 at table index %d", i + 1);
        scratch[i] = (uint32_t)v;
        lua_pop(L, 1);
    }
    memcpy(col.values, scratch, bytes);
    return 0;
}

static int column_download(lua_State *L)
{
    Column col = check_column(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    for (int i = 0; i < col.count; ++i) {
        lua_pushnumber(L, (lua_Number)col.values[i]);
        lua_rawseti(L, 2, i + 1);
    }
    return 0;
}

static int column_iota(lua_State *L)
{
    Column col = check_column(L, 1);
    for (int i = 0; i < col.count; ++i)
        col.values[i] = (uint32_t)i;
    return 0;
}

static int column_add(lua_State *L)
{
    Column out = check_column(L, 1);
    Column a = check_operand(L, 2, out.count);
    if (lua_type(L, 3) == LUA_TUSERDATA) {
        Column b = check_operand(L, 3, out.count);
        for (int i = 0; i < out.count; ++i)
            out.values[i] = a.values[i] + b.values[i];
    } else {
        uint32_t scalar = check_u32(L, 3);
        for (int i = 0; i < out.count; ++i)
            out.values[i] = a.values[i] + scalar;
    }
    return 0;
}

static int column_rem(lua_State *L)
{
    Column out = check_column(L, 1);
    Column a = check_operand(L, 2, out.count);
    uint32_t divisor = check_u32(L, 3);
    luaL_argcheck(L, divisor != 0, 3, "divisor must be positive");
    uint32_t mask = divisor - 1;
    if ((divisor & mask) == 0) {
        for (int i = 0; i < out.count; ++i)
            out.values[i] = a.values[i] & mask;
    } else {
        // m = floor(2^32/d). For x < 2^32, 0 <= x/d - x*m/2^32 < 1.
        // The estimated quotient is exact or one low, so one correction suffices.
        uint32_t reciprocal = (uint32_t)((UINT64_C(1) << 32) / divisor);
        for (int i = 0; i < out.count; ++i) {
            uint32_t x = a.values[i];
            uint32_t q = (uint32_t)(((uint64_t)x * reciprocal) >> 32);
            uint32_t r = x - q * divisor;
            out.values[i] = r >= divisor ? r - divisor : r;
        }
    }
    return 0;
}

static int column_add_if(lua_State *L)
{
    Column out = check_column(L, 1);
    Column base = check_operand(L, 2, out.count);
    Column selector = check_operand(L, 3, out.count);
    uint32_t match = check_u32(L, 4);
    uint32_t delta = check_u32(L, 5);
    for (int i = 0; i < out.count; ++i)
        out.values[i] = base.values[i] + (selector.values[i] == match ? delta : 0u);
    return 0;
}

static int column_match_indices(lua_State *L)
{
    Column col = check_column(L, 1);
    uint32_t match = check_u32(L, 2);
    luaL_checktype(L, 3, LUA_TTABLE);
    int found = 0;
    for (int i = 0; i < col.count; ++i) {
        if (col.values[i] == match) {
            lua_pushinteger(L, i + 1);
            lua_rawseti(L, 3, ++found);
        }
    }
    lua_pushinteger(L, found);
    return 1;
}

static int column_sub_from(lua_State *L)
{
    Column out = check_column(L, 1);
    uint32_t scalar = check_u32(L, 2);
    Column col = check_operand(L, 3, out.count);
    for (int i = 0; i < out.count; ++i)
        out.values[i] = scalar - col.values[i];
    return 0;
}


static void pack_f32_le(unsigned char *dst, uint32_t value)
{
    _Static_assert(CHAR_BIT == 8 && sizeof(float) == 4 && FLT_RADIX == 2 &&
                   FLT_MANT_DIG == 24 && FLT_MIN_EXP == -125 && FLT_MAX_EXP == 128,
                   "packed XY needs IEEE binary32");
    float f = (float)(lua_Number)value;
    uint32_t bits;
    memcpy(&bits, &f, sizeof(bits));
    dst[0] = (unsigned char)bits;
    dst[1] = (unsigned char)(bits >> 8);
    dst[2] = (unsigned char)(bits >> 16);
    dst[3] = (unsigned char)(bits >> 24);
}

static int column_pack_xy(lua_State *L)
{
    luaL_checktype(L, 1, LUA_TUSERDATA);
    luaL_checktype(L, 2, LUA_TUSERDATA);
    Column x = check_column(L, 1);
    Column y = check_column(L, 2);
    uint32_t count;
    if (lua_isnoneornil(L, 3)) {
        luaL_argcheck(L, y.count == x.count, 2, "column length mismatch");
        count = (uint32_t)x.count;
    } else {
        count = check_u32(L, 3);
        luaL_argcheck(L, count <= (uint32_t)x.count && count <= (uint32_t)y.count,
                      3, "packed prefix exceeds a column");
    }
    if (!count) {
        lua_pushliteral(L, "");
        return 1;
    }
    const uint64_t size = (uint64_t)count * 8;
    luaL_argcheck(L, size <= SIZE_MAX && size <= INT_MAX, 3, "packed string too large");
    const size_t bytes = (size_t)size;

    // Keep scratch on this call's stack until Lua owns the string. A finalizer
    // reentering pack_xy during allocation cannot overwrite a checked-out buffer.
    const int slot = lua_upvalueindex(1);
    lua_pushvalue(L, slot);
    lua_pushnil(L);
    lua_replace(L, slot);
    if (lua_objlen(L, -1) < bytes) {
        lua_pop(L, 1);
        lua_newuserdata(L, bytes);
    }
    unsigned char *scratch = lua_touserdata(L, -1);
    unsigned char *dst = scratch;
    for (uint32_t i = 0; i < count; ++i, dst += 8) {
        pack_f32_le(dst, x.values[i]);
        pack_f32_le(dst + 4, y.values[i]);
    }
    lua_pushlstring(L, (const char *)scratch, bytes);
    lua_insert(L, -2);
    lua_replace(L, slot);
    return 1;
}


__declspec(dllexport) int luaopen_column(lua_State *L)
{
    static const luaL_Reg functions[] = {
        {"new", column_new}, {"get", column_get}, {"set", column_set},
        {"download", column_download},
        {"match_indices", column_match_indices}, {"sub_from", column_sub_from},
        {"iota", column_iota}, {"add", column_add}, {"rem", column_rem},
        {"add_if", column_add_if}, {NULL, NULL}
    };
    if (luaL_newmetatable(L, column_type)) {
        lua_pushstring(L, column_type);
        lua_setfield(L, -2, "__metatable");
    }
    lua_pop(L, 1);
    lua_newtable(L);
    luaL_register(L, NULL, functions);
    lua_pushnil(L);
    lua_pushcclosure(L, column_pack_xy, 1);
    lua_setfield(L, -2, "pack_xy");
    lua_createtable(L, 1, 0);
    lua_pushcclosure(L, column_upload, 1);
    lua_setfield(L, -2, "upload");
    return 1;
}
