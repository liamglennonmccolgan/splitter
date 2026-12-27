// Input maps, the player's saved bindings, and the Lua functions a controls
// menu is built from.
#include "splitter/core/Log.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/runtime/SaveStore.hpp"

#include <optional>
#include <string>
#include <vector>

namespace splitter {
namespace {

constexpr std::string_view kBindingsSlot = "bindings";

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

} // namespace

SaveStore Game::settingsStore() {
    return SaveStore(saves().directory() + "/settings");
}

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
    const auto text = settingsStore().read(kBindingsSlot);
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
    return settingsStore().write(kBindingsSlot, m_input.changedBindings().toJson());
}

void Game::bindInputScripts() {
    m_scripts->bind("input", "device", [this](ScriptCall& call) {
        call.push(std::string(inputDeviceName(m_input.device())));
    });
    m_scripts->bind("input", "setAction", [this](ScriptCall& call) {
        const std::string action = call.string(1);
        const double strength = call.number(2);
        if (!call.failed()) {
            m_input.setAction(action, static_cast<float>(strength));
        }
    });
    m_scripts->bind("input", "pan", [this](ScriptCall& call) {
        call.push(static_cast<double>(m_input.pan().x));
        call.push(static_cast<double>(m_input.pan().y));
    });
    m_scripts->bind("input", "twist",
                    [this](ScriptCall& call) { call.push(static_cast<double>(m_input.twist())); });
    m_scripts->bind("input", "captureMouse",
                    [this](ScriptCall& call) { setMouseCaptured(call.boolean(1)); });
    m_scripts->bind("input", "actions", [this](ScriptCall& call) {
        std::vector<std::string> names;
        for (const auto& [action, bindings] : m_input.actionMap().actions) {
            names.push_back(action);
        }
        call.push(names);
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
        call.push(names);
    });
    m_scripts->bind("input", "setBindings", [this](ScriptCall& call) {
        const std::string action = call.string(1);
        const std::vector<std::string> names = call.strings(2);
        if (call.failed()) {
            return;
        }
        std::vector<InputBinding> bindings;
        for (const std::string& name : names) {
            const auto binding = InputBinding::parse(name);
            if (!binding) {
                call.fail("unknown binding '" + name + "'");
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
            call.push(m_input.actionMap().usedBy(*binding));
        }
    });
    m_scripts->bind("input", "label", [this](ScriptCall& call) {
        if (const auto binding = bindingArgument(call, 1)) {
            // "Space" and "D-pad left" can be translated, under "input.Space" and so on.
            const std::string label = binding->label();
            call.push(std::string_view(m_localization.find("input." + label).value_or(label)));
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
