#pragma once
// Private: shared between ScriptEngine.cpp and LuaBindings.cpp.

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Math3D.hpp"
#include "splitter/script/ScriptEngine.hpp"

// Lua is compiled as C, so its headers need C linkage.
extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace splitter {

struct ScriptEngine::Impl {
    Impl(World& w, Input& i, AssetManager& a) : world(w), input(i), assets(a) {}

    World& world;
    Input& input;
    AssetManager& assets;
    lua_State* L = nullptr;
    std::vector<std::unique_ptr<NativeFunction>> natives;
    std::size_t errors = 0;
    /// Registry reference to a table from component names to their ComponentInfo. Lua
    /// compares interned strings by address, so this beats the registry's own lookup.
    int componentsByName = LUA_NOREF;

    /// A loaded script file: the table it returned, kept in the Lua registry.
    struct ScriptClass {
        int ref = LUA_NOREF;
        AssetManager::WatchId watch = 0;
    };
    std::map<std::string, ScriptClass> classes;

    /// One entity's `self` table.
    struct Instance {
        int ref = LUA_NOREF;
        std::string path;
        bool started = false;
        bool failed = false;
    };
    /// References stay valid while others are added; iterators do not.
    std::unordered_map<std::uint64_t, Instance> instances;
    /// State from a saved game, handed to `onLoad` once the entity's script starts.
    std::map<std::uint64_t, std::string> restore;

    /// lua_pcall with a traceback. Pops the function and args; on success
    /// leaves `results` values, on failure logs and leaves nothing. Errors name
    /// `where`, or `where:method`; it is only put together when there is one, because
    /// this runs for every script on every step.
    bool call(int args, int results, std::string_view where, std::string_view method = {});
    /// Loads (or reloads) a script file and stores the table it returns.
    bool loadClass(const std::string& path);
    void reportError(const std::string& what, const char* message);
};

/// Vec3 is the Lua table {x, y, z}; Quat is {x, y, z, w}.
void pushVec2(lua_State* L, Vec2 v);
void pushVec3(lua_State* L, Vec3 v);
void pushQuat(lua_State* L, Quat q);
/// Reads a (possibly partial) table into `out`. False on a wrong type.
bool readVec2(lua_State* L, int index, Vec2& out);
bool readVec3(lua_State* L, int index, Vec3& out);
bool readQuat(lua_State* L, int index, Quat& out);
/// A table {r, g, b, a}; missing keys keep their value in `out`.
bool readColor(lua_State* L, int index, Color& out);

/// Installs the `world`, `input`, `log`, and `require` globals.
void openEngineApi(ScriptEngine::Impl& impl);

/// Registry key of the Lua function that wraps raw native functions.
inline constexpr const char* kWrapNativeKey = "splitter.wrapNative";

/// Pushes a Lua function that calls `fn`. Errors from `fn` (ScriptCall::fail)
/// are raised by Lua code in the wrapper, never by lua_error from C++.
void pushNative(lua_State* L, NativeFunction* fn);

} // namespace splitter
