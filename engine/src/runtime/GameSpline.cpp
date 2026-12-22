// The Game's side of splines: the `spline` Lua module, and moving followers.

#include "splitter/ecs/Transform.hpp"
#include "splitter/render/RenderSystem.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/script/ScriptEngine.hpp"
#include "splitter/spline/SplineSystem.hpp"
#include "json/Json.hpp"

#include <cmath>

namespace splitter {

void Game::stepSplines(float dt) {
    const SplineEvents events = m_splines->step(m_world, dt);
    for (const Entity e : events.jumped) {
        // Draw it at the start at once instead of racing back along the path.
        if (const auto* t = m_world.get<Transform3D>(e)) {
            m_world.add<PreviousTransform3D>(e, {t->position, t->rotation});
        } else if (const auto* t2 = m_world.get<Transform2D>(e)) {
            m_world.add<PreviousTransform2D>(e, {t2->position, t2->rotation});
        }
    }
    for (const Entity e : events.reachedEnd) {
        const auto* follower = m_world.get<SplineFollower>(e); // a script may have removed it
        if (follower != nullptr) {
            m_scripts->send(e, "onSplineEnd", {{"spline", follower->spline}});
        }
    }
}

void Game::bindSplineScripts() {
    ScriptEngine& s = *m_scripts;
    // The curve of the entity in argument 1 (which must have a Spline).
    const auto curveArg = [this](ScriptCall& call, const char* function) -> const SplineCurve* {
        const Entity e = call.entity(1);
        const SplineCurve* curve = call.failed() ? nullptr : m_splines->curve(m_world, e);
        if (curve == nullptr && !call.failed()) {
            call.fail(std::string("spline.") + function +
                      " needs an entity with a Spline that has points");
        }
        return curve;
    };
    s.bind("spline", "length", [curveArg](ScriptCall& call) {
        if (const SplineCurve* curve = curveArg(call, "length")) {
            call.push(static_cast<double>(curve->length()));
        }
    });
    // spline.at(entity, distance): a table describing that place on the path.
    s.bind("spline", "at", [this, curveArg](ScriptCall& call) {
        const SplineCurve* curve = curveArg(call, "at");
        const double distance = call.number(2);
        if (curve == nullptr || call.failed()) {
            return;
        }
        const SplineSample p = curve->at(static_cast<float>(distance));
        const auto vector = [this](Vec3 v) {
            json::Value out{{"x", v.x}, {"y", v.y}};
            if (m_settings.use3D) {
                out["z"] = v.z;
            }
            return out;
        };
        json::Value out;
        out["position"] = vector(p.position);
        out["direction"] = vector(p.direction);
        out["width"] = p.width;
        out["distance"] = p.distance;
        if (m_settings.use3D) {
            out["up"] = vector(p.up);
            const Quat q = p.rotation();
            out["rotation"] = {{"x", q.x}, {"y", q.y}, {"z", q.z}, {"w", q.w}};
        } else {
            out["rotation"] = std::atan2(p.direction.y, p.direction.x);
        }
        call.pushJson(out.dump());
    });
    // spline.nearest(entity, point) -> distance along the path, position there.
    s.bind("spline", "nearest", [this, curveArg](ScriptCall& call) {
        const SplineCurve* curve = curveArg(call, "nearest");
        const Vec3 point = call.vec3(2);
        if (curve == nullptr || call.failed()) {
            return;
        }
        const float distance = curve->nearest(point);
        const Vec3 at = curve->at(distance).position;
        call.push(static_cast<double>(distance));
        if (m_settings.use3D) {
            call.push(at);
        } else {
            call.push(Vec2{at.x, at.y});
        }
    });
    // spline.pointDistance(entity, index): how far along its nth point is (from 1).
    s.bind("spline", "pointDistance", [curveArg](ScriptCall& call) {
        const SplineCurve* curve = curveArg(call, "pointDistance");
        const double index = call.number(2);
        if (curve == nullptr || call.failed()) {
            return;
        }
        if (index < 1.0 || index != std::floor(index)) {
            call.fail("spline.pointDistance counts points from 1");
            return;
        }
        call.push(static_cast<double>(curve->distanceOfPoint(static_cast<std::size_t>(index) - 1)));
    });
}

} // namespace splitter
