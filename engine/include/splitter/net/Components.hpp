#pragma once
#include <string>
#include <vector>
namespace splitter {
class ComponentRegistry;
/// Both ends declare the same stable key and list of reflected components.
struct Replicated {
    std::string id;
    std::vector<std::string> components;
    bool despawn = false;
};
void registerNetworkComponents(ComponentRegistry& registry);
} // namespace splitter
