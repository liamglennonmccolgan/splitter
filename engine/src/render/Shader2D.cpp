#include "splitter/render/Shader2D.hpp"

#include "render/Shading2D.hpp"
#include "splitter/core/Log.hpp"

#include <algorithm>

namespace splitter {

namespace {
const std::vector<ShaderParameter> kNoParameters;
const std::vector<std::string> kNoTextures;
} // namespace

const std::vector<ShaderParameter>& Shader2D::parameters() const {
    return m_program ? m_program->text.parameters : kNoParameters;
}

const std::vector<std::string>& Shader2D::textures() const {
    return m_program ? m_program->text.textures : kNoTextures;
}

void Shader2D::pack(const NamedValues& settings, std::vector<float>& values) const {
    values.clear();
    std::size_t used = 0;
    const auto complain = [this](const std::string& name, const std::string& what) {
        if (m_program && m_program->reported.insert(name).second) {
            log::warn("{}: {}", m_program->text.name, what);
        }
    };
    for (const ShaderParameter& p : parameters()) {
        const auto count = static_cast<std::size_t>(p.components);
        const auto it = settings.find(p.name);
        const auto* numbers =
            it != settings.end() ? std::get_if<std::vector<float>>(&it->second) : nullptr;
        used += it != settings.end() ? 1U : 0U;
        if (numbers != nullptr && numbers->size() == count) {
            values.insert(values.end(), numbers->begin(), numbers->end());
            continue;
        }
        if (it != settings.end()) {
            complain(p.name, "'" + p.name + "' takes " + std::to_string(count) +
                                 (count == 1 ? " number" : " numbers"));
        }
        values.insert(values.end(), p.initial.begin(), p.initial.end());
    }
    for (const std::string& name : textures()) {
        const auto it = settings.find(name);
        if (it == settings.end()) {
            continue;
        }
        ++used;
        if (!std::holds_alternative<std::string>(it->second)) {
            complain(name, "'" + name + "' takes the path of an image");
        }
    }
    if (used == settings.size()) {
        return;
    }
    for (const auto& [name, value] : settings) {
        const auto& own = parameters();
        const bool known =
            std::any_of(own.begin(), own.end(),
                        [&n = name](const ShaderParameter& p) { return p.name == n; }) ||
            std::find(textures().begin(), textures().end(), name) != textures().end();
        if (!known) {
            complain(name, "there is no uniform '" + name + "'");
        }
    }
}

} // namespace splitter
