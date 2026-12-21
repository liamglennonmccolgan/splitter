#include "splitter/runtime/Game.hpp"
#include "json/Json.hpp"

#include <cmath>
#include <limits>

namespace splitter {
namespace {
Mixer::VoiceId voiceId(ScriptCall& call) {
    const double id = call.number(1);
    if (!(id >= 0 && id <= std::numeric_limits<Mixer::VoiceId>::max() && std::floor(id) == id)) {
        call.fail("invalid voice id");
        return 0;
    }
    return static_cast<Mixer::VoiceId>(id);
}

void readVoice(ScriptCall& call, VoiceOptions& options) {
    if (!call.isTable(2)) {
        call.fail("expected a voice options table");
        return;
    }
    if (auto bus = call.optString(2, "bus"))
        options.bus = *bus;
    if (auto volume = call.optNumber(2, "volume"))
        options.volume = static_cast<float>(*volume);
    if (auto pitch = call.optNumber(2, "pitch"))
        options.pitch = static_cast<float>(*pitch);
    if (auto pan = call.optNumber(2, "pan"))
        options.pan = static_cast<float>(*pan);
    if (auto loop = call.optBoolean(2, "loop"))
        options.loop = *loop;
    if (auto muted = call.optBoolean(2, "muted"))
        options.muted = *muted;
    if (auto paused = call.optBoolean(2, "paused"))
        options.paused = *paused;
}
} // namespace

Mixer::VoiceId Game::playSound(std::string_view assetPath, float volume, bool loop) {
    VoiceOptions options;
    options.volume = volume;
    options.loop = loop;
    return playSound(assetPath, options);
}

Mixer::VoiceId Game::playSound(std::string_view assetPath, const VoiceOptions& options) {
    const Sound* sound = m_sounds->get(assetPath);
    return sound == nullptr ? 0 : m_mixer.play(*sound, options);
}

void Game::bindAudioScripts() {
    m_scripts->bind("audio", "play", [this](ScriptCall& call) {
        const auto path = call.string(1);
        VoiceOptions options;
        if (call.isTable(2))
            readVoice(call, options);
        else {
            if (!call.isNil(2))
                options.volume = static_cast<float>(call.number(2));
            options.loop = call.boolean(3);
        }
        if (!call.failed())
            call.push(static_cast<double>(playSound(path, options)));
    });
    m_scripts->bind("audio", "playing",
                    [this](ScriptCall& call) { call.push(m_mixer.playing(voiceId(call))); });
    m_scripts->bind("audio", "stop", [this](ScriptCall& call) {
        const auto id = voiceId(call);
        if (!call.failed())
            m_mixer.stop(id);
    });
    m_scripts->bind("audio", "stopAll", [this](ScriptCall&) { m_mixer.stopAll(); });
    m_scripts->bind("audio", "setVolume", [this](ScriptCall& call) {
        const double volume = call.number(1);
        if (!call.failed())
            m_mixer.setMasterVolume(static_cast<float>(volume));
    });
    m_scripts->bind("audio", "volume", [this](ScriptCall& call) {
        call.push(static_cast<double>(m_mixer.masterVolume()));
    });
    m_scripts->bind("audio", "setVoice", [this](ScriptCall& call) {
        const auto id = voiceId(call);
        auto state = m_mixer.voice(id);
        if (state)
            readVoice(call, state->options);
        call.push(state && !call.failed() && m_mixer.setVoice(id, state->options));
    });
    m_scripts->bind("audio", "voice", [this](ScriptCall& call) {
        if (auto state = m_mixer.voice(voiceId(call))) {
            const auto& v = state->options;
            call.pushJson(json::Value{{"bus", v.bus},
                                      {"volume", v.volume},
                                      {"pitch", v.pitch},
                                      {"pan", v.pan},
                                      {"loop", v.loop},
                                      {"muted", v.muted},
                                      {"paused", v.paused},
                                      {"position", state->position},
                                      {"duration", state->duration}}
                              .dump());
        } else
            call.pushNil();
    });
    m_scripts->bind("audio", "seek", [this](ScriptCall& call) {
        const auto id = voiceId(call);
        const auto seconds = call.number(2);
        call.push(!call.failed() && m_mixer.seek(id, seconds));
    });
    m_scripts->bind("audio", "setBus", [this](ScriptCall& call) {
        const auto name = call.string(1);
        if (!call.isTable(2)) {
            call.fail("expected a bus options table");
            return;
        }
        auto b = m_mixer.bus(name).value_or(AudioBus{});
        if (auto parent = call.optString(2, "parent"))
            b.parent = *parent;
        if (auto volume = call.optNumber(2, "volume"))
            b.volume = static_cast<float>(*volume);
        if (auto muted = call.optBoolean(2, "muted"))
            b.muted = *muted;
        if (auto paused = call.optBoolean(2, "paused"))
            b.paused = *paused;
        call.push(!call.failed() && m_mixer.setBuses({{name, b}}));
    });
    m_scripts->bind("audio", "bus", [this](ScriptCall& call) {
        if (auto b = m_mixer.bus(call.string(1))) {
            call.pushJson(json::Value{
                {"parent", b->parent},
                {"volume", b->volume},
                {"muted", b->muted},
                {"paused",
                 b->paused}}.dump());
        } else
            call.pushNil();
    });
    m_scripts->bind("audio", "stopBus", [this](ScriptCall& call) {
        const auto name = call.string(1);
        call.push(!call.failed() && m_mixer.stopBus(name));
    });
}
} // namespace splitter
