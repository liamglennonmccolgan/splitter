// Input maps, the player's saved bindings, and the Lua functions a controls
// menu is built from.
#include "splitter/core/Log.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/runtime/SaveStore.hpp"
#include "json/Json.hpp"

#include <optional>
#include <string>
#include <vector>

namespace splitter {
namespace {

constexpr std::string_view kBindingsSlot = "bindings";

/// Settings sit beside the slots, not among them, so save.list() stays the
/// player's own saves.
SaveStore settingsStore(const SaveStore& saves) {
    return SaveStore(saves.directory() + "/settings");
}

std::optional<InputBinding> bindingArgument(ScriptCall& call, int index) {
    const std::string text = call.string(index);
    if (call.failed()) {
        return std::nullopt;
    }
    auto binding = InputBinding::parse(text);
    if (!binding) {
        call.fail("unknown binding '" + text + "'");
    }
    return binding;
}

std::string toJsonList(const std::vector<std::string>& names) {
    json::Value list = json::Value::array();
    for (const std::string& name : names) {
        list.push_back(name);
    }
    return json::write(list);
}

} // namespace

bool Game::loadInputMap() {
    const auto text = m_assets.readText(m_settings.inputMap);
    if (!text) {
        return false;
    }
    std::string error;
    auto map = ActionMap::fromJson(*text, &error);
    if (!map) {
        log::error("{}: {}", m_settings.inputMap, error);
        return false;
    }
    // A hot reload changes the defaults and keeps what the player changed.
    const ActionMap changes = m_input.changedBindings();
    m_input.setActionMap(std::move(*map));
    m_input.applyBindings(changes);
    log::info("Loaded input map '{}' ({} actions)", m_settings.inputMap,
              m_input.actionMap().actions.size());
    return true;
}

void Game::loadSavedBindings() {
    if (!m_bindingsPending) {
        return;
    }
    if (config().headless && m_settings.saveDirectory.empty()) {
        m_bindingsPending = false; // tests and replays start from the defaults
        return;
    }
    if (!saves().ready()) {
        return; // the web build is still reading browser storage
    }
    m_bindingsPending = false;
    const auto text = settingsStore(saves()).read(kBindingsSlot);
    if (!text) {
        return;
    }
    std::string error;
    const auto changes = ActionMap::fromJson(*text, &error);
    if (!changes) {
        log::warn("Ignoring the saved controls: {}", error);
        return;
    }
    m_input.applyBindings(*changes);
    log::info("Loaded the player's controls ({} changed)", changes->actions.size());
}

bool Game::saveBindings() {
    return settingsStore(saves()).write(kBindingsSlot, m_input.changedBindings().toJson());
}

void Game::bindInputScripts() {
    m_scripts->bind("input", "captureMouse",
                    [this](ScriptCall& call) { setMouseCaptured(call.boolean(1)); });
    m_scripts->bind("input", "actions", [this](ScriptCall& call) {
        std::vector<std::string> names;
        for (const auto& [action, bindings] : m_input.actionMap().actions) {
            names.push_back(action);
        }
        call.pushJson(toJsonList(names));
    });
    m_scripts->bind("input", "bindings", [this](ScriptCall& call) {
        const std::string action = call.string(1);
        if (call.failed()) {
            return;
        }
        const auto& actions = m_input.actionMap().actions;
        const auto it = actions.find(action);
        if (it == actions.end()) {
            call.pushNil();
            return;
        }
        std::vector<std::string> names;
        for (const InputBinding& binding : it->second) {
            names.push_back(binding.toString());
        }
        call.pushJson(toJsonList(names));
    });
    m_scripts->bind("input", "setBindings", [this](ScriptCall& call) {
        const std::string action = call.string(1);
        if (!call.failed() && !call.isTable(2)) {
            call.fail("expected a list of bindings");
        }
        const std::string text = call.failed() ? std::string() : call.json(2);
        if (call.failed()) {
            return;
        }
        std::vector<InputBinding> bindings;
        const auto list = json::parse(text);
        for (const auto& entry : list ? *list : json::Value::array()) {
            const auto binding =
                entry.is_string() ? InputBinding::parse(entry.get<std::string>()) : std::nullopt;
            if (!binding) {
                call.fail("unknown binding " + entry.dump());
                return;
            }
            bindings.push_back(*binding);
        }
        call.push(m_input.setBindings(action, std::move(bindings)));
    });
    m_scripts->bind("input", "resetBindings", [this](ScriptCall& call) {
        if (call.isNil(1)) {
            m_input.resetBindings();
            call.push(true);
            return;
        }
        const std::string action = call.string(1);
        if (!call.failed()) {
            call.push(m_input.resetBindings(action));
        }
    });
    m_scripts->bind("input", "saveBindings",
                    [this](ScriptCall& call) { call.push(saveBindings()); });
    m_scripts->bind("input", "usedBy", [this](ScriptCall& call) {
        if (const auto binding = bindingArgument(call, 1)) {
            call.pushJson(toJsonList(m_input.actionMap().usedBy(*binding)));
        }
    });
    m_scripts->bind("input", "label", [](ScriptCall& call) {
        if (const auto binding = bindingArgument(call, 1)) {
            call.push(std::string_view(binding->label()));
        }
    });
    // input.capture({keyboard = true, mouse = true, gamepad = false}): devices
    // left out are not listened to; no table listens to all of them.
    m_scripts->bind("input", "capture", [this](ScriptCall& call) {
        CaptureDevices devices;
        if (!call.isNil(1)) {
            devices = {call.optBoolean(1, "keyboard").value_or(false),
                       call.optBoolean(1, "mouse").value_or(false),
                       call.optBoolean(1, "gamepad").value_or(false)};
            if (!call.failed() && !devices.keyboard && !devices.mouse && !devices.gamepad) {
                call.fail("name at least one of keyboard, mouse, and gamepad");
            }
        }
        if (!call.failed()) {
            m_input.beginCapture(devices);
        }
    });
    m_scripts->bind("input", "captured", [this](ScriptCall& call) {
        if (const auto binding = m_input.takeCaptured()) {
            call.push(std::string_view(binding->toString()));
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("input", "capturing",
                    [this](ScriptCall& call) { call.push(m_input.capturing()); });
    m_scripts->bind("input", "cancelCapture", [this](ScriptCall&) { m_input.cancelCapture(); });
}

} // namespace splitter
