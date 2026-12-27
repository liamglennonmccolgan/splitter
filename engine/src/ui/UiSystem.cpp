#include "splitter/ui/Ui.hpp"

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/loc/Localization.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "ui/UiBackend.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <SDL3/SDL.h>

#include <cmath>
#include <set>
#include <span>
#include <string_view>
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
    const Localization* localization = nullptr;
    std::uint64_t languageVersion = 0;
    std::set<std::string, std::less<>> fallbackFonts; ///< RmlUi keeps them until it shuts down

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
        localizeDocument(doc.element);
        doc.element->AddEventListener(Rml::EventId::Click, this);
        doc.element->AddEventListener(Rml::EventId::Change, this);
        doc.element->AddEventListener(Rml::EventId::Submit, this);
        if (doc.visible) {
            doc.element->Show();
        }
    }

    /// Lets every font look in these for letters it lacks.
    void addFallbackFonts(const std::vector<std::string>& paths) {
        bool added = false;
        for (const std::string& path : paths) {
            if (fallbackFonts.insert(path).second) {
                added = Rml::LoadFontFace(path, true) || added;
            }
        }
        if (added) {
            Rml::ReleaseFontResources(); // text already laid out looks for its letters again
        }
    }

    /// Fills in an element's `loc` attributes, and those of everything in it.
    void localize(Rml::Element* e) const {
        if (localization == nullptr || localization->languages().empty()) {
            return;
        }
        std::vector<std::pair<std::string, std::string>> wanted; // attribute ("" the text), key
        for (const auto& [name, value] : e->GetAttributes()) {
            if (name == "loc" || name.starts_with("loc-")) {
                wanted.emplace_back(name.size() > 4 ? name.substr(4) : "",
                                    value.Get<Rml::String>());
            }
        }
        bool translated = false;
        for (const auto& [attribute, key] : wanted) {
            const auto text = localization->find(key);
            if (!text) {
                (void)localization->text(key); // reports the missing key
            } else if (!attribute.empty()) {
                e->SetAttribute(attribute, *text);
            } else {
                setInner(e, escapeRml(*text));
                translated = true;
            }
        }
        if (translated) {
            return; // what was in it is gone
        }
        // All children, so that the options inside a <select> are found too.
        for (int i = 0; i < e->GetNumChildren(true); ++i) {
            localize(e->GetChild(i));
        }
        if (auto* select = dynamic_cast<Rml::ElementFormControlSelect*>(e);
            select != nullptr && select->GetSelection() >= 0) {
            select->SetSelection(select->GetSelection()); // it shows a copy of the option's text
        }
    }

    void localizeDocument(Rml::ElementDocument* document) const {
        if (localization == nullptr || localization->languages().empty()) {
            return;
        }
        // For style sheets: body[lang="ja"], body[dir="rtl"].
        document->SetAttribute("lang", localization->language());
        document->SetAttribute("dir", Rml::String(localization->rightToLeft() ? "rtl" : "ltr"));
        localize(document);
    }

    void followLanguage() {
        if (localization == nullptr || localization->version() == languageVersion) {
            return;
        }
        languageVersion = localization->version();
        addFallbackFonts(localization->fonts());
        Rml::ReleaseTextures(); // images may have a version for this language
        for (auto& [bits, doc] : documents) {
            if (doc.element != nullptr) {
                localizeDocument(doc.element);
            }
        }
    }

    static void setInner(Rml::Element* e, const Rml::String& markup) {
        if (e->GetInnerRML() != markup) { // unchanged text costs no relayout
            e->SetInnerRML(markup);
        }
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

void UiSystem::setLocalization(const Localization* localization) {
    m_impl->localization = localization;
    m_impl->languageVersion = 0;
}

void UiSystem::sync(World& world) {
    Impl& impl = *m_impl;
    if (!impl.ready) {
        return;
    }
    impl.followLanguage();
    // Close documents whose entity or component went away.
    for (auto it = impl.documents.begin(); it != impl.documents.end();) {
        const Entity e = Entity::fromBits(it->first);
        if (!world.alive(e) || world.get<UiDocument>(e) == nullptr) {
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
    if (m_impl->system.sawOtherLetters && m_impl->localization != nullptr) {
        // Such as a list of languages, each in its own letters. These fonts can be large, so they
        // wait until something needs them.
        m_impl->addFallbackFonts(m_impl->localization->otherFonts());
    }
    m_impl->context->SetDimensions(m_impl->size());
    m_impl->context->SetDensityIndependentPixelRatio(m_impl->renderer.uiScale());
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

bool UiSystem::covers(Vec2 pixel) const {
    if (!m_impl->ready) {
        return false;
    }
    const Rml::Element* hit = m_impl->context->GetElementAtPoint({pixel.x, pixel.y});
    return hit != nullptr && hit != m_impl->context->GetRootElement();
}

void UiSystem::touch(Touch phase, std::uint64_t finger, Vec2 pixel) {
    if (!m_impl->ready) {
        return;
    }
    Rml::Context& context = *m_impl->context;
    const Rml::TouchList touches{
        {static_cast<Rml::TouchId>(finger), Rml::Vector2f(pixel.x, pixel.y)}};
    switch (phase) {
    case Touch::Down:
        context.ProcessTouchStart(touches, 0);
        break;
    case Touch::Move:
        context.ProcessTouchMove(touches, 0);
        break;
    case Touch::Up:
        context.ProcessTouchEnd(touches, 0);
        context.ProcessMouseLeave(); // nothing hovers once the finger is gone
        break;
    case Touch::Cancel:
        context.ProcessMouseLeave(); // first, so that letting go clicks nothing
        context.ProcessTouchCancel(touches);
        break;
    }
}

void UiSystem::releaseTextures() {
    if (m_impl->ready) {
        Rml::ReleaseTextures();
        Rml::ReleaseFontResources();
    }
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
    if (e->HasAttribute("loc")) {
        e->RemoveAttribute("loc");
    }
    Impl::setInner(e, Rml::String(rml));
    if (rml.find("loc") != std::string_view::npos) {
        m_impl->localize(e);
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
