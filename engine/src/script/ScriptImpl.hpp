#pragma once
// Private: shared between ScriptEngine.cpp and LuaBindings.cpp.

#include "splitter/assets/AssetManager.hpp"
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
    std::map<std::uint64_t, Instance> instances;

    /// lua_pcall with a traceback. Pops the function and args; on success
    /// leaves `results` values, on failure logs and leaves nothing.
    bool call(int args, int results, const std::string& what);
    /// Loads (or reloads) a script file and stores the table it returns.
    bool loadClass(const std::string& path);
    void reportError(const std::string& what, const char* message);
};

/// Installs the `world`, `input`, `log`, and `require` globals.
void openEngineApi(ScriptEngine::Impl& impl);

/// Pushes a value that the native-function trampoline will call with `fn`.
void pushNative(lua_State* L, NativeFunction* fn);

} // namespace splitter
