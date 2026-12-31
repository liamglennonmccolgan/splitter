#include "splitter/scene/Scene.hpp"

#include "scene/CopyMaker.hpp"
#include "splitter/scene/SplineCopies.hpp"

#include "scene/Fields.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"

#include <cmath>
#include <map>
#include <memory>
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

} // namespace

using json::Value;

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
        const auto degrees = [](float radians) {
            // Half a turn is the same either way around. Without choosing one, rounding makes a
            // saved scene alternate between 180 and -180.
            const float value = cleanDegrees(radians);
            return json::cleanFloat(value == -180.0f ? 180.0f : value);
        };
        return Value{{"x", degrees(e.x)}, {"y", degrees(e.y)}, {"z", degrees(e.z)}};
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
    case FieldType::FloatList:
    case FieldType::AngleList: {
        Value list = Value::array();
        for (float f : field.get<std::vector<float>>(c)) {
            list.push_back(
                json::cleanFloat(field.type == FieldType::AngleList ? cleanDegrees(f) : f));
        }
        return list;
    }
    case FieldType::Vec2List: {
        Value list = Value::array();
        for (const Vec2 v : field.get<std::vector<Vec2>>(c)) {
            list.push_back(vec2(v));
        }
        return list;
    }
    case FieldType::Vec3List: {
        Value list = Value::array();
        for (const Vec3 v : field.get<std::vector<Vec3>>(c)) {
            list.push_back(vec3(v));
        }
        return list;
    }
    case FieldType::Named: {
        Value all = Value::object();
        for (const auto& [name, value] : field.get<NamedValues>(c)) {
            if (const auto* text = std::get_if<std::string>(&value)) {
                all[name] = *text;
                continue;
            }
            const auto& numbers = std::get<std::vector<float>>(value);
            Value list = Value::array();
            for (const float f : numbers) {
                list.push_back(json::cleanFloat(f));
            }
            all[name] = numbers.size() == 1 ? list.front() : list;
        }
        return all;
    }
    }
    return nullptr;
}

namespace {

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

} // namespace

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
    case FieldType::FloatList:
    case FieldType::AngleList: {
        if (!v.is_array())
            return false;
        std::vector<float> list;
        for (const auto& item : v) {
            float f = 0.0f;
            if (!readFloat(item, f))
                return false;
            list.push_back(field.type == FieldType::AngleList ? degreesToRadians(f) : f);
        }
        field.get<std::vector<float>>(c) = std::move(list);
        return true;
    }
    case FieldType::Vec2List: {
        if (!v.is_array())
            return false;
        std::vector<Vec2> list;
        for (const auto& item : v) {
            Vec2 p;
            if (!readMembers(item, {{"x", &p.x}, {"y", &p.y}}))
                return false;
            list.push_back(p);
        }
        field.get<std::vector<Vec2>>(c) = std::move(list);
        return true;
    }
    case FieldType::Vec3List: {
        if (!v.is_array())
            return false;
        std::vector<Vec3> list;
        for (const auto& item : v) {
            Vec3 p;
            if (!readMembers(item, {{"x", &p.x}, {"y", &p.y}, {"z", &p.z}}))
                return false;
            list.push_back(p);
        }
        field.get<std::vector<Vec3>>(c) = std::move(list);
        return true;
    }
    case FieldType::Named: {
        if (!v.is_object())
            return false;
        NamedValues all;
        for (const auto& [name, value] : v.items()) {
            if (value.is_string()) {
                all[name] = value.get<std::string>();
                continue;
            }
            std::vector<float> numbers;
            for (const auto& item : value.is_array() ? value : Value::array({value})) {
                float f = 0.0f;
                if (!readFloat(item, f))
                    return false;
                numbers.push_back(f);
            }
            all[name] = std::move(numbers);
        }
        field.get<NamedValues>(c) = std::move(all);
        return true;
    }
    }
    return false;
}

namespace {

/// Checks one entity object against the registry. `null` for a component
/// means "remove it" (an instance taking something away from its prefab).
/// "children" holds nested entity objects; in a child, "removed": true takes
/// away a child its parent's prefab made.
bool validateEntity(const ComponentRegistry& registry, const Value& entity,
                    const std::string& where, std::string& error, bool isChild = false) {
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
        if (key == "removed") {
            if (!isChild || !value.is_boolean()) {
                error = where + ": \"removed\" must be true or false, and only in children";
                return false;
            }
            continue;
        }
        if (key == "children") {
            if (!value.is_array()) {
                error = where + ": \"children\" must be a list";
                return false;
            }
            std::size_t index = 0;
            for (const auto& child : value) {
                if (!validateEntity(registry, child, where + " child " + std::to_string(index++),
                                    error, true)) {
                    return false;
                }
            }
            continue;
        }
        if (key == "LocalTransform2D" || key == "LocalTransform3D") {
            error = where + ": \"" + key +
                    "\" is not written in files; a child's transform there is already "
                    "relative to its parent";
            return false;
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
    using Prefabs = std::map<std::string, Value, std::less<>>;

    /// `cache` keeps parsed prefabs for others. Null keeps them for this one alone.
    Applier(const ComponentRegistry& registry, const LoadOptions& options, Prefabs* cache = nullptr)
        : m_registry(registry), m_options(options), m_cache(cache != nullptr ? *cache : m_own) {}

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
    /// variants of other prefabs), then its own name and components, then its
    /// children. A child entry whose name matches a child the prefab made
    /// changes that child (the first unmatched one with that name, so repeated
    /// names line up in order); any other entry adds a child. Children's
    /// transforms stay as written (relative) until finalize().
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
            if (key == "name" || key == "children" || key == "removed") {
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
        if (!doc.contains("children")) {
            return true;
        }
        std::vector<Entity> fromPrefab = world.childrenOf(e);
        std::size_t index = 0;
        for (const auto& childDoc : doc["children"]) {
            const std::string childWhere = where + " child " + std::to_string(index++);
            Entity child = kNullEntity;
            if (childDoc.contains("SplineCopy")) {
                // A copy the prefab changed too: matched by its place in the row.
                const auto& copy = childDoc["SplineCopy"];
                const int place = copy.is_object() ? copy.value("index", 0) : 0;
                for (auto it = fromPrefab.begin(); it != fromPrefab.end(); ++it) {
                    if (const auto* made = world.get<SplineCopy>(*it);
                        made != nullptr && made->index == place) {
                        child = *it;
                        fromPrefab.erase(it);
                        break;
                    }
                }
            } else if (childDoc.contains("name")) {
                const auto& name = childDoc["name"].get_ref<const std::string&>();
                for (auto it = fromPrefab.begin(); it != fromPrefab.end(); ++it) {
                    if (world.nameOf(*it) == name) {
                        child = *it;
                        fromPrefab.erase(it);
                        break;
                    }
                }
            }
            if (childDoc.contains("removed") && childDoc["removed"].get<bool>()) {
                world.destroy(child); // ignores kNullEntity: already gone from the prefab
                continue;
            }
            if (!child.valid()) {
                child = world.create();
                world.setParent(child, e, false);
            }
            if (!apply(world, child, childDoc, childWhere, depth)) {
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] const std::string& error() const { return m_error; }

private:
    static constexpr int kMaxDepth = 16;
    const ComponentRegistry& m_registry;
    const LoadOptions& m_options;
    Prefabs m_own;
    Prefabs& m_cache;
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

/// Turns the relative transforms that apply() left on `root`'s descendants
/// into local transforms, then computes their world transforms.
void finalize(World& world, Entity root) {
    for (const Entity child : world.childrenOf(root)) {
        world.setParent(child, root, false);
        finalize(world, child);
    }
}

void finalizeRoot(World& world, Entity root) {
    finalize(world, root);
    updateTransforms(world, root);
}

/// `e` and its descendants, parents first.
void collect(const World& world, Entity e, std::vector<Entity>& out) {
    out.push_back(e);
    for (const Entity child : world.childrenOf(e)) {
        collect(world, child, out);
    }
}

std::string_view prefabOf(const World& world, Entity e) {
    const Prefab* prefab = world.get<Prefab>(e);
    return prefab == nullptr ? std::string_view{} : std::string_view{prefab->path};
}

/// Writes entities as scene JSON, diffing prefab instances against their prefab.
class Saver {
public:
    Saver(const ComponentRegistry& registry, const PrefabReader& prefabs)
        : m_registry(registry), m_hasPrefabs(static_cast<bool>(prefabs)),
          m_applier(registry, m_options) {
        m_options.prefabs = prefabs;
    }

    /// The entity object for `e`. `base` (in `baseWorld`) is what loading
    /// would make before this object applies: the entity's prefab, or the
    /// child its parent's prefab made (`matched`, which the object names).
    Value entity(World& world, Entity e, World* baseWorld, Entity base, bool matched) {
        // A prefab instance of its own diffs against a fresh copy of its prefab.
        std::unique_ptr<World> own;
        const std::string_view prefabPath = prefabOf(world, e);
        if (!matched && !prefabPath.empty() && m_hasPrefabs) {
            own = std::make_unique<World>();
            base = own->create();
            Value link = Value::object();
            link["Prefab"] = Value{{"path", std::string(prefabPath)}};
            if (!m_applier.apply(*own, base, link, std::string(prefabPath))) {
                base = kNullEntity; // unreadable prefab: save the entity in full
            }
            baseWorld = own.get();
        }
        if (!matched && prefabPath.empty()) {
            base = kNullEntity;
        }
        order.push_back(e);

        Value doc = Value::object();
        const std::string_view name = world.nameOf(e);
        const std::string_view baseName =
            base.valid() ? baseWorld->nameOf(base) : std::string_view{};
        if (matched || (!name.empty() && name != baseName)) {
            doc["name"] = std::string(name);
        }
        // The prefab link comes first: it says where everything else starts from.
        if (!matched && !prefabPath.empty()) {
            doc["Prefab"] = Value{{"path", std::string(prefabPath)}};
        }
        const bool isChild = world.parentOf(e).valid();
        for (const auto& info : m_registry.all()) {
            if (info->name == "Name" || info->name == "Prefab" ||
                info->name == "LocalTransform2D" || info->name == "LocalTransform3D") {
                continue;
            }
            void* component = info->get(world, e);
            // A child's transform is written relative to its parent.
            Transform2D local2D;
            Transform3D local3D;
            if (isChild && component != nullptr && info->name == "Transform2D") {
                if (const auto* local = world.get<LocalTransform2D>(e)) {
                    local2D = {local->position, local->rotation, local->scale};
                    component = &local2D;
                }
            } else if (isChild && component != nullptr && info->name == "Transform3D") {
                if (const auto* local = world.get<LocalTransform3D>(e)) {
                    local3D = {local->position, local->rotation, local->scale};
                    component = &local3D;
                }
            }
            void* baseline = base.valid() ? info->get(*baseWorld, base) : nullptr;
            if (component == nullptr) {
                if (baseline != nullptr) {
                    doc[info->name] = nullptr; // removed from this instance
                }
                continue;
            }
            if (baseline != nullptr) {
                Value fields = changedFields(*info, component, baseline);
                if (!fields.empty()) {
                    doc[info->name] = std::move(fields);
                }
                continue;
            }
            // Only fields that differ from the defaults are written, so files stay short.
            const auto defaults = info->makeDefault();
            doc[info->name] = changedFields(*info, component, defaults.get());
        }

        Value children = childEntries(world, e, baseWorld, base);
        if (!children.empty()) {
            doc["children"] = std::move(children);
        }
        return doc;
    }

    /// Every entity written, parents before children, in the order loading creates them.
    std::vector<Entity> order;

private:
    Value childEntries(World& world, Entity e, World* baseWorld, Entity base) {
        Value children = Value::array();
        std::vector<Entity> actual = world.childrenOf(e);
        std::vector<Entity> copies;
        if (world.has<SplineCopies>(e)) {
            std::erase_if(actual, [&](Entity c) {
                const bool copy = world.has<SplineCopy>(c);
                if (copy) {
                    copies.push_back(c);
                }
                return copy;
            });
        }
        std::vector<bool> used(actual.size(), false);
        if (base.valid()) {
            // Children the prefab makes: match them by name (and prefab), in order.
            struct Entry {
                Value doc;
                std::string name;
                bool needed = false;
            };
            std::vector<Entry> entries;
            std::vector<Entity> made = baseWorld->childrenOf(base);
            std::erase_if(made, [&](Entity b) { return baseWorld->has<SplineCopy>(b); });
            for (const Entity b : made) {
                Entry entry;
                entry.name = std::string(baseWorld->nameOf(b));
                std::size_t found = actual.size();
                for (std::size_t i = 0; i < actual.size(); ++i) {
                    if (!used[i] && world.nameOf(actual[i]) == entry.name &&
                        prefabOf(world, actual[i]) == prefabOf(*baseWorld, b)) {
                        found = i;
                        break;
                    }
                }
                if (found == actual.size()) {
                    entry.doc = Value{{"name", entry.name}, {"removed", true}};
                    entry.needed = true;
                } else {
                    used[found] = true;
                    entry.doc = entity(world, actual[found], baseWorld, b, true);
                    entry.needed = entry.doc.size() > 1; // more than its name
                }
                entries.push_back(std::move(entry));
            }
            // Entries match by name in order, so a written entry needs every
            // earlier sibling of the same name written too, even unchanged.
            for (std::size_t i = entries.size(); i > 0; --i) {
                if (!entries[i - 1].needed) {
                    continue;
                }
                for (std::size_t j = 0; j + 1 < i; ++j) {
                    if (entries[j].name == entries[i - 1].name) {
                        entries[j].needed = true;
                    }
                }
            }
            for (Entry& entry : entries) {
                if (entry.needed) {
                    children.push_back(std::move(entry.doc));
                }
            }
        }
        for (std::size_t i = 0; i < actual.size(); ++i) {
            if (!used[i]) {
                children.push_back(entity(world, actual[i], nullptr, kNullEntity, false));
            }
        }
        for (const Entity copy : copies) {
            Value doc = copyEntry(world, copy);
            // Only copies that someone changed are written: loading makes the rest.
            Value usual;
            usual["Prefab"] = Value{{"path", world.get<SplineCopies>(e)->prefab}};
            usual["SplineCopy"] = doc["SplineCopy"];
            if (base.valid()) {
                const std::size_t written = order.size();
                for (const Entity b : baseWorld->childrenOf(base)) {
                    const auto* made = baseWorld->get<SplineCopy>(b);
                    if (made != nullptr && made->index == world.get<SplineCopy>(copy)->index) {
                        usual = copyEntry(*baseWorld, b);
                    }
                }
                order.resize(written);
            }
            if (doc != usual) {
                children.push_back(std::move(doc));
            }
        }
        return children;
    }

    /// One of a SplineCopies' copies. Its place follows from the path, so its
    /// transform is only written if something moved it.
    Value copyEntry(World& world, Entity copy) {
        Value doc = entity(world, copy, nullptr, kNullEntity, false);
        if (!world.get<SplineCopy>(copy)->moved) {
            doc.erase("Transform2D");
            doc.erase("Transform3D");
        }
        return doc;
    }

    const ComponentRegistry& m_registry;
    bool m_hasPrefabs;
    LoadOptions m_options;
    Applier m_applier;
};

PrefabMaker makerFor(Applier& applier) {
    return [&applier](World& world, std::string_view path, std::string& error) {
        Value link = Value::object();
        link["Prefab"] = Value{{"path", std::string(path)}};
        const Entity e = world.create();
        if (!applier.apply(world, e, link, std::string(path))) {
            error = applier.error();
            world.destroy(e);
            return kNullEntity;
        }
        finalizeRoot(world, e);
        return e;
    };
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
                world.destroy(c); // and its children
            }
            return fail(applier.error());
        }
    }
    std::vector<Entity> all;
    for (const Entity e : created) {
        finalizeRoot(world, e);
    }
    if (options.prefabs && options.copies) {
        syncSplineCopies(world, makerFor(applier));
    }
    for (const Entity e : created) {
        collect(world, e, all);
    }
    if (options.created != nullptr) {
        *options.created = std::move(all);
    }
    return true;
}

struct PrefabCache::Impl {
    Applier::Prefabs prefabs;
};

PrefabCache::PrefabCache() : m_impl(std::make_unique<Impl>()) {}
PrefabCache::~PrefabCache() = default;

void PrefabCache::clear() {
    m_impl->prefabs.clear();
}

Entity instantiate(World& world, std::string_view prefabPath, const PrefabReader& prefabs,
                   std::string* error, PrefabCache* cache) {
    LoadOptions options;
    options.prefabs = prefabs;
    Applier applier(world.registry(), options, cache != nullptr ? &cache->impl().prefabs : nullptr);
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
    finalizeRoot(world, e);
    syncSplineCopies(world, makerFor(applier));
    return e;
}

std::string save(const World& constWorld, const PrefabReader& prefabs,
                 std::vector<Entity>* written) {
    // Reading components through the registry needs a mutable world. The only
    // change is bringing child transforms up to date, so local ones are current.
    World& world = const_cast<World&>(constWorld);
    updateTransforms(world);
    noteSplineCopyEdits(world);
    Saver saver(world.registry(), prefabs);
    Value entities = Value::array();
    for (const Entity e : world.entities()) {
        if (world.parentOf(e).valid()) {
            continue; // written inside its parent
        }
        Value entityDoc = saver.entity(world, e, nullptr, kNullEntity, false);
        if (entityDoc.empty()) {
            saver.order.pop_back(); // nothing to save (it has no children either)
            continue;
        }
        entities.push_back(std::move(entityDoc));
    }
    if (written != nullptr) {
        *written = std::move(saver.order);
    }
    Value doc = Value::object();
    doc["entities"] = std::move(entities);
    return json::write(doc);
}

} // namespace splitter::scene

namespace splitter {

void registerSceneComponents(ComponentRegistry& registry) {
    registry.add<Prefab>("Prefab").field("path", &Prefab::path);
    registry.add<SplineCopies>("SplineCopies")
        .field("spline", &SplineCopies::spline)
        .field("prefab", &SplineCopies::prefab)
        .field("spacing", &SplineCopies::spacing)
        .field("offset", &SplineCopies::offset)
        .field("orient", &SplineCopies::orient)
        .field("upright", &SplineCopies::upright)
        .field("removed", &SplineCopies::removed);
    registry.add<SplineCopy>("SplineCopy")
        .field("index", &SplineCopy::index)
        .field("moved", &SplineCopy::moved);
}

void syncSplineCopies(World& world, const PrefabReader& prefabs) {
    scene::LoadOptions options;
    options.prefabs = prefabs;
    scene::Applier applier(world.registry(), options);
    syncSplineCopies(world, scene::makerFor(applier));
}

} // namespace splitter
