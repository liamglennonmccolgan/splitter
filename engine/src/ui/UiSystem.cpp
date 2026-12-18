#include "splitter/ui/Ui.hpp"

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "ui/UiBackend.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <span>
#include <unordered_map>

namespace splitter {

namespace embedded {
std::span<const unsigned char> defaultFont(); // generated from engine/assets/fonts
}

void registerUiComponents(ComponentRegistry& registry) {
    registry.add<UiDocument>("UiDocument")
        .field("path", &UiDocument::path)
        .field("visible", &UiDocument::visible);
}

namespace {

/// Markup-safe version of plain text.
std::string escapeRml(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '\n':
            out += "<br/>";
            break;
        default:
            out += c;
        }
    }
    return out;
}

UiSystem::Impl* g_active = nullptr; // RmlUi is global, so only one UiSystem runs at a time

} // namespace

struct UiSystem::Impl final : public Rml::EventListener {
    struct Document {
        std::string path;
        Rml::ElementDocument* element = nullptr;
        bool visible = false;
        bool dirty = false;
        bool overlay = false; // shown by showOverlay, not by a UiDocument component
        std::vector<AssetManager::WatchId> watches;
    };

    AssetManager& assets;
    Renderer2D& renderer;
    UiFiles files;
    UiSystemInterface system;
    UiRenderInterface render;
    Rml::Context* context = nullptr;
    bool ready = false;
    std::unordered_map<std::uint64_t, Document> documents;
    std::vector<UiEvent> events;

    Impl(AssetManager& a, Renderer2D& r) : assets(a), renderer(r), files(a) {
        if (g_active != nullptr) {
            log::error("Only one UiSystem can run at a time; this one is disabled");
            return;
        }
        system.renderer = &renderer;
        render.renderer = &renderer;
        render.assets = &assets;
        Rml::SetFileInterface(&files);
        Rml::SetSystemInterface(&system);
        Rml::SetRenderInterface(&render);
        if (!Rml::Initialise()) {
            log::error("UI disabled: RmlUi failed to start");
            return;
        }
        g_active = this;
        const auto font = embedded::defaultFont();
        Rml::LoadFontFace({reinterpret_cast<const Rml::byte*>(font.data()), font.size()}, "Inter",
                          Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, true);
        context = Rml::CreateContext("game", size());
        ready = context != nullptr;
    }

    ~Impl() override {
        if (g_active != this) {
            return;
        }
        for (auto& [bits, doc] : documents) {
            unwatch(doc);
        }
        documents.clear();
        Rml::Shutdown(); // releases every texture and mesh while the renderer still exists
        g_active = nullptr;
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    [[nodiscard]] Rml::Vector2i size() const {
        const Vec2 out = renderer.outputSize();
        return {std::max(1, static_cast<int>(out.x)), std::max(1, static_cast<int>(out.y))};
    }

    void unwatch(Document& doc) {
        for (const auto id : doc.watches) {
            assets.unwatch(id);
        }
        doc.watches.clear();
    }

    void close(Document& doc) {
        unwatch(doc);
        if (doc.element != nullptr) {
            doc.element->RemoveEventListener(Rml::EventId::Click, this);
            doc.element->RemoveEventListener(Rml::EventId::Change, this);
            doc.element->RemoveEventListener(Rml::EventId::Submit, this);
            doc.element->Close();
            doc.element = nullptr;
        }
    }

    void open(std::uint64_t bits, Document& doc) {
        // Style sheets and templates are cached by path; clear them so edits show
        // and so every file the document uses is read (and watched) again.
        Rml::Factory::ClearStyleSheetCache();
        Rml::Factory::ClearTemplateCache();
        files.beginRecording();
        doc.element = context->LoadDocument(doc.path);
        const auto used = files.endRecording();
        doc.dirty = false;
        for (const std::string& path : used) {
            doc.watches.push_back(assets.watch(path, [this, bits] {
                if (const auto it = documents.find(bits); it != documents.end()) {
                    it->second.dirty = true;
                }
            }));
        }
        if (doc.element == nullptr) {
            log::error("Cannot load UI document '{}'", doc.path);
            return;
        }
        doc.element->AddEventListener(Rml::EventId::Click, this);
        doc.element->AddEventListener(Rml::EventId::Change, this);
        doc.element->AddEventListener(Rml::EventId::Submit, this);
        if (doc.visible) {
            doc.element->Show();
            if (doc.overlay) {
                doc.element->PullToFront();
            }
        }
    }

    /// The overlay showing `path`, or documents.end().
    auto findOverlay(std::string_view path) {
        return std::find_if(documents.begin(), documents.end(), [&](const auto& entry) {
            return entry.second.overlay && entry.second.path == path;
        });
    }

    Rml::Element* element(Entity e, std::string_view id) const {
        const auto it = documents.find(e.toBits());
        if (it == documents.end() || it->second.element == nullptr) {
            return nullptr;
        }
        return it->second.element->GetElementById(Rml::String(id));
    }

    void ProcessEvent(Rml::Event& event) override {
        Rml::Element* target = event.GetTargetElement();
        if (target == nullptr) {
            return;
        }
        Rml::ElementDocument* owner = target->GetOwnerDocument();
        for (const auto& [bits, doc] : documents) {
            if (doc.element != owner) {
                continue;
            }
            UiEvent out;
            out.entity = Entity::fromBits(bits);
            out.type = event.GetType();
            for (Rml::Element* e = target; e != nullptr && e != owner; e = e->GetParentNode()) {
                if (!e->GetId().empty()) {
                    out.id = e->GetId();
                    break;
                }
            }
            out.value = event.GetParameter<Rml::String>("value", "");
            events.push_back(std::move(out));
            return;
        }
    }
};

UiSystem::UiSystem(AssetManager& assets, Renderer2D& renderer)
    : m_impl(std::make_unique<Impl>(assets, renderer)) {}

UiSystem::~UiSystem() = default;

bool UiSystem::ready() const {
    return m_impl->ready;
}

void UiSystem::sync(World& world) {
    Impl& impl = *m_impl;
    if (!impl.ready) {
        return;
    }
    // Close documents whose entity or component went away, and reopen
    // overlays whose files changed.
    for (auto it = impl.documents.begin(); it != impl.documents.end();) {
        const Entity e = Entity::fromBits(it->first);
        if (it->second.overlay) {
            if (it->second.dirty) {
                impl.close(it->second);
                impl.open(it->first, it->second);
            }
            ++it;
        } else if (!world.alive(e) || world.get<UiDocument>(e) == nullptr) {
            impl.close(it->second);
            it = impl.documents.erase(it);
        } else {
            ++it;
        }
    }
    world.each<UiDocument>([&](Entity e, UiDocument& ui) {
        auto [it, created] = impl.documents.try_emplace(e.toBits());
        Impl::Document& doc = it->second;
        if (created || doc.path != ui.path || doc.dirty) {
            if (!created) {
                impl.close(doc);
                if (doc.dirty) {
                    log::info("Reloaded UI document '{}'", ui.path);
                }
            }
            doc.path = ui.path;
            doc.visible = ui.visible;
            if (!doc.path.empty()) {
                impl.open(e.toBits(), doc);
            }
            return;
        }
        if (doc.element != nullptr && doc.visible != ui.visible) {
            if (ui.visible) {
                doc.element->Show();
            } else {
                doc.element->Hide();
            }
        }
        doc.visible = ui.visible;
    });
}

void UiSystem::update() {
    if (!m_impl->ready) {
        return;
    }
    m_impl->context->SetDimensions(m_impl->size());
    m_impl->context->Update();
}

void UiSystem::render(int layer) {
    if (!m_impl->ready) {
        return;
    }
    m_impl->render.layer = layer;
    m_impl->context->Render();
}

bool UiSystem::processEvent(const SDL_Event& event) {
    Impl& impl = *m_impl;
    if (!impl.ready) {
        return false;
    }
    SDL_Event e = event;
    if (SDL_Renderer* sdl = impl.renderer.sdlRenderer()) {
        SDL_ConvertEventToRenderCoordinates(sdl, &e);
    }
    Vec2 origin;
    if (const auto& viewport = impl.renderer.viewport()) {
        origin = {viewport->x, viewport->y};
    }
    Rml::Context& context = *impl.context;
    const int mods = rmlModifiers();
    bool propagate = true;
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        propagate = context.ProcessMouseMove(static_cast<int>(e.motion.x - origin.x),
                                             static_cast<int>(e.motion.y - origin.y), mods);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
        // SDL: 1 left, 2 middle, 3 right. RmlUi: 0 left, 1 right, 2 middle.
        const int button = e.button.button == SDL_BUTTON_LEFT    ? 0
                           : e.button.button == SDL_BUTTON_RIGHT ? 1
                                                                 : 2;
        propagate = e.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                        ? context.ProcessMouseButtonDown(button, mods)
                        : context.ProcessMouseButtonUp(button, mods);
        break;
    }
    case SDL_EVENT_MOUSE_WHEEL:
        propagate = context.ProcessMouseWheel(-e.wheel.y, mods);
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        context.ProcessMouseLeave();
        break;
    case SDL_EVENT_KEY_DOWN:
        propagate = context.ProcessKeyDown(toRmlKey(e.key.key), mods);
        if (e.key.key == SDLK_RETURN || e.key.key == SDLK_KP_ENTER) {
            propagate = context.ProcessTextInput('\n') && propagate;
        }
        break;
    case SDL_EVENT_KEY_UP:
        propagate = context.ProcessKeyUp(toRmlKey(e.key.key), mods);
        break;
    case SDL_EVENT_TEXT_INPUT:
        propagate = context.ProcessTextInput(Rml::String(e.text.text));
        break;
    default:
        break;
    }
    return !propagate;
}

std::vector<UiEvent> UiSystem::takeEvents() {
    std::vector<UiEvent> out;
    out.swap(m_impl->events);
    return out;
}

bool UiSystem::setText(Entity document, std::string_view id, std::string_view text) {
    return setRml(document, id, escapeRml(text));
}

bool UiSystem::setRml(Entity document, std::string_view id, std::string_view rml) {
    Rml::Element* e = m_impl->element(document, id);
    if (e == nullptr) {
        return false;
    }
    const Rml::String markup(rml);
    if (e->GetInnerRML() != markup) { // unchanged text costs no relayout
        e->SetInnerRML(markup);
    }
    return true;
}

bool UiSystem::setClass(Entity document, std::string_view id, std::string_view name, bool on) {
    Rml::Element* e = m_impl->element(document, id);
    if (e == nullptr) {
        return false;
    }
    e->SetClass(Rml::String(name), on);
    return true;
}

bool UiSystem::setStyle(Entity document, std::string_view id, std::string_view property,
                        std::string_view value) {
    Rml::Element* e = m_impl->element(document, id);
    if (e == nullptr) {
        return false;
    }
    if (value.empty()) {
        e->RemoveProperty(Rml::String(property));
        return true;
    }
    return e->SetProperty(Rml::String(property), Rml::String(value));
}

bool UiSystem::setAttribute(Entity document, std::string_view id, std::string_view name,
                            std::string_view value) {
    Rml::Element* e = m_impl->element(document, id);
    if (e == nullptr) {
        return false;
    }
    e->SetAttribute(Rml::String(name), Rml::String(value));
    return true;
}

bool UiSystem::setValue(Entity document, std::string_view id, std::string_view value) {
    auto* field = dynamic_cast<Rml::ElementFormControl*>(m_impl->element(document, id));
    if (field == nullptr) {
        return false;
    }
    field->SetValue(Rml::String(value));
    return true;
}

std::optional<std::string> UiSystem::value(Entity document, std::string_view id) const {
    auto* field = dynamic_cast<Rml::ElementFormControl*>(m_impl->element(document, id));
    if (field == nullptr) {
        return std::nullopt;
    }
    return field->GetValue();
}

std::optional<std::string> UiSystem::rml(Entity document, std::string_view id) const {
    Rml::Element* e = m_impl->element(document, id);
    if (e == nullptr) {
        return std::nullopt;
    }
    return e->GetInnerRML();
}

bool UiSystem::click(Entity document, std::string_view id) {
    Rml::Element* e = m_impl->element(document, id);
    if (e == nullptr) {
        return false;
    }
    e->Click();
    return true;
}

void UiSystem::setBuiltinFile(std::string path, std::string content) {
    for (auto& [bits, doc] : m_impl->documents) {
        doc.dirty = doc.dirty || doc.path == path;
    }
    m_impl->files.setBuiltin(std::move(path), std::move(content));
}

Entity UiSystem::showOverlay(std::string_view path, bool visible) {
    Impl& impl = *m_impl;
    if (!impl.ready) {
        return kNullEntity;
    }
    auto it = impl.findOverlay(path);
    if (it == impl.documents.end()) {
        // Handles count down from the top of the index range, which no world reaches.
        std::uint32_t index = Entity::kInvalidIndex - 1;
        while (impl.documents.contains(Entity{index, 0}.toBits())) {
            --index;
        }
        it = impl.documents.try_emplace(Entity{index, 0}.toBits()).first;
        it->second.path = path;
        it->second.overlay = true;
        it->second.visible = visible;
        impl.open(it->first, it->second);
        return Entity::fromBits(it->first);
    }
    Impl::Document& doc = it->second;
    if (doc.element != nullptr && doc.visible != visible) {
        if (visible) {
            doc.element->Show();
            doc.element->PullToFront();
        } else {
            doc.element->Hide();
        }
    }
    doc.visible = visible;
    return Entity::fromBits(it->first);
}

bool UiSystem::overlayVisible(std::string_view path) const {
    const auto it = m_impl->findOverlay(path);
    return it != m_impl->documents.end() && it->second.visible && it->second.element != nullptr;
}

std::size_t UiSystem::documentCount() const {
    std::size_t count = 0;
    for (const auto& [bits, doc] : m_impl->documents) {
        count += doc.element != nullptr ? 1 : 0;
    }
    return count;
}

bool UiSystem::pointerOverUi() const {
    return m_impl->ready && m_impl->context->IsMouseInteracting();
}

} // namespace splitter
