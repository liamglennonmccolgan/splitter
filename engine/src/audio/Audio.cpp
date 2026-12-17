#include "splitter/audio/Audio.hpp"

#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#include <algorithm>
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

Mixer::VoiceId Mixer::play(Sound sound, float volume, bool loop) {
    if (!sound || sound->frames() == 0) {
        return 0;
    }
    std::lock_guard lock(m_mutex);
    const VoiceId id = m_nextId++;
    m_voices.push_back(Voice{id, std::move(sound), 0, volume, loop});
    return id;
}

void Mixer::stop(VoiceId voice) {
    std::lock_guard lock(m_mutex);
    std::erase_if(m_voices, [&](const Voice& v) { return v.id == voice; });
}

void Mixer::stopAll() {
    std::lock_guard lock(m_mutex);
    m_voices.clear();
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
    m_master = std::max(0.0f, volume);
}

float Mixer::masterVolume() const {
    std::lock_guard lock(m_mutex);
    return m_master;
}

void Mixer::mix(float* out, std::size_t frames) {
    std::fill(out, out + frames * kChannels, 0.0f);
    std::lock_guard lock(m_mutex);
    for (Voice& voice : m_voices) {
        const auto& samples = voice.sound->samples;
        const std::size_t length = voice.sound->frames();
        const float gain = voice.volume * m_master;
        std::size_t written = 0;
        while (written < frames && voice.cursor < length) {
            const std::size_t n = std::min(frames - written, length - voice.cursor);
            const float* src = samples.data() + voice.cursor * kChannels;
            float* dst = out + written * kChannels;
            for (std::size_t i = 0; i < n * kChannels; ++i) {
                dst[i] += src[i] * gain;
            }
            written += n;
            voice.cursor += n;
            if (voice.cursor >= length && voice.loop) {
                voice.cursor = 0;
            }
        }
    }
    std::erase_if(m_voices, [](const Voice& v) { return v.cursor >= v.sound->frames(); });
    // Many overlapping sounds can exceed full scale; clip instead of wrapping.
    for (std::size_t i = 0; i < frames * kChannels; ++i) {
        out[i] = std::clamp(out[i], -1.0f, 1.0f);
    }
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
