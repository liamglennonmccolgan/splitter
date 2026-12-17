#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

struct SDL_AudioStream;

namespace splitter {

/// Decoded audio: interleaved stereo float samples at Mixer::kSampleRate.
struct SoundBuffer {
    std::vector<float> samples;
    [[nodiscard]] std::size_t frames() const { return samples.size() / 2; }
};

/// Shared so a sound can be hot-reloaded while the old version is still playing.
using Sound = std::shared_ptr<const SoundBuffer>;

/// Decodes WAV or Ogg Vorbis file contents (detected from the header) and
/// converts them to the mixer's format. Works without an audio device.
std::optional<Sound> decodeSound(std::string_view fileBytes);

/// Mixes any number of playing sounds into one stereo stream.
///
/// Pure software and thread-safe: the audio device calls mix() from its own
/// thread, the game calls play()/stop() from the main thread, and tests call
/// mix() directly with no device at all.
class Mixer {
public:
    static constexpr int kSampleRate = 48000;
    static constexpr int kChannels = 2;
    using VoiceId = std::uint32_t;

    /// Starts a sound. Returns an id for stop(), or 0 if `sound` is empty.
    VoiceId play(Sound sound, float volume = 1.0f, bool loop = false);
    void stop(VoiceId voice);
    void stopAll();
    [[nodiscard]] bool playing(VoiceId voice) const;
    [[nodiscard]] std::size_t activeVoices() const;

    void setMasterVolume(float volume);
    [[nodiscard]] float masterVolume() const;

    /// Writes `frames` stereo frames into `out` (2 * frames floats), replacing
    /// its contents, and advances every voice. Finished voices are removed.
    void mix(float* out, std::size_t frames);

private:
    struct Voice {
        VoiceId id = 0;
        Sound sound;
        std::size_t cursor = 0; ///< in frames
        float volume = 1.0f;
        bool loop = false;
    };

    mutable std::mutex m_mutex;
    std::vector<Voice> m_voices;
    VoiceId m_nextId = 1;
    float m_master = 1.0f;
};

/// Connects a Mixer to the default playback device through SDL.
class AudioDevice {
public:
    AudioDevice() = default;
    ~AudioDevice();
    AudioDevice(const AudioDevice&) = delete;
    AudioDevice& operator=(const AudioDevice&) = delete;

    /// Opens the device and starts pulling from `mixer`. Returns false (after
    /// logging) if no device is available; the game keeps running silently.
    bool open(Mixer& mixer);
    void close();
    [[nodiscard]] bool isOpen() const { return m_stream != nullptr; }

private:
    SDL_AudioStream* m_stream = nullptr;
    Mixer* m_mixer = nullptr;
    bool m_ownsSubsystem = false;
    std::vector<float> m_scratch;

    friend struct AudioDeviceCallback;
};

} // namespace splitter
