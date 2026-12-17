#include "splitter/scene/Scene.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "json/Json.hpp"

#include <cmath>
#include <vector>

namespace splitter::scene {

namespace {

using json::Value;

Value vec2(Vec2 v) {
    return Value{{"x", json::cleanFloat(v.x)}, {"y", json::cleanFloat(v.y)}};
}

Value vec3(Vec3 v) {
    return Value{
        {"x", json::cleanFloat(v.x)}, {"y", json::cleanFloat(v.y)}, {"z", json::cleanFloat(v.z)}};
}

/// Degrees for data files, rounded so 90 stays 90 after a trip through radians.
float cleanDegrees(float radians) {
    const float degrees = std::round(radiansToDegrees(radians) * 10000.0f) / 10000.0f;
    return degrees == 0.0f ? 0.0f : degrees; // no "-0.0" in files
}

Value writeField(const FieldInfo& field, void* c) {
    switch (field.type) {
    case FieldType::Bool:
        return field.get<bool>(c);
    case FieldType::Int:
        return field.get<int>(c);
    case FieldType::Float:
        return json::cleanFloat(field.get<float>(c));
    case FieldType::Angle:
        return json::cleanFloat(cleanDegrees(field.get<float>(c)));
    case FieldType::String:
        return field.get<std::string>(c);
    case FieldType::StringList:
        return field.get<std::vector<std::string>>(c);
    case FieldType::Vec2:
        return vec2(field.get<Vec2>(c));
    case FieldType::Vec3:
        return vec3(field.get<Vec3>(c));
    case FieldType::Rotation: {
        const Vec3 e = toEuler(field.get<Quat>(c));
        return Value{{"x", json::cleanFloat(cleanDegrees(e.x))},
                     {"y", json::cleanFloat(cleanDegrees(e.y))},
                     {"z", json::cleanFloat(cleanDegrees(e.z))}};
    }
    case FieldType::Color: {
        const auto& col = field.get<Color>(c);
        return Value{{"r", json::cleanFloat(col.r)},
                     {"g", json::cleanFloat(col.g)},
                     {"b", json::cleanFloat(col.b)},
                     {"a", json::cleanFloat(col.a)}};
    }
    case FieldType::Rect: {
        const auto& r = field.get<Rect>(c);
        return Value{{"x", json::cleanFloat(r.x)},
                     {"y", json::cleanFloat(r.y)},
                     {"w", json::cleanFloat(r.w)},
                     {"h", json::cleanFloat(r.h)}};
    }
    }
    return nullptr;
}

bool readFloat(const Value& v, float& out) {
    if (!v.is_number()) {
        return false;
    }
    out = v.get<float>();
    return true;
}

/// Reads named float members of an object; missing members keep their value.
bool readMembers(const Value& v, std::initializer_list<std::pair<const char*, float*>> members) {
    if (!v.is_object()) {
        return false;
    }
    for (const auto& [key, out] : members) {
        if (const auto it = v.find(key); it != v.end() && !readFloat(*it, *out)) {
            return false;
        }
    }
    return true;
}

bool readField(const FieldInfo& field, const Value& v, void* c) {
    switch (field.type) {
    case FieldType::Bool:
        if (!v.is_boolean())
            return false;
        field.get<bool>(c) = v.get<bool>();
        return true;
    case FieldType::Int:
        if (!v.is_number_integer())
            return false;
        field.get<int>(c) = v.get<int>();
        return true;
    case FieldType::Float:
        return readFloat(v, field.get<float>(c));
    case FieldType::Angle: {
        float degrees = 0.0f;
        if (!readFloat(v, degrees))
            return false;
        field.get<float>(c) = degreesToRadians(degrees);
        return true;
    }
    case FieldType::String:
        if (!v.is_string())
            return false;
        field.get<std::string>(c) = v.get<std::string>();
        return true;
    case FieldType::StringList: {
        if (!v.is_array())
            return false;
        std::vector<std::string> list;
        for (const auto& item : v) {
            if (!item.is_string())
                return false;
            list.push_back(item.get<std::string>());
        }
        field.get<std::vector<std::string>>(c) = std::move(list);
        return true;
    }
    case FieldType::Vec2: {
        auto& p = field.get<Vec2>(c);
        return readMembers(v, {{"x", &p.x}, {"y", &p.y}});
    }
    case FieldType::Vec3: {
        auto& p = field.get<Vec3>(c);
        return readMembers(v, {{"x", &p.x}, {"y", &p.y}, {"z", &p.z}});
    }
    case FieldType::Rotation: {
        auto& q = field.get<Quat>(c);
        const Vec3 current = toEuler(q);
        Vec3 degrees{radiansToDegrees(current.x), radiansToDegrees(current.y),
                     radiansToDegrees(current.z)};
        if (!readMembers(v, {{"x", &degrees.x}, {"y", &degrees.y}, {"z", &degrees.z}})) {
            return false;
        }
        q = Quat::fromEuler({degreesToRadians(degrees.x), degreesToRadians(degrees.y),
                             degreesToRadians(degrees.z)});
        return true;
    }
    case FieldType::Color: {
        auto& col = field.get<Color>(c);
        return readMembers(v, {{"r", &col.r}, {"g", &col.g}, {"b", &col.b}, {"a", &col.a}});
    }
    case FieldType::Rect: {
        auto& r = field.get<Rect>(c);
        return readMembers(v, {{"x", &r.x}, {"y", &r.y}, {"w", &r.w}, {"h", &r.h}});
    }
    }
    return false;
}

/// Checks a scene document against the registry before touching the world,
/// so a typo in a hand-edited file never leaves a half-loaded scene.
bool validate(const ComponentRegistry& registry, const Value& doc, std::string& error) {
    if (!doc.is_object() || !doc.contains("entities") || !doc["entities"].is_array()) {
        error = "scene needs an \"entities\" list";
        return false;
    }
    std::size_t index = 0;
    for (const auto& entity : doc["entities"]) {
        const std::string where = "entity " + std::to_string(index++);
        if (!entity.is_object()) {
            error = where + " is not an object";
            return false;
        }
        for (const auto& [key, value] : entity.items()) {
            if (key == "name") {
                if (!value.is_string()) {
                    error = where + ": \"name\" must be a string";
                    return false;
                }
                continue;
            }
            const ComponentInfo* info = registry.find(key);
            if (info == nullptr || key == "Name") {
                error = where + ": unknown component \"" + key + "\"";
                return false;
            }
            if (!value.is_object()) {
                error = where + ": \"" + key + "\" must be an object";
                return false;
            }
            for (const auto& [fieldName, fieldValue] : value.items()) {
                if (info->field(fieldName) == nullptr) {
                    error = where + ": " + key + " has no field \"" + fieldName + "\"";
                    return false;
                }
            }
        }
    }
    return true;
}

} // namespace

bool load(World& world, std::string_view text, std::string* error) {
    std::string message;
    auto fail = [&](std::string m) {
        if (error != nullptr) {
            *error = std::move(m);
        }
        return false;
    };
    const auto doc = json::parse(text, &message);
    if (!doc) {
        return fail(message);
    }
    if (!validate(world.registry(), *doc, message)) {
        return fail(message);
    }

    // Types are checked while applying; on failure, undo by destroying what we made.
    std::vector<Entity> created;
    std::size_t index = 0;
    for (const auto& entityDoc : (*doc)["entities"]) {
        const Entity e = entityDoc.contains("name")
                             ? world.create(entityDoc["name"].get<std::string>())
                             : world.create();
        created.push_back(e);
        for (const auto& [key, value] : entityDoc.items()) {
            if (key == "name") {
                continue;
            }
            const ComponentInfo* info = world.registry().find(key);
            void* component = info->getOrAdd(world, e);
            for (const auto& [fieldName, fieldValue] : value.items()) {
                const FieldInfo* field = info->field(fieldName);
                // Re-fetch: adding a component of the same type elsewhere may move it.
                component = info->get(world, e);
                if (!readField(*field, fieldValue, component)) {
                    for (const Entity c : created) {
                        world.destroy(c);
                    }
                    return fail("entity " + std::to_string(index) + ": " + key + "." + fieldName +
                                " has the wrong type");
                }
            }
        }
        ++index;
    }
    return true;
}

std::string save(const World& constWorld) {
    // Reading components through the registry needs a mutable world; nothing is modified.
    World& world = const_cast<World&>(constWorld);
    const ComponentRegistry& registry = world.registry();

    Value entities = Value::array();
    for (const Entity e : world.entities()) {
        Value entityDoc = Value::object();
        if (const auto name = world.nameOf(e); !name.empty()) {
            entityDoc["name"] = std::string(name);
        }
        for (const auto& info : registry.all()) {
            if (info->name == "Name") {
                continue;
            }
            void* component = info->get(world, e);
            if (component == nullptr) {
                continue;
            }
            // Only fields that differ from the defaults are written, so files stay short.
            const auto defaults = info->makeDefault();
            Value fields = Value::object();
            for (const auto& field : info->fields) {
                Value value = writeField(field, component);
                if (value != writeField(field, defaults.get())) {
                    fields[field.name] = std::move(value);
                }
            }
            entityDoc[info->name] = std::move(fields);
        }
        if (!entityDoc.empty()) {
            entities.push_back(std::move(entityDoc));
        }
    }
    Value doc = Value::object();
    doc["entities"] = std::move(entities);
    return json::write(doc);
}

} // namespace splitter::scene
