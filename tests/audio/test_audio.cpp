#include "TestUtil.hpp"

#include <splitter/audio/Audio.hpp>
#include <splitter/platform/FileSystem.hpp>

#include <doctest/doctest.h>

#include <vector>

using namespace splitter;

namespace {
Sound constantSound(std::size_t frames, float value) {
    auto buffer = std::make_shared<SoundBuffer>();
    buffer->samples.assign(frames * 2, value);
    return buffer;
}
std::optional<Sound> loadSample(const std::string& name) {
    const auto bytes = fs::readFile(test::sourceDir() + "/apps/platformer/assets/sounds/" + name);
    REQUIRE(bytes.has_value());
    return decodeSound(*bytes);
}
} // namespace

TEST_CASE("WAV and Ogg Vorbis files decode to 48 kHz stereo") {
    const auto wav = loadSample("jump.wav");
    REQUIRE(wav.has_value());
    // jump.wav is 0.16 s of mono audio.
    CHECK(static_cast<double>((*wav)->frames()) ==
          doctest::Approx(0.16 * Mixer::kSampleRate).epsilon(0.01));

    const auto ogg = loadSample("music.ogg");
    REQUIRE(ogg.has_value());
    CHECK((*ogg)->frames() > static_cast<std::size_t>(Mixer::kSampleRate)); // several seconds

    CHECK_FALSE(decodeSound("definitely not audio").has_value());
}

TEST_CASE("the mixer sums voices, applies volume, and drops finished sounds") {
    Mixer mixer;
    std::vector<float> out(8);
    const auto a = mixer.play(constantSound(3, 0.25f));
    mixer.play(constantSound(10, 0.5f), 0.5f);
    CHECK(mixer.activeVoices() == 2);

    mixer.mix(out.data(), 4);
    CHECK(out[0] == doctest::Approx(0.5f));  // 0.25 + 0.5 * 0.5
    CHECK(out[6] == doctest::Approx(0.25f)); // first sound ended after 3 frames
    CHECK_FALSE(mixer.playing(a));
    CHECK(mixer.activeVoices() == 1);

    mixer.stopAll();
    mixer.mix(out.data(), 4);
    CHECK(out[0] == 0.0f);
    CHECK(mixer.play(nullptr) == 0);
}

TEST_CASE("looping voices wrap around and loud mixes are clipped") {
    Mixer mixer;
    const auto loop = mixer.play(constantSound(2, 0.9f), 1.0f, true);
    mixer.play(constantSound(100, 0.9f));
    std::vector<float> out(20);
    mixer.mix(out.data(), 10);
    CHECK(mixer.playing(loop));
    CHECK(out[19] == 1.0f);
    mixer.stop(loop);
    CHECK_FALSE(mixer.playing(loop));
}
