#include "splitter/scene/Scene.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "json/Json.hpp"

#include <cmath>
#include <map>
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

/// Checks one entity object against the registry. `null` for a component
/// means "remove it" (an instance taking something away from its prefab).
bool validateEntity(const ComponentRegistry& registry, const Value& entity,
                    const std::string& where, std::string& error) {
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
        if (value.is_null() && key != "Prefab") {
            continue;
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
    return true;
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
        if (!validateEntity(registry, entity, "entity " + std::to_string(index++), error)) {
            return false;
        }
    }
    return true;
}

/// The prefab path an entity object refers to, or empty.
std::string prefabPathOf(const Value& entity) {
    if (!entity.contains("Prefab")) {
        return {};
    }
    const Value& prefab = entity["Prefab"];
    if (!prefab.is_object() || !prefab.contains("path") || !prefab["path"].is_string()) {
        return {};
    }
    return prefab["path"].get<std::string>();
}

/// Applies entity objects (with their prefabs) to entities. Shared by
/// scene loading, prefab instancing, and the prefab baseline used when saving.
class Applier {
public:
    Applier(const ComponentRegistry& registry, const LoadOptions& options)
        : m_registry(registry), m_options(options) {}

    /// Parsed and validated prefab, or null with error() set.
    const Value* prefab(const std::string& path) {
        if (const auto it = m_cache.find(path); it != m_cache.end()) {
            return &it->second;
        }
        if (!m_options.prefabs) {
            m_error = "prefab \"" + path + "\" used, but prefabs cannot be read here";
            return nullptr;
        }
        const auto text = m_options.prefabs(path);
        if (!text) {
            m_error = "cannot read prefab \"" + path + "\"";
            return nullptr;
        }
        std::string message;
        auto doc = json::parse(*text, &message);
        if (!doc) {
            m_error = path + ": " + message;
            return nullptr;
        }
        if (!validateEntity(m_registry, *doc, path, message)) {
            m_error = message;
            return nullptr;
        }
        if (m_options.prefabsUsed != nullptr) {
            m_options.prefabsUsed->push_back(path);
        }
        return &m_cache.emplace(path, std::move(*doc)).first->second;
    }

    /// Applies `doc` to `e`: first its prefab (recursively, so prefabs can be
    /// variants of other prefabs), then its own name and components.
    bool apply(World& world, Entity e, const Value& doc, const std::string& where, int depth = 0) {
        if (const std::string path = prefabPathOf(doc); !path.empty()) {
            if (depth >= kMaxDepth) {
                m_error = where + ": prefabs nest too deeply (a prefab may include itself)";
                return false;
            }
            const Value* base = prefab(path);
            if (base == nullptr || !apply(world, e, *base, path, depth + 1)) {
                return false;
            }
        }
        if (doc.contains("name")) {
            world.add<Name>(e, Name{doc["name"].get<std::string>()});
        }
        for (const auto& [key, value] : doc.items()) {
            if (key == "name") {
                continue;
            }
            const ComponentInfo* info = m_registry.find(key);
            if (value.is_null()) {
                info->remove(world, e);
                continue;
            }
            info->getOrAdd(world, e);
            for (const auto& [fieldName, fieldValue] : value.items()) {
                const FieldInfo* field = info->field(fieldName);
                // Re-fetch: adding a component of the same type elsewhere may move it.
                if (!readField(*field, fieldValue, info->get(world, e))) {
                    m_error = where + ": " + key + "." + fieldName + " has the wrong type";
                    return false;
                }
            }
        }
        return true;
    }

    [[nodiscard]] const std::string& error() const { return m_error; }

private:
    static constexpr int kMaxDepth = 16;
    const ComponentRegistry& m_registry;
    const LoadOptions& m_options;
    std::map<std::string, Value> m_cache;
    std::string m_error;
};

/// Fields of `component` that differ from `baseline`, as a JSON object.
Value changedFields(const ComponentInfo& info, void* component, void* baseline) {
    Value fields = Value::object();
    for (const auto& field : info.fields) {
        Value value = writeField(field, component);
        if (value != writeField(field, baseline)) {
            fields[field.name] = std::move(value);
        }
    }
    return fields;
}

} // namespace

bool load(World& world, std::string_view text, std::string* error, const LoadOptions& options) {
    auto fail = [&](std::string m) {
        if (error != nullptr) {
            *error = std::move(m);
        }
        return false;
    };
    std::string message;
    const auto doc = json::parse(text, &message);
    if (!doc) {
        return fail(message);
    }
    if (!validate(world.registry(), *doc, message)) {
        return fail(message);
    }

    // Types are checked while applying; on failure, undo by destroying what we made.
    Applier applier(world.registry(), options);
    std::vector<Entity> created;
    std::size_t index = 0;
    for (const auto& entityDoc : (*doc)["entities"]) {
        const Entity e = world.create();
        created.push_back(e);
        if (!applier.apply(world, e, entityDoc, "entity " + std::to_string(index++))) {
            for (const Entity c : created) {
                world.destroy(c);
            }
            return fail(applier.error());
        }
    }
    if (options.created != nullptr) {
        *options.created = std::move(created);
    }
    return true;
}

Entity instantiate(World& world, std::string_view prefabPath, const PrefabReader& prefabs,
                   std::string* error) {
    LoadOptions options;
    options.prefabs = prefabs;
    Applier applier(world.registry(), options);
    Value doc = Value::object();
    doc["Prefab"] = Value{{"path", std::string(prefabPath)}};
    const Entity e = world.create();
    if (!applier.apply(world, e, doc, std::string(prefabPath))) {
        world.destroy(e);
        if (error != nullptr) {
            *error = applier.error();
        }
        return kNullEntity;
    }
    return e;
}

std::string save(const World& constWorld, const PrefabReader& prefabs,
                 std::vector<Entity>* written) {
    // Reading components through the registry needs a mutable world; nothing is modified.
    World& world = const_cast<World&>(constWorld);
    const ComponentRegistry& registry = world.registry();
    LoadOptions options;
    options.prefabs = prefabs;
    Applier applier(registry, options);

    Value entities = Value::array();
    for (const Entity e : world.entities()) {
        // An instance saves only what differs from its prefab: build the prefab
        // in a scratch world (registrations are shared through the registry).
        World scratch;
        Entity base = kNullEntity;
        if (const Prefab* prefab = world.get<Prefab>(e); prefab != nullptr && prefabs) {
            base = scratch.create();
            Value link = Value::object();
            link["Prefab"] = Value{{"path", prefab->path}};
            if (!applier.apply(scratch, base, link, prefab->path)) {
                base = kNullEntity; // unreadable prefab: save the entity in full
            }
        }

        Value entityDoc = Value::object();
        const std::string_view name = world.nameOf(e);
        const std::string_view baseName = base.valid() ? scratch.nameOf(base) : std::string_view{};
        if (!name.empty() && name != baseName) {
            entityDoc["name"] = std::string(name);
        }
        // The prefab link comes first: it says where everything else starts from.
        if (const Prefab* prefab = world.get<Prefab>(e)) {
            entityDoc["Prefab"] = Value{{"path", prefab->path}};
        }
        for (const auto& info : registry.all()) {
            if (info->name == "Name" || info->name == "Prefab") {
                continue;
            }
            void* component = info->get(world, e);
            void* baseline = base.valid() ? info->get(scratch, base) : nullptr;
            if (component == nullptr) {
                if (baseline != nullptr) {
                    entityDoc[info->name] = nullptr; // removed from this instance
                }
                continue;
            }
            if (baseline != nullptr) {
                Value fields = changedFields(*info, component, baseline);
                if (!fields.empty()) {
                    entityDoc[info->name] = std::move(fields);
                }
                continue;
            }
            // Only fields that differ from the defaults are written, so files stay short.
            const auto defaults = info->makeDefault();
            entityDoc[info->name] = changedFields(*info, component, defaults.get());
        }
        if (!entityDoc.empty()) {
            entities.push_back(std::move(entityDoc));
            if (written != nullptr) {
                written->push_back(e);
            }
        }
    }
    Value doc = Value::object();
    doc["entities"] = std::move(entities);
    return json::write(doc);
}

} // namespace splitter::scene

namespace splitter {

void registerSceneComponents(ComponentRegistry& registry) {
    registry.add<Prefab>("Prefab").field("path", &Prefab::path);
}

} // namespace splitter
