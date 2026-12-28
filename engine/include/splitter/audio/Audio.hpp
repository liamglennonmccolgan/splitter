#pragma once

#include "splitter/core/Math3D.hpp"
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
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

/// Buses form a tree rooted at "master". Only the root has an empty parent.
/// Muting keeps playback moving. Pausing freezes every cursor below the bus.
struct AudioBus {
    std::string parent = "master";
    float volume = 1.0f;
    bool muted = false;
    bool paused = false;
};
using AudioBuses = std::map<std::string, AudioBus, std::less<>>;

struct Reverb {
    float wet = 0;         ///< Return level, 0 (off) to 1.
    float decay = 1.5f;    ///< Seconds to drop by 60 dB.
    float damping = 0.35f; ///< High frequency absorption, 0 to 1.
    [[nodiscard]] bool valid() const;
    bool operator==(const Reverb&) const = default;
};

struct ListenerPose {
    Vec3 position;
    Vec3 velocity;
    Quat rotation;
};

struct SpatialSound {
    Vec3 position;
    Vec3 velocity;
    float minDistance = 1.0f;
    float maxDistance = 100.0f;
    float rolloff = 1.0f;
    float doppler = 1.0f;
};

struct VoiceOptions {
    std::string bus = "master";
    float volume = 1.0f;
    float pan = 0.0f;   ///< Stereo balance, -1 left to +1 right.
    float pitch = 1.0f; ///< Positive playback rate. 2 plays an octave up in half the time.
    bool loop = false;
    int repeat = 0;      ///< How many more times to play after the first. `loop` never ends.
    float fadeIn = 0.0f; ///< Seconds to rise from silence. Only read when the sound starts.
    bool muted = false;
    bool paused = false;
    std::optional<SpatialSound> spatial = std::nullopt;
    float reverbSend = 1.0f;
};

struct VoiceState {
    VoiceOptions options;
    double position = 0.0; ///< Seconds in the source sound.
    double duration = 0.0;
    bool streaming = false;
    bool stopping = false; ///< Fading out after a stop.
};

/// Mixes any number of playing sounds into one stereo stream.
///
/// Pure software and thread-safe: the audio device calls mix() from its own
/// thread, the game calls play()/stop() from the main thread, and tests call
/// mix() directly with no device at all.
class Mixer {
public:
    Mixer();
    ~Mixer();
    static constexpr int kSampleRate = 48000;
    static constexpr int kChannels = 2;
    using VoiceId = std::uint32_t;

    /// Starts a sound. Returns an id for stop(), or 0 if `sound` is empty.
    VoiceId play(Sound sound, float volume = 1.0f, bool loop = false);
    VoiceId play(Sound sound, const VoiceOptions& options);
    /// File-backed Ogg Vorbis or 16-bit PCM WAV. Call pumpStreams each game frame.
    VoiceId playStream(const std::string& path, const VoiceOptions& options = {});
    void pumpStreams();
    /// Changes controls and routing without restarting the sound.
    bool setVoice(VoiceId id, const VoiceOptions& options);
    [[nodiscard]] std::optional<VoiceState> voice(VoiceId id) const;
    bool seek(VoiceId id, double seconds);
    /// With a fade, the sound is still playing() until it is silent. Stopping it again while it
    /// fades changes nothing, unless it is to end at once.
    void stop(VoiceId voice, float fadeSeconds = 0.0f);
    void stopAll();
    [[nodiscard]] bool playing(VoiceId voice) const;
    [[nodiscard]] std::size_t activeVoices() const;

    /// Adds or replaces buses atomically. Rejects missing parents and cycles.
    bool setBuses(const AudioBuses& changes, std::string* error = nullptr);
    [[nodiscard]] std::optional<AudioBus> bus(std::string_view name) const;
    /// Stops the entire subtree, leaving the routing intact.
    bool stopBus(std::string_view name, float fadeSeconds = 0.0f);
    /// Positions are metres, velocities metres per second. The default listener is at the origin.
    bool setListener(const ListenerPose& pose);
    bool setReverb(Reverb settings);
    [[nodiscard]] Reverb reverb() const;
    [[nodiscard]] Reverb effectiveReverb() const;
    /// Blend the listener's environment with the global reverb. Zero clears it.
    bool setReverbZone(Reverb zone, float weight);
    void setMasterVolume(float volume);
    [[nodiscard]] float masterVolume() const;

    /// Writes `frames` stereo frames into `out` (2 * frames floats), replacing
    /// its contents, and advances every voice. Finished voices are removed.
    void mix(float* out, std::size_t frames);

private:
    struct ReverbFilter;
    std::unique_ptr<ReverbFilter> m_filter;
    Reverb m_global, m_zone, m_effective;
    float m_weight = 0;
    void updateReverb();
    void mixBlock(float* out, std::size_t frames);
    struct Stream;
    struct Voice {
        VoiceId id = 0;
        Sound sound;
        VoiceOptions options;
        std::shared_ptr<Stream> stream = {};
        std::size_t frames = 0;
        double sampleRate = kSampleRate;
        double cursor = 0.0; ///< Fractional source frame.
        double rate = 1.0;
        float left = 1.0f;
        float right = 1.0f;
        bool paused = false;
        int repeats = 0;       ///< Still to come.
        float fade = 1.0f;     ///< From 0 to 1, on top of the volume.
        float fadeStep = 0.0f; ///< What `fade` changes by in each output frame.
        bool stopping = false;

        [[nodiscard]] bool wraps() const { return options.loop || repeats > 0; }
    };
    /// True if the voice can go at once.
    static bool beginStop(Voice& voice, float fadeSeconds);

    VoiceId startVoice(Voice voice);
    // Retain decoders until the game thread collects finished voices.
    std::mutex m_pumpMutex;
    std::map<VoiceId, std::shared_ptr<Stream>> m_streams;
    Voice* findVoice(VoiceId id);
    void updateRoute(Voice& voice) const;
    ListenerPose m_listener;
    AudioBuses m_buses{{"master", AudioBus{""}}};
    mutable std::mutex m_mutex;
    std::vector<Voice> m_voices;
    VoiceId m_nextId = 1;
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
