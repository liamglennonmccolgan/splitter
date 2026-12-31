// The `world`, `input`, `log`, and `require` APIs that every script sees.
//
// These are raw Lua C functions rather than NativeFunctions because they
// build and read tables. Each one validates its arguments by hand and reports
// errors through raise(), which runs only after every C++ object in the
// function has been destroyed (lua_error is a longjmp).
#include "script/ScriptImpl.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/platform/Input.hpp"

#include <string>
#include <vector>

namespace splitter {

namespace {

ScriptEngine::Impl& impl(lua_State* L) {
    return *static_cast<ScriptEngine::Impl*>(lua_touserdata(L, lua_upvalueindex(1)));
}

/// Raises a Lua error. Only call with no live C++ objects in the calling frame.
int raise(lua_State* L, const char* message) {
    lua_pushstring(L, message);
    return lua_error(L);
}

bool toEntity(lua_State* L, int index, Entity& out) {
    int ok = 0;
    const lua_Integer bits = lua_tointegerx(L, index, &ok);
    out = ok ? Entity::fromBits(static_cast<std::uint64_t>(bits)) : kNullEntity;
    return ok != 0;
}

void pushEntity(lua_State* L, Entity e) {
    if (e.valid()) {
        lua_pushinteger(L, static_cast<lua_Integer>(e.toBits()));
    } else {
        lua_pushnil(L);
    }
}

// --- Field conversion ------------------------------------------------------------

void setNumber(lua_State* L, const char* key, float value) {
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_setfield(L, -2, key);
}

/// Reads `t[key]` as a number into `out` if present. Returns false on a wrong type.
bool readNumberKey(lua_State* L, int table, const char* key, float& out) {
    const int type = lua_getfield(L, table, key);
    bool ok = true;
    if (type == LUA_TNUMBER) {
        out = static_cast<float>(lua_tonumber(L, -1));
    } else if (type != LUA_TNIL) {
        ok = false;
    }
    lua_pop(L, 1);
    return ok;
}

} // namespace

void pushVec2(lua_State* L, Vec2 v) {
    lua_createtable(L, 0, 2);
    setNumber(L, "x", v.x);
    setNumber(L, "y", v.y);
}

void pushVec3(lua_State* L, Vec3 v) {
    lua_createtable(L, 0, 3);
    setNumber(L, "x", v.x);
    setNumber(L, "y", v.y);
    setNumber(L, "z", v.z);
}

void pushQuat(lua_State* L, Quat q) {
    lua_createtable(L, 0, 4);
    setNumber(L, "x", q.x);
    setNumber(L, "y", q.y);
    setNumber(L, "z", q.z);
    setNumber(L, "w", q.w);
}

bool readVec2(lua_State* L, int index, Vec2& out) {
    index = lua_absindex(L, index);
    if (!lua_istable(L, index)) {
        return false;
    }
    return readNumberKey(L, index, "x", out.x) && readNumberKey(L, index, "y", out.y);
}

bool readVec3(lua_State* L, int index, Vec3& out) {
    index = lua_absindex(L, index);
    if (!lua_istable(L, index)) {
        return false;
    }
    return readNumberKey(L, index, "x", out.x) && readNumberKey(L, index, "y", out.y) &&
           readNumberKey(L, index, "z", out.z);
}

bool readQuat(lua_State* L, int index, Quat& out) {
    index = lua_absindex(L, index);
    if (!lua_istable(L, index)) {
        return false;
    }
    if (!readNumberKey(L, index, "x", out.x) || !readNumberKey(L, index, "y", out.y) ||
        !readNumberKey(L, index, "z", out.z) || !readNumberKey(L, index, "w", out.w)) {
        return false;
    }
    out = normalize(out);
    return true;
}

bool readColor(lua_State* L, int index, Color& out) {
    index = lua_absindex(L, index);
    if (!lua_istable(L, index)) {
        return false;
    }
    return readNumberKey(L, index, "r", out.r) && readNumberKey(L, index, "g", out.g) &&
           readNumberKey(L, index, "b", out.b) && readNumberKey(L, index, "a", out.a);
}

namespace {

/// One number by itself, others as a list.
void pushNumbers(lua_State* L, const std::vector<float>& numbers) {
    if (numbers.size() == 1) {
        lua_pushnumber(L, numbers.front());
        return;
    }
    lua_createtable(L, static_cast<int>(numbers.size()), 0);
    for (std::size_t i = 0; i < numbers.size(); ++i) {
        lua_pushnumber(L, numbers[i]);
        lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
    }
}

/// A number, a list of numbers, or a text.
bool readNamedValue(lua_State* L, int index, NamedValue& out) {
    index = lua_absindex(L, index);
    if (lua_type(L, index) == LUA_TNUMBER) {
        out = std::vector<float>{static_cast<float>(lua_tonumber(L, index))};
        return true;
    }
    if (lua_type(L, index) == LUA_TSTRING) {
        std::size_t len = 0;
        const char* s = lua_tolstring(L, index, &len);
        out = std::string(s, len);
        return true;
    }
    if (!lua_istable(L, index)) {
        return false;
    }
    std::vector<float> numbers;
    const auto n = static_cast<lua_Integer>(lua_rawlen(L, index));
    for (lua_Integer i = 1; i <= n; ++i) {
        const bool isNumber = lua_rawgeti(L, index, i) == LUA_TNUMBER;
        numbers.push_back(isNumber ? static_cast<float>(lua_tonumber(L, -1)) : 0.0f);
        lua_pop(L, 1);
        if (!isNumber) {
            return false;
        }
    }
    out = std::move(numbers);
    return true;
}

void pushField(lua_State* L, const FieldInfo& field, void* component) {
    switch (field.type) {
    case FieldType::Bool:
        lua_pushboolean(L, field.get<bool>(component) ? 1 : 0);
        break;
    case FieldType::Int:
        lua_pushinteger(L, field.get<int>(component));
        break;
    case FieldType::Float:
    case FieldType::Angle:
        lua_pushnumber(L, field.get<float>(component));
        break;
    case FieldType::String: {
        const auto& s = field.get<std::string>(component);
        lua_pushlstring(L, s.data(), s.size());
        break;
    }
    case FieldType::StringList: {
        const auto& list = field.get<std::vector<std::string>>(component);
        lua_createtable(L, static_cast<int>(list.size()), 0);
        for (std::size_t i = 0; i < list.size(); ++i) {
            lua_pushlstring(L, list[i].data(), list[i].size());
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        break;
    }
    case FieldType::Vec2: {
        const auto& v = field.get<Vec2>(component);
        lua_createtable(L, 0, 2);
        setNumber(L, "x", v.x);
        setNumber(L, "y", v.y);
        break;
    }
    case FieldType::Vec3:
        pushVec3(L, field.get<Vec3>(component));
        break;
    case FieldType::Rotation:
        pushQuat(L, field.get<Quat>(component));
        break;
    case FieldType::Color: {
        const auto& c = field.get<Color>(component);
        lua_createtable(L, 0, 4);
        setNumber(L, "r", c.r);
        setNumber(L, "g", c.g);
        setNumber(L, "b", c.b);
        setNumber(L, "a", c.a);
        break;
    }
    case FieldType::Rect: {
        const auto& r = field.get<Rect>(component);
        lua_createtable(L, 0, 4);
        setNumber(L, "x", r.x);
        setNumber(L, "y", r.y);
        setNumber(L, "w", r.w);
        setNumber(L, "h", r.h);
        break;
    }
    case FieldType::FloatList:
    case FieldType::AngleList: {
        const auto& list = field.get<std::vector<float>>(component);
        lua_createtable(L, static_cast<int>(list.size()), 0);
        for (std::size_t i = 0; i < list.size(); ++i) {
            lua_pushnumber(L, list[i]);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        break;
    }
    case FieldType::Vec2List: {
        const auto& list = field.get<std::vector<Vec2>>(component);
        lua_createtable(L, static_cast<int>(list.size()), 0);
        for (std::size_t i = 0; i < list.size(); ++i) {
            pushVec2(L, list[i]);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        break;
    }
    case FieldType::Vec3List: {
        const auto& list = field.get<std::vector<Vec3>>(component);
        lua_createtable(L, static_cast<int>(list.size()), 0);
        for (std::size_t i = 0; i < list.size(); ++i) {
            pushVec3(L, list[i]);
            lua_rawseti(L, -2, static_cast<lua_Integer>(i + 1));
        }
        break;
    }
    case FieldType::Named: {
        const auto& all = field.get<NamedValues>(component);
        lua_createtable(L, 0, static_cast<int>(all.size()));
        for (const auto& [name, value] : all) {
            if (const auto* text = std::get_if<std::string>(&value)) {
                lua_pushlstring(L, text->data(), text->size());
            } else {
                pushNumbers(L, std::get<std::vector<float>>(value));
            }
            lua_setfield(L, -2, name.c_str());
        }
        break;
    }
    }
}

void pushComponent(lua_State* L, const ComponentInfo& info, void* component) {
    lua_createtable(L, 0, static_cast<int>(info.fields.size()));
    for (const auto& field : info.fields) {
        pushField(L, field, component);
        lua_setfield(L, -2, field.name.c_str());
    }
}

/// Writes the Lua value at `index` into a field. Tables may be partial
/// ({x = 1} changes only x). Returns false if the value has the wrong type.
bool readField(lua_State* L, int index, const FieldInfo& field, void* component) {
    index = lua_absindex(L, index);
    switch (field.type) {
    case FieldType::Bool:
        if (!lua_isboolean(L, index))
            return false;
        field.get<bool>(component) = lua_toboolean(L, index) != 0;
        return true;
    case FieldType::Int: {
        int ok = 0;
        const lua_Integer v = lua_tointegerx(L, index, &ok);
        if (!ok)
            return false;
        field.get<int>(component) = static_cast<int>(v);
        return true;
    }
    case FieldType::Float:
    case FieldType::Angle:
        if (lua_type(L, index) != LUA_TNUMBER)
            return false;
        field.get<float>(component) = static_cast<float>(lua_tonumber(L, index));
        return true;
    case FieldType::String: {
        if (lua_type(L, index) != LUA_TSTRING)
            return false;
        std::size_t len = 0;
        const char* s = lua_tolstring(L, index, &len);
        field.get<std::string>(component).assign(s, len);
        return true;
    }
    case FieldType::StringList: {
        if (!lua_istable(L, index))
            return false;
        auto& list = field.get<std::vector<std::string>>(component);
        list.clear();
        const lua_Integer n = luaL_len(L, index);
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, i);
            std::size_t len = 0;
            const char* s = lua_type(L, -1) == LUA_TSTRING ? lua_tolstring(L, -1, &len) : nullptr;
            if (s != nullptr) {
                list.emplace_back(s, len);
            }
            lua_pop(L, 1);
            if (s == nullptr)
                return false;
        }
        return true;
    }
    case FieldType::Vec2: {
        if (!lua_istable(L, index))
            return false;
        auto& v = field.get<Vec2>(component);
        return readNumberKey(L, index, "x", v.x) && readNumberKey(L, index, "y", v.y);
    }
    case FieldType::Vec3:
        return readVec3(L, index, field.get<Vec3>(component));
    case FieldType::Rotation:
        return readQuat(L, index, field.get<Quat>(component));
    case FieldType::Color: {
        if (!lua_istable(L, index))
            return false;
        auto& c = field.get<Color>(component);
        return readNumberKey(L, index, "r", c.r) && readNumberKey(L, index, "g", c.g) &&
               readNumberKey(L, index, "b", c.b) && readNumberKey(L, index, "a", c.a);
    }
    case FieldType::Rect: {
        if (!lua_istable(L, index))
            return false;
        auto& r = field.get<Rect>(component);
        return readNumberKey(L, index, "x", r.x) && readNumberKey(L, index, "y", r.y) &&
               readNumberKey(L, index, "w", r.w) && readNumberKey(L, index, "h", r.h);
    }
    case FieldType::FloatList:
    case FieldType::AngleList: {
        if (!lua_istable(L, index))
            return false;
        auto& list = field.get<std::vector<float>>(component);
        list.clear();
        const auto n = static_cast<lua_Integer>(lua_rawlen(L, index));
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, i);
            const bool isNumber = lua_type(L, -1) == LUA_TNUMBER;
            if (isNumber) {
                list.push_back(static_cast<float>(lua_tonumber(L, -1)));
            }
            lua_pop(L, 1);
            if (!isNumber)
                return false;
        }
        return true;
    }
    case FieldType::Vec2List: {
        if (!lua_istable(L, index))
            return false;
        auto& list = field.get<std::vector<Vec2>>(component);
        list.clear();
        const auto n = static_cast<lua_Integer>(lua_rawlen(L, index));
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, i);
            Vec2 v;
            const bool ok = readVec2(L, -1, v);
            lua_pop(L, 1);
            if (!ok)
                return false;
            list.push_back(v);
        }
        return true;
    }
    case FieldType::Vec3List: {
        if (!lua_istable(L, index))
            return false;
        auto& list = field.get<std::vector<Vec3>>(component);
        list.clear();
        const auto n = static_cast<lua_Integer>(lua_rawlen(L, index));
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, i);
            Vec3 v;
            const bool ok = readVec3(L, -1, v);
            lua_pop(L, 1);
            if (!ok)
                return false;
            list.push_back(v);
        }
        return true;
    }
    case FieldType::Named: {
        if (!lua_istable(L, index))
            return false;
        NamedValues all;
        lua_pushnil(L);
        while (lua_next(L, index) != 0) {
            const bool ok = lua_type(L, -2) == LUA_TSTRING &&
                            readNamedValue(L, -1, all[std::string(lua_tostring(L, -2))]);
            lua_pop(L, 1);
            if (!ok) {
                lua_pop(L, 1);
                return false;
            }
        }
        field.get<NamedValues>(component) = std::move(all);
        return true;
    }
    }
    return false;
}

const ComponentInfo* componentArg(lua_State* L, int index) {
    if (lua_type(L, index) != LUA_TSTRING) {
        return nullptr;
    }
    const ScriptEngine::Impl& engine = impl(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, engine.componentsByName);
    lua_pushvalue(L, index);
    lua_rawget(L, -2);
    const auto* info = static_cast<const ComponentInfo*>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    if (info == nullptr) {
        // Components keep their address once registered, even if registered again.
        info = engine.world.registry().find(lua_tostring(L, index));
        if (info != nullptr) {
            lua_pushvalue(L, index);
            lua_pushlightuserdata(L, const_cast<ComponentInfo*>(info));
            lua_rawset(L, -3);
        }
    }
    lua_pop(L, 1);
    return info;
}

// --- world.* ------------------------------------------------------------------------

int worldFind(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    pushEntity(L, impl(L).world.findByName(name));
    return 1;
}

int worldName(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    const std::string_view name = impl(L).world.nameOf(e);
    lua_pushlstring(L, name.data(), name.size());
    return 1;
}

int worldAlive(lua_State* L) {
    Entity e;
    lua_pushboolean(L, toEntity(L, 1, e) && impl(L).world.alive(e) ? 1 : 0);
    return 1;
}

int worldSpawn(lua_State* L) {
    World& world = impl(L).world;
    const Entity e = lua_isstring(L, 1) ? world.create(lua_tostring(L, 1)) : world.create();
    pushEntity(L, e);
    return 1;
}

int worldDestroy(lua_State* L) {
    Entity e;
    if (toEntity(L, 1, e)) {
        impl(L).world.destroy(e);
    }
    return 0;
}

/// world.setParent(child, parent [, keepWorld]): parent nil makes it a root.
/// keepWorld (default true) leaves the child where it is; false takes its
/// current transform as relative to the parent. Returns false if refused.
int worldSetParent(lua_State* L) {
    Entity child;
    Entity parent;
    toEntity(L, 1, child);
    toEntity(L, 2, parent);
    const bool keepWorld = lua_isnoneornil(L, 3) || lua_toboolean(L, 3) != 0;
    lua_pushboolean(L, impl(L).world.setParent(child, parent, keepWorld) ? 1 : 0);
    return 1;
}

int worldParent(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    pushEntity(L, impl(L).world.parentOf(e));
    return 1;
}

int worldChildren(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    const auto& children = impl(L).world.childrenOf(e);
    lua_createtable(L, static_cast<int>(children.size()), 0);
    lua_Integer i = 1;
    for (const Entity child : children) {
        pushEntity(L, child);
        lua_rawseti(L, -2, i++);
    }
    return 1;
}

int worldUpdateTransforms(lua_State* L) {
    updateTransforms(impl(L).world);
    return 0;
}

int worldGet(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    const ComponentInfo* info = componentArg(L, 2);
    if (info == nullptr) {
        return raise(L, "world.get: unknown component name");
    }
    void* component = info->get(impl(L).world, e);
    if (component == nullptr) {
        lua_pushnil(L);
    } else {
        pushComponent(L, *info, component);
    }
    return 1;
}

int worldSet(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    World& world = impl(L).world;
    const ComponentInfo* info = componentArg(L, 2);
    if (info == nullptr) {
        return raise(L, "world.set: unknown component name");
    }
    if (!world.alive(e)) {
        return raise(L, "world.set: entity is not alive");
    }
    luaL_checktype(L, 3, LUA_TTABLE);
    void* component = info->getOrAdd(world, e);
    const FieldInfo* bad = nullptr;
    for (const auto& field : info->fields) {
        lua_getfield(L, 3, field.name.c_str());
        const bool present = !lua_isnil(L, -1);
        const bool ok = !present || readField(L, -1, field, component);
        lua_pop(L, 1);
        if (!ok) {
            bad = &field;
            break;
        }
    }
    if (bad != nullptr) {
        lua_pushfstring(L, "world.set: field '%s.%s' has the wrong type", info->name.c_str(),
                        bad->name.c_str());
        return lua_error(L);
    }
    return 0;
}

int worldHas(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    const ComponentInfo* info = componentArg(L, 2);
    lua_pushboolean(L, info != nullptr && info->get(impl(L).world, e) != nullptr ? 1 : 0);
    return 1;
}

int worldRemove(lua_State* L) {
    Entity e;
    toEntity(L, 1, e);
    if (const ComponentInfo* info = componentArg(L, 2)) {
        info->remove(impl(L).world, e);
    }
    return 0;
}

int worldEach(lua_State* L) {
    const ComponentInfo* info = componentArg(L, 1);
    if (info == nullptr) {
        return raise(L, "world.each: unknown component name");
    }
    World& world = impl(L).world;
    lua_newtable(L);
    lua_Integer n = 0;
    for (const Entity e : world.entities()) {
        if (info->get(world, e) != nullptr) {
            pushEntity(L, e);
            lua_rawseti(L, -2, ++n);
        }
    }
    return 1;
}

// --- input.* ------------------------------------------------------------------------

int inputDown(lua_State* L) {
    lua_pushboolean(L, impl(L).input.actionDown(luaL_checkstring(L, 1)) ? 1 : 0);
    return 1;
}
int inputPressed(lua_State* L) {
    lua_pushboolean(L, impl(L).input.actionPressed(luaL_checkstring(L, 1)) ? 1 : 0);
    return 1;
}
int inputReleased(lua_State* L) {
    lua_pushboolean(L, impl(L).input.actionReleased(luaL_checkstring(L, 1)) ? 1 : 0);
    return 1;
}
int inputAxis(lua_State* L) {
    const char* negative = luaL_checkstring(L, 1);
    const char* positive = luaL_checkstring(L, 2);
    lua_pushnumber(L, static_cast<lua_Number>(impl(L).input.actionAxis(negative, positive)));
    return 1;
}

int inputMouse(lua_State* L) {
    const Vec2 p = impl(L).input.mousePosition();
    lua_pushnumber(L, static_cast<lua_Number>(p.x));
    lua_pushnumber(L, static_cast<lua_Number>(p.y));
    return 2;
}

int inputMouseDelta(lua_State* L) {
    const Vec2 d = impl(L).input.mouseDelta();
    lua_pushnumber(L, static_cast<lua_Number>(d.x));
    lua_pushnumber(L, static_cast<lua_Number>(d.y));
    return 2;
}

int inputWheel(lua_State* L) {
    lua_pushnumber(L, static_cast<lua_Number>(impl(L).input.wheel()));
    return 1;
}

// --- globals --------------------------------------------------------------------------

int logMessage(lua_State* L) {
    const int n = lua_gettop(L);
    luaL_Buffer buffer;
    luaL_buffinit(L, &buffer);
    for (int i = 1; i <= n; ++i) {
        if (i > 1) {
            luaL_addchar(&buffer, ' ');
        }
        luaL_tolstring(L, i, nullptr);
        luaL_addvalue(&buffer);
    }
    luaL_pushresult(&buffer);
    log::info("[lua] {}", lua_tostring(L, -1));
    return 0;
}

/// Loads an asset file as a Lua chunk. Returns the chunk, or nil and a message;
/// it never raises, so no longjmp crosses the C++ objects here. `require` is
/// written in Lua on top of it (see kPrelude).
int loadAsset(lua_State* L) {
    const char* path = lua_tostring(L, 1);
    if (path == nullptr) {
        lua_pushnil(L);
        lua_pushliteral(L, "require: path must be a string");
        return 2;
    }
    const auto source = impl(L).assets.readText(path);
    if (!source) {
        lua_pushnil(L);
        lua_pushfstring(L, "require: cannot read '%s'", path);
        return 2;
    }
    const std::string chunkName = std::string("@") + path;
    if (luaL_loadbuffer(L, source->data(), source->size(), chunkName.c_str()) != LUA_OK) {
        lua_pushnil(L);
        lua_insert(L, -2); // nil, message
        return 2;
    }
    return 1;
}

/// Engine helpers written in Lua. Runs with (loadAsset, wrapper key) as arguments.
constexpr const char* kPrelude = R"lua(
local loadAsset = ...

local modules = {}
function require(path)
  local module = modules[path]
  if module == nil then
    local chunk, err = loadAsset(path)
    if not chunk then error(err, 2) end
    module = chunk()
    if module == nil then module = true end
    modules[path] = module
  end
  return module
end

-- Turns a raw native (returning ok, ...) into a function that raises on failure.
local function check(ok, ...)
  if not ok then error((...), 3) end
  return ...
end
return function(raw)
  return function(...) return check(raw(...)) end
end
)lua";

void setFunctions(lua_State* L, ScriptEngine::Impl& engine, const luaL_Reg* functions) {
    lua_pushlightuserdata(L, &engine);
    luaL_setfuncs(L, functions, 1);
}

} // namespace

void openEngineApi(ScriptEngine::Impl& engine) {
    lua_State* L = engine.L;
    lua_newtable(L);
    engine.componentsByName = luaL_ref(L, LUA_REGISTRYINDEX);

    static const luaL_Reg kWorld[] = {
        {"find", worldFind},
        {"name", worldName},
        {"alive", worldAlive},
        {"spawn", worldSpawn},
        {"destroy", worldDestroy},
        {"get", worldGet},
        {"set", worldSet},
        {"has", worldHas},
        {"remove", worldRemove},
        {"each", worldEach},
        {"setParent", worldSetParent},
        {"parent", worldParent},
        {"children", worldChildren},
        {"updateTransforms", worldUpdateTransforms},
        {nullptr, nullptr},
    };
    lua_newtable(L);
    setFunctions(L, engine, kWorld);
    lua_setglobal(L, "world");

    static const luaL_Reg kInput[] = {
        {"down", inputDown},   {"pressed", inputPressed}, {"released", inputReleased},
        {"axis", inputAxis},   {"mouse", inputMouse},     {"mouseDelta", inputMouseDelta},
        {"wheel", inputWheel}, {nullptr, nullptr},
    };
    lua_newtable(L);
    setFunctions(L, engine, kInput);
    lua_setglobal(L, "input");

    static const luaL_Reg kGlobals[] = {
        {"log", logMessage},
        {"print", logMessage},
        {nullptr, nullptr},
    };
    lua_pushglobaltable(L);
    setFunctions(L, engine, kGlobals);
    lua_pop(L, 1);

    // The prelude defines `require` and returns the native-function wrapper factory.
    if (luaL_loadstring(L, kPrelude) != LUA_OK) {
        log::error("Lua prelude failed to compile: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
        return;
    }
    lua_pushlightuserdata(L, &engine);
    lua_pushcclosure(L, &loadAsset, 1);
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        log::error("Lua prelude failed: {}", lua_tostring(L, -1));
        lua_pop(L, 1);
        return;
    }
    lua_setfield(L, LUA_REGISTRYINDEX, kWrapNativeKey);
}

} // namespace splitter
