// Particle effect files: reading and writing the JSON described in Particles.hpp.
#include "splitter/render/Particles.hpp"

#include "json/Json.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

class EffectParser {
public:
    explicit EffectParser(std::string* error) : m_error(error) {}

    std::optional<ParticleEffect> parse(std::string_view text) {
        std::string parseError;
        const auto root = json::parse(text, &parseError);
        if (!root) {
            return fail(parseError);
        }
        if (!root->is_object()) {
            return fail("a particle effect is a JSON object");
        }
        const json::Value& j = *root;
        ParticleEffect e;
        bool ok = true;
        ok = ok && boolean(j, "localSpace", e.localSpace);
        double maxParticles = static_cast<double>(e.maxParticles);
        ok = ok && number(j, "maxParticles", maxParticles);
        e.maxParticles = static_cast<std::size_t>(
            std::clamp(maxParticles, 1.0, static_cast<double>(ParticleEffect::kMaxGpuParticles)));
        double fallback = static_cast<double>(e.fallbackParticles);
        ok = ok && number(j, "fallbackParticles", fallback);
        e.fallbackParticles = static_cast<std::size_t>(
            std::clamp(fallback, 0.0, static_cast<double>(ParticleEffect::kMaxCpuParticles)));
        ok = ok && number(j, "duration", e.duration);
        ok = ok && boolean(j, "loop", e.loop);
        // An effect made of bursts emits nothing else unless it also names a rate.
        if (j.contains("bursts") && !j.contains("rate")) {
            e.rate = 0.0f;
        }
        ok = ok && number(j, "rate", e.rate);
        ok = ok && number(j, "rateOverDistance", e.rateOverDistance);
        ok = ok && range(j, "lifetime", e.lifetime);
        ok = ok && range(j, "speed", e.speed);
        ok = ok && range(j, "size", e.size);
        ok = ok && range(j, "rotation", e.rotation);
        ok = ok && range(j, "spin", e.spin);
        ok = ok && number(j, "randomDirection", e.randomDirection);
        ok = ok && number(j, "inheritVelocity", e.inheritVelocity);
        ok = ok && vec3(j, "gravity", e.gravity);
        ok = ok && number(j, "drag", e.drag);
        ok = ok && colorCurve(j, "color", e.color);
        ok = ok && floatCurve(j, "sizeOverLife", e.sizeScale);
        ok = ok && floatCurve(j, "speedOverLife", e.speedScale);
        ok = ok && color(j, "tint", e.tint);
        ok = ok && number(j, "emissive", e.emissive);
        ok = ok && number(j, "lighting", e.lighting);
        ok = ok && number(j, "softness", e.softness);
        ok = ok && string(j, "texture", e.texture);
        ok = ok && integer(j, "columns", e.columns);
        ok = ok && integer(j, "rows", e.rows);
        ok = ok && number(j, "frameRate", e.frameRate);
        ok = ok && boolean(j, "randomFrame", e.randomFrame);
        ok = ok && number(j, "stretch", e.stretch);
        ok = ok && integer(j, "layer", e.layer);
        if (!ok) {
            return std::nullopt;
        }
        if (const auto it = j.find("simulation"); it != j.end()) {
            if (*it == "auto") {
                e.simulation = ParticleEffect::Simulation::Auto;
            } else if (*it == "cpu") {
                e.simulation = ParticleEffect::Simulation::Cpu;
            } else if (*it == "gpu") {
                e.simulation = ParticleEffect::Simulation::Gpu;
            } else {
                return fail("'simulation' must be \"auto\", \"cpu\", or \"gpu\"");
            }
        }
        if (const auto it = j.find("blend"); it != j.end()) {
            if (*it == "alpha") {
                e.blend = ParticleEffect::Blend::Alpha;
            } else if (*it == "additive") {
                e.blend = ParticleEffect::Blend::Additive;
            } else {
                return fail("'blend' must be \"alpha\" or \"additive\"");
            }
        }
        if (const auto it = j.find("align"); it != j.end()) {
            if (*it == "camera") {
                e.align = ParticleEffect::Align::Camera;
            } else if (*it == "velocity") {
                e.align = ParticleEffect::Align::Velocity;
            } else {
                return fail("'align' must be \"camera\" or \"velocity\"");
            }
        }
        if (const auto it = j.find("bursts"); it != j.end()) {
            if (!it->is_array()) {
                return fail("'bursts' must be a list of {\"time\", \"count\"}");
            }
            for (const auto& b : *it) {
                if (!b.is_object()) {
                    return fail("each burst is an object such as {\"time\": 0, \"count\": 20}");
                }
                ParticleEffect::Burst burst;
                if (!number(b, "time", burst.time) || !integer(b, "count", burst.count) ||
                    !integer(b, "cycles", burst.cycles) || !number(b, "interval", burst.interval)) {
                    return std::nullopt;
                }
                e.bursts.push_back(burst);
            }
        }
        if (const auto it = j.find("shape"); it != j.end()) {
            if (!parseShape(*it, e)) {
                return std::nullopt;
            }
        }
        if (const auto it = j.find("collision"); it != j.end()) {
            if (!parseCollision(*it, e)) {
                return std::nullopt;
            }
        }
        clampParticleEffect(e);
        return e;
    }

private:
    std::nullopt_t fail(const std::string& message) {
        if (m_error != nullptr) {
            *m_error = message;
        }
        return std::nullopt;
    }

    bool bad(const std::string& message) {
        fail(message);
        return false;
    }

    template <typename T> bool number(const json::Value& j, const char* key, T& out) {
        const auto it = j.find(key);
        if (it == j.end()) {
            return true;
        }
        if (!it->is_number()) {
            return bad(std::string("'") + key + "' must be a number");
        }
        out = it->get<T>();
        return true;
    }

    bool integer(const json::Value& j, const char* key, int& out) {
        double value = out;
        if (!number(j, key, value)) {
            return false;
        }
        out = static_cast<int>(std::lround(value));
        return true;
    }

    bool boolean(const json::Value& j, const char* key, bool& out) {
        const auto it = j.find(key);
        if (it == j.end()) {
            return true;
        }
        if (!it->is_boolean()) {
            return bad(std::string("'") + key + "' must be true or false");
        }
        out = it->get<bool>();
        return true;
    }

    bool string(const json::Value& j, const char* key, std::string& out) {
        const auto it = j.find(key);
        if (it == j.end()) {
            return true;
        }
        if (!it->is_string()) {
            return bad(std::string("'") + key + "' must be a string");
        }
        out = it->get<std::string>();
        return true;
    }

    bool range(const json::Value& j, const char* key, ParticleRange& out) {
        const auto it = j.find(key);
        if (it == j.end()) {
            return true;
        }
        if (it->is_number()) {
            out.min = out.max = it->get<float>();
            return true;
        }
        if (it->is_array() && it->size() == 2 && (*it)[0].is_number() && (*it)[1].is_number()) {
            out.min = (*it)[0].get<float>();
            out.max = (*it)[1].get<float>();
            return true;
        }
        return bad(std::string("'") + key + "' must be a number or [min, max]");
    }

    bool vec3(const json::Value& j, const char* key, Vec3& out) {
        const auto it = j.find(key);
        if (it == j.end()) {
            return true;
        }
        return vec3Value(*it, key, out);
    }

    bool vec3Value(const json::Value& v, const char* key, Vec3& out) {
        if (!v.is_object()) {
            return bad(std::string("'") + key + "' must be {\"x\", \"y\", \"z\"}");
        }
        for (auto [name, field] : {std::pair{"x", &out.x}, {"y", &out.y}, {"z", &out.z}}) {
            if (const auto c = v.find(name); c != v.end()) {
                if (!c->is_number()) {
                    return bad(std::string("'") + key + "." + name + "' must be a number");
                }
                *field = c->get<float>();
            }
        }
        return true;
    }

    static int hexDigit(char c) {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
            return c - 'A' + 10;
        }
        return -1;
    }

    bool colorValue(const json::Value& v, const char* key, Color& out) {
        if (v.is_string()) {
            const std::string text = v.get<std::string>();
            if ((text.size() == 7 || text.size() == 9) && text[0] == '#') {
                float channels[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                for (std::size_t i = 0; i + 1 < text.size(); i += 2) {
                    const int hi = hexDigit(text[i + 1]);
                    const int lo = hexDigit(text[i + 2]);
                    if (hi < 0 || lo < 0) {
                        return bad(std::string("'") + key + "': bad hex color '" + text + "'");
                    }
                    channels[i / 2] = static_cast<float>(hi * 16 + lo) / 255.0f;
                }
                out = {channels[0], channels[1], channels[2], channels[3]};
                return true;
            }
            return bad(std::string("'") + key + "': colors are \"#rrggbb\" or \"#rrggbbaa\"");
        }
        if (v.is_object()) {
            for (auto [name, field] :
                 {std::pair{"r", &out.r}, {"g", &out.g}, {"b", &out.b}, {"a", &out.a}}) {
                if (const auto c = v.find(name); c != v.end()) {
                    if (!c->is_number()) {
                        return bad(std::string("'") + key + "." + name + "' must be a number");
                    }
                    *field = c->get<float>();
                }
            }
            return true;
        }
        return bad(std::string("'") + key + "' must be a color");
    }

    bool color(const json::Value& j, const char* key, Color& out) {
        const auto it = j.find(key);
        return it == j.end() || colorValue(*it, key, out);
    }

    /// A list of values spread evenly over life, or of {"t", "value"} keys.
    template <typename T, typename ReadValue>
    bool curve(const json::Value& j, const char* key, ParticleCurve<T>& out, ReadValue read) {
        const auto it = j.find(key);
        if (it == j.end()) {
            return true;
        }
        if (!it->is_array()) {
            T value{};
            if (!read(*it, value)) {
                return false;
            }
            out.keys = {{0.0f, value}};
            return true;
        }
        const std::size_t n = it->size();
        for (std::size_t i = 0; i < n; ++i) {
            const json::Value& entry = (*it)[i];
            typename ParticleCurve<T>::Key k;
            k.t = n > 1 ? static_cast<float>(i) / static_cast<float>(n - 1) : 0.0f;
            if (entry.is_object() && entry.contains("t")) {
                if (!entry["t"].is_number() || !entry.contains("value")) {
                    return bad(std::string("'") + key + "' keys are {\"t\": 0..1, \"value\": ...}");
                }
                k.t = entry["t"].get<float>();
                if (!read(entry["value"], k.value)) {
                    return false;
                }
            } else if (!read(entry, k.value)) {
                return false;
            }
            out.keys.push_back(k);
        }
        std::stable_sort(out.keys.begin(), out.keys.end(),
                         [](const auto& a, const auto& b) { return a.t < b.t; });
        return true;
    }

    bool colorCurve(const json::Value& j, const char* key, ParticleCurve<Color>& out) {
        return curve(j, key, out,
                     [&](const json::Value& v, Color& c) { return colorValue(v, key, c); });
    }

    bool floatCurve(const json::Value& j, const char* key, ParticleCurve<float>& out) {
        return curve(j, key, out, [&](const json::Value& v, float& f) {
            if (!v.is_number()) {
                return bad(std::string("'") + key + "' values must be numbers");
            }
            f = v.get<float>();
            return true;
        });
    }

    bool parseShape(const json::Value& s, ParticleEffect& e) {
        if (!s.is_object()) {
            return bad("'shape' must be an object such as {\"type\": \"cone\", \"angle\": 20}");
        }
        if (const auto it = s.find("type"); it != s.end()) {
            static const std::pair<const char*, ParticleEffect::Shape> kShapes[] = {
                {"point", ParticleEffect::Shape::Point},
                {"sphere", ParticleEffect::Shape::Sphere},
                {"hemisphere", ParticleEffect::Shape::Hemisphere},
                {"cone", ParticleEffect::Shape::Cone},
                {"box", ParticleEffect::Shape::Box},
                {"circle", ParticleEffect::Shape::Circle},
                {"line", ParticleEffect::Shape::Line},
            };
            bool found = false;
            for (const auto& [name, shape] : kShapes) {
                if (*it == name) {
                    e.shape = shape;
                    found = true;
                }
            }
            if (!found) {
                return bad("shape 'type' must be point, sphere, hemisphere, cone, box, circle, "
                           "or line");
            }
        }
        return number(s, "radius", e.radius) && number(s, "angle", e.angle) &&
               vec3(s, "size", e.boxSize) && boolean(s, "surface", e.fromSurface);
    }

    bool parseCollision(const json::Value& c, ParticleEffect& e) {
        if (!c.is_object()) {
            return bad("'collision' must be an object such as {\"mode\": \"world\"}");
        }
        if (const auto it = c.find("mode"); it != c.end()) {
            if (*it == "none") {
                e.collision = ParticleEffect::Collision::None;
            } else if (*it == "plane") {
                e.collision = ParticleEffect::Collision::Plane;
            } else if (*it == "world") {
                e.collision = ParticleEffect::Collision::World;
            } else {
                return bad("collision 'mode' must be none, plane, or world");
            }
        }
        return number(c, "height", e.planeHeight) && number(c, "bounce", e.bounce) &&
               number(c, "friction", e.friction) && boolean(c, "die", e.dieOnCollision);
    }

    std::string* m_error;
};

} // namespace

std::optional<ParticleEffect> parseParticleEffect(std::string_view text, std::string* error) {
    return EffectParser(error).parse(text);
}

// --- Limits and writing --------------------------------------------------------------------

void clampParticleEffect(ParticleEffect& e) {
    e.maxParticles = std::clamp<std::size_t>(e.maxParticles, 1, ParticleEffect::kMaxGpuParticles);
    e.fallbackParticles = std::min(e.fallbackParticles, ParticleEffect::kMaxCpuParticles);
    e.duration = std::max(e.duration, 0.01f);
    e.columns = std::max(e.columns, 1);
    e.rows = std::max(e.rows, 1);
    e.randomDirection = std::clamp(e.randomDirection, 0.0f, 1.0f);
    e.drag = std::max(e.drag, 0.0f);
    e.lighting = std::clamp(e.lighting, 0.0f, 1.0f);
    e.softness = std::max(e.softness, 0.0f);
    for (ParticleEffect::Burst& burst : e.bursts) {
        burst.count = std::max(burst.count, 0);
        burst.cycles = std::max(burst.cycles, 0);
        burst.interval = std::max(burst.interval, 0.01f);
    }
}

namespace {

json::Value numberValue(float value) {
    // 5 rather than 5.0, as people write them.
    if (std::abs(value) < 1e9f && value == std::floor(value)) {
        return static_cast<std::int64_t>(value);
    }
    return json::cleanFloat(value);
}

json::Value rangeValue(const ParticleRange& range) {
    if (range.min == range.max) {
        return numberValue(range.min);
    }
    return json::Value::array({numberValue(range.min), numberValue(range.max)});
}

json::Value vectorValue(Vec3 v) {
    return {{"x", numberValue(v.x)}, {"y", numberValue(v.y)}, {"z", numberValue(v.z)}};
}

/// "#rrggbb" or "#rrggbbaa", or channels where one is outside 0 to 1.
json::Value colorJson(const Color& c) {
    const float channels[] = {c.r, c.g, c.b, c.a};
    if (std::ranges::any_of(channels, [](float v) { return !(v >= 0.0f && v <= 1.0f); })) {
        return {{"r", numberValue(c.r)},
                {"g", numberValue(c.g)},
                {"b", numberValue(c.b)},
                {"a", numberValue(c.a)}};
    }
    std::string text = "#";
    for (const float v : channels) {
        constexpr const char* kDigits = "0123456789abcdef";
        const auto byte = static_cast<unsigned>(std::lround(v * 255.0f));
        text += kDigits[byte >> 4];
        text += kDigits[byte & 15];
    }
    if (text.ends_with("ff")) {
        text.resize(7);
    }
    return text;
}

template <typename T, typename Write>
json::Value curveValue(const ParticleCurve<T>& curve, Write write) {
    const std::size_t n = curve.keys.size();
    bool even = true;
    for (std::size_t i = 0; i < n && n > 1; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n - 1);
        even = even && std::abs(curve.keys[i].t - t) < 1e-5f;
    }
    json::Value list = json::Value::array();
    for (const auto& key : curve.keys) {
        if (even) {
            list.push_back(write(key.value));
        } else {
            list.push_back({{"t", numberValue(key.t)}, {"value", write(key.value)}});
        }
    }
    return list;
}

json::Value shapeValue(const ParticleEffect& e) {
    static constexpr const char* kNames[] = {"point", "sphere", "hemisphere", "cone",
                                             "box",   "circle", "line"};
    const ParticleEffect plain;
    json::Value shape{{"type", kNames[static_cast<std::size_t>(e.shape)]}};
    if (e.angle != plain.angle) {
        shape["angle"] = numberValue(e.angle);
    }
    if (e.radius != plain.radius) {
        shape["radius"] = numberValue(e.radius);
    }
    if (!(e.boxSize == plain.boxSize)) {
        shape["size"] = vectorValue(e.boxSize);
    }
    if (e.fromSurface) {
        shape["surface"] = true;
    }
    return shape;
}

json::Value collisionValue(const ParticleEffect& e) {
    static constexpr const char* kNames[] = {"none", "plane", "world"};
    const ParticleEffect plain;
    json::Value collision{{"mode", kNames[static_cast<std::size_t>(e.collision)]}};
    if (e.planeHeight != plain.planeHeight) {
        collision["height"] = numberValue(e.planeHeight);
    }
    if (e.bounce != plain.bounce) {
        collision["bounce"] = numberValue(e.bounce);
    }
    if (e.friction != plain.friction) {
        collision["friction"] = numberValue(e.friction);
    }
    if (e.dieOnCollision) {
        collision["die"] = true;
    }
    return collision;
}

/// Every setting, in the order files list them.
json::Value everySetting(const ParticleEffect& e) {
    using Effect = ParticleEffect;
    json::Value bursts = json::Value::array();
    for (const Effect::Burst& b : e.bursts) {
        json::Value burst{{"time", numberValue(b.time)}, {"count", b.count}};
        if (b.cycles != 1) {
            burst["cycles"] = b.cycles;
        }
        if (b.interval != 1.0f) {
            burst["interval"] = numberValue(b.interval);
        }
        bursts.push_back(std::move(burst));
    }
    const auto scalar = [](float v) { return numberValue(v); };
    json::Value j = json::Value::object();
    j["simulation"] = e.simulation == Effect::Simulation::Auto  ? "auto"
                      : e.simulation == Effect::Simulation::Cpu ? "cpu"
                                                                : "gpu";
    j["loop"] = e.loop;
    j["duration"] = numberValue(e.duration);
    j["rate"] = numberValue(e.rate);
    j["rateOverDistance"] = numberValue(e.rateOverDistance);
    j["bursts"] = std::move(bursts);
    j["maxParticles"] = static_cast<std::int64_t>(e.maxParticles);
    j["fallbackParticles"] = static_cast<std::int64_t>(e.fallbackParticles);
    j["lifetime"] = rangeValue(e.lifetime);
    j["speed"] = rangeValue(e.speed);
    j["size"] = rangeValue(e.size);
    j["rotation"] = rangeValue(e.rotation);
    j["spin"] = rangeValue(e.spin);
    j["shape"] = shapeValue(e);
    j["randomDirection"] = numberValue(e.randomDirection);
    j["inheritVelocity"] = numberValue(e.inheritVelocity);
    j["localSpace"] = e.localSpace;
    j["gravity"] = vectorValue(e.gravity);
    j["drag"] = numberValue(e.drag);
    j["color"] = curveValue(e.color, colorJson);
    j["sizeOverLife"] = curveValue(e.sizeScale, scalar);
    j["speedOverLife"] = curveValue(e.speedScale, scalar);
    j["tint"] = colorJson(e.tint);
    j["blend"] = e.blend == Effect::Blend::Additive ? "additive" : "alpha";
    j["emissive"] = numberValue(e.emissive);
    j["lighting"] = numberValue(e.lighting);
    j["softness"] = numberValue(e.softness);
    j["align"] = e.align == Effect::Align::Velocity ? "velocity" : "camera";
    j["stretch"] = numberValue(e.stretch);
    j["texture"] = e.texture;
    j["columns"] = e.columns;
    j["rows"] = e.rows;
    j["frameRate"] = numberValue(e.frameRate);
    j["randomFrame"] = e.randomFrame;
    j["layer"] = e.layer;
    j["collision"] = collisionValue(e);
    return j;
}

/// `object` with a setting added after another, or first if that is not there.
json::Value insertedAfter(const json::Value& object, const std::string& after,
                          const std::string& key, const json::Value& value) {
    json::Value out = json::Value::object();
    if (!object.contains(after)) {
        out[key] = value;
    }
    for (const auto& [name, item] : object.items()) {
        out[name] = item;
        if (name == after) {
            out[key] = value;
        }
    }
    return out;
}

} // namespace

std::string writeParticleEffect(const ParticleEffect& effect, std::string_view previous) {
    const json::Value now = everySetting(effect);
    const json::Value plain = everySetting({});
    json::Value file = json::Value::object();
    json::Value before = plain;
    if (const auto old = previous.empty() ? std::nullopt : parseParticleEffect(previous)) {
        before = everySetting(*old);
        if (before == now) {
            return std::string(previous); // comments and all
        }
        file = *json::parse(previous);
    }
    // A file that lists bursts and names no rate has a rate of 0 (see parse()).
    const bool impliedRate = effect.rate == (effect.bursts.empty() ? plain["rate"].get<float>() //
                                                                   : 0.0f);
    std::string after; // the setting written before this one
    for (const auto& [key, value] : now.items()) {
        const bool leaveOut = key == "rate" ? impliedRate : value == plain[key];
        const bool same = value == before[key] && key != "rate";
        const auto it = file.find(key);
        if (it != file.end()) {
            if (leaveOut && !same) {
                file.erase(it);
                continue;
            }
            if (!same) {
                *it = value;
            }
        } else if (!leaveOut) {
            file = insertedAfter(file, after, key, value);
        } else {
            continue;
        }
        after = key;
    }
    return json::write(file);
}

} // namespace splitter
