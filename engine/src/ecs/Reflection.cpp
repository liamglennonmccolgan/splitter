#include "splitter/ecs/Reflection.hpp"

#include "splitter/core/Log.hpp"

namespace splitter {

const FieldInfo* ComponentInfo::field(std::string_view fieldName) const {
    for (const auto& f : fields) {
        if (f.name == fieldName) {
            return &f;
        }
    }
    return nullptr;
}

const ComponentInfo* ComponentRegistry::find(std::string_view name) const {
    const auto it = m_byName.find(name);
    return it == m_byName.end() ? nullptr : it->second;
}

ComponentInfo& ComponentRegistry::insert(ComponentInfo info) {
    if (auto it = m_byName.find(info.name); it != m_byName.end()) {
        // Re-registering replaces the old entry, so modules can be registered twice safely.
        *it->second = std::move(info);
        return *it->second;
    }
    m_components.push_back(std::make_unique<ComponentInfo>(std::move(info)));
    ComponentInfo& stored = *m_components.back();
    m_byName.emplace(stored.name, &stored);
    return stored;
}

} // namespace splitter
