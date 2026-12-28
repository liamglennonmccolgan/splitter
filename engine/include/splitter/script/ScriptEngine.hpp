#pragma once

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

struct lua_State;

namespace splitter {

class World;
class Input;
class AssetManager;
class ComponentRegistry;

/// Attaches a Lua script to an entity. The script file returns a table of
/// functions; each entity gets its own instance (`self`) of that table:
///
///     local Coin = {}
///     function Coin:start() self.spin = 0 end
///     function Coin:update(dt) self.spin = self.spin + dt end
///     return Coin
///
/// `self.entity` is the entity the script is attached to.
struct Script {
    /// Asset path of the script, e.g. "scripts/coin.lua".
    std::string path;
};

void registerScriptComponents(ComponentRegistry& registry);

class ScriptTable;

/// Argument and result access for a native function called from Lua.
/// Reading an argument of the wrong type records an error, which Lua raises
/// once the native function returns.
class ScriptCall {
public:
    explicit ScriptCall(lua_State* state) : m_state(state) {}

    [[nodiscard]] int argCount() const;
    /// Arguments are numbered from 1, as in Lua.
    std::string string(int index);
    double number(int index);
    bool boolean(int index);
    Entity entity(int index);
    /// A table {x, y}; missing keys are 0.
    Vec2 vec2(int index);
    /// A table {x, y, z}; missing keys are 0.
    Vec3 vec3(int index);
    /// A table {x, y, z, w}, normalized.
    Quat quat(int index);
    /// A table {r, g, b, a} with components 0 to 1; missing keys are 1.
    Color color(int index);
    /// A list of numbers, {1.5, 2, 3}, copied straight out of the Lua table: use it for
    /// matrices, samples, weights, and points of any dimension.
    std::vector<double> numbers(int index);
    /// The same for a list of exactly out.size() numbers, without allocating. Records an
    /// error and returns false for anything else.
    bool numbers(int index, std::span<double> out);
    bool numbers(int index, std::span<float> out);
    /// A list of strings.
    std::vector<std::string> strings(int index);
    [[nodiscard]] bool isNil(int index) const;
    [[nodiscard]] bool isNumber(int index) const;
    [[nodiscard]] bool isBoolean(int index) const;
    [[nodiscard]] bool isTable(int index) const;

    /// Fields of an options table at `index`, such as `{size = 32}`. nullopt
    /// when the argument is not a table or the field is missing; a field of
    /// the wrong type records an error.
    std::optional<double> optNumber(int index, const char* key);
    std::optional<std::string> optString(int index, const char* key);
    std::optional<bool> optBoolean(int index, const char* key);
    std::optional<Vec2> optVec2(int index, const char* key);
    std::optional<Vec3> optVec3(int index, const char* key);
    std::optional<Color> optColor(int index, const char* key);
    std::optional<std::vector<double>> optNumbers(int index, const char* key);
    /// Every field of a table that holds a number or a string, sorted by name. List items are
    /// named by their place: "1", "2". Records an error for other values; empty for no table.
    std::vector<std::pair<std::string, std::variant<double, std::string>>> fields(int index);
    /// The argument (a table, number, string, or boolean) as JSON text.
    /// Tables with keys 1..n become arrays, other tables objects; functions
    /// and other non-data values are left out. Records an error for
    /// tables nested more than 64 deep (or containing themselves).
    /// Goes through text, so it is for data that is stored or sent. It is far
    /// slower than numbers() and the opt...() functions.
    std::string json(int index);

    void push(double value);
    void push(bool value);
    /// Whole numbers stay integers in Lua: 3 rather than 3.0.
    template <std::integral T>
        requires(!std::same_as<T, bool>)
    void push(T value) {
        pushInteger(static_cast<std::int64_t>(value));
    }
    void push(std::string_view value);
    void push(const char* value) { push(std::string_view(value)); }
    void push(Entity entity);
    void push(Vec2 value);
    void push(Vec3 value);
    void push(Quat value);
    /// Pushes JSON text as Lua values (objects and arrays become tables).
    /// Pushes nil, fills `error`, and returns false if the text is not valid JSON. For text that
    /// already exists, such as a file: to return new values, pushTable() and pushList() are far
    /// faster.
    bool pushJson(std::string_view json, std::string* error = nullptr);
    /// An array of entities.
    void push(const std::vector<Entity>& entities);
    /// A list of {x, y} or {x, y, z} tables (paths, polygons).
    void push(const std::vector<Vec2>& points);
    void push(const std::vector<Vec3>& points);
    /// A list of numbers, copied straight into a Lua table. Takes vectors and arrays.
    void push(std::span<const double> numbers);
    void push(std::span<const float> numbers);
    void push(const std::vector<std::string>& strings);
    void pushNil();
    /// Pushes an empty table, to fill in through the returned ScriptTable.
    ScriptTable pushTable();
    /// A list of `count` items. `pushItem(i)`, with i from 0, pushes one item:
    ///
    ///     call.pushList(cells.size(), [&](std::size_t i) { call.push(cells[i].name); });
    template <std::invocable<std::size_t> F> void pushList(std::size_t count, F&& pushItem) {
        const int list = beginTable(count);
        for (std::size_t i = 0; i < count; ++i) {
            const int before = m_results;
            pushItem(i);
            storeItem(list, i, before);
        }
    }

    /// Raises a Lua error with this message after the native function returns.
    void fail(std::string message);

    [[nodiscard]] int resultCount() const { return m_results; }
    [[nodiscard]] bool failed() const { return m_failed; }
    [[nodiscard]] const std::string& errorMessage() const { return m_error; }

private:
    friend class ScriptTable;

    void pushInteger(std::int64_t value);
    /// Pushes a table with room for `items` and returns its stack index.
    int beginTable(std::size_t items);
    /// Leaves exactly one value above the `before` results there were (nil if there is none).
    void keepOneResult(int before);
    /// Moves the value on top into the table.
    void storeItem(int table, std::size_t item, int before);
    void storeField(int table, const char* key, int before);

    lua_State* m_state;
    int m_results = 0;
    bool m_failed = false;
    std::string m_error;
};

/// A table being returned to Lua, from ScriptCall::pushTable:
///
///     ScriptTable out = call.pushTable();
///     out.set("depth", depth);         // anything that ScriptCall::push takes
///     out.set("velocity", velocity);
///     out.set("cells", [&] { call.pushList(...); }); // or a function that pushes the value
///
/// Fill it in before pushing the next result.
class ScriptTable {
public:
    template <typename T> ScriptTable& set(const char* key, T&& value) {
        const int before = m_call.m_results;
        if constexpr (std::is_invocable_v<T&>) {
            value();
        } else {
            m_call.push(std::forward<T>(value));
        }
        m_call.storeField(m_table, key, before);
        return *this;
    }

private:
    friend class ScriptCall;
    ScriptTable(ScriptCall& call, int table) : m_call(call), m_table(table) {}

    ScriptCall& m_call;
    int m_table;
};

using NativeFunction = std::function<void(ScriptCall&)>;

/// Runs gameplay scripts in Lua 5.4.
///
/// Scripts see a small, sandboxed API (no file or OS access):
/// - `world`: find, name, alive, spawn, destroy, get, set, has, remove, each
/// - `input`: down, pressed, released, axis, mouse, mouseDelta, wheel
/// - `log(...)` and `print(...)` write to the engine log
/// - `require("scripts/util.lua")` loads another script from the assets folder
/// - `math3d`: euler, toEuler, rotate, lookAt, forward, multiply (b first, then a), inverse,
///   slerp, axisAngle, between (turns one direction to another) (vectors are {x, y, z}
///   tables, rotations are quaternions {x, y, z, w}, angles are radians)
/// Games and modules add more with bind(), e.g. `audio.play`.
/// Scripts reload automatically when their files change, keeping each
/// instance's `self` state.
class ScriptEngine {
public:
    ScriptEngine(World& world, Input& input, AssetManager& assets);
    ~ScriptEngine();
    ScriptEngine(const ScriptEngine&) = delete;
    ScriptEngine& operator=(const ScriptEngine&) = delete;

    /// Exposes `fn` to Lua as `module.name(...)`, creating the table if needed.
    void bind(std::string_view module, std::string_view name, NativeFunction fn);

    /// Runs a chunk of Lua code. Logs and returns false on error.
    bool run(std::string_view code, std::string_view chunkName = "chunk");

    /// Starts new script instances and calls `update(self, dt)` on each.
    /// The runtime calls this once per fixed simulation step.
    void update(float dt);

    /// Calls `method(self, other)` on the entity's script, if it has started
    /// and defines that method. Used for events such as `onContact`.
    void send(Entity target, std::string_view method, Entity other);
    /// Calls `method(self, event)` with `event` made from JSON text. Used for
    /// events with numbers and vectors, such as `onFluidEnter`.
    void sendJson(Entity target, std::string_view method, std::string_view json);
    /// The same with `event` a table of string fields, e.g.
    /// `{type = "click", id = "play"}`. Used for events such as `onUi`.
    void send(Entity target, std::string_view method,
              const std::vector<std::pair<std::string, std::string>>& event);

    /// Calls `self:onSave()` on the entity's script and returns the table it
    /// returned as JSON, or nullopt if it has no onSave or returned nothing.
    std::optional<std::string> saveState(Entity entity);
    /// After the entity's script next starts, calls `self:onLoad(state)` with
    /// this JSON (from saveState in an earlier run).
    void restoreState(Entity entity, std::string json);

    /// Drops every script instance (their `start` runs again next update).
    /// Call after replacing the world's contents, e.g. on scene reload.
    void reset();

    /// Number of script errors so far (each error is also logged).
    [[nodiscard]] std::size_t errorCount() const;

    /// The raw Lua state, for engine modules that bind richer APIs.
    [[nodiscard]] lua_State* state() const;

    struct Impl;

private:
    void bindMath();

    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
