#include "splitter/audio/Components.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/runtime/Game.hpp"

#include <algorithm>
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
    if (auto send = call.optNumber(2, "reverbSend"))
        options.reverbSend = static_cast<float>(*send);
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
    if (auto repeat = call.optNumber(2, "repeat"))
        options.repeat = static_cast<int>(std::clamp(*repeat, -1.0, 1e9));
    if (auto fade = call.optNumber(2, "fadeIn"))
        options.fadeIn = static_cast<float>(*fade);
    if (auto muted = call.optBoolean(2, "muted"))
        options.muted = *muted;
    if (auto paused = call.optBoolean(2, "paused"))
        options.paused = *paused;
    if (auto point = call.optVec3(2, "source")) {
        if (!options.spatial)
            options.spatial.emplace();
        options.spatial->position = *point;
    }
    if (auto spatial = call.optBoolean(2, "spatial")) {
        if (!*spatial)
            options.spatial.reset();
        else if (!options.spatial)
            options.spatial.emplace();
    }
    if (options.spatial) {
        auto& s = *options.spatial;
        if (auto velocity = call.optVec3(2, "velocity"))
            s.velocity = *velocity;
        if (auto value = call.optNumber(2, "minDistance"))
            s.minDistance = static_cast<float>(*value);
        if (auto value = call.optNumber(2, "maxDistance"))
            s.maxDistance = static_cast<float>(*value);
        if (auto value = call.optNumber(2, "rolloff"))
            s.rolloff = static_cast<float>(*value);
        if (auto value = call.optNumber(2, "doppler"))
            s.doppler = static_cast<float>(*value);
    }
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

void Game::resetSpatialAudio() {
    for (auto& [key, track] : m_sources)
        m_mixer.stop(track.id);
    m_sources.clear();
    m_listenerEntity = {};
    m_mixer.setListener({});
    m_mixer.setReverbZone({}, 0);
}

void Game::updateSpatialAudio(float dt) {
    ListenerPose pose;
    Entity listener;
    int priority = 0;
    m_world.each<AudioListener, Transform3D>([&](Entity e, AudioListener& l, Transform3D& t) {
        if (!l.enabled ||
            (listener.valid() &&
             (l.priority < priority || (l.priority == priority && e.index > listener.index))))
            return;
        listener = e;
        priority = l.priority;
        pose.position = t.position;
        pose.rotation = t.rotation;
    });
    if (listener.valid() && listener == m_listenerEntity && dt > 0)
        pose.velocity = (pose.position - m_listenerPosition) / dt;
    if (listener.valid() || m_listenerEntity.valid())
        m_mixer.setListener(pose);
    m_listenerEntity = listener;
    m_listenerPosition = pose.position;

    Entity zone;
    Reverb environment;
    float weight = 0;
    int zonePriority = 0;
    if (listener.valid()) {
        m_world.each<AudioReverbZone, Transform3D>(
            [&](Entity e, AudioReverbZone& z, Transform3D& t) {
                if (!z.enabled || !(z.innerRadius >= 0 && z.outerRadius > z.innerRadius &&
                                    std::isfinite(z.outerRadius)))
                    return;
                const float d = length(t.position - pose.position);
                Reverb r{z.wet, z.decay, z.damping};
                if (!(d < z.outerRadius) || !r.valid())
                    return;
                float w = std::min(1.0f, (z.outerRadius - d) / (z.outerRadius - z.innerRadius));
                if (zone.valid() && (z.priority < zonePriority ||
                                     (z.priority == zonePriority &&
                                      (w < weight || (w == weight && e.index > zone.index)))))
                    return;
                zone = e;
                zonePriority = z.priority;
                weight = w;
                environment = r;
            });
    }
    m_mixer.setReverbZone(environment, weight);

    for (auto& [key, track] : m_sources)
        track.seen = false;
    m_world.each<AudioSource, Transform3D>([&](Entity entity, AudioSource& source, Transform3D& t) {
        if (!source.playing || source.sound.empty())
            return;
        auto& track = m_sources[entity.toBits()];
        if (track.sound != source.sound) {
            if (track.id)
                m_mixer.stop(track.id);
            track = {0, source.sound, t.position, true};
        }
        if (track.id && !m_mixer.playing(track.id)) {
            source.playing = false;
            return;
        }
        VoiceOptions options;
        options.bus = source.bus;
        options.reverbSend = source.reverbSend;
        options.volume = source.volume;
        options.pitch = source.pitch;
        options.paused = source.paused;
        options.loop = source.loop;
        const Vec3 velocity = dt > 0 ? (t.position - track.position) / dt : Vec3{};
        options.spatial = SpatialSound{t.position,         velocity,       source.minDistance,
                                       source.maxDistance, source.rolloff, source.doppler};
        if (!track.id)
            track.id = playSound(source.sound, options);
        else if (!m_mixer.setVoice(track.id, options)) {
            m_mixer.stop(track.id);
            track.id = 0;
        }
        track.position = t.position;
        track.seen = track.id != 0;
        source.playing = track.seen;
    });
    std::erase_if(m_sources, [this](const auto& entry) {
        if (entry.second.seen)
            return false;
        if (entry.second.id)
            m_mixer.stop(entry.second.id);
        return true;
    });
}

void Game::bindAudioScripts() {
    m_scripts->bind("audio", "setReverb", [this](ScriptCall& call) {
        if (!call.isTable(1)) {
            call.fail("expected a reverb settings table");
            return;
        }
        auto r = m_mixer.reverb();
        if (auto n = call.optNumber(1, "wet"))
            r.wet = static_cast<float>(*n);
        if (auto n = call.optNumber(1, "decay"))
            r.decay = static_cast<float>(*n);
        if (auto n = call.optNumber(1, "damping"))
            r.damping = static_cast<float>(*n);
        call.push(!call.failed() && m_mixer.setReverb(r));
    });
    m_scripts->bind("audio", "reverb", [this](ScriptCall& call) {
        auto r = m_mixer.effectiveReverb();
        call.pushTable().set("wet", r.wet).set("decay", r.decay).set("damping", r.damping);
    });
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
    m_scripts->bind("audio", "stream", [this](ScriptCall& call) {
        const auto path = call.string(1);
        VoiceOptions options;
        if (!call.isNil(2))
            readVoice(call, options);
        if (!call.failed())
            call.push(static_cast<double>(m_mixer.playStream(m_assets.resolve(path), options)));
    });
    m_scripts->bind("audio", "playing",
                    [this](ScriptCall& call) { call.push(m_mixer.playing(voiceId(call))); });
    m_scripts->bind("audio", "stop", [this](ScriptCall& call) {
        const auto id = voiceId(call);
        if (!call.failed())
            m_mixer.stop(id, call.isNil(2) ? 0.0f : static_cast<float>(call.number(2)));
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
            ScriptTable info = call.pushTable();
            info.set("bus", v.bus);
            info.set("volume", v.volume);
            info.set("pitch", v.pitch);
            info.set("pan", v.pan);
            info.set("loop", v.loop);
            info.set("muted", v.muted);
            info.set("paused", v.paused);
            info.set("position", state->position);
            info.set("duration", state->duration);
            info.set("streaming", state->streaming);
            info.set("reverbSend", v.reverbSend);
            info.set("spatial", v.spatial.has_value());
            if (v.spatial) {
                const auto& s = *v.spatial;
                info.set("source", s.position);
                info.set("velocity", s.velocity);
                info.set("minDistance", s.minDistance);
                info.set("maxDistance", s.maxDistance);
                info.set("rolloff", s.rolloff);
                info.set("doppler", s.doppler);
            }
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
            ScriptTable info = call.pushTable();
            info.set("parent", b->parent);
            info.set("volume", b->volume);
            info.set("muted", b->muted);
            info.set("paused", b->paused);
        } else
            call.pushNil();
    });
    m_scripts->bind("audio", "stopBus", [this](ScriptCall& call) {
        const auto name = call.string(1);
        const auto fade = call.isNil(2) ? 0.0f : static_cast<float>(call.number(2));
        call.push(!call.failed() && m_mixer.stopBus(name, fade));
    });
}
} // namespace splitter
