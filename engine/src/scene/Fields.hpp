#pragma once
#include "splitter/ecs/Reflection.hpp"
#include "json/Json.hpp"

namespace splitter::scene {
json::Value writeField(const FieldInfo& field, void* component);
bool readField(const FieldInfo& field, const json::Value& value, void* component);
} // namespace splitter::scene
