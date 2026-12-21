#include "splitter/audio/Components.hpp"
#include "splitter/ecs/Reflection.hpp"

namespace splitter {
void registerAudioComponents(ComponentRegistry& registry) {
    registry.add<AudioListener>("AudioListener")
        .field("enabled", &AudioListener::enabled)
        .field("priority", &AudioListener::priority);
    registry.add<AudioSource>("AudioSource")
        .field("sound", &AudioSource::sound)
        .field("bus", &AudioSource::bus)
        .field("volume", &AudioSource::volume)
        .field("pitch", &AudioSource::pitch)
        .field("loop", &AudioSource::loop)
        .field("playing", &AudioSource::playing)
        .field("paused", &AudioSource::paused)
        .field("minDistance", &AudioSource::minDistance)
        .field("maxDistance", &AudioSource::maxDistance)
        .field("rolloff", &AudioSource::rolloff)
        .field("doppler", &AudioSource::doppler)
        .field("reverbSend", &AudioSource::reverbSend);
    registry.add<AudioReverbZone>("AudioReverbZone")
        .field("enabled", &AudioReverbZone::enabled)
        .field("priority", &AudioReverbZone::priority)
        .field("innerRadius", &AudioReverbZone::innerRadius)
        .field("outerRadius", &AudioReverbZone::outerRadius)
        .field("wet", &AudioReverbZone::wet)
        .field("decay", &AudioReverbZone::decay)
        .field("damping", &AudioReverbZone::damping);
}
} // namespace splitter
