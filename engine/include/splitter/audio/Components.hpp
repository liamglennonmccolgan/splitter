#pragma once
#include <string>
namespace splitter {
class ComponentRegistry;
struct AudioListener {
    bool enabled = true;
    int priority = 0;
};

/// A sound attached to the entity's world transform. Toggle playing to retrigger.
struct AudioSource {
    std::string sound;
    std::string bus = "master";
    float volume = 1;
    float pitch = 1;
    bool loop = false;
    bool playing = true;
    bool paused = false;
    float minDistance = 1;
    float maxDistance = 100;
    float rolloff = 1;
    float doppler = 1;
    float reverbSend = 1;
};

/// Spherical listener region, in world metres.
struct AudioReverbZone {
    bool enabled = true;
    int priority = 0;
    float innerRadius = 3;
    float outerRadius = 10;
    float wet = 0.35f;
    float decay = 1.5f;
    float damping = 0.35f;
};
void registerAudioComponents(ComponentRegistry& registry);
} // namespace splitter
