#include "TestUtil.hpp"

#include <limits>
#include <splitter/audio/Audio.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/runtime/Game.hpp>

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

TEST_CASE("sounds fade in, fade out, and play a set number of times") {
    Mixer mixer;
    constexpr std::size_t kFrames = 4800; // a tenth of a second
    std::vector<float> out(kFrames * 2);
    VoiceOptions options;
    options.loop = true;
    options.fadeIn = 0.1f;
    const auto music = mixer.play(constantSound(100, 0.5f), options);
    mixer.mix(out.data(), kFrames);
    CHECK(out[0] < 0.01f);
    CHECK(out[kFrames] == doctest::Approx(0.25f).epsilon(0.01)); // half way
    mixer.mix(out.data(), kFrames);
    CHECK(out[0] == doctest::Approx(0.5f).epsilon(0.01));
    CHECK(out[2 * kFrames - 1] == doctest::Approx(0.5f));

    mixer.stop(music, 0.1f);
    CHECK(mixer.playing(music));
    CHECK(mixer.voice(music)->stopping);
    mixer.mix(out.data(), kFrames / 2);
    mixer.stop(music, 10.0f); // the first fade goes on
    mixer.mix(out.data(), kFrames);
    CHECK(out[0] == doctest::Approx(0.25f).epsilon(0.01));
    CHECK_FALSE(mixer.playing(music));

    options.fadeIn = 0.0f;
    options.bus = "effects";
    REQUIRE(mixer.setBuses({{"effects", {}}}));
    options.paused = true;
    const auto paused = mixer.play(constantSound(100, 0.5f), options);
    options.paused = false;
    const auto heard = mixer.play(constantSound(100, 0.5f), options);
    CHECK(mixer.stopBus("effects", 0.1f));
    CHECK_FALSE(mixer.playing(paused));
    CHECK(mixer.playing(heard));
    mixer.stop(heard);
    CHECK_FALSE(mixer.playing(heard));

    VoiceOptions thrice;
    thrice.repeat = 2;
    const auto beep = mixer.play(constantSound(100, 0.5f), thrice);
    mixer.mix(out.data(), 299);
    CHECK(mixer.playing(beep));
    mixer.mix(out.data(), 10);
    CHECK(out[0] == doctest::Approx(0.5f));
    CHECK(out[2] == 0.0f);
    CHECK_FALSE(mixer.playing(beep));
    thrice.repeat = -1;
    CHECK(mixer.play(constantSound(100, 0.5f), thrice) == 0);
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

TEST_CASE("audio buses multiply gains and reroute a playing subtree without changing siblings") {
    Mixer mixer;
    REQUIRE(mixer.setBuses({{"coin", {"effects", 0.5f}},
                            {"effects", {"master", 0.5f}},
                            {"music", {"master", 0.25f}}}));
    mixer.setMasterVolume(0.5f);
    const auto sound = constantSound(8, 1.0f);
    const auto coin = mixer.play(sound, VoiceOptions{"coin", 0.5f});
    const auto music = mixer.play(sound, VoiceOptions{"music"});
    REQUIRE(coin != 0);
    REQUIRE(music != 0);
    float out[2];
    mixer.mix(out, 1);
    CHECK(out[0] == doctest::Approx(0.1875f));
    REQUIRE(mixer.setBuses({{"effects", {"music", 0.5f}}}));
    mixer.mix(out, 1);
    CHECK(out[0] == doctest::Approx(0.140625f));
    CHECK(mixer.voice(coin)->position == doctest::Approx(2.0 / Mixer::kSampleRate));
    REQUIRE(mixer.stopBus("effects"));
    CHECK_FALSE(mixer.playing(coin));
    CHECK(mixer.playing(music));
    REQUIRE(mixer.stopBus("master"));
    CHECK(mixer.activeVoices() == 0);
    CHECK_FALSE(mixer.stopBus("missing"));
}

TEST_CASE("audio rejects invalid routes atomically and keeps existing voices alive") {
    Mixer mixer;
    REQUIRE(mixer.setBuses({{"effects", {}}, {"steps", {"effects"}}}));
    CHECK_FALSE(mixer.setBuses({{"music", {}}, {"effects", {"steps"}}}));
    CHECK_FALSE(mixer.bus("music"));
    CHECK(mixer.bus("effects")->parent == "master");
    CHECK_FALSE(mixer.setBuses({{"master", {"effects"}}}));
    CHECK_FALSE(mixer.setBuses({{"broken", {"missing"}}}));
    CHECK_FALSE(mixer.setBuses({{"broken", {"master", -1.0f}}}));
    CHECK_FALSE(mixer.setBuses({{"", {}}}));
    auto sound = constantSound(8, 1.0f);
    CHECK(mixer.play(sound, VoiceOptions{"missing"}) == 0);
    auto id = mixer.play(sound);
    CHECK_FALSE(mixer.setVoice(id, VoiceOptions{"missing"}));
    VoiceOptions bad;
    bad.pitch = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(mixer.setVoice(id, bad));
    bad.pitch = 0.0f;
    CHECK_FALSE(mixer.setVoice(id, bad));
    CHECK_FALSE(mixer.seek(id, -1));
    CHECK_FALSE(mixer.seek(id, 1));
    CHECK(mixer.voice(id)->options.bus == "master");
    CHECK(mixer.playing(id));
}

TEST_CASE("audio pause freezes a cursor and mute advances it across nested buses") {
    Mixer mixer;
    REQUIRE(mixer.setBuses({{"effects", {"master", 1.0f, false, true}}, {"steps", {"effects"}}}));
    const auto id = mixer.play(constantSound(4, 0.5f), VoiceOptions{"steps"});
    float out[4];
    mixer.mix(out, 2);
    CHECK(out[0] == 0);
    CHECK(mixer.voice(id)->position == 0);
    REQUIRE(mixer.setBuses({{"effects", {"master", 1.0f, true, false}}}));
    mixer.mix(out, 2);
    CHECK(out[2] == 0);
    CHECK(mixer.voice(id)->position == doctest::Approx(2.0 / Mixer::kSampleRate));
    VoiceOptions v;
    v.pan = 1;
    v.paused = true;
    REQUIRE(mixer.setVoice(id, v));
    mixer.mix(out, 2);
    CHECK(mixer.playing(id));
    v.paused = false;
    REQUIRE(mixer.setVoice(id, v));
    mixer.mix(out, 2);
    CHECK(out[0] == 0);
    CHECK(out[1] == 0.5f);
    CHECK_FALSE(mixer.playing(id));
    CHECK_FALSE(mixer.voice(id));
    CHECK_FALSE(mixer.setVoice(id, v));
    CHECK_FALSE(mixer.seek(id, 0));
}

TEST_CASE("audio voice pitch interpolates across loops and seeking preserves stereo balance") {
    Mixer mixer;
    auto sound = std::make_shared<SoundBuffer>();
    sound->samples = {0.0f, 0.25f, 1.0f, 0.75f};
    VoiceOptions v;
    v.loop = true;
    v.pitch = 0.5f;
    v.pan = -0.5f;
    auto id = mixer.play(sound, v);
    float out[8];
    mixer.mix(out, 4);
    CHECK(out[0] == 0.0f);
    CHECK(out[1] == 0.125f);
    CHECK(out[2] == 0.5f);
    CHECK(out[3] == 0.25f);
    CHECK(out[4] == 1);
    CHECK(out[6] == 0.5f);
    CHECK(out[7] == 0.25f);
    REQUIRE(mixer.seek(id, 1.0 / Mixer::kSampleRate));
    v.pitch = 5;
    v.volume = 0.25f;
    REQUIRE(mixer.setVoice(id, v));
    mixer.mix(out, 1);
    CHECK(out[0] == 0.25f);
    CHECK(mixer.voice(id)->position == 0);
    v.loop = false;
    REQUIRE(mixer.setVoice(id, v));
    mixer.mix(out, 1);
    CHECK_FALSE(mixer.playing(id));
}

TEST_CASE("audio bus configuration reports invalid game data before starting") {
    test::TempDir dir("invalid-audio-buses");
    for (auto text :
         {R"({"audioBuses":{"fx":{"parent":"fx"}}})",
          R"({"audioBuses":{"fx":{"parent":"missing"}}})", R"({"audioBuses":{"fx":{"muted":1}}})",
          R"({"audioBuses":{"fx":{"volum":1}}})"}) {
        dir.write("game.json", text);
        std::string error;
        CHECK_FALSE(GameSettings::load(dir.path(), &error));
        CHECK(error.find("fx") != std::string::npos);
    }
}

TEST_CASE("Lua audio controls use game buses, preserve old calls and update voices in place") {
    auto settings = GameSettings::load(test::sourceDir() + "/apps/platformer/assets");
    REQUIRE(settings);
    settings->startScene.clear();
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 1;
    Game game(config, *settings);
    REQUIRE(game.run() == 0);
    REQUIRE(game.scripts().run(R"(
        assert(audio.setReverb({wet=0.25,decay=2}))
        assert(audio.reverb().decay==2)
        assert(not audio.setReverb({wet=-1}))
        assert(audio.reverb().wet==0.25)
        local music=audio.stream("sounds/music.ogg", {bus="music", loop=true})
        assert(music>0 and audio.voice(music).streaming)
        assert(audio.setVoice(music,{reverbSend=0}))
        assert(audio.voice(music).reverbSend==0)
        assert(audio.seek(music, 0.75))
        audio.stop(music)
        assert(audio.bus("pickups").parent == "effects")
        audio.setVolume(0.5)
        assert(audio.bus("master").volume == 0.5)
        local id = audio.play("sounds/jump.wav", 0.25, true)
        assert(id > 0 and audio.voice(id).loop)
        assert(audio.setBus("music", {volume=0.25, muted=true}))
        assert(audio.setBus("solo", {parent="music"}))
        assert(not audio.setBus("music", {parent="solo"}))
        assert(audio.setVoice(id, {bus="solo", pitch=2, paused=true}))
        assert(audio.setVoice(id, {pan=-1, loop=false}))
        assert(audio.seek(id,0.05))
        local v = audio.voice(id)
        assert(v.position == 0.05 and v.duration > 0.1)
        assert(v.volume == 0.25 and v.bus == "solo" and v.paused and not v.loop)
        assert(v.pitch == 2 and v.pan == -1)
        assert(not audio.setVoice(id, {bus="unknown"}))
        assert(not audio.setVoice(id, {pan=2}))
        local second = audio.play("sounds/jump.wav", {bus="effects", muted=true})
        assert(audio.voice(second).muted)
        assert(audio.setVoice(second, {source={x=1,y=0,z=0}, maxDistance=5}))
        assert(audio.voice(second).source.x==1 and audio.voice(second).spatial)
        assert(not audio.setVoice(second, {minDistance=6}))
        assert(audio.setVoice(second, {spatial=false}))
        assert(not audio.voice(second).spatial)
        assert(audio.stopBus("music"))
        assert(not audio.playing(id) and audio.voice(id)==nil and audio.playing(second))
        assert(not audio.setVoice(id, {volume=1}))
        audio.stopAll()
    )"));
}

TEST_CASE("spatial audio follows listener orientation, distance and radial velocities") {
    Mixer mixer;
    VoiceOptions v;
    auto& s = v.spatial.emplace();
    s.position = {2, 0, 0};
    s.maxDistance = 3;
    s.velocity = {-171.5f, 0, 0};
    const auto id = mixer.play(constantSound(16, 1), v);
    REQUIRE(id);
    float out[2];
    mixer.mix(out, 1);
    CHECK(out[0] == 0);
    CHECK(out[1] == doctest::Approx(0.25));
    CHECK(mixer.voice(id)->position * Mixer::kSampleRate == doctest::Approx(2));
    ListenerPose listener;
    listener.rotation = Quat::fromEuler({0, kPi, 0});
    listener.velocity = s.velocity;
    REQUIRE(mixer.setListener(listener));
    mixer.mix(out, 1);
    CHECK(out[0] == doctest::Approx(0.25));
    CHECK(out[1] == doctest::Approx(0));
    CHECK(mixer.voice(id)->position * Mixer::kSampleRate == doctest::Approx(3));
    listener.position = {-1, 0, 0};
    REQUIRE(mixer.setListener(listener));
    mixer.mix(out, 1);
    CHECK(out[0] + out[1] == 0);
    listener.position = s.position;
    REQUIRE(mixer.setListener(listener));
    mixer.mix(out, 1);
    CHECK(out[0] == 1);
    CHECK(out[1] == 1);
    s.rolloff = -1;
    CHECK_FALSE(mixer.setVoice(id, v));
    listener.velocity.x = std::numeric_limits<float>::infinity();
    CHECK_FALSE(mixer.setListener(listener));
}

TEST_CASE("spatial audio components track moving entities and stop on destruction") {
    test::TempDir dir("audio-source");
    dir.write("game.json", R"({"startScene":"scene.json"})");
    auto bytes = fs::readFile(test::sourceDir() + "/apps/platformer/assets/sounds/jump.wav");
    REQUIRE(bytes);
    dir.write("jump.wav", *bytes);
    dir.write("scene.json", R"({"entities":[
        {"name":"ear","Transform3D":{},"AudioListener":{},"Script":{"path":"test.lua"}},
        {"name":"bell","Transform3D":{},"AudioSource":{"sound":"jump.wav","loop":true}}
    ]})");
    dir.write("test.lua", R"(
local M={}
function M:update(dt)
    self.tick=(self.tick or 0)+1
    if self.tick==2 then
        local e=world.find("bell")
        assert(audio.voice(1).spatial)
        world.set(e,"Transform3D",{position={x=1,y=0,z=0}})
    elseif self.tick==3 then
        local v=audio.voice(1)
        assert(v.source.x==1 and v.velocity.x>0)
        world.destroy(world.find("bell"))
    end
end
return M
)");
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings);
    auto config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 5;
    Game game(config, *settings);
    REQUIRE(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.mixer().activeVoices() == 0);
}

TEST_CASE("audio streams refill, pause, seek and loop without a device") {
    Mixer mixer;
    auto root = test::sourceDir() + "/apps/platformer/assets/sounds/";
    CHECK_FALSE(mixer.playStream(root + "missing.ogg"));
    CHECK_FALSE(mixer.playStream(root + "../game.json"));
    VoiceOptions options;
    options.loop = true;
    auto id = mixer.playStream(root + "music.ogg", options);
    REQUIRE(id);
    const auto state = mixer.voice(id);
    REQUIRE(state);
    CHECK(state->streaming);
    CHECK(state->duration > 1);
    std::vector<float> out(2048);
    double energy = 0;
    for (int i = 0; i < 48; ++i) {
        mixer.pumpStreams();
        mixer.mix(out.data(), 1024);
        for (float v : out)
            energy += v * v;
    }
    CHECK(energy > 0.01);
    REQUIRE(mixer.playing(id));
    CHECK(mixer.voice(id)->position == doctest::Approx(1.024));
    REQUIRE(mixer.seek(id, state->duration - 0.005));
    mixer.mix(out.data(), 480);
    REQUIRE(mixer.playing(id));
    CHECK(mixer.voice(id)->position == doctest::Approx(0.005));
    options.paused = true;
    REQUIRE(mixer.setVoice(id, options));
    mixer.mix(out.data(), 480);
    CHECK(mixer.voice(id)->position == doctest::Approx(0.005));
    options.loop = options.paused = false;
    REQUIRE(mixer.setVoice(id, options));
    REQUIRE(mixer.seek(id, state->duration - 0.005));
    mixer.mix(out.data(), 480);
    CHECK_FALSE(mixer.playing(id));
    mixer.pumpStreams();
}

TEST_CASE("WAV streaming holds an empty buffer until refill and preserves stereo across seeks") {
    test::TempDir dir("wave-stream");
    std::string data;
    auto put = [&](unsigned n, int size) {
        for (int i = 0; i < size; ++i) {
            data += static_cast<char>(n & 255u);
            n >>= 8;
        }
    };
    constexpr unsigned frames = 48000;
    data += "RIFF";
    put(36 + frames * 4, 4);
    data += "WAVEfmt ";
    put(16, 4);
    put(1, 2);
    put(2, 2);
    put(48000, 4);
    put(192000, 4);
    put(4, 2);
    put(16, 2);
    data += "data";
    put(frames * 4, 4);
    for (unsigned i = 0; i < frames; ++i) {
        put(i, 2);
        put(16384, 2);
    }
    dir.write("track.wav", data);
    dir.write("bad.wav", data.substr(0, 52));
    Mixer mixer;
    CHECK_FALSE(mixer.playStream(dir.path() + "/bad.wav"));
    auto id = mixer.playStream(dir.path() + "/track.wav");
    REQUIRE(id);
    std::vector<float> out(frames * 2);
    mixer.mix(out.data(), frames);
    REQUIRE(mixer.playing(id));
    auto cursor = mixer.voice(id)->position;
    CHECK(cursor > 0);
    CHECK(cursor < 1);
    CHECK(out.back() == 0);
    mixer.pumpStreams();
    mixer.mix(out.data(), 1);
    CHECK(out[0] == doctest::Approx(cursor * 48000 / 32768));
    CHECK(out[1] == 0.5f);
    REQUIRE(mixer.seek(id, 0.25));
    mixer.mix(out.data(), 1);
    CHECK(out[0] == doctest::Approx(12000.0 / 32768));
    CHECK_FALSE(mixer.seek(id, 1));
}

TEST_CASE("audio reverb rings after an impulse, respects master controls and clears on stop") {
    Mixer mixer;
    REQUIRE(mixer.setReverb({1, 0.3f, 0.25f}));
    CHECK_FALSE(mixer.setReverb({1, 0, 1}));
    CHECK_FALSE(mixer.setReverb({1, 1, 1.1f}));
    std::vector<float> out(48000);
    auto energy = [&]() {
        mixer.mix(out.data(), out.size() / 2);
        double sum = 0;
        for (float x : out)
            sum += x * x;
        return sum;
    };
    auto impulse = constantSound(1, 1);
    VoiceOptions voice;
    voice.reverbSend = 0;
    REQUIRE(mixer.play(impulse, voice));
    CHECK(energy() == 2);
    voice.reverbSend = 2;
    CHECK_FALSE(mixer.play(impulse, voice));
    REQUIRE(mixer.play(impulse));
    mixer.mix(out.data(), 1);
    CHECK(out[0] == 1);
    CHECK(mixer.activeVoices() == 0);
    REQUIRE(mixer.setBuses({{"master", AudioBus{"", 1, false, true}}}));
    CHECK(energy() == 0);
    REQUIRE(mixer.setBuses({{"master", AudioBus{"", 0.5f}}}));
    const double tail = energy();
    CHECK(tail > 0.1);
    CHECK(energy() < tail * 0.01);
    REQUIRE(mixer.play(impulse));
    mixer.mix(out.data(), 1);
    CHECK(out[0] == doctest::Approx(0.5));
    REQUIRE(mixer.setBuses({{"master", AudioBus{"", 1, true}}}));
    CHECK(energy() == 0);
    mixer.stopAll();
    REQUIRE(mixer.setBuses({{"master", AudioBus{""}}}));
    CHECK(energy() == 0);
}

TEST_CASE("audio reverb zones select by priority and fade to the global room") {
    test::TempDir dir("audio-zone");
    dir.write("game.json", R"({"startScene":"scene.json"})");
    dir.write("scene.json", R"({"entities":[
        {"name":"ear","Transform3D":{},"AudioListener":{},"Script":{"path":"move.lua"}},
        {"name":"wide","Transform3D":{},"AudioReverbZone":{"innerRadius":2,"outerRadius":6,"wet":0.75}},
        {"name":"small","Transform3D":{},"AudioReverbZone":{"innerRadius":1,"outerRadius":2,"priority":1,"wet":1}}
    ]})");
    dir.write("move.lua", R"(
local M={}
function M:start()
    assert(audio.setReverb({wet=0.25}))
end
function M:update(dt)
    self.tick=(self.tick or 0)+1
    if self.tick==2 then
        assert(audio.reverb().wet==1)
        world.set(self.entity,"Transform3D",{position={x=4,y=0,z=0}})
    elseif self.tick==3 then
        assert(audio.reverb().wet==0.5)
        world.set(self.entity,"Transform3D",{position={x=7,y=0,z=0}})
    elseif self.tick==4 then
        assert(audio.reverb().wet==0.25)
        world.set(self.entity,"Transform3D",{position={x=0,y=0,z=0}})
    end
end
return M
)");
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings);
    auto config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 5;
    Game game(config, *settings);
    REQUIRE(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.mixer().effectiveReverb().wet == 1);
}
