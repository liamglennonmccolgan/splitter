// The language a game is played in: choosing, changing, and keeping it, and Lua's `loc` table.
#include "splitter/core/Log.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/runtime/SaveStore.hpp"
#include "splitter/ui/Ui.hpp"
#include "json/Json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace splitter {

namespace {

constexpr std::string_view kLanguageSlot = "language";

/// The languages the player's system is set to, best first.
std::vector<std::string> systemLanguages() {
    std::vector<std::string> codes;
    int count = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&count);
    for (int i = 0; locales != nullptr && i < count; ++i) {
        std::string code = locales[i]->language;
        if (locales[i]->country != nullptr) {
            code += std::string("-") + locales[i]->country;
        }
        codes.push_back(std::move(code));
    }
    SDL_free(static_cast<void*>(locales));
    return codes;
}

} // namespace

void Game::startLocalization() {
    if (!m_localization.load(m_settings.localeFolder, m_settings.sourceLanguage)) {
        // No languages yet: a file added while the game runs is found all the same.
        m_ui->setLocalization(&m_localization);
        return;
    }
    if (!config().language.empty()) {
        if (!m_localization.setLanguage(config().language)) {
            log::warn("The game has no language like '{}'", config().language);
        }
    } else {
        if (!config().headless) {
            for (const std::string& code : systemLanguages()) {
                if (m_localization.setLanguage(code)) {
                    break;
                }
            }
        }
        m_languagePending = !config().headless || !m_settings.saveDirectory.empty();
        loadSavedLanguage();
    }
    m_ui->setLocalization(&m_localization);
    applyLanguage();
    m_tellLanguage = false; // no script has started yet
    log::info("Playing in '{}', one of {} languages", m_localization.language(),
              m_localization.languages().size());
}

void Game::loadSavedLanguage() {
    if (!m_languagePending || !saves().ready()) {
        return; // the web build is still reading browser storage
    }
    m_languagePending = false;
    const auto text = settingsStore().read(kLanguageSlot);
    const auto saved = text ? json::parse(*text) : std::nullopt;
    if (saved && saved->is_object() && saved->contains("language") &&
        (*saved)["language"].is_string()) {
        m_localization.setLanguage((*saved)["language"].get<std::string>());
    }
}

bool Game::saveLanguage() {
    return settingsStore().write(kLanguageSlot,
                                 json::write({{"language", m_localization.language()}}));
}

bool Game::setLanguage(std::string_view code) {
    m_languagePending = false; // this is newer than what was saved
    if (!m_localization.setLanguage(code)) {
        return false;
    }
    if (!m_inFixedStep) {
        applyLanguage(); // otherwise after the step, as assets must not change during it
    }
    return true;
}

void Game::applyLanguage() {
    if (m_languageVersion == m_localization.version()) {
        return;
    }
    m_languageVersion = m_localization.version();
    m_tellLanguage = true;
    m_assets.setReplacements(m_localization.assets());
    if (m_text) {
        std::vector<std::string> fonts = m_localization.fonts();
        const std::vector<std::string>& others = m_localization.otherFonts();
        fonts.insert(fonts.end(), others.begin(), others.end());
        m_text->setFallbackFonts(std::move(fonts), m_localization.language());
    }
}

void Game::dispatchLanguage() {
    if (!std::exchange(m_tellLanguage, false)) {
        return;
    }
    std::vector<Entity> listeners; // a script may create or destroy entities
    m_world.each<Script>([&](Entity e, Script&) { listeners.push_back(e); });
    for (const Entity e : listeners) {
        if (m_world.alive(e)) {
            m_scripts->sendJson(e, "onLanguage", json::write(m_localization.language()));
        }
    }
}

void Game::bindLocalizationScripts() {
    // loc.text(key [, values]): the text in the player's language, with {name} filled in from
    // the table of values.
    m_scripts->bind("loc", "text", [this](ScriptCall& call) {
        const std::string key = call.string(1);
        loc::Arguments arguments;
        for (auto& [name, value] : call.fields(2)) {
            arguments.push_back({std::move(name), std::move(value)});
        }
        if (!call.failed()) {
            call.push(std::string_view(m_localization.text(key, arguments)));
        }
    });
    m_scripts->bind("loc", "has", [this](ScriptCall& call) {
        const std::string key = call.string(1);
        if (!call.failed()) {
            call.push(m_localization.find(key).has_value());
        }
    });
    // loc.number(1234.5, {decimals = 2, percent = false, group = true})
    m_scripts->bind("loc", "number", [this](ScriptCall& call) {
        const double value = call.number(1);
        loc::NumberStyle style;
        style.percent = call.optBoolean(2, "percent").value_or(false);
        style.group = call.optBoolean(2, "group").value_or(true);
        if (const auto decimals = call.optNumber(2, "decimals")) {
            style.minDecimals = style.maxDecimals =
                static_cast<int>(std::clamp(*decimals, 0.0, 15.0));
        } else if (style.percent) {
            style.maxDecimals = 0;
        }
        if (!call.failed()) {
            call.push(std::string_view(m_localization.number(value, style)));
        }
    });
    m_scripts->bind("loc", "language",
                    [this](ScriptCall& call) { call.push(m_localization.language()); });
    m_scripts->bind("loc", "languages", [this](ScriptCall& call) {
        const std::vector<LanguageInfo>& languages = m_localization.languages();
        call.pushList(languages.size(), [&](std::size_t i) {
            ScriptTable language = call.pushTable();
            language.set("code", languages[i].code);
            language.set("name", languages[i].name);
            language.set("rightToLeft", languages[i].rightToLeft);
        });
    });
    m_scripts->bind("loc", "setLanguage", [this](ScriptCall& call) {
        const std::string code = call.string(1);
        if (!call.failed()) {
            call.push(setLanguage(code));
        }
    });
    m_scripts->bind("loc", "saveLanguage", [this](ScriptCall& call) { call.push(saveLanguage()); });
}

} // namespace splitter
