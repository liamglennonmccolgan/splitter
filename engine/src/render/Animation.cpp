#include "splitter/render/Animation.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/AnimationGraph.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/RenderSystem3D.hpp"

#include "render/AnimationDetail.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

/// Playback bookkeeping beside each Animator. Not registered, never saved.
struct AnimatorState {
    /// The clip `Animator::time` belongs to (to notice a change of clip).
    std::string current;
    bool started = false;
    /// `time` before and after the latest step, to draw between steps, and
    /// whether the clip looped then.
    float previousTime = 0.0f;
    float time = 0.0f;
    bool loop = true;
    /// The clip being faded out, its time, and how far the fade has gone (0 to 1).
    std::string from;
    float fromTime = 0.0f;
    float fromPreviousTime = 0.0f;
    bool fromLoop = true;
    float fade = 1.0f;
    float previousFade = 1.0f;
    bool ended = false;
};

/// The key before `time` and how far toward the next one it is (0 to 1).
std::pair<std::size_t, float> findKey(const std::vector<float>& times, float time) {
    if (time <= times.front() || times.size() == 1) {
        return {0, 0.0f};
    }
    if (time >= times.back()) {
        return {times.size() - 1, 0.0f};
    }
    const auto it = std::upper_bound(times.begin(), times.end(), time);
    const auto i = static_cast<std::size_t>(it - times.begin()) - 1;
    const float span = times[i + 1] - times[i];
    return {i, span > 0.0f ? (time - times[i]) / span : 0.0f};
}

/// Samples a channel into `out` (3 or 4 floats).
void sampleChannel(const AnimationChannel& ch, float time, float* out, std::size_t width) {
    const auto [i, u] = findKey(ch.times, time);
    const bool cubic = ch.interpolation == AnimationChannel::Interpolation::CubicSpline;
    const std::size_t stride = cubic ? width * 3 : width;
    const std::size_t valueOffset = cubic ? width : 0; // cubic keys: in, value, out
    const float* a = &ch.values[i * stride + valueOffset];
    if (u == 0.0f || i + 1 >= ch.times.size() ||
        ch.interpolation == AnimationChannel::Interpolation::Step) {
        std::copy(a, a + width, out);
        return;
    }
    const float* b = &ch.values[(i + 1) * stride + valueOffset];
    if (cubic) {
        const float span = ch.times[i + 1] - ch.times[i];
        const float* outTangent = &ch.values[i * stride + 2 * width];
        const float* inTangent = &ch.values[(i + 1) * stride];
        const float u2 = u * u;
        const float u3 = u2 * u;
        const float h00 = 2 * u3 - 3 * u2 + 1;
        const float h10 = u3 - 2 * u2 + u;
        const float h01 = -2 * u3 + 3 * u2;
        const float h11 = u3 - u2;
        for (std::size_t k = 0; k < width; ++k) {
            out[k] =
                h00 * a[k] + h10 * span * outTangent[k] + h01 * b[k] + h11 * span * inTangent[k];
        }
        return;
    }
    if (width == 4) {
        const Quat q = slerp({a[0], a[1], a[2], a[3]}, {b[0], b[1], b[2], b[3]}, u);
        out[0] = q.x;
        out[1] = q.y;
        out[2] = q.z;
        out[3] = q.w;
        return;
    }
    for (std::size_t k = 0; k < width; ++k) {
        out[k] = a[k] + (b[k] - a[k]) * u;
    }
}

} // namespace

namespace detail {

float wrapTime(float time, float duration) {
    if (duration <= 0.0f) {
        return 0.0f;
    }
    time = std::fmod(time, duration);
    return time < 0.0f ? time + duration : time;
}

/// Time between two steps of a clip, unwrapping a loop that passed its end.
float between(float previous, float now, float alpha, float duration, bool loop) {
    if (loop && duration > 0.0f && std::abs(now - previous) > duration * 0.5f) {
        previous += now < previous ? -duration : duration;
    }
    const float t = previous + (now - previous) * alpha;
    return loop ? wrapTime(t, duration) : t;
}

const Model* modelOf(RenderAssets3D& assets, const MeshRenderer& mr) {
    const Model* model = assets.model(mr.mesh);
    return model != nullptr && model->rig ? model : nullptr;
}

/// Poses the entity at its current step and places its BoneAttachment children.
void placeAttachments(World& world, Entity e, const ModelRig& rig, const MeshRenderer& mr,
                      ModelPose& pose) {
    bool posed = false;
    for (const Entity child : world.childrenOf(e)) {
        const auto* attachment = world.get<BoneAttachment>(child);
        auto* local = world.get<LocalTransform3D>(child);
        if (attachment == nullptr || local == nullptr) {
            continue;
        }
        const int bone = rig.node(attachment->bone);
        if (bone < 0) {
            continue;
        }
        if (!posed) {
            animatedPose(world, e, rig, 1.0f, pose);
            posed = true;
        }
        const Mat4 m = Mat4::translation(mr.offset) * pose.world[static_cast<std::size_t>(bone)] *
                       Mat4::trs(attachment->position, attachment->rotation, {1.0f, 1.0f, 1.0f});
        decompose(m, local->position, local->rotation, local->scale);
    }
}

} // namespace detail

using detail::between;
using detail::modelOf;
using detail::placeAttachments;
using detail::wrapTime;

void restPose(const ModelRig& rig, ModelPose& pose) {
    const std::size_t n = rig.nodes.size();
    pose.translation.resize(n);
    pose.rotation.resize(n);
    pose.scale.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        pose.translation[i] = rig.nodes[i].translation;
        pose.rotation[i] = rig.nodes[i].rotation;
        pose.scale[i] = rig.nodes[i].scale;
    }
}

void sampleClip(const ModelRig& rig, const AnimationClip& clip, float time, float weight,
                ModelPose& pose) {
    if (pose.translation.size() != rig.nodes.size()) {
        restPose(rig, pose);
    }
    weight = std::clamp(weight, 0.0f, 1.0f);
    for (const AnimationChannel& ch : clip.channels) {
        const auto n = static_cast<std::size_t>(ch.node);
        if (n >= rig.nodes.size()) {
            continue;
        }
        float v[4] = {};
        switch (ch.path) {
        case AnimationChannel::Path::Translation:
            sampleChannel(ch, time, v, 3);
            pose.translation[n] = lerp(pose.translation[n], {v[0], v[1], v[2]}, weight);
            break;
        case AnimationChannel::Path::Scale:
            sampleChannel(ch, time, v, 3);
            pose.scale[n] = lerp(pose.scale[n], {v[0], v[1], v[2]}, weight);
            break;
        case AnimationChannel::Path::Rotation:
            sampleChannel(ch, time, v, 4);
            pose.rotation[n] = weight >= 1.0f
                                   ? normalize(Quat{v[0], v[1], v[2], v[3]})
                                   : slerp(pose.rotation[n], {v[0], v[1], v[2], v[3]}, weight);
            break;
        }
    }
}

void computeWorld(const ModelRig& rig, ModelPose& pose) {
    if (pose.translation.size() != rig.nodes.size()) {
        restPose(rig, pose);
    }
    pose.world.resize(rig.nodes.size());
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        const Mat4 local = Mat4::trs(pose.translation[i], pose.rotation[i], pose.scale[i]);
        const int parent = rig.nodes[i].parent;
        pose.world[i] = parent < 0 ? local : pose.world[static_cast<std::size_t>(parent)] * local;
    }
}

void skinMatrices(const ModelRig& rig, int skin, const ModelPose& pose, std::vector<Mat4>& out) {
    out.clear();
    if (skin < 0 || static_cast<std::size_t>(skin) >= rig.skins.size()) {
        return;
    }
    const ModelSkin& s = rig.skins[static_cast<std::size_t>(skin)];
    out.reserve(s.joints.size());
    for (std::size_t j = 0; j < s.joints.size(); ++j) {
        out.push_back(pose.world[static_cast<std::size_t>(s.joints[j])] * s.inverseBind[j]);
    }
}

void registerAnimationComponents(ComponentRegistry& registry) {
    registry.add<Animator>("Animator")
        .field("clip", &Animator::clip)
        .field("speed", &Animator::speed)
        .field("loop", &Animator::loop)
        .field("playing", &Animator::playing)
        .field("time", &Animator::time)
        .field("blend", &Animator::blend);
    registry.add<BoneAttachment>("BoneAttachment")
        .field("bone", &BoneAttachment::bone)
        .field("position", &BoneAttachment::position)
        .field("rotation", &BoneAttachment::rotation);
    registry.add<AnimationStateMachine>("AnimationStateMachine")
        .field("graph", &AnimationStateMachine::graph)
        .field("state", &AnimationStateMachine::state)
        .field("speed", &AnimationStateMachine::speed);
}

std::vector<AnimationEvent> updateAnimators(World& world, RenderAssets3D& assets, float dt) {
    std::vector<AnimationEvent> ended;
    ModelPose pose;
    for (const Entity e : world.query<Animator, MeshRenderer>()) {
        const Model* model = modelOf(assets, *world.get<MeshRenderer>(e));
        if (model == nullptr) {
            continue;
        }
        const ModelRig& rig = *model->rig;
        if (!world.has<AnimatorState>(e)) {
            world.add<AnimatorState>(e);
        }
        Animator& a = *world.get<Animator>(e);
        AnimatorState& state = *world.get<AnimatorState>(e);
        if (!state.started || a.clip != state.current) {
            if (state.started && !state.current.empty() && a.blend > 0.0f) {
                state.from = state.current; // fade out from where the old clip was
                state.fromTime = a.time;
                state.fromLoop = a.loop;
                state.fade = 0.0f;
            } else {
                state.fade = 1.0f;
            }
            if (state.started) {
                a.time = 0.0f;
            }
            state.current = a.clip;
            state.started = true;
            state.ended = false;
        }
        state.previousTime = a.time;
        state.previousFade = state.fade;
        state.fromPreviousTime = state.fromTime;

        if (const AnimationClip* clip = rig.clip(a.clip); clip != nullptr && a.playing) {
            a.time += dt * a.speed;
            if (a.loop) {
                a.time = wrapTime(a.time, clip->duration);
            } else {
                const float end = a.speed >= 0.0f ? clip->duration : 0.0f;
                if (state.previousTime != end) {
                    state.ended = false; // started again (time moved away from the end)
                }
                a.time = std::clamp(a.time, 0.0f, clip->duration);
                if (a.time == end && !state.ended) {
                    state.ended = true;
                    ended.push_back({e, AnimationEvent::Kind::End, a.clip, {}, {}});
                }
            }
        }
        if (state.fade < 1.0f) {
            if (const AnimationClip* from = rig.clip(state.from)) {
                const float t = state.fromTime + dt * a.speed;
                state.fromTime = state.fromLoop ? wrapTime(t, from->duration)
                                                : std::clamp(t, 0.0f, from->duration);
            }
            state.fade = a.blend > 0.0f ? std::min(1.0f, state.fade + dt / a.blend) : 1.0f;
        }
        state.time = a.time;
        state.loop = a.loop;
        placeAttachments(world, e, rig, *world.get<MeshRenderer>(e), pose);
    }
    detail::updateStateMachines(world, assets, dt, ended);
    return ended;
}

bool animatedPose(World& world, Entity entity, const ModelRig& rig, float alpha, ModelPose& pose) {
    if (world.has<AnimationStateMachine>(entity)) {
        return detail::stateMachinePose(world, entity, rig, alpha, pose);
    }
    const Animator* a = world.get<Animator>(entity);
    if (a == nullptr) {
        return false;
    }
    restPose(rig, pose);
    const AnimatorState* state = world.get<AnimatorState>(entity);
    if (state == nullptr || !state->started) {
        if (const AnimationClip* clip = rig.clip(a->clip)) {
            sampleClip(rig, *clip, a->time, 1.0f, pose);
        }
        computeWorld(rig, pose);
        return true;
    }
    // Draw what the last step left, even if a script has since changed the
    // clip: the change (and its fade) starts with the next step.
    float fade = 1.0f;
    if (state->fade < 1.0f) {
        fade = state->previousFade + (state->fade - state->previousFade) * alpha;
        if (const AnimationClip* from = rig.clip(state->from)) {
            sampleClip(rig, *from,
                       between(state->fromPreviousTime, state->fromTime, alpha, from->duration,
                               state->fromLoop),
                       1.0f, pose);
        }
    }
    if (const AnimationClip* clip = rig.clip(state->current)) {
        const float time =
            between(state->previousTime, state->time, alpha, clip->duration, state->loop);
        sampleClip(rig, *clip, time, fade, pose);
    }
    computeWorld(rig, pose);
    return true;
}

} // namespace splitter
