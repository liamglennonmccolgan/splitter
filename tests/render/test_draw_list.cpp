#include "render/DrawList.hpp"

#include <splitter/render/Renderer3D.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <random>

using namespace splitter;
using detail::DrawList;

namespace {

Frustum looking(Vec3 from, Vec3 at) {
    return Frustum::fromMatrix(Mat4::perspective(1.0f, 1.5f, 0.1f, 60.0f) *
                               Mat4::lookAt(from, at, kUp));
}

DrawList::Draw boxAt(Vec3 p, std::uint32_t mesh, float size = 1.0f) {
    DrawList::Draw draw;
    draw.mesh = mesh;
    draw.bounds = {p - Vec3{size, size, size}, p + Vec3{size, size, size}};
    draw.triangles = 12;
    draw.instance = {Mat4::translation(p), {}};
    return draw;
}

} // namespace

TEST_CASE("draws are culled for each view, and grouped by what they look like") {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> spread(-50.0f, 50.0f);
    const auto pick = [&](unsigned count) { return static_cast<std::uint32_t>(random() % count); };
    DrawList list;
    std::vector<DrawList::Draw> draws;
    std::vector<Surface3D> looks;
    for (int i = 0; i < 20000; ++i) { // enough for several threads
        DrawList::Draw draw = boxAt({spread(random), spread(random), spread(random)}, 1 + pick(5));
        draw.castShadows = pick(4) != 0;
        Surface3D look;
        look.texture = pick(3);
        look.pbr.roughness = 0.25f * static_cast<float>(pick(3));
        list.add(draw, look);
        draws.push_back(draw);
        looks.push_back(look);
    }
    CHECK(list.size() == draws.size());

    const Vec3 lamp{10.0f, 5.0f, -5.0f};
    std::vector<Batch3D> seen;
    std::vector<Batch3D> sun;
    std::vector<Batch3D> spot;
    const Aabb reach{lamp - Vec3{12.0f, 12.0f, 12.0f}, lamp + Vec3{12.0f, 12.0f, 12.0f}};
    const std::vector<DrawList::View> views{
        {looking({0.0f, 0.0f, 40.0f}, {}), std::nullopt, false, &seen},
        {looking({0.0f, 40.0f, 1.0f}, {}), std::nullopt, true, &sun},
        {looking(lamp, {}), reach, true, &spot}};
    Frame3D frame;
    RenderStats3D stats;
    list.sort(views, frame, stats);

    for (const DrawList::View& view : views) {
        // The slow way.
        std::vector<Vec3> expected;
        for (const DrawList::Draw& d : draws) {
            const bool near =
                !view.reach ||
                (d.bounds.min.x <= view.reach->max.x && d.bounds.max.x >= view.reach->min.x &&
                 d.bounds.min.y <= view.reach->max.y && d.bounds.max.y >= view.reach->min.y &&
                 d.bounds.min.z <= view.reach->max.z && d.bounds.max.z >= view.reach->min.z);
            if (near && view.frustum.intersects(d.bounds) && (d.castShadows || !view.shadow)) {
                expected.push_back(d.bounds.center());
            }
        }
        REQUIRE(expected.size() > 20);
        std::size_t drawn = 0;
        for (const Batch3D& batch : *view.batches) {
            drawn += batch.instances.size();
        }
        CHECK(drawn == expected.size());
        // One batch for each mesh and look, or for each mesh alone in a shadow.
        CHECK(view.batches->size() == (view.shadow ? 5 : 5 * 3 * 3));
        for (std::size_t i = 0; i < view.batches->size(); ++i) {
            for (std::size_t j = 0; j < i; ++j) {
                const Batch3D& a = (*view.batches)[i];
                const Batch3D& b = (*view.batches)[j];
                CHECK_FALSE((a.mesh == b.mesh && a.surface == b.surface));
            }
        }
    }
    CHECK(stats.visible + stats.shadowCasters > 0);
    CHECK(stats.triangles == stats.visible * 12);

    // Batches come in the order of their first draw, and keep the order of draws.
    const auto first = std::ranges::find_if(
        draws, [&](const DrawList::Draw& d) { return views[0].frustum.intersects(d.bounds); });
    REQUIRE(first != draws.end());
    CHECK(seen[0].mesh == first->mesh);
    CHECK(seen[0].surface == looks[static_cast<std::size_t>(first - draws.begin())]);
    CHECK(seen[0].instances[0].world.at(0, 3) == first->bounds.center().x);

    // It can be used again.
    list.clear();
    CHECK(list.size() == 0);
    list.sort(views, frame, stats);
    CHECK(seen.empty());
    CHECK(spot.empty());
}

TEST_CASE("draws in different poses share a batch, unless morph targets change them") {
    DrawList list;
    const auto add = [&](Vec3 at, float joint, std::vector<float> morphs) {
        DrawList::Draw draw = boxAt(at, 1);
        draw.palette = list.addPalette({Mat4::translation({joint, 0.0f, 0.0f})}, std::move(morphs));
        list.add(draw, {});
    };
    add({0.0f, 0.0f, 500.0f}, 1.0f, {}); // behind the camera
    add({0.0f, 0.0f, 0.0f}, 2.0f, {});
    add({2.0f, 0.0f, 0.0f}, 3.0f, {});
    add({4.0f, 0.0f, 0.0f}, 4.0f, {0.5f});
    add({-4.0f, 0.0f, 0.0f}, 5.0f, {0.5f});
    std::vector<Batch3D> seen;
    std::vector<Batch3D> shadow;
    const Frustum frustum = looking({0.0f, 0.0f, 30.0f}, {});
    const std::vector<DrawList::View> views{{frustum, std::nullopt, false, &seen},
                                            {frustum, std::nullopt, true, &shadow}};
    Frame3D frame;
    RenderStats3D stats;
    list.sort(views, frame, stats);
    REQUIRE(seen.size() == 3);
    REQUIRE(shadow.size() == 3);
    CHECK(seen[0].palettes.size() == 2);
    CHECK(seen[0].instances.size() == 2);
    // Only the poses that something shows are kept, once for all views.
    REQUIRE(frame.palettes.size() == 4);
    REQUIRE(frame.morphs.size() == 4);
    for (const auto* batches : {&seen, &shadow}) {
        float expected = 2.0f;
        for (const Batch3D& batch : *batches) {
            for (const int palette : batch.palettes) {
                const auto p = static_cast<std::size_t>(palette);
                CHECK(frame.palettes[p][0].at(0, 3) == expected);
                CHECK(frame.morphs[p].size() == (expected < 4.0f ? 0 : 1));
                expected += 1.0f;
            }
        }
        CHECK(expected == 6.0f);
    }
}

TEST_CASE("a mesh that changes keeps its identity, and trades its memory for the new") {
    Renderer3D r;
    Mesh mesh;
    MeshData data = primitives::box({1.0f, 1.0f, 1.0f});
    r.updateMesh(mesh, data);
    REQUIRE(mesh.valid());
    CHECK(data.vertices.empty());
    const std::uint32_t id = mesh.id();
    const Vertex3D* memory = mesh.data().vertices.data();
    data = primitives::box({4.0f, 1.0f, 1.0f});
    r.updateMesh(mesh, data);
    CHECK(mesh.id() == id);
    CHECK(mesh.bounds().max.x == 2.0f);
    CHECK(data.vertices.data() == memory);
}
