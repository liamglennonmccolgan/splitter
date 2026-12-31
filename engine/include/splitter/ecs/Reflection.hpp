#pragma once

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/NamedValues.hpp"
#include "splitter/ecs/World.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace splitter {

/// The field types that scene files, scripts, and the editor understand.
/// Adding a type means teaching scene/SceneSerializer.cpp and
/// script/LuaBindings.cpp how to read and write it.
enum class FieldType {
    Bool,
    Int,
    Float,
    /// A float stored in radians in code, written in degrees in data files.
    Angle,
    String,
    StringList,
    Vec2,
    Vec3,
    /// A Quat in code; Euler angles in degrees ({"x": pitch, "y": yaw, "z": roll})
    /// in data files, so people can read and edit them.
    Rotation,
    Color,
    Rect,
    /// A list of floats (`std::vector<float>`), an array in data files and Lua.
    FloatList,
    /// A list of angles: radians in code, degrees in data files.
    AngleList,
    /// Lists of points (`std::vector<Vec2>`, `std::vector<Vec3>`).
    Vec2List,
    Vec3List,
    /// Settings by name (`NamedValues`): an object of numbers, lists of numbers, and texts.
    Named,
};

/// Maps a C++ member type to its FieldType. Angle is opt-in at registration.
template <typename T> constexpr FieldType fieldTypeOf() {
    if constexpr (std::is_same_v<T, bool>) {
        return FieldType::Bool;
    } else if constexpr (std::is_same_v<T, int>) {
        return FieldType::Int;
    } else if constexpr (std::is_same_v<T, float>) {
        return FieldType::Float;
    } else if constexpr (std::is_same_v<T, std::string>) {
        return FieldType::String;
    } else if constexpr (std::is_same_v<T, std::vector<std::string>>) {
        return FieldType::StringList;
    } else if constexpr (std::is_same_v<T, Vec2>) {
        return FieldType::Vec2;
    } else if constexpr (std::is_same_v<T, Vec3>) {
        return FieldType::Vec3;
    } else if constexpr (std::is_same_v<T, Quat>) {
        return FieldType::Rotation;
    } else if constexpr (std::is_same_v<T, Color>) {
        return FieldType::Color;
    } else if constexpr (std::is_same_v<T, Rect>) {
        return FieldType::Rect;
    } else if constexpr (std::is_same_v<T, std::vector<float>>) {
        return FieldType::FloatList;
    } else if constexpr (std::is_same_v<T, std::vector<Vec2>>) {
        return FieldType::Vec2List;
    } else if constexpr (std::is_same_v<T, std::vector<Vec3>>) {
        return FieldType::Vec3List;
    } else if constexpr (std::is_same_v<T, NamedValues>) {
        return FieldType::Named;
    } else {
        static_assert(sizeof(T) == 0, "unsupported component field type");
    }
}

/// One reflected field: its name in data files and a way to reach it.
struct FieldInfo {
    std::string name;
    FieldType type = FieldType::Int;
    /// Returns the address of this field inside a component instance.
    std::function<void*(void* component)> access;

    template <typename T> T& get(void* component) const {
        return *static_cast<T*>(access(component));
    }
};

/// Everything the engine needs to handle a component type without knowing it
/// at compile time: its name, fields, and type-erased world operations.
struct ComponentInfo {
    std::string name;
    std::vector<FieldInfo> fields;
    /// Returns the component on `entity`, or nullptr.
    std::function<void*(World&, Entity)> get;
    /// Adds a default-constructed component if missing; returns it either way.
    std::function<void*(World&, Entity)> getOrAdd;
    std::function<void(World&, Entity)> remove;
    /// A default-constructed instance, used to tell which fields were changed.
    std::function<std::shared_ptr<void>()> makeDefault;

    [[nodiscard]] const FieldInfo* field(std::string_view fieldName) const;
};

/// Builder returned by ComponentRegistry::add, for chaining field declarations.
template <typename C> class ComponentBuilder {
public:
    explicit ComponentBuilder(ComponentInfo& info) : m_info(info) {}

    template <typename T> ComponentBuilder& field(std::string name, T C::*member) {
        return addField(std::move(name), fieldTypeOf<T>(), member);
    }

    /// A float member holding radians, written to data files in degrees.
    ComponentBuilder& angle(std::string name, float C::*member) {
        return addField(std::move(name), FieldType::Angle, member);
    }

    /// A float list holding radians, written to data files in degrees.
    ComponentBuilder& angles(std::string name, std::vector<float> C::*member) {
        return addField(std::move(name), FieldType::AngleList, member);
    }

private:
    template <typename T>
    ComponentBuilder& addField(std::string name, FieldType type, T C::*member) {
        FieldInfo info;
        info.name = std::move(name);
        info.type = type;
        info.access = [member](void* component) -> void* {
            return &(static_cast<C*>(component)->*member);
        };
        m_info.fields.push_back(std::move(info));
        return *this;
    }

    ComponentInfo& m_info;
};

/// Name-to-metadata table for components. Registration order is the order
/// components appear in saved scene files.
///
///     registry.add<Velocity>("Velocity")
///         .field("linear", &Velocity::linear)
///         .angle("spin", &Velocity::spin);
class ComponentRegistry {
public:
    template <typename C> ComponentBuilder<C> add(std::string name) {
        ComponentInfo info;
        info.name = name;
        info.get = [](World& world, Entity e) -> void* { return world.get<C>(e); };
        info.getOrAdd = [](World& world, Entity e) -> void* {
            if (C* existing = world.get<C>(e)) {
                return existing;
            }
            return &world.add<C>(e);
        };
        info.remove = [](World& world, Entity e) { world.remove<C>(e); };
        info.makeDefault = [] { return std::shared_ptr<void>(std::make_shared<C>()); };
        auto& stored = insert(std::move(info));
        return ComponentBuilder<C>(stored);
    }

    /// Looks up a component by its registered name.
    [[nodiscard]] const ComponentInfo* find(std::string_view name) const;
    /// All components in registration order.
    [[nodiscard]] const std::vector<std::unique_ptr<ComponentInfo>>& all() const {
        return m_components;
    }

private:
    ComponentInfo& insert(ComponentInfo info);

    std::vector<std::unique_ptr<ComponentInfo>> m_components;
    std::map<std::string, ComponentInfo*, std::less<>> m_byName;
};

} // namespace splitter
