#pragma once

#include "splitter/audio/Audio.hpp"
#include <array>
#include <cstdio>

struct stb_vorbis;

namespace splitter {
struct Mixer::Stream {
    static constexpr std::size_t block = 8192;
    struct Page {
        std::size_t start = 0;
        std::array<float, 2 * block> data;
    };
    using Window = std::array<std::shared_ptr<Page>, 3>;

    ~Stream();
    bool open(const std::string& path);
    bool load(Window& next, std::size_t cursor, bool loop);
    const float* at(std::size_t frame) const {
        for (const auto& p : pages)
            if (p && frame - p->start < block)
                return p->data.data() + 2 * (frame - p->start);
        return nullptr;
    }

    Window pages;
    std::size_t frames = 0;
    unsigned rate = 0;

private:
    bool read(Page& page);
    std::FILE* file = nullptr;
    stb_vorbis* ogg = nullptr;
    long dataOffset = 0;
    unsigned channels = 0;
    std::size_t offset = 0;
};
} // namespace splitter
