#include "render/Backend3D.hpp"

#include <splitter/render/Animation.hpp>
#include <splitter/render/Model.hpp>
#include <splitter/render/Renderer3D.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

using namespace splitter;

namespace {

bool near(Vec3 a, Vec3 b, float eps = 1e-3f) {
    return distance(a, b) < eps;
}

/// Two bones: "lower" at the origin and "upper" 1 m above it, with one clip,
/// "bend", that turns "upper" 90 degrees about Z (to point along -X) over 1 s.
ModelRig twoBoneRig(AnimationChannel::Interpolation interpolation) {
    ModelRig rig;
    rig.nodes.push_back({"lower", -1, {}, {}, {1, 1, 1}});
    rig.nodes.push_back({"upper", 0, {0.0f, 1.0f, 0.0f}, {}, {1, 1, 1}});
    rig.skins.push_back({{0, 1}, {Mat4::identity(), Mat4::translation({0.0f, -1.0f, 0.0f})}});
    rig.restInverse = {Mat4::identity(), Mat4::translation({0.0f, -1.0f, 0.0f})};
    AnimationChannel ch;
    ch.node = 1;
    ch.path = AnimationChannel::Path::Rotation;
    ch.interpolation = interpolation;
    ch.times = {0.0f, 1.0f};
    const Quat bent = Quat::axisAngle({0.0f, 0.0f, 1.0f}, kPi / 2.0f);
    if (interpolation == AnimationChannel::Interpolation::CubicSpline) {
        // in-tangent, value, out-tangent per key; zero tangents ease in and out.
        ch.values = {0, 0, 0, 0, 0,      0,      0,      1,      0, 0, 0, 0,
                     0, 0, 0, 0, bent.x, bent.y, bent.z, bent.w, 0, 0, 0, 0};
    } else {
        ch.values = {0, 0, 0, 1, bent.x, bent.y, bent.z, bent.w};
    }
    rig.clips.push_back({"bend", 1.0f, {ch}});
    AnimationChannel lift;
    lift.node = 0;
    lift.times = {0.0f, 2.0f};
    lift.values = {0, 0, 0, 0, 2, 0};
    rig.clips.push_back({"lift", 2.0f, {lift}});
    return rig;
}

/// Where the tip of the upper bone (1 m along it) ends up in a pose.
Vec3 tip(const ModelRig& rig, ModelPose& pose) {
    computeWorld(rig, pose);
    return transformPoint(pose.world[1], {0.0f, 1.0f, 0.0f});
}

/// A 0.4 x 2 x 0.4 bar standing on the origin: its bottom vertices follow
/// "lower", its top ones "upper". Rigged with twoBoneRig.
ModelData bentBar() {
    ModelData data;
    data.rig = twoBoneRig(AnimationChannel::Interpolation::Linear);
    ModelPart part;
    part.mesh = primitives::box({0.4f, 2.0f, 0.4f});
    for (Vertex3D& v : part.mesh.vertices) {
        v.position.y += 1.0f;
        SkinWeights w;
        w.joints = {static_cast<std::uint16_t>(v.position.y > 1.0f ? 1 : 0), 0, 0, 0};
        part.mesh.skin.push_back(w);
    }
    part.mesh.bounds = {{-0.2f, 0.0f, -0.2f}, {0.2f, 2.0f, 0.2f}};
    part.color = {0.9f, 0.1f, 0.1f, 1.0f};
    part.node = 0;
    part.skin = 0;
    part.jointBounds = {{{-0.2f, 0.0f, -0.2f}, {0.2f, 1.0f, 0.2f}},
                        {{-0.2f, 1.0f, -0.2f}, {0.2f, 2.0f, 0.2f}}};
    data.parts.push_back(part);
    data.bounds = part.mesh.bounds;
    return data;
}

/// The bar fully bent: its top half points along -X.
ModelPose bentPose(const ModelRig& rig) {
    ModelPose pose;
    sampleClip(rig, *rig.clip("bend"), 1.0f, 1.0f, pose);
    computeWorld(rig, pose);
    return pose;
}

View3D frontView(float aspect) {
    View3D v;
    v.eye = {0.0f, 1.0f, 6.0f};
    v.view = Mat4::lookAt(v.eye, {0.0f, 1.0f, 0.0f});
    v.projection = Mat4::perspective(degreesToRadians(50.0f), aspect, 0.1f, 50.0f);
    v.clearColor = {0.0f, 0.0f, 1.0f, 1.0f};
    return v;
}

struct Rgb {
    int r, g, b;
};

Rgb pixel(const ImageData& image, int x, int y) {
    const auto i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) +
                    static_cast<std::size_t>(x)) *
                   4;
    return {image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
}

bool isRed(Rgb c) {
    return c.r > c.b + 40 && c.r > c.g + 40;
}

/// The bent bar seen from the front at 320 x 180: red to the left of the
/// bend (where the top half now points), sky where the top half used to be.
void checkBentBar(const ImageData& image) {
    // The top face swings to x = -1, y = 0.8..1.2; the bottom stays on the origin.
    const Rgb left = pixel(image, 134, 96);    // (-0.8, 0.8, 0): the bent top half
    const Rgb above = pixel(image, 160, 58);   // (0, 2, 0): where the top was
    const Rgb bottom = pixel(image, 157, 118); // (-0.1, 0.1, 0): the foot
    CHECK(isRed(left));
    CHECK(above.b > 200);
    CHECK(isRed(bottom));
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

} // namespace

TEST_CASE("slerp keeps a constant angular speed and takes the short way") {
    const Quat a;
    const Quat b = Quat::axisAngle(kUp, kPi / 2.0f);
    const Vec3 half = rotate(slerp(a, b, 0.5f), {0.0f, 0.0f, -1.0f});
    CHECK(near(half, normalize(Vec3{-1.0f, 0.0f, -1.0f})));
    const Vec3 third = rotate(slerp(a, b, 1.0f / 3.0f), {1.0f, 0.0f, 0.0f});
    CHECK(std::atan2(-third.z, third.x) == doctest::Approx(kPi / 6.0f).epsilon(0.01));
    // -b is the same rotation; slerp must not go the long way round.
    const Quat negB{-b.x, -b.y, -b.z, -b.w};
    CHECK(near(rotate(slerp(a, negB, 0.5f), {0, 0, -1}), half));
}

TEST_CASE("clips sample with step, linear, and cubic spline keys") {
    {
        const ModelRig rig = twoBoneRig(AnimationChannel::Interpolation::Linear);
        ModelPose pose;
        restPose(rig, pose);
        CHECK(near(tip(rig, pose), {0.0f, 2.0f, 0.0f}));
        sampleClip(rig, *rig.clip("bend"), 0.5f, 1.0f, pose);
        const float s = std::sqrt(0.5f);
        CHECK(near(tip(rig, pose), {-s, 1.0f + s, 0.0f}));    // 45 degrees
        sampleClip(rig, *rig.clip("bend"), 5.0f, 1.0f, pose); // clamped to the end
        CHECK(near(tip(rig, pose), {-1.0f, 1.0f, 0.0f}));
        // Weights blend over what is there: half of 90 degrees from rest.
        restPose(rig, pose);
        sampleClip(rig, *rig.clip("bend"), 1.0f, 0.5f, pose);
        CHECK(near(tip(rig, pose), {-s, 1.0f + s, 0.0f}));
        // Translation keys; "lift" leaves "upper" alone.
        restPose(rig, pose);
        sampleClip(rig, *rig.clip("lift"), 1.0f, 1.0f, pose);
        CHECK(near(tip(rig, pose), {0.0f, 3.0f, 0.0f}));
    }
    {
        const ModelRig rig = twoBoneRig(AnimationChannel::Interpolation::Step);
        ModelPose pose;
        sampleClip(rig, *rig.clip("bend"), 0.9f, 1.0f, pose);
        CHECK(near(tip(rig, pose), {0.0f, 2.0f, 0.0f})); // holds the first key
        sampleClip(rig, *rig.clip("bend"), 1.0f, 1.0f, pose);
        CHECK(near(tip(rig, pose), {-1.0f, 1.0f, 0.0f}));
    }
    {
        // Zero tangents ease: a quarter of the way in time is well under a quarter of the angle.
        const ModelRig rig = twoBoneRig(AnimationChannel::Interpolation::CubicSpline);
        ModelPose pose;
        sampleClip(rig, *rig.clip("bend"), 0.25f, 1.0f, pose);
        const Vec3 t = tip(rig, pose);
        const float angle = std::atan2(-t.x, t.y - 1.0f);
        CHECK(angle > 0.05f);
        CHECK(angle < kPi / 8.0f);
        sampleClip(rig, *rig.clip("bend"), 0.5f, 1.0f, pose);
        const Vec3 m = tip(rig, pose);
        CHECK(std::atan2(-m.x, m.y - 1.0f) == doctest::Approx(kPi / 4.0f).epsilon(0.02));
    }
}

TEST_CASE("skin matrices move bind-pose vertices with their joints") {
    const ModelRig rig = twoBoneRig(AnimationChannel::Interpolation::Linear);
    ModelPose pose;
    restPose(rig, pose);
    computeWorld(rig, pose);
    std::vector<Mat4> palette;
    skinMatrices(rig, 0, pose, palette);
    REQUIRE(palette.size() == 2);
    CHECK(
        near(transformPoint(palette[1], {0.0f, 2.0f, 0.0f}), {0.0f, 2.0f, 0.0f})); // rest: no move
    pose = bentPose(rig);
    skinMatrices(rig, 0, pose, palette);
    CHECK(near(transformPoint(palette[1], {0.0f, 2.0f, 0.0f}), {-1.0f, 1.0f, 0.0f}));
    CHECK(near(transformPoint(palette[0], {0.0f, 0.5f, 0.0f}), {0.0f, 0.5f, 0.0f}));
    skinMatrices(rig, 3, pose, palette);
    CHECK(palette.empty());
}

TEST_CASE("the sample robot loads with its skin, joints, and clips") {
    const std::string path =
        std::string(SPLITTER_SOURCE_DIR) + "/apps/crpg/assets/models/robot.gltf";
    const std::string text = readFile(path);
    REQUIRE_FALSE(text.empty());
    auto noFiles = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    std::string error;
    const auto model = loadGltf(text, "models/robot.gltf", noFiles, &error);
    REQUIRE_MESSAGE(model.has_value(), error);
    const ModelRig& rig = model->rig;
    CHECK(rig.nodes.size() == 14); // the "robot" node and its 13 joints
    REQUIRE(rig.skins.size() == 1);
    CHECK(rig.skins[0].joints.size() == 13);
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        CHECK(rig.nodes[i].parent < static_cast<int>(i)); // parents first
    }
    CHECK(rig.node("hand.R") >= 0);
    CHECK(rig.node("tail") == -1);
    REQUIRE(rig.clip("walk") != nullptr);
    CHECK(rig.clip("walk")->duration == doctest::Approx(1.0f));
    CHECK(rig.clip("idle")->duration == doctest::Approx(2.0f));
    CHECK(rig.clip("wave")->duration == doctest::Approx(1.5f));
    CHECK(rig.clip("aim")->duration == 0.0f); // one pose
    CHECK(rig.animated());

    REQUIRE_FALSE(model->parts.empty());
    for (const ModelPart& part : model->parts) {
        CHECK(part.skin == 0);
        REQUIRE(part.mesh.skin.size() == part.mesh.vertices.size());
        CHECK(part.jointBounds.size() == 13);
        for (const SkinWeights& w : part.mesh.skin) {
            CHECK(w.weights[0] + w.weights[1] + w.weights[2] + w.weights[3] ==
                  doctest::Approx(1.0f));
        }
    }
    // Feet on the ground, about 2 m tall (the antenna's tip).
    CHECK(model->bounds.min.y == doctest::Approx(0.0f).epsilon(0.01));
    CHECK(model->bounds.max.y == doctest::Approx(2.06f).epsilon(0.01));

    // The right hand swings forward and back through a walk.
    ModelPose pose;
    const int hand = rig.node("hand.R");
    sampleClip(rig, *rig.clip("walk"), 0.0f, 1.0f, pose);
    computeWorld(rig, pose);
    const float z0 = pose.world[static_cast<std::size_t>(hand)].m[14];
    sampleClip(rig, *rig.clip("walk"), 0.5f, 1.0f, pose);
    computeWorld(rig, pose);
    const float z1 = pose.world[static_cast<std::size_t>(hand)].m[14];
    CHECK(std::abs(z0 - z1) > 0.3f);
}

TEST_CASE("posed models give each skinned draw its own palette and posed bounds") {
    Renderer3D r;
    const Model model = r.createModel(bentBar());
    REQUIRE(model.rig != nullptr);
    REQUIRE(model.restPalettes.size() == 1);
    const ModelPose pose = bentPose(*model.rig);
    r.beginFrame(frontView(16.0f / 9.0f));
    SunLight sun;
    sun.direction = normalize(Vec3{0.2f, -1.0f, -0.6f});
    r.setSun(sun);
    r.draw(model, Mat4::identity());                                 // at rest
    r.draw(model, Mat4::translation({3.0f, 0.0f, 0.0f}), {}, &pose); // bent
    r.endFrame();
    const Frame3D& frame = r.frame();
    REQUIRE(frame.palettes.size() == 2);
    REQUIRE(frame.batches.size() == 1); // one draw call, in different poses
    REQUIRE(frame.batches[0].palettes == std::vector<int>{0, 1});
    const auto& bent = frame.palettes[1];
    CHECK(near(transformPoint(bent[1], {0.0f, 2.0f, 0.0f}), {-1.0f, 1.0f, 0.0f}));
    REQUIRE(frame.shadowBatches.size() == 1);
    CHECK(frame.shadowBatches[0].palettes == std::vector<int>{0, 1});
    CHECK(r.stats().visible == 2);
}

TEST_CASE("rigid parts hanging from an animated node follow it") {
    Renderer3D r;
    ModelData data;
    data.rig = twoBoneRig(AnimationChannel::Interpolation::Linear);
    ModelPart hat; // baked at the top of the upper bone
    hat.mesh = primitives::box({0.2f, 0.2f, 0.2f});
    for (Vertex3D& v : hat.mesh.vertices) {
        v.position.y += 2.0f;
    }
    hat.mesh.bounds = {{-0.1f, 1.9f, -0.1f}, {0.1f, 2.1f, 0.1f}};
    hat.node = 1;
    data.parts.push_back(hat);
    data.bounds = hat.mesh.bounds;
    const Model model = r.createModel(data);
    const ModelPose pose = bentPose(*model.rig);
    r.beginFrame(frontView(16.0f / 9.0f));
    r.draw(model, Mat4::identity(), {}, &pose);
    r.endFrame();
    REQUIRE(r.frame().batches.size() == 1);
    const Mat4& world = r.frame().batches[0].instances[0].world;
    CHECK(near(transformPoint(world, {0.0f, 2.0f, 0.0f}), {-1.0f, 1.0f, 0.0f}));
    CHECK(r.frame().palettes.empty());
}

TEST_CASE("the software backend skins on the CPU") {
    SDL_Surface* surface = SDL_CreateSurface(320, 180, SDL_PIXELFORMAT_RGBA32);
    REQUIRE(surface != nullptr);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    {
        auto backend = detail::createSoftwareBackend(sdl);
        const ModelData data = bentBar();
        backend->createMesh(1, std::make_shared<const MeshData>(data.parts[0].mesh));
        Frame3D frame;
        frame.view = frontView(320.0f / 180.0f);
        frame.sun.direction = normalize(Vec3{0.2f, -1.0f, -0.6f});
        frame.palettes.emplace_back();
        skinMatrices(data.rig, 0, bentPose(data.rig), frame.palettes[0]);
        Batch3D bar;
        bar.mesh = 1;
        bar.palettes.push_back(0);
        bar.instances.push_back({Mat4::identity(), {0.9f, 0.1f, 0.1f, 1.0f}});
        frame.batches.push_back(bar);
        backend->render(frame);
        SDL_FlushRenderer(sdl);
    }
    ImageData image{320, 180, {}};
    image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                      static_cast<const std::uint8_t*>(surface->pixels) + 320 * 180 * 4);
    checkBentBar(image);
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("the GPU backend skins in the vertex shader (skipped without a GPU)") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem: " << SDL_GetError());
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r;
        if (!r.initOffscreen(320, 180)) {
            MESSAGE("skipped: no GPU device");
        } else {
            const Model model = r.createModel(bentBar());
            const ModelPose pose = bentPose(*model.rig);
            r.beginFrame(frontView(320.0f / 180.0f));
            SunLight sun;
            sun.direction = normalize(Vec3{0.2f, -1.0f, -0.6f});
            r.setSun(sun);
            // Another in a pose of its own, in the same draw call.
            r.draw(model, Mat4::translation({3.0f, 0.0f, 0.0f}));
            r.draw(model, Mat4::identity(), {}, &pose);
            r.endFrame();
            REQUIRE(r.frame().batches.size() == 1);
            r.render();
            const auto image = r.readPixels();
            REQUIRE(image.has_value());
            checkBentBar(*image);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("models load morph targets, sparse or not, and clips that move their weights") {
    const std::string text =
        readFile(std::string(SPLITTER_SOURCE_DIR) + "/apps/crpg/assets/models/robot.gltf");
    auto noFiles = [](std::string_view) -> std::optional<std::string> { return std::nullopt; };
    const auto model = loadGltf(text, "models/robot.gltf", noFiles);
    REQUIRE(model.has_value());
    const ModelRig& rig = model->rig;
    REQUIRE(rig.morphs.size() == 2);
    CHECK(rig.morphs[0].name == "blink");
    CHECK(rig.morphs[1].name == "surprise");
    const int holder = rig.node("robot");
    CHECK(rig.morphs[0].node == holder);
    CHECK(rig.nodes[static_cast<std::size_t>(holder)].morphCount == 2);

    int moving = 0;
    for (const ModelPart& part : model->parts) {
        REQUIRE(part.mesh.morphs.size() == 2);
        const MorphTarget& blink = part.mesh.morphs[0];
        REQUIRE(blink.positions.size() == part.mesh.vertices.size());
        if (blink.reach == 0.0f) {
            continue;
        }
        ++moving; // the visor: 10 cm high, its corners close by 85%
        CHECK(blink.reach == doctest::Approx(0.0425f));
        for (std::size_t v = 0; v < blink.positions.size(); ++v) {
            const float y = part.mesh.vertices[v].position.y;
            const float expected = y < 1.9f ? (1.8f - y) * 0.85f : 0.0f; // the antenna stays
            CHECK(blink.positions[v].y == doctest::Approx(expected));
        }
    }
    CHECK(moving == 1);

    ModelPose pose;
    sampleClip(rig, *rig.clip("blink"), 3.75f, 1.0f, pose);
    REQUIRE(pose.morphs.size() == 2);
    CHECK(pose.morphs[0] == doctest::Approx(0.5f));
    CHECK(pose.morphs[1] == 0.0f);
    sampleClip(rig, *rig.clip("wave"), 0.5f, 0.5f, pose); // halfway from there to (0, 1)
    CHECK(pose.morphs[0] == doctest::Approx(0.25f));
    CHECK(pose.morphs[1] == doctest::Approx(0.5f));
}

namespace {

/// A 1 m red box on the origin that "slide" moves 1.5 m to the left (and
/// "turn" turns its normals toward the ground), hanging from a node or skinned.
ModelData slidingBox(bool skinned) {
    ModelData data;
    data.rig.nodes.push_back({"box", -1, {}, {}, {1, 1, 1}, 0, 2});
    data.rig.restInverse = {Mat4::identity()};
    data.rig.morphs = {{"slide", 0, 0.0f}, {"turn", 0, 0.0f}};
    ModelPart part;
    part.mesh = primitives::box({1.0f, 1.0f, 1.0f});
    MorphTarget slide;
    slide.positions.assign(part.mesh.vertices.size(), {-1.5f, 0.0f, 0.0f});
    slide.reach = 1.5f;
    MorphTarget turn;
    turn.positions.resize(part.mesh.vertices.size());
    for (const Vertex3D& v : part.mesh.vertices) {
        turn.normals.push_back(Vec3{0.0f, -1.0f, 0.0f} - v.normal);
    }
    part.mesh.morphs = {slide, turn};
    part.color = {0.9f, 0.1f, 0.1f, 1.0f};
    part.node = 0;
    if (skinned) {
        data.rig.skins.push_back({{0}, {Mat4::identity()}});
        part.mesh.skin.assign(part.mesh.vertices.size(), SkinWeights{});
        part.skin = 0;
        part.jointBounds = {part.mesh.bounds};
    }
    data.bounds = part.mesh.bounds;
    data.parts.push_back(std::move(part));
    return data;
}

ModelPose weighed(const ModelRig& rig, float slide, float turn) {
    ModelPose pose;
    restPose(rig, pose);
    pose.morphs = {slide, turn};
    computeWorld(rig, pose);
    return pose;
}

View3D boxView() {
    View3D v = frontView(320.0f / 180.0f);
    v.eye = {0.0f, 0.0f, 6.0f};
    v.view = Mat4::lookAt(v.eye, {});
    return v;
}

SunLight frontSun() {
    SunLight sun;
    sun.direction = normalize(Vec3{0.0f, -0.4f, -1.0f});
    return sun;
}

/// Where the red box is in a 320 x 180 picture: its mean column and brightness.
std::pair<float, float> redBox(const ImageData& image) {
    float column = 0.0f;
    float brightness = 0.0f;
    int count = 0;
    for (int x = 0; x < image.width; ++x) {
        if (const Rgb c = pixel(image, x, 90); isRed(c)) {
            column += static_cast<float>(x);
            brightness += static_cast<float>(c.r);
            ++count;
        }
    }
    const auto n = static_cast<float>(std::max(count, 1));
    return {column / n, brightness / n};
}

/// `draw` renders the sliding box with the given weights.
template <typename Draw> void checkSlidingBox(const Draw& draw) {
    const auto rest = redBox(draw(0.0f, 0.0f));
    CHECK(rest.first == doctest::Approx(160.0f).epsilon(0.02));
    // 1.5 m at a distance of about 5.5 m: some 50 pixels.
    const auto half = redBox(draw(0.5f, 0.0f));
    const auto full = redBox(draw(1.0f, 0.0f));
    CHECK(rest.first - half.first == doctest::Approx(26.0f).epsilon(0.12));
    CHECK(rest.first - full.first == doctest::Approx(52.0f).epsilon(0.12));
    // Normals facing down are out of the sun.
    CHECK(redBox(draw(0.0f, 1.0f)).second < rest.second - 20.0f);
}

} // namespace

TEST_CASE("morphed draws carry their weights and are not culled where they move to") {
    Renderer3D r;
    for (const bool skinned : {false, true}) {
        CAPTURE(skinned);
        const Model model = r.createModel(slidingBox(skinned));
        // The box is just outside the right of the view, and slides into it.
        const Mat4 aside = Mat4::translation({6.0f, 0.0f, 0.0f});
        const ModelPose still = weighed(*model.rig, 0.0f, 0.0f);
        const ModelPose slid = weighed(*model.rig, 1.0f, 0.0f);
        r.beginFrame(boxView());
        r.setSun(frontSun());
        r.draw(model, aside, {}, &still);
        r.draw(model, aside, {}, &slid);
        r.draw(model, Mat4::identity(), {}, &still);
        r.draw(model, Mat4::translation({0.0f, 1.0f, 0.0f}), {}, &still);
        r.endFrame();
        const Frame3D& frame = r.frame();
        CHECK(r.stats().visible == 3);
        CHECK(frame.morphs.size() == frame.palettes.size());
        // Boxes at rest still share one instanced draw.
        CHECK(frame.batches.size() == 2);
        int bent = 0;
        for (const auto& weights : frame.morphs) {
            bent += weights == std::vector<float>{1.0f, 0.0f} ? 1 : 0;
        }
        CHECK(bent == 1);
    }
}

TEST_CASE("the software backend bends meshes by their morph targets") {
    for (const bool skinned : {false, true}) {
        CAPTURE(skinned);
        const ModelData data = slidingBox(skinned);
        checkSlidingBox([&](float slide, float turn) {
            SDL_Surface* surface = SDL_CreateSurface(320, 180, SDL_PIXELFORMAT_RGBA32);
            SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
            REQUIRE(sdl != nullptr);
            {
                auto backend = detail::createSoftwareBackend(sdl);
                backend->createMesh(1, std::make_shared<const MeshData>(data.parts[0].mesh));
                Frame3D frame;
                frame.view = boxView();
                frame.sun = frontSun();
                frame.palettes = {{Mat4::identity()}};
                frame.morphs = {{slide, turn}};
                Batch3D box;
                box.mesh = 1;
                box.palettes.push_back(0);
                box.instances.push_back({Mat4::identity(), data.parts[0].color});
                frame.batches.push_back(box);
                backend->render(frame);
                SDL_FlushRenderer(sdl);
            }
            ImageData image{320, 180, {}};
            image.rgba.assign(static_cast<const std::uint8_t*>(surface->pixels),
                              static_cast<const std::uint8_t*>(surface->pixels) + 320 * 180 * 4);
            SDL_DestroyRenderer(sdl);
            SDL_DestroySurface(surface);
            return image;
        });
    }
}

TEST_CASE("the GPU backend bends meshes by their morph targets (skipped without a GPU)") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem: " << SDL_GetError());
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r;
        if (!r.initOffscreen(320, 180)) {
            MESSAGE("skipped: no GPU device");
        } else {
            for (const bool skinned : {false, true}) {
                CAPTURE(skinned);
                const Model model = r.createModel(slidingBox(skinned));
                checkSlidingBox([&](float slide, float turn) {
                    const ModelPose pose = weighed(*model.rig, slide, turn);
                    r.beginFrame(boxView());
                    r.setSun(frontSun());
                    r.draw(model, Mat4::identity(), {}, &pose);
                    r.endFrame();
                    r.render();
                    const auto image = r.readPixels();
                    REQUIRE(image.has_value());
                    return *image;
                });
            }
            // More targets than fit at once: the ones that move the mesh farthest count.
            ModelData many = slidingBox(false);
            const MorphTarget slide = many.parts[0].mesh.morphs[0];
            MorphTarget nudge = slide;
            nudge.positions.assign(slide.positions.size(), {0.0f, 1e-4f, 0.0f});
            nudge.reach = 1e-4f;
            many.parts[0].mesh.morphs.assign(kMaxActiveMorphs + 40, nudge);
            many.parts[0].mesh.morphs.back() = slide;
            many.rig.morphs.assign(kMaxActiveMorphs + 40, {"nudge", 0, 0.0f});
            many.rig.nodes[0].morphCount = static_cast<int>(kMaxActiveMorphs + 40);
            const Model model = r.createModel(many);
            ModelPose pose;
            restPose(*model.rig, pose);
            std::fill(pose.morphs.begin(), pose.morphs.end(), 1.0f);
            computeWorld(*model.rig, pose);
            r.beginFrame(boxView());
            r.setSun(frontSun());
            r.draw(model, Mat4::identity(), {}, &pose);
            r.endFrame();
            r.render();
            const auto image = r.readPixels();
            REQUIRE(image.has_value());
            CHECK(redBox(*image).first == doctest::Approx(108.0f).epsilon(0.05));
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}
