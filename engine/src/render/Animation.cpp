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

/// Samples a channel into `out` (`width` floats; four turn as a rotation).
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
    if (ch.path == AnimationChannel::Path::Rotation) {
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

namespace detail {

void PoseMix::reset(const ModelRig& rig) {
    const std::size_t n = rig.nodes.size();
    m_pose.translation.resize(n);
    m_pose.rotation.resize(n);
    m_pose.scale.resize(n);
    m_pose.morphs.resize(rig.morphs.size());
    m_translation.assign(n, 0.0f);
    m_rotation.assign(n, 0.0f);
    m_scale.assign(n, 0.0f);
    m_morphs.assign(n, 0.0f);
}

void PoseMix::add(const ModelRig& rig, const AnimationClip& clip, float time, float weight,
                  const ModelPose* reference) {
    if (weight <= 0.0f) {
        return;
    }
    // A running weighted average: each clip pulls a value by its share of the total so far.
    const auto share = [weight](float& total) {
        total += weight;
        return weight / total;
    };
    for (const AnimationChannel& ch : clip.channels) {
        const auto n = static_cast<std::size_t>(ch.node);
        if (n >= rig.nodes.size()) {
            continue;
        }
        float v[4] = {};
        switch (ch.path) {
        case AnimationChannel::Path::Translation: {
            sampleChannel(ch, time, v, 3);
            Vec3 value{v[0], v[1], v[2]};
            if (reference != nullptr) {
                value -= reference->translation[n];
            }
            m_pose.translation[n] = lerp(m_pose.translation[n], value, share(m_translation[n]));
            break;
        }
        case AnimationChannel::Path::Scale: {
            sampleChannel(ch, time, v, 3);
            Vec3 value{v[0], v[1], v[2]};
            if (reference != nullptr) {
                const Vec3 r = reference->scale[n];
                value = {r.x != 0.0f ? value.x / r.x : 1.0f, r.y != 0.0f ? value.y / r.y : 1.0f,
                         r.z != 0.0f ? value.z / r.z : 1.0f};
            }
            m_pose.scale[n] = lerp(m_pose.scale[n], value, share(m_scale[n]));
            break;
        }
        case AnimationChannel::Path::Rotation: {
            sampleChannel(ch, time, v, 4);
            Quat value = normalize(Quat{v[0], v[1], v[2], v[3]});
            if (reference != nullptr) {
                value = conjugate(normalize(reference->rotation[n])) * value;
            }
            const float t = share(m_rotation[n]);
            m_pose.rotation[n] = t >= 1.0f ? value : slerp(m_pose.rotation[n], value, t);
            break;
        }
        case AnimationChannel::Path::Weights: {
            const auto first = static_cast<std::size_t>(rig.nodes[n].firstMorph);
            const auto count = static_cast<std::size_t>(rig.nodes[n].morphCount);
            m_weights.resize(count);
            sampleChannel(ch, time, m_weights.data(), count);
            const float t = share(m_morphs[n]);
            for (std::size_t i = 0; i < count; ++i) {
                const float value =
                    m_weights[i] - (reference != nullptr ? reference->morphs[first + i] : 0.0f);
                float& mixed = m_pose.morphs[first + i];
                mixed = t >= 1.0f ? value : mixed + (value - mixed) * t;
            }
            break;
        }
        }
    }
}

void PoseMix::applyTo(const ModelRig& rig, float strength, const std::vector<float>& mask,
                      bool additive, ModelPose& pose) const {
    for (std::size_t n = 0; n < rig.nodes.size(); ++n) {
        const float s = strength * (mask.empty() ? 1.0f : mask[n]);
        if (s <= 0.0f) {
            continue;
        }
        const auto amount = [s](float weight) { return std::min(weight, 1.0f) * s; };
        if (const float t = amount(m_translation[n]); t > 0.0f) {
            Vec3& p = pose.translation[n];
            p = additive ? p + m_pose.translation[n] * t : lerp(p, m_pose.translation[n], t);
        }
        if (const float t = amount(m_rotation[n]); t > 0.0f) {
            Quat& q = pose.rotation[n];
            q = additive ? normalize(q * slerp(Quat{}, m_pose.rotation[n], t))
                         : (t >= 1.0f ? m_pose.rotation[n] : slerp(q, m_pose.rotation[n], t));
        }
        if (const float t = amount(m_scale[n]); t > 0.0f) {
            Vec3& k = pose.scale[n];
            const Vec3 by = lerp(Vec3{1.0f, 1.0f, 1.0f}, m_pose.scale[n], t);
            k = additive ? Vec3{k.x * by.x, k.y * by.y, k.z * by.z} : lerp(k, m_pose.scale[n], t);
        }
        if (const float t = amount(m_morphs[n]); t > 0.0f) {
            const auto first = static_cast<std::size_t>(rig.nodes[n].firstMorph);
            const auto count = static_cast<std::size_t>(rig.nodes[n].morphCount);
            for (std::size_t i = first; i < first + count; ++i) {
                float& w = pose.morphs[i];
                w += (additive ? m_pose.morphs[i] : m_pose.morphs[i] - w) * t;
            }
        }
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
    pose.morphs.resize(rig.morphs.size());
    for (std::size_t i = 0; i < rig.morphs.size(); ++i) {
        pose.morphs[i] = rig.morphs[i].weight;
    }
}

void sampleClip(const ModelRig& rig, const AnimationClip& clip, float time, float weight,
                ModelPose& pose) {
    if (pose.translation.size() != rig.nodes.size() || pose.morphs.size() != rig.morphs.size()) {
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
        case AnimationChannel::Path::Weights: {
            const auto first = static_cast<std::size_t>(rig.nodes[n].firstMorph);
            const auto count = static_cast<std::size_t>(rig.nodes[n].morphCount);
            std::vector<float> weights(count);
            sampleChannel(ch, time, weights.data(), count);
            for (std::size_t i = 0; i < count; ++i) {
                float& w = pose.morphs[first + i];
                w += (weights[i] - w) * weight;
            }
            break;
        }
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

void setMorphTarget(MorphTargets& morphs, std::string_view target, std::optional<float> weight) {
    morphs.weights.resize(morphs.targets.size()); // the two lists may be edited by hand
    const auto at = std::find(morphs.targets.begin(), morphs.targets.end(), target);
    const auto i = at - morphs.targets.begin();
    if (at == morphs.targets.end()) {
        if (weight) {
            morphs.targets.emplace_back(target);
            morphs.weights.push_back(*weight);
        }
    } else if (weight) {
        morphs.weights[static_cast<std::size_t>(i)] = *weight;
    } else {
        morphs.targets.erase(at);
        morphs.weights.erase(morphs.weights.begin() + i);
    }
}

std::optional<float> heldMorphTarget(const MorphTargets& morphs, std::string_view target) {
    const auto at = std::find(morphs.targets.begin(), morphs.targets.end(), target);
    const auto i = static_cast<std::size_t>(at - morphs.targets.begin());
    if (i >= morphs.weights.size()) {
        return std::nullopt;
    }
    return morphs.weights[i];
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
    registry.add<MorphTargets>("MorphTargets")
        .field("targets", &MorphTargets::targets)
        .field("weights", &MorphTargets::weights);
    registry.add<AnimationStateMachine>("AnimationStateMachine")
        .field("graph", &AnimationStateMachine::graph)
        .field("state", &AnimationStateMachine::state)
        .field("speed", &AnimationStateMachine::speed)
        .field("smoothing", &AnimationStateMachine::smoothing);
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
                    ended.push_back({e, AnimationEvent::Kind::End, a.clip, {}, {}, {}});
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

namespace {

/// Poses an entity with an Animator (local transforms only).
void animatorPose(World& world, Entity entity, const Animator& a, const ModelRig& rig, float alpha,
                  ModelPose& pose) {
    const AnimatorState* state = world.get<AnimatorState>(entity);
    if (state == nullptr || !state->started) {
        if (const AnimationClip* clip = rig.clip(a.clip)) {
            sampleClip(rig, *clip, a.time, 1.0f, pose);
        }
        return;
    }
    // Draw what the last step left, even if a script has since changed the
    // clip: the change (and its fade) starts with the next step.
    const AnimationClip* clip = rig.clip(state->current);
    const auto now = [&] {
        return between(state->previousTime, state->time, alpha, clip->duration, state->loop);
    };
    if (state->fade >= 1.0f) {
        if (clip != nullptr) {
            sampleClip(rig, *clip, now(), 1.0f, pose);
        }
        return;
    }
    // What only one of the two clips moves fades to or from its place at rest.
    const float fade = state->previousFade + (state->fade - state->previousFade) * alpha;
    static thread_local detail::PoseMix mix;
    mix.reset(rig);
    if (const AnimationClip* from = rig.clip(state->from)) {
        mix.add(rig, *from,
                between(state->fromPreviousTime, state->fromTime, alpha, from->duration,
                        state->fromLoop),
                1.0f - fade);
    }
    if (clip != nullptr) {
        mix.add(rig, *clip, now(), fade);
    }
    mix.applyTo(rig, 1.0f, {}, false, pose);
}

} // namespace

bool animatedPose(World& world, Entity entity, const ModelRig& rig, float alpha, ModelPose& pose) {
    const bool machine = world.has<AnimationStateMachine>(entity);
    const Animator* animator = machine ? nullptr : world.get<Animator>(entity);
    const MorphTargets* morphs = rig.morphs.empty() ? nullptr : world.get<MorphTargets>(entity);
    if (!machine && animator == nullptr && morphs == nullptr) {
        return false;
    }
    restPose(rig, pose);
    if (machine) {
        detail::stateMachinePose(world, entity, rig, alpha, pose);
    } else if (animator != nullptr) {
        animatorPose(world, entity, *animator, rig, alpha, pose);
    }
    if (morphs != nullptr) {
        for (std::size_t i = 0; i < morphs->targets.size() && i < morphs->weights.size(); ++i) {
            for (std::size_t m = 0; m < rig.morphs.size(); ++m) {
                if (rig.morphs[m].name == morphs->targets[i]) {
                    pose.morphs[m] = morphs->weights[i];
                }
            }
        }
    }
    computeWorld(rig, pose);
    return true;
}

} // namespace splitter
