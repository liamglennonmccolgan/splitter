#include "splitter/audio/Audio.hpp"

#include "Stream.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace splitter {

namespace {

const SDL_AudioSpec kMixSpec{SDL_AUDIO_F32, Mixer::kChannels, Mixer::kSampleRate};

std::optional<Sound> convert(const SDL_AudioSpec& spec, const Uint8* data, int length) {
    Uint8* converted = nullptr;
    int convertedLength = 0;
    if (!SDL_ConvertAudioSamples(&spec, data, length, &kMixSpec, &converted, &convertedLength)) {
        log::error("Cannot convert audio: {}", SDL_GetError());
        return std::nullopt;
    }
    auto buffer = std::make_shared<SoundBuffer>();
    buffer->samples.resize(static_cast<std::size_t>(convertedLength) / sizeof(float));
    std::memcpy(buffer->samples.data(), converted, buffer->samples.size() * sizeof(float));
    SDL_free(converted);
    return Sound(std::move(buffer));
}

std::optional<Sound> decodeWav(std::string_view bytes) {
    SDL_IOStream* io = SDL_IOFromConstMem(bytes.data(), bytes.size());
    SDL_AudioSpec spec;
    Uint8* data = nullptr;
    Uint32 length = 0;
    if (!SDL_LoadWAV_IO(io, true, &spec, &data, &length)) {
        log::error("Cannot decode WAV: {}", SDL_GetError());
        return std::nullopt;
    }
    auto sound = convert(spec, data, static_cast<int>(length));
    SDL_free(data);
    return sound;
}

std::optional<Sound> decodeOgg(std::string_view bytes) {
    int channels = 0;
    int rate = 0;
    short* samples = nullptr;
    const int frames =
        stb_vorbis_decode_memory(reinterpret_cast<const unsigned char*>(bytes.data()),
                                 static_cast<int>(bytes.size()), &channels, &rate, &samples);
    if (frames < 0 || samples == nullptr) {
        log::error("Cannot decode Ogg Vorbis data");
        return std::nullopt;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_S16, channels, rate};
    auto sound = convert(spec, reinterpret_cast<const Uint8*>(samples),
                         frames * channels * static_cast<int>(sizeof(short)));
    std::free(samples);
    return sound;
}

} // namespace

std::optional<Sound> decodeSound(std::string_view bytes) {
    if (bytes.size() >= 4 && bytes.substr(0, 4) == "OggS") {
        return decodeOgg(bytes);
    }
    if (bytes.size() >= 4 && bytes.substr(0, 4) == "RIFF") {
        return decodeWav(bytes);
    }
    log::error("Unknown audio format (expected WAV or Ogg Vorbis)");
    return std::nullopt;
}

// --- Mixer ---------------------------------------------------------------------

namespace {
bool finiteVector(Vec3 v) {
    return std::isfinite(lengthSquared(v));
}

bool valid(const VoiceOptions& options) {
    if (!(options.reverbSend >= 0 && options.reverbSend <= 1))
        return false;
    if (options.spatial) {
        const auto& s = *options.spatial;
        if (!finiteVector(s.position) || !finiteVector(s.velocity) ||
            !(s.minDistance > 0 && s.maxDistance > s.minDistance && std::isfinite(s.maxDistance)) ||
            !(s.rolloff >= 0 && std::isfinite(s.rolloff)) ||
            !(s.doppler >= 0 && std::isfinite(s.doppler)))
            return false;
    }
    return options.repeat >= 0 && options.fadeIn >= 0.0f && std::isfinite(options.fadeIn) &&
           std::isfinite(options.volume) && options.volume >= 0.0f &&
           std::isfinite(options.pitch) && options.pitch > 0.0f && options.pan >= -1.0f &&
           options.pan <= 1.0f;
}
} // namespace

bool Reverb::valid() const {
    return wet >= 0 && wet <= 1 && decay > 0 && std::isfinite(decay) && damping >= 0 &&
           damping <= 1;
}

// Four delay lines with an orthogonal feedback matrix. Different lengths
// spread the echoes, and a one-pole filter absorbs highs on each trip.
struct Mixer::ReverbFilter {
    struct Line {
        explicit Line(std::size_t n) : samples(n) {}
        std::vector<float> samples;
        std::size_t index = 0;
        float gain = 0, low = 0;
    };
    Line lines[4] = {Line(1423), Line(1601), Line(1867), Line(2053)};
    void tune(float decay) {
        for (auto& line : lines)
            line.gain =
                std::min(0.99999f, std::pow(0.001f, static_cast<float>(line.samples.size()) /
                                                        Mixer::kSampleRate / decay));
    }
    void apply(float* out, float input, Reverb r) {
        float feedback[4];
        float halfSum = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            auto& l = lines[i];
            float value = l.samples[l.index];
            out[i % 2] += value * (0.5f * r.wet);
            l.low = value + 0.98f * r.damping * (l.low - value);
            feedback[i] = l.low * l.gain;
            halfSum += 0.5f * feedback[i];
        }
        for (std::size_t i = 0; i < 4; ++i) {
            auto& l = lines[i];
            float next = input + feedback[i] - halfSum;
            l.samples[l.index] = std::abs(next) < 1e-15f ? 0 : next;
            if (++l.index == l.samples.size())
                l.index = 0;
        }
    }
    void clear() {
        for (auto& l : lines) {
            std::fill(l.samples.begin(), l.samples.end(), 0.0f);
            l.low = 0;
        }
    }
};

Mixer::Mixer() = default;
Mixer::~Mixer() = default;

bool Mixer::setReverb(Reverb settings) {
    if (!settings.valid())
        return false;
    std::lock_guard lock(m_mutex);
    m_global = settings;
    updateReverb();
    return true;
}
Reverb Mixer::reverb() const {
    std::lock_guard lock(m_mutex);
    return m_global;
}
Reverb Mixer::effectiveReverb() const {
    std::lock_guard lock(m_mutex);
    return m_effective;
}
bool Mixer::setReverbZone(Reverb zone, float weight) {
    if (!zone.valid() || !(weight >= 0 && weight <= 1))
        return false;
    std::lock_guard lock(m_mutex);
    m_zone = zone;
    m_weight = weight;
    updateReverb();
    return true;
}
void Mixer::updateReverb() {
    Reverb r{std::lerp(m_global.wet, m_zone.wet, m_weight),
             std::lerp(m_global.decay, m_zone.decay, m_weight),
             std::lerp(m_global.damping, m_zone.damping, m_weight)};
    if (r == m_effective)
        return;
    if (r.wet > 0) {
        if (!m_filter)
            m_filter = std::make_unique<ReverbFilter>();
        m_filter->tune(r.decay);
    } else
        m_filter.reset();
    m_effective = r;
}

bool Mixer::setBuses(const AudioBuses& changes, std::string* error) {
    std::lock_guard lock(m_mutex);
    auto next = m_buses;
    for (const auto& [name, settings] : changes)
        next.insert_or_assign(name, settings);
    for (const auto& [name, settings] : next) {
        auto reject = [&](const std::string& reason) {
            if (error)
                *error = "audio bus '" + name + "': " + reason;
            return false;
        };
        if (name.empty() || (name == "master") != settings.parent.empty())
            return reject("only master may have no parent");
        if (!std::isfinite(settings.volume) || settings.volume < 0.0f)
            return reject("expected a non-negative finite volume");
        auto* current = &settings;
        for (std::size_t depth = 0; !current->parent.empty(); ++depth) {
            if (depth >= next.size())
                return reject("routing cycle");
            auto it = next.find(current->parent);
            if (it == next.end())
                return reject("unknown parent '" + current->parent + "'");
            current = &it->second;
        }
    }
    m_buses.swap(next);
    for (auto& v : m_voices)
        updateRoute(v);
    return true;
}

std::optional<AudioBus> Mixer::bus(std::string_view name) const {
    std::lock_guard lock(m_mutex);
    auto it = m_buses.find(name);
    if (it == m_buses.end())
        return std::nullopt;
    return it->second;
}

bool Mixer::stopBus(std::string_view name, float fadeSeconds) {
    std::lock_guard lock(m_mutex);
    if (!m_buses.contains(name))
        return false;
    if (name == "master" && m_filter && !(fadeSeconds > 0.0f))
        m_filter->clear();
    std::erase_if(m_voices, [&](Voice& v) {
        std::string_view route = v.options.bus;
        while (!route.empty()) {
            if (route == name)
                return beginStop(v, fadeSeconds);
            route = m_buses.find(route)->second.parent;
        }
        return false;
    });
    return true;
}

bool Mixer::setListener(const ListenerPose& pose) {
    const auto q = pose.rotation;
    const float norm = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    if (!finiteVector(pose.position) || !finiteVector(pose.velocity) || !std::isfinite(norm) ||
        norm < 1e-8f)
        return false;
    std::lock_guard lock(m_mutex);
    m_listener = pose;
    m_listener.rotation = normalize(q);
    for (auto& v : m_voices)
        if (v.options.spatial)
            updateRoute(v);
    return true;
}

// Resolve the full route on control changes. The audio callback never looks up bus names.
void Mixer::updateRoute(Voice& v) const {
    const auto& options = v.options;
    float gain = options.muted ? 0.0f : options.volume;
    v.paused = options.paused;
    std::string_view route = options.bus;
    while (!route.empty()) {
        const auto& b = m_buses.find(route)->second;
        // Master gain is applied once after the shared effect return.
        if (!b.parent.empty())
            gain = b.muted ? 0.0f : gain * b.volume;
        v.paused = v.paused || b.paused;
        route = b.parent;
    }
    float pan = options.pan;
    v.rate = options.pitch * (v.sampleRate / kSampleRate);
    if (options.spatial) {
        const auto& s = *options.spatial;
        const auto offset = s.position - m_listener.position;
        const float d = length(offset);
        if (d >= s.maxDistance) {
            gain = 0;
        } else if (d > 0) {
            const auto direction = offset / d;
            pan =
                std::clamp(pan + dot(direction, rotate(m_listener.rotation, kRight)), -1.0f, 1.0f);
            if (d > s.minDistance) {
                const float range = s.maxDistance - s.minDistance;
                gain *= ((s.maxDistance - d) / range) /
                        (1.0f + s.rolloff * ((d - s.minDistance) / s.minDistance));
            }
            // Project each velocity onto the listener-to-source ray. Clamp before
            // division so a teleport cannot turn playback backwards.
            constexpr float speed = 343.0f;
            auto radial = [&](Vec3 velocity) {
                return std::clamp(s.doppler * dot(velocity, direction), -0.9f * speed,
                                  0.9f * speed);
            };
            v.rate *= std::clamp(
                (speed + radial(m_listener.velocity)) / (speed + radial(s.velocity)), 0.5f, 2.0f);
        }
    }
    v.left = gain * std::min(1.0f, 1.0f - pan);
    v.right = gain * std::min(1.0f, 1.0f + pan);
}

Mixer::VoiceId Mixer::play(Sound sound, float volume, bool loop) {
    VoiceOptions options;
    options.volume = volume;
    options.loop = loop;
    return play(std::move(sound), options);
}

Mixer::VoiceId Mixer::play(Sound sound, const VoiceOptions& options) {
    if (!sound || !sound->frames())
        return 0;
    Voice voice{0, std::move(sound), options};
    voice.frames = voice.sound->frames();
    return startVoice(std::move(voice));
}

Mixer::VoiceId Mixer::startVoice(Voice voice) {
    std::lock_guard lock(m_mutex);
    if (!valid(voice.options) || !m_buses.contains(voice.options.bus))
        return 0;
    const VoiceId id = m_nextId++;
    if (!m_nextId)
        ++m_nextId;
    voice.id = id;
    voice.repeats = voice.options.repeat;
    if (voice.options.fadeIn > 0.0f) {
        voice.fade = 0.0f;
        voice.fadeStep = 1.0f / (voice.options.fadeIn * static_cast<float>(kSampleRate));
    }
    if (voice.stream)
        m_streams.emplace(id, voice.stream);
    auto& v = m_voices.emplace_back(std::move(voice));
    updateRoute(v);
    return id;
}

Mixer::Voice* Mixer::findVoice(VoiceId id) {
    for (auto& v : m_voices)
        if (v.id == id)
            return &v;
    return nullptr;
}

bool Mixer::setVoice(VoiceId id, const VoiceOptions& options) {
    std::lock_guard lock(m_mutex);
    auto* v = findVoice(id);
    if (!v || !valid(options) || !m_buses.contains(options.bus))
        return false;
    v->options = options;
    updateRoute(*v);
    return true;
}

std::optional<VoiceState> Mixer::voice(VoiceId id) const {
    std::lock_guard lock(m_mutex);
    for (const auto& v : m_voices) {
        if (v.id == id)
            return VoiceState{v.options, v.cursor / v.sampleRate,
                              static_cast<double>(v.frames) / v.sampleRate, !!v.stream, v.stopping};
    }
    return std::nullopt;
}

bool Mixer::seek(VoiceId id, double seconds) {
    std::unique_lock lock(m_mutex);
    auto* v = findVoice(id);
    if (!v)
        return false;
    const double frame = seconds * v->sampleRate;
    if (!(frame >= 0 && frame < static_cast<double>(v->frames)))
        return false;
    v->cursor = frame;
    if (v->stream) {
        lock.unlock();
        pumpStreams();
        return playing(id);
    }
    return true;
}

bool Mixer::beginStop(Voice& voice, float fadeSeconds) {
    // Nobody hears a paused sound fade, and it would never end.
    if (!(fadeSeconds > 0.0f) || !std::isfinite(fadeSeconds) || voice.paused) {
        return true;
    }
    if (!voice.stopping) {
        voice.stopping = true;
        voice.fadeStep = -voice.fade / (fadeSeconds * static_cast<float>(kSampleRate));
    }
    return voice.fadeStep >= 0.0f; // it had not made a sound yet
}

void Mixer::stop(VoiceId voice, float fadeSeconds) {
    std::lock_guard lock(m_mutex);
    std::erase_if(m_voices, [&](Voice& v) { return v.id == voice && beginStop(v, fadeSeconds); });
}

void Mixer::stopAll() {
    std::lock_guard lock(m_mutex);
    m_voices.clear();
    if (m_filter)
        m_filter->clear();
}

bool Mixer::playing(VoiceId voice) const {
    std::lock_guard lock(m_mutex);
    return std::any_of(m_voices.begin(), m_voices.end(),
                       [&](const Voice& v) { return v.id == voice; });
}

std::size_t Mixer::activeVoices() const {
    std::lock_guard lock(m_mutex);
    return m_voices.size();
}

void Mixer::setMasterVolume(float volume) {
    std::lock_guard lock(m_mutex);
    if (!std::isfinite(volume))
        return;
    m_buses.at("master").volume = std::max(0.0f, volume);
}

float Mixer::masterVolume() const {
    std::lock_guard lock(m_mutex);
    return m_buses.at("master").volume;
}

void Mixer::mix(float* out, std::size_t frames) {
    if (!frames)
        return;
    std::fill(out, out + frames * kChannels, 0.0f);
    std::lock_guard lock(m_mutex);
    const auto& master = m_buses.at("master");
    if (master.paused)
        return;
    for (std::size_t i = 0; i < frames;) {
        const auto count = std::min<std::size_t>(frames - i, 512);
        mixBlock(out + 2 * i, count);
        i += count;
    }
    std::erase_if(m_voices,
                  [](const Voice& v) { return v.cursor >= static_cast<double>(v.frames); });
    for (std::size_t i = 0; i < frames * kChannels; ++i)
        out[i] = master.muted ? 0.0f : std::clamp(out[i] * master.volume, -1.0f, 1.0f);
}

void Mixer::mixBlock(float* out, std::size_t frames) {
    float sends[512]{};
    for (auto& v : m_voices) {
        if (v.paused || v.cursor >= static_cast<double>(v.frames))
            continue;
        const auto count = v.frames;
        auto at = [&](std::size_t frame) {
            return v.stream ? v.stream->at(frame) : v.sound->samples.data() + 2 * frame;
        };
        const auto length = static_cast<double>(count);
        for (std::size_t i = 0; i < frames; ++i) {
            const auto a = static_cast<std::size_t>(v.cursor);
            const auto b = a + 1 < count ? a + 1 : (v.wraps() ? 0 : a);
            const float fraction = static_cast<float>(v.cursor - static_cast<double>(a));
            const float* first = at(a);
            const float* second = at(b);
            // Underflow holds position until the next game-thread refill.
            if (!first || !second)
                break;
            auto sample = [&](std::size_t channel) {
                return first[channel] + (second[channel] - first[channel]) * fraction;
            };
            float left = sample(0), right = sample(1);
            if (v.options.spatial)
                left = right = 0.5f * (left + right);
            if (v.fadeStep != 0.0f) {
                v.fade += v.fadeStep;
                if (v.fade >= 1.0f) {
                    v.fade = 1.0f;
                    v.fadeStep = 0.0f;
                } else if (v.fade <= 0.0f) {
                    v.repeats = 0;
                    v.options.loop = false;
                    v.cursor = length; // done, and removed after the mix
                    break;
                }
            }
            left *= v.fade;
            right *= v.fade;
            out[2 * i] += v.left * left;
            out[2 * i + 1] += v.right * right;
            if (m_filter)
                sends[i] += 0.5f * v.options.reverbSend * (v.left * left + v.right * right);
            v.cursor += v.rate;
            if (v.cursor >= length) {
                if (!v.wraps())
                    break;
                if (!v.options.loop)
                    --v.repeats;
                v.cursor = std::fmod(v.cursor, length);
            }
        }
    }
    if (m_filter)
        for (std::size_t i = 0; i < frames; ++i)
            m_filter->apply(out + 2 * i, sends[i], m_effective);
}

// --- AudioDevice -----------------------------------------------------------------

struct AudioDeviceCallback {
    static void SDLCALL pull(void* userdata, SDL_AudioStream* stream, int additionalBytes, int) {
        auto& device = *static_cast<AudioDevice*>(userdata);
        const auto frames =
            static_cast<std::size_t>(additionalBytes) / (sizeof(float) * Mixer::kChannels);
        if (frames == 0) {
            return;
        }
        device.m_scratch.resize(frames * Mixer::kChannels);
        device.m_mixer->mix(device.m_scratch.data(), frames);
        SDL_PutAudioStreamData(stream, device.m_scratch.data(),
                               static_cast<int>(device.m_scratch.size() * sizeof(float)));
    }
};

AudioDevice::~AudioDevice() {
    close();
}

bool AudioDevice::open(Mixer& mixer) {
    close();
    if (!SDL_WasInit(SDL_INIT_AUDIO)) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
            log::warn("Audio unavailable: {}", SDL_GetError());
            return false;
        }
        m_ownsSubsystem = true;
    }
    m_mixer = &mixer;
    m_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &kMixSpec,
                                         &AudioDeviceCallback::pull, this);
    if (m_stream == nullptr) {
        log::warn("No audio device: {}", SDL_GetError());
        close();
        return false;
    }
    SDL_ResumeAudioStreamDevice(m_stream);
    log::info("Audio device open ({} Hz stereo)", Mixer::kSampleRate);
    return true;
}

void AudioDevice::close() {
    if (m_stream != nullptr) {
        SDL_DestroyAudioStream(m_stream);
        m_stream = nullptr;
    }
    if (m_ownsSubsystem) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        m_ownsSubsystem = false;
    }
    m_mixer = nullptr;
}

} // namespace splitter
