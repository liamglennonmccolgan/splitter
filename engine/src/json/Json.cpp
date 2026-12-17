#include "json/Json.hpp"

#include <charconv>
#include <cstdlib>
#include <system_error>

namespace splitter::json {

std::optional<Value> parse(std::string_view text, std::string* error) {
    try {
        return Value::parse(text.begin(), text.end(), nullptr, true, true);
    } catch (const Value::parse_error& e) {
        if (error != nullptr) {
            *error = e.what();
        }
        return std::nullopt;
    }
}

double cleanFloat(float value) {
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer) - 1, value);
    if (result.ec != std::errc{}) {
        return static_cast<double>(value);
    }
    *result.ptr = '\0';
    return std::strtod(buffer, nullptr);
}

namespace {

constexpr std::size_t kLineWidth = 80;

bool isScalar(const Value& v) {
    return !v.is_object() && !v.is_array();
}

/// Single-line form: [1, 2] or {"x": 1, "y": {"z": 2}}.
std::string inlineForm(const Value& v) {
    if (isScalar(v)) {
        return v.dump();
    }
    std::string out = v.is_object() ? "{" : "[";
    bool first = true;
    if (v.is_object()) {
        for (const auto& [key, item] : v.items()) {
            out += first ? "" : ", ";
            out += Value(key).dump() + ": " + inlineForm(item);
            first = false;
        }
    } else {
        for (const auto& item : v) {
            out += first ? "" : ", ";
            out += inlineForm(item);
            first = false;
        }
    }
    out += v.is_object() ? "}" : "]";
    return out;
}

void writeValue(const Value& v, std::string& out, std::size_t indent, std::size_t column) {
    // Anything that fits on the rest of the line (leaving room for a comma) stays on it.
    std::string line = inlineForm(v);
    if (isScalar(v) || v.empty() || column + line.size() + 1 <= kLineWidth) {
        out += line;
        return;
    }
    const std::string pad(indent + 2, ' ');
    out += v.is_object() ? "{\n" : "[\n";
    bool first = true;
    if (v.is_object()) {
        for (const auto& [key, item] : v.items()) {
            out += first ? "" : ",\n";
            const std::string prefix = pad + Value(key).dump() + ": ";
            out += prefix;
            writeValue(item, out, indent + 2, prefix.size());
            first = false;
        }
    } else {
        for (const auto& item : v) {
            out += first ? "" : ",\n";
            out += pad;
            writeValue(item, out, indent + 2, pad.size());
            first = false;
        }
    }
    out += "\n" + std::string(indent, ' ') + (v.is_object() ? "}" : "]");
}

} // namespace

std::string write(const Value& value) {
    std::string out;
    writeValue(value, out, 0, 0);
    out += "\n";
    return out;
}

} // namespace splitter::json
