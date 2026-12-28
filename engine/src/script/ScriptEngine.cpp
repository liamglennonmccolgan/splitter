#include "splitter/script/ScriptEngine.hpp"

#include "script/ScriptImpl.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "json/Json.hpp"

#include <algorithm>
#include <span>
#include <stdexcept>
#include <vector>

namespace splitter {

void registerScriptComponents(ComponentRegistry& registry) {
    registry.add<Script>("Script").field("path", &Script::path);
}

// --- ScriptCall -------------------------------------------------------------------

int ScriptCall::argCount() const {
    return lua_gettop(m_state);
}

bool ScriptCall::isTable(int index) const {
    return lua_istable(m_state, index);
}

bool ScriptCall::isNil(int index) const {
    return lua_isnoneornil(m_state, index);
}

bool ScriptCall::isNumber(int index) const {
    return lua_type(m_state, index) == LUA_TNUMBER;
}

bool ScriptCall::isBoolean(int index) const {
    return lua_type(m_state, index) == LUA_TBOOLEAN;
}

std::string ScriptCall::string(int index) {
    std::size_t length = 0;
    if (lua_type(m_state, index) != LUA_TSTRING) {
        fail("argument " + std::to_string(index) + " must be a string");
        return {};
    }
    const char* text = lua_tolstring(m_state, index, &length);
    return std::string(text, length);
}

double ScriptCall::number(int index) {
    int ok = 0;
    const lua_Number value = lua_tonumberx(m_state, index, &ok);
    if (!ok) {
        fail("argument " + std::to_string(index) + " must be a number");
    }
    return value;
}

bool ScriptCall::boolean(int index) {
    return lua_toboolean(m_state, index) != 0;
}

Entity ScriptCall::entity(int index) {
    int ok = 0;
    const lua_Integer bits = lua_tointegerx(m_state, index, &ok);
    if (!ok) {
        fail("argument " + std::to_string(index) + " must be an entity");
        return kNullEntity;
    }
    return Entity::fromBits(static_cast<std::uint64_t>(bits));
}

Vec2 ScriptCall::vec2(int index) {
    Vec2 v;
    if (!readVec2(m_state, index, v)) {
        fail("argument " + std::to_string(index) + " must be a vector {x, y}");
    }
    return v;
}

Vec3 ScriptCall::vec3(int index) {
    Vec3 v;
    if (!readVec3(m_state, index, v)) {
        fail("argument " + std::to_string(index) + " must be a vector {x, y, z}");
    }
    return v;
}

Color ScriptCall::color(int index) {
    Color c;
    if (!readColor(m_state, index, c)) {
        fail("argument " + std::to_string(index) + " must be a color {r, g, b, a}");
    }
    return c;
}

Quat ScriptCall::quat(int index) {
    Quat q;
    if (!readQuat(m_state, index, q)) {
        fail("argument " + std::to_string(index) + " must be a rotation {x, y, z, w}");
    }
    return q;
}

namespace {

/// Pushes options[key] and returns its absolute stack index, or 0 (nothing
/// pushed) when `index` is not a table or the field is nil.
int pushOption(lua_State* state, int index, const char* key) {
    if (lua_type(state, index) != LUA_TTABLE) {
        return 0;
    }
    if (lua_getfield(state, lua_absindex(state, index), key) == LUA_TNIL) {
        lua_pop(state, 1);
        return 0;
    }
    return lua_gettop(state);
}

} // namespace

std::optional<double> ScriptCall::optNumber(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    int ok = 0;
    const lua_Number value = lua_tonumberx(m_state, field, &ok);
    lua_pop(m_state, 1);
    if (!ok) {
        fail(std::string("option '") + key + "' must be a number");
        return std::nullopt;
    }
    return value;
}

std::optional<bool> ScriptCall::optBoolean(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    std::optional<bool> result;
    if (lua_type(m_state, field) == LUA_TBOOLEAN) {
        result = lua_toboolean(m_state, field) != 0;
    } else {
        fail(std::string("option '") + key + "' must be a boolean");
    }
    lua_pop(m_state, 1);
    return result;
}

std::optional<std::string> ScriptCall::optString(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    std::optional<std::string> result;
    if (lua_type(m_state, field) == LUA_TSTRING) {
        std::size_t length = 0;
        const char* text = lua_tolstring(m_state, field, &length);
        result = std::string(text, length);
    } else {
        fail(std::string("option '") + key + "' must be a string");
    }
    lua_pop(m_state, 1);
    return result;
}

std::optional<Vec2> ScriptCall::optVec2(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    Vec2 v;
    const bool ok = readVec2(m_state, field, v);
    lua_pop(m_state, 1);
    if (!ok) {
        fail(std::string("option '") + key + "' must be a vector {x, y}");
        return std::nullopt;
    }
    return v;
}
std::optional<Vec3> ScriptCall::optVec3(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    Vec3 v;
    const bool ok = readVec3(m_state, field, v);
    lua_pop(m_state, 1);
    if (!ok) {
        fail(std::string("option '") + key + "' must be a vector {x, y, z}");
        return std::nullopt;
    }
    return v;
}

std::optional<Color> ScriptCall::optColor(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    Color c;
    const bool ok = readColor(m_state, field, c);
    lua_pop(m_state, 1);
    if (!ok) {
        fail(std::string("option '") + key + "' must be a color {r, g, b, a}");
        return std::nullopt;
    }
    return c;
}

namespace {

/// Copies the list at `index` into `out`, which has one place for each item. Returns an
/// error to follow "argument 1 " or "option 'x' ", or an empty string. Reads raw, so no
/// metamethod can raise a Lua error past the C++ caller.
template <typename T> std::string readNumbers(lua_State* L, int index, std::span<T> out) {
    for (std::size_t i = 0; i < out.size(); ++i) {
        const int type = lua_rawgeti(L, index, static_cast<lua_Integer>(i + 1));
        out[i] = static_cast<T>(lua_tonumber(L, -1));
        lua_pop(L, 1);
        if (type != LUA_TNUMBER) {
            return "must be a list of numbers, but item " + std::to_string(i + 1) + " is a " +
                   lua_typename(L, type);
        }
    }
    return {};
}

std::string readNumbers(lua_State* L, int index, std::vector<double>& out) {
    if (!lua_istable(L, index)) {
        return "must be a list of numbers";
    }
    out.resize(static_cast<std::size_t>(lua_rawlen(L, index)));
    return readNumbers(L, index, std::span<double>(out));
}

template <typename T> std::string readExactly(lua_State* L, int index, std::span<T> out) {
    if (!lua_istable(L, index)) {
        return "must be a list of " + std::to_string(out.size()) + " numbers";
    }
    if (const auto length = lua_rawlen(L, index); length != out.size()) {
        return "must be a list of " + std::to_string(out.size()) + " numbers, but has " +
               std::to_string(length);
    }
    return readNumbers(L, index, out);
}

} // namespace

std::vector<double> ScriptCall::numbers(int index) {
    std::vector<double> out;
    if (const std::string error = readNumbers(m_state, index, out); !error.empty()) {
        fail("argument " + std::to_string(index) + " " + error);
        out.clear();
    }
    return out;
}

bool ScriptCall::numbers(int index, std::span<double> out) {
    const std::string error = readExactly(m_state, index, out);
    if (!error.empty()) {
        fail("argument " + std::to_string(index) + " " + error);
    }
    return error.empty();
}

bool ScriptCall::numbers(int index, std::span<float> out) {
    const std::string error = readExactly(m_state, index, out);
    if (!error.empty()) {
        fail("argument " + std::to_string(index) + " " + error);
    }
    return error.empty();
}

std::optional<std::vector<double>> ScriptCall::optNumbers(int index, const char* key) {
    const int field = pushOption(m_state, index, key);
    if (field == 0) {
        return std::nullopt;
    }
    std::vector<double> out;
    const std::string error = readNumbers(m_state, field, out);
    lua_pop(m_state, 1);
    if (!error.empty()) {
        fail(std::string("option '") + key + "' " + error);
        return std::nullopt;
    }
    return out;
}

std::vector<std::string> ScriptCall::strings(int index) {
    std::vector<std::string> out;
    if (!lua_istable(m_state, index)) {
        fail("argument " + std::to_string(index) + " must be a list of strings");
        return out;
    }
    const auto count = static_cast<std::size_t>(lua_rawlen(m_state, index));
    out.reserve(count);
    for (std::size_t i = 1; i <= count; ++i) {
        const int type = lua_rawgeti(m_state, index, static_cast<lua_Integer>(i));
        if (type == LUA_TSTRING) {
            std::size_t length = 0;
            const char* text = lua_tolstring(m_state, -1, &length);
            out.emplace_back(text, length);
        }
        lua_pop(m_state, 1);
        if (type != LUA_TSTRING) {
            fail("argument " + std::to_string(index) + " must be a list of strings, but item " +
                 std::to_string(i) + " is a " + lua_typename(m_state, type));
            return {};
        }
    }
    return out;
}

namespace {

constexpr int kMaxJsonDepth = 64;

/// Lua value at `index` as JSON. Returns false for values that are not data.
bool luaToJson(lua_State* L, int index, json::Value& out, int depth) {
    index = lua_absindex(L, index);
    switch (lua_type(L, index)) {
    case LUA_TBOOLEAN:
        out = lua_toboolean(L, index) != 0;
        return true;
    case LUA_TNUMBER:
        if (lua_isinteger(L, index)) {
            out = static_cast<std::int64_t>(lua_tointeger(L, index));
        } else {
            out = static_cast<double>(lua_tonumber(L, index));
        }
        return true;
    case LUA_TSTRING: {
        std::size_t length = 0;
        const char* text = lua_tolstring(L, index, &length);
        out = std::string(text, length);
        return true;
    }
    case LUA_TTABLE:
        break;
    default:
        return false;
    }
    if (depth >= kMaxJsonDepth) {
        throw std::runtime_error("table nested too deeply (or contains itself)");
    }
    // An array if its keys are exactly 1..n.
    const auto n = static_cast<lua_Integer>(lua_rawlen(L, index));
    lua_Integer keys = 0;
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        ++keys;
        lua_pop(L, 1);
    }
    if (n > 0 && keys == n) {
        out = json::Value::array();
        for (lua_Integer i = 1; i <= n; ++i) {
            lua_rawgeti(L, index, i);
            json::Value item;
            if (!luaToJson(L, -1, item, depth + 1)) {
                item = nullptr;
            }
            out.push_back(std::move(item));
            lua_pop(L, 1);
        }
        return true;
    }
    out = json::Value::object();
    lua_pushnil(L);
    while (lua_next(L, index) != 0) {
        std::string key;
        if (lua_type(L, -2) == LUA_TSTRING) {
            std::size_t length = 0;
            const char* text = lua_tolstring(L, -2, &length);
            key.assign(text, length);
        } else if (lua_type(L, -2) == LUA_TNUMBER) {
            lua_pushvalue(L, -2); // tostring on a copy, so lua_next keeps its key
            key = lua_tostring(L, -1);
            lua_pop(L, 1);
        }
        json::Value item;
        if (!key.empty() && luaToJson(L, -1, item, depth + 1)) {
            out[key] = std::move(item);
        }
        lua_pop(L, 1);
    }
    return true;
}

void pushJsonValue(lua_State* L, const json::Value& v) {
    if (v.is_boolean()) {
        lua_pushboolean(L, v.get<bool>() ? 1 : 0);
    } else if (v.is_number_integer()) {
        lua_pushinteger(L, static_cast<lua_Integer>(v.get<std::int64_t>()));
    } else if (v.is_number()) {
        lua_pushnumber(L, static_cast<lua_Number>(v.get<double>()));
    } else if (v.is_string()) {
        const auto& text = v.get_ref<const std::string&>();
        lua_pushlstring(L, text.data(), text.size());
    } else if (v.is_array()) {
        lua_createtable(L, static_cast<int>(v.size()), 0);
        lua_Integer i = 1;
        for (const auto& item : v) {
            pushJsonValue(L, item);
            lua_rawseti(L, -2, i++);
        }
    } else if (v.is_object()) {
        lua_createtable(L, 0, static_cast<int>(v.size()));
        for (const auto& [key, item] : v.items()) {
            if (item.is_null()) {
                continue;
            }
            pushJsonValue(L, item);
            lua_setfield(L, -2, key.c_str());
        }
    } else {
        lua_pushnil(L);
    }
}

} // namespace

std::vector<std::pair<std::string, std::variant<double, std::string>>>
ScriptCall::fields(int index) {
    std::vector<std::pair<std::string, std::variant<double, std::string>>> out;
    if (isNil(index)) {
        return out;
    }
    if (lua_type(m_state, index) != LUA_TTABLE) {
        fail("argument " + std::to_string(index) + " must be a table");
        return out;
    }
    const int table = lua_absindex(m_state, index);
    lua_pushnil(m_state);
    while (lua_next(m_state, table) != 0) {
        // Read a copy of the name: lua_tolstring would turn a number into text in place, and
        // lua_next could not go on from it.
        lua_pushvalue(m_state, -2);
        const std::string name =
            lua_tostring(m_state, -1) != nullptr ? lua_tostring(m_state, -1) : "";
        lua_pop(m_state, 1);
        const int type = lua_type(m_state, -1);
        if (name.empty() || (type != LUA_TNUMBER && type != LUA_TSTRING)) {
            fail("'" + name + "' must be a number or a string");
            lua_pop(m_state, 2);
            return out;
        }
        if (type == LUA_TNUMBER) {
            out.emplace_back(name, static_cast<double>(lua_tonumber(m_state, -1)));
        } else {
            std::size_t length = 0;
            const char* text = lua_tolstring(m_state, -1, &length);
            out.emplace_back(name, std::string(text, length));
        }
        lua_pop(m_state, 1);
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

std::string ScriptCall::json(int index) {
    json::Value value;
    try {
        if (!luaToJson(m_state, index, value, 0)) {
            value = nullptr;
        }
    } catch (const std::exception& e) {
        fail(std::string("argument ") + std::to_string(index) + ": " + e.what());
        return "null";
    }
    return json::write(value);
}

bool ScriptCall::pushJson(std::string_view text, std::string* error) {
    const auto value = json::parse(text, error);
    if (value) {
        pushJsonValue(m_state, *value);
    } else {
        lua_pushnil(m_state);
    }
    ++m_results;
    return value.has_value();
}

void ScriptCall::push(Vec2 value) {
    pushVec2(m_state, value);
    ++m_results;
}
void ScriptCall::push(Vec3 value) {
    pushVec3(m_state, value);
    ++m_results;
}
void ScriptCall::push(Quat value) {
    pushQuat(m_state, value);
    ++m_results;
}

void ScriptCall::push(double value) {
    lua_pushnumber(m_state, value);
    ++m_results;
}
void ScriptCall::push(bool value) {
    lua_pushboolean(m_state, value ? 1 : 0);
    ++m_results;
}
void ScriptCall::push(std::string_view value) {
    lua_pushlstring(m_state, value.data(), value.size());
    ++m_results;
}
void ScriptCall::push(Entity entity) {
    if (entity.valid()) {
        lua_pushinteger(m_state, static_cast<lua_Integer>(entity.toBits()));
    } else {
        lua_pushnil(m_state);
    }
    ++m_results;
}
void ScriptCall::push(const std::vector<Entity>& entities) {
    lua_createtable(m_state, static_cast<int>(entities.size()), 0);
    lua_Integer i = 1;
    for (const Entity e : entities) {
        lua_pushinteger(m_state, static_cast<lua_Integer>(e.toBits()));
        lua_rawseti(m_state, -2, i++);
    }
    ++m_results;
}
void ScriptCall::push(const std::vector<Vec2>& points) {
    lua_createtable(m_state, static_cast<int>(points.size()), 0);
    lua_Integer i = 1;
    for (const Vec2 p : points) {
        pushVec2(m_state, p);
        lua_rawseti(m_state, -2, i++);
    }
    ++m_results;
}
void ScriptCall::push(const std::vector<Vec3>& points) {
    lua_createtable(m_state, static_cast<int>(points.size()), 0);
    lua_Integer i = 1;
    for (const Vec3 p : points) {
        pushVec3(m_state, p);
        lua_rawseti(m_state, -2, i++);
    }
    ++m_results;
}

namespace {

template <typename T> void pushNumbers(lua_State* L, std::span<const T> numbers) {
    lua_createtable(L, static_cast<int>(numbers.size()), 0);
    lua_Integer i = 1;
    for (const T n : numbers) {
        lua_pushnumber(L, static_cast<lua_Number>(n));
        lua_rawseti(L, -2, i++);
    }
}

} // namespace

void ScriptCall::push(std::span<const double> numbers) {
    pushNumbers(m_state, numbers);
    ++m_results;
}
void ScriptCall::push(std::span<const float> numbers) {
    pushNumbers(m_state, numbers);
    ++m_results;
}
void ScriptCall::push(const std::vector<std::string>& strings) {
    pushList(strings.size(), [&](std::size_t i) { push(std::string_view(strings[i])); });
}
void ScriptCall::pushInteger(std::int64_t value) {
    lua_pushinteger(m_state, static_cast<lua_Integer>(value));
    ++m_results;
}

ScriptTable ScriptCall::pushTable() {
    return ScriptTable(*this, beginTable(0));
}

int ScriptCall::beginTable(std::size_t items) {
    // Lua gives a native function 20 free slots, which deep nesting could use up.
    lua_checkstack(m_state, 20);
    lua_createtable(m_state, static_cast<int>(items), 0);
    ++m_results;
    return lua_gettop(m_state);
}

void ScriptCall::keepOneResult(int before) {
    if (m_results == before) {
        pushNil();
    }
    lua_pop(m_state, m_results - before - 1);
    m_results = before;
}

void ScriptCall::storeItem(int table, std::size_t item, int before) {
    keepOneResult(before);
    lua_rawseti(m_state, table, static_cast<lua_Integer>(item + 1));
}

void ScriptCall::storeField(int table, const char* key, int before) {
    keepOneResult(before);
    lua_setfield(m_state, table, key);
}

void ScriptCall::pushNil() {
    lua_pushnil(m_state);
    ++m_results;
}

void ScriptCall::fail(std::string message) {
    if (!m_failed) {
        m_failed = true;
        m_error = std::move(message);
    }
}

// --- Native function trampoline ---------------------------------------------------

namespace {

/// Calls a NativeFunction and returns `true, results...` or `false, message`.
/// It never raises a Lua error itself: lua_error is a longjmp, and jumping
/// over C++ frames corrupts the heap on MSVC. The Lua wrapper made in
/// pushNative raises the error instead, from Lua code.
int nativeTrampoline(lua_State* L) {
    auto* fn = static_cast<NativeFunction*>(lua_touserdata(L, lua_upvalueindex(1)));
    ScriptCall call(L);
    (*fn)(call);
    if (call.failed()) {
        lua_pushboolean(L, 0);
        lua_pushlstring(L, call.errorMessage().data(), call.errorMessage().size());
        return 2;
    }
    const int results = call.resultCount();
    lua_pushboolean(L, 1);
    lua_insert(L, -(results + 1));
    return results + 1;
}

int traceback(lua_State* L) {
    const char* message = lua_tostring(L, 1);
    luaL_traceback(L, L, message != nullptr ? message : "(error object is not a string)", 1);
    return 1;
}

} // namespace

void pushNative(lua_State* L, NativeFunction* fn) {
    lua_getfield(L, LUA_REGISTRYINDEX, kWrapNativeKey);
    lua_pushlightuserdata(L, fn);
    lua_pushcclosure(L, &nativeTrampoline, 1);
    lua_call(L, 1, 1); // the wrapper never raises here, it only builds a closure
}

// --- Impl -------------------------------------------------------------------------

void ScriptEngine::Impl::reportError(const std::string& what, const char* message) {
    ++errors;
    log::error("Script error in {}: {}", what, message != nullptr ? message : "?");
}

bool ScriptEngine::Impl::call(int args, int results, std::string_view where,
                              std::string_view method) {
    const int base = lua_gettop(L) - args; // index of the function
    lua_pushcfunction(L, &traceback);
    lua_insert(L, base);
    const int status = lua_pcall(L, args, results, base);
    if (status != LUA_OK) {
        std::string what(where);
        if (!method.empty()) {
            what.append(":").append(method);
        }
        reportError(what, lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_remove(L, base); // the traceback handler
    return status == LUA_OK;
}

bool ScriptEngine::Impl::loadClass(const std::string& path) {
    const auto source = assets.readText(path);
    if (!source) {
        ++errors;
        return false;
    }
    const std::string chunkName = "@" + path;
    if (luaL_loadbuffer(L, source->data(), source->size(), chunkName.c_str()) != LUA_OK) {
        reportError(path, lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    if (!call(0, 1, path)) {
        return false;
    }
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        reportError(path, "a script file must return a table of functions");
        return false;
    }

    auto& entry = classes[path];
    if (entry.ref != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, entry.ref);
    }
    entry.ref = luaL_ref(L, LUA_REGISTRYINDEX);

    // Point existing instances at the new functions; their `self` state survives.
    for (auto& [bits, instance] : instances) {
        if (instance.path != path) {
            continue;
        }
        lua_rawgeti(L, LUA_REGISTRYINDEX, instance.ref);
        lua_newtable(L);
        lua_rawgeti(L, LUA_REGISTRYINDEX, entry.ref);
        lua_setfield(L, -2, "__index");
        lua_setmetatable(L, -2);
        lua_pop(L, 1);
        instance.failed = false;
    }

    if (entry.watch == 0) {
        entry.watch = assets.watch(path, [this, path] {
            if (loadClass(path)) {
                log::info("Reloaded script '{}'", path);
            }
        });
    }
    return true;
}

// --- ScriptEngine -------------------------------------------------------------------

ScriptEngine::ScriptEngine(World& world, Input& input, AssetManager& assets)
    : m_impl(std::make_unique<Impl>(world, input, assets)) {
    lua_State* L = luaL_newstate();
    m_impl->L = L;
    // Sandbox: no io, os, package, or debug libraries. Scripts reach files only
    // through require(), which reads from the assets folder.
    static const luaL_Reg kLibraries[] = {
        {LUA_GNAME, luaopen_base},        {LUA_TABLIBNAME, luaopen_table},
        {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
        {LUA_UTF8LIBNAME, luaopen_utf8},  {LUA_COLIBNAME, luaopen_coroutine},
    };
    for (const auto& lib : kLibraries) {
        luaL_requiref(L, lib.name, lib.func, 1);
        lua_pop(L, 1);
    }
    for (const char* unsafe : {"dofile", "loadfile"}) {
        lua_pushnil(L);
        lua_setglobal(L, unsafe);
    }
    openEngineApi(*m_impl);
    bindMath();
}

void ScriptEngine::bindMath() {
    bind("math3d", "euler", [](ScriptCall& call) {
        const Vec3 e{static_cast<float>(call.number(1)), static_cast<float>(call.number(2)),
                     call.isNil(3) ? 0.0f : static_cast<float>(call.number(3))};
        if (!call.failed()) {
            call.push(Quat::fromEuler(e));
        }
    });
    bind("math3d", "toEuler", [](ScriptCall& call) {
        const Vec3 e = toEuler(call.quat(1));
        if (!call.failed()) {
            call.push(static_cast<double>(e.x));
            call.push(static_cast<double>(e.y));
            call.push(static_cast<double>(e.z));
        }
    });
    bind("math3d", "rotate", [](ScriptCall& call) {
        const Quat q = call.quat(1);
        const Vec3 v = call.vec3(2);
        if (!call.failed()) {
            call.push(rotate(q, v));
        }
    });
    bind("math3d", "forward", [](ScriptCall& call) {
        const Quat q = call.quat(1);
        if (!call.failed()) {
            call.push(rotate(q, kForward));
        }
    });
    bind("math3d", "lookAt", [](ScriptCall& call) {
        const Vec3 from = call.vec3(1);
        const Vec3 to = call.vec3(2);
        if (!call.failed()) {
            call.push(Quat::lookRotation(to - from));
        }
    });
    bind("math3d", "multiply", [](ScriptCall& call) {
        const Quat a = call.quat(1);
        const Quat b = call.quat(2);
        if (!call.failed()) {
            call.push(a * b);
        }
    });
    bind("math3d", "inverse", [](ScriptCall& call) {
        const Quat q = call.quat(1);
        if (!call.failed()) {
            call.push(conjugate(q));
        }
    });
    bind("math3d", "slerp", [](ScriptCall& call) {
        const Quat a = call.quat(1);
        const Quat b = call.quat(2);
        const auto t = static_cast<float>(call.number(3));
        if (!call.failed()) {
            call.push(slerp(a, b, t));
        }
    });
    bind("math3d", "axisAngle", [](ScriptCall& call) {
        const Vec3 axis = call.vec3(1);
        const auto angle = static_cast<float>(call.number(2));
        if (!call.failed()) {
            call.push(Quat::axisAngle(axis, angle));
        }
    });
    bind("math3d", "between", [](ScriptCall& call) {
        const Vec3 from = call.vec3(1);
        const Vec3 to = call.vec3(2);
        if (!call.failed()) {
            call.push(Quat::between(from, to));
        }
    });
}

ScriptEngine::~ScriptEngine() {
    for (const auto& [path, entry] : m_impl->classes) {
        m_impl->assets.unwatch(entry.watch);
    }
    lua_close(m_impl->L);
}

lua_State* ScriptEngine::state() const {
    return m_impl->L;
}

std::size_t ScriptEngine::errorCount() const {
    return m_impl->errors;
}

void ScriptEngine::bind(std::string_view module, std::string_view name, NativeFunction fn) {
    lua_State* L = m_impl->L;
    m_impl->natives.push_back(std::make_unique<NativeFunction>(std::move(fn)));
    const std::string moduleName(module);
    const std::string functionName(name);
    if (lua_getglobal(L, moduleName.c_str()) != LUA_TTABLE) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setglobal(L, moduleName.c_str());
    }
    pushNative(L, m_impl->natives.back().get());
    lua_setfield(L, -2, functionName.c_str());
    lua_pop(L, 1);
}

bool ScriptEngine::run(std::string_view code, std::string_view chunkName) {
    lua_State* L = m_impl->L;
    const std::string name = "=" + std::string(chunkName);
    if (luaL_loadbuffer(L, code.data(), code.size(), name.c_str()) != LUA_OK) {
        m_impl->reportError(std::string(chunkName), lua_tostring(L, -1));
        lua_pop(L, 1);
        return false;
    }
    return m_impl->call(0, 0, std::string(chunkName));
}

namespace {

/// Pushes `self.method` and `self` for an event call, or returns false (nothing
/// pushed) if the script has not started, failed, or lacks the method.
bool pushEventMethod(ScriptEngine::Impl& impl, Entity target, const std::string& method,
                     std::string& where) {
    const auto it = impl.instances.find(target.toBits());
    if (it == impl.instances.end() || !it->second.started || it->second.failed) {
        return false;
    }
    lua_State* L = impl.L;
    lua_rawgeti(L, LUA_REGISTRYINDEX, it->second.ref);
    lua_getfield(L, -1, method.c_str());
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 2);
        return false;
    }
    lua_insert(L, -2); // function, self
    where = it->second.path + ":" + method;
    return true;
}

void markFailed(ScriptEngine::Impl& impl, Entity target) {
    if (const auto it = impl.instances.find(target.toBits()); it != impl.instances.end()) {
        it->second.failed = true;
    }
}

} // namespace

void ScriptEngine::send(Entity target, std::string_view method, Entity other) {
    std::string where;
    if (!pushEventMethod(*m_impl, target, std::string(method), where)) {
        return;
    }
    lua_pushinteger(m_impl->L, static_cast<lua_Integer>(other.toBits()));
    if (!m_impl->call(2, 0, where)) {
        markFailed(*m_impl, target);
    }
}

void ScriptEngine::send(Entity target, std::string_view method,
                        const std::vector<std::pair<std::string, std::string>>& event) {
    std::string where;
    if (!pushEventMethod(*m_impl, target, std::string(method), where)) {
        return;
    }
    lua_State* L = m_impl->L;
    lua_createtable(L, 0, static_cast<int>(event.size()));
    for (const auto& [key, value] : event) {
        lua_pushlstring(L, value.data(), value.size());
        lua_setfield(L, -2, key.c_str());
    }
    if (!m_impl->call(2, 0, where)) {
        markFailed(*m_impl, target);
    }
}

void ScriptEngine::sendJson(Entity target, std::string_view method, std::string_view json) {
    std::string where;
    const auto event = json::parse(json);
    if (!event || !pushEventMethod(*m_impl, target, std::string(method), where)) {
        return;
    }
    pushJsonValue(m_impl->L, *event);
    if (!m_impl->call(2, 0, where)) {
        markFailed(*m_impl, target);
    }
}

std::optional<std::string> ScriptEngine::saveState(Entity entity) {
    std::string where;
    if (!pushEventMethod(*m_impl, entity, "onSave", where)) {
        return std::nullopt;
    }
    lua_State* L = m_impl->L;
    if (!m_impl->call(1, 1, where)) {
        return std::nullopt;
    }
    std::optional<std::string> result;
    try {
        json::Value value;
        if (lua_type(L, -1) == LUA_TTABLE && luaToJson(L, -1, value, 0)) {
            result = json::write(value);
        }
    } catch (const std::exception& e) {
        log::error("{}: cannot save: {}", where, e.what());
    }
    lua_pop(L, 1);
    return result;
}

void ScriptEngine::restoreState(Entity entity, std::string json) {
    m_impl->restore[entity.toBits()] = std::move(json);
}

void ScriptEngine::reset() {
    for (auto& [bits, instance] : m_impl->instances) {
        luaL_unref(m_impl->L, LUA_REGISTRYINDEX, instance.ref);
    }
    m_impl->instances.clear();
    m_impl->restore.clear();
}

void ScriptEngine::update(float dt) {
    Impl& impl = *m_impl;
    lua_State* L = impl.L;
    World& world = impl.world;

    // Drop instances whose entity died or whose Script was removed or changed.
    for (auto it = impl.instances.begin(); it != impl.instances.end();) {
        const Entity e = Entity::fromBits(it->first);
        const Script* script = world.get<Script>(e);
        if (script == nullptr || script->path != it->second.path) {
            luaL_unref(L, LUA_REGISTRYINDEX, it->second.ref);
            it = impl.instances.erase(it);
        } else {
            ++it;
        }
    }

    // Snapshot: scripts may spawn or destroy entities while we iterate.
    const std::vector<Entity> scripted = world.query<Script>();
    for (const Entity e : scripted) {
        const Script* script = world.get<Script>(e);
        if (script == nullptr || script->path.empty()) {
            continue;
        }
        const std::uint64_t bits = e.toBits();
        auto [it, created] = impl.instances.try_emplace(bits);
        Impl::Instance& instance = it->second;
        if (created) {
            instance.path = script->path;
            if (!impl.classes.contains(instance.path) ||
                impl.classes[instance.path].ref == LUA_NOREF) {
                if (!impl.loadClass(instance.path)) {
                    instance.failed = true;
                }
            }
            lua_newtable(L); // self
            lua_pushinteger(L, static_cast<lua_Integer>(e.toBits()));
            lua_setfield(L, -2, "entity");
            lua_newtable(L); // metatable
            const auto cls = impl.classes.find(instance.path);
            if (cls != impl.classes.end()) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, cls->second.ref);
            } else {
                lua_newtable(L);
            }
            lua_setfield(L, -2, "__index");
            lua_setmetatable(L, -2);
            instance.ref = luaL_ref(L, LUA_REGISTRYINDEX);
        }
        if (instance.failed) {
            continue;
        }

        const ProfileScope scope(script->path);
        const char* method = instance.started ? "update" : "start";
        lua_rawgeti(L, LUA_REGISTRYINDEX, instance.ref);
        lua_getfield(L, -1, method);
        if (lua_isfunction(L, -1)) {
            lua_insert(L, -2); // function, self
            int args = 1;
            if (instance.started) {
                lua_pushnumber(L, static_cast<lua_Number>(dt));
                args = 2;
            }
            if (!impl.call(args, 0, instance.path, method)) {
                // Stop calling a broken script until its file changes.
                instance.failed = true;
                continue;
            }
        } else {
            lua_pop(L, 2);
        }
        // `instance` is still valid if the script made others be added; `it` may not be.
        const bool justStarted = !instance.started;
        instance.started = true;
        if (justStarted) {
            if (const auto r = impl.restore.find(bits); r != impl.restore.end()) {
                const std::string state = std::move(r->second);
                impl.restore.erase(r);
                std::string onLoad;
                if (pushEventMethod(impl, e, "onLoad", onLoad)) {
                    if (const auto value = json::parse(state)) {
                        pushJsonValue(L, *value);
                    } else {
                        lua_pushnil(L);
                    }
                    if (!impl.call(2, 0, onLoad)) {
                        instance.failed = true;
                    }
                }
            }
        }
    }
}

} // namespace splitter
