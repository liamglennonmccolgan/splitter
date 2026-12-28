#include "Stream.hpp"
#define STB_VORBIS_HEADER_ONLY
#include <stb_vorbis.c>

#include <algorithm>
#include <climits>
#include <cstring>
#include <filesystem>

namespace splitter {
namespace {
unsigned le16(const unsigned char* p) {
    return p[0] + 256u * p[1];
}
unsigned le32(const unsigned char* p) {
    return le16(p) + (le16(p + 2) << 16);
}
} // namespace

Mixer::Stream::~Stream() {
    if (ogg)
        stb_vorbis_close(ogg);
    if (file)
        std::fclose(file);
}

bool Mixer::Stream::open(const std::string& path) {
#ifdef _WIN32
    const std::u8string utf8(path.begin(), path.end());
    if (_wfopen_s(&file, std::filesystem::path(utf8).c_str(), L"rb") != 0)
        return false;
#else
    file = std::fopen(path.c_str(), "rb");
#endif
    unsigned char header[16];
    if (!file || std::fread(header, 1, 12, file) != 12)
        return false;
    if (std::memcmp(header, "OggS", 4) == 0) {
        std::rewind(file);
        ogg = stb_vorbis_open_file(file, 0, nullptr, nullptr);
        if (!ogg)
            return false;
        auto info = stb_vorbis_get_info(ogg);
        rate = info.sample_rate;
        channels = static_cast<unsigned>(info.channels);
        frames = stb_vorbis_stream_length_in_samples(ogg);
        return frames && rate && (channels == 1 || channels == 2) && stb_vorbis_seek_start(ogg);
    }
    if (std::memcmp(header, "RIFF", 4) || std::memcmp(header + 8, "WAVE", 4))
        return false;
    // Skip ancillary chunks including the padding byte after odd-sized chunks.
    while (std::fread(header, 1, 8, file) == 8) {
        const unsigned size = le32(header + 4);
        if (size >= INT_MAX)
            return false;
        long skip = static_cast<long>(size + (size & 1u));
        if (!std::memcmp(header, "fmt ", 4)) {
            if (size < 16 || std::fread(header, 1, 16, file) != 16 || le16(header) != 1 ||
                le16(header + 14) != 16)
                return false;
            channels = le16(header + 2);
            rate = le32(header + 4);
            if (!rate || (channels != 1 && channels != 2))
                return false;
            skip -= 16;
        } else if (!std::memcmp(header, "data", 4)) {
            if (!channels || size % (channels * 2) != 0)
                return false;
            dataOffset = std::ftell(file);
            frames = size / (channels * 2);
            return frames && dataOffset >= 0 && dataOffset <= INT_MAX - static_cast<long>(size);
        }
        if (std::fseek(file, skip, SEEK_CUR) != 0)
            return false;
    }
    return false;
}

bool Mixer::Stream::read(Page& page) {
    const auto start = page.start;
    const auto count = std::min(block, frames - start);
    if (ogg) {
        if (offset != start && !stb_vorbis_seek(ogg, static_cast<unsigned>(start)))
            return false;
        const int got = stb_vorbis_get_samples_float_interleaved(ogg, 2, page.data.data(),
                                                                 static_cast<int>(2 * count));
        if (got != static_cast<int>(count))
            return false;
        if (channels == 1)
            for (std::size_t i = 0; i < count; ++i)
                page.data[2 * i + 1] = page.data[2 * i];
    } else {
        if (offset != start &&
            std::fseek(file, dataOffset + static_cast<long>(start * channels * 2), SEEK_SET))
            return false;
        std::array<unsigned char, 4 * block> bytes;
        if (std::fread(bytes.data(), 2 * channels, count, file) != count)
            return false;
        for (std::size_t i = 0; i < count * 2; ++i) {
            auto raw = le16(bytes.data() + 2 * (channels == 1 ? i / 2 : i));
            page.data[i] = static_cast<float>(static_cast<std::int16_t>(raw)) / 32768.0f;
        }
    }
    offset = start + count;
    return true;
}

// Reuse overlapping pages. Sequential playback normally decodes just one new
// page when the cursor crosses a boundary, including across the loop seam.
bool Mixer::Stream::load(Window& next, std::size_t cursor, bool loop) {
    const auto first = cursor - cursor % block;
    auto start = first;
    for (auto& page : next) {
        for (auto& old : pages)
            if (old && old->start == start)
                page = old;
        if (!page) {
            page = std::make_shared<Page>();
            page->start = start;
            if (!read(*page))
                return false;
        }
        if (frames - start <= block) {
            if (!loop)
                break;
            start = 0;
        } else
            start += block;
        if (start == first)
            break;
    }
    return true;
}

Mixer::VoiceId Mixer::playStream(const std::string& path, const VoiceOptions& options) {
    auto stream = std::make_shared<Stream>();
    Stream::Window initial;
    if (!stream->open(path) || !stream->load(initial, 0, options.loop || options.repeat > 0))
        return 0;
    stream->pages = std::move(initial);
    Voice v{0, {}, options};
    v.frames = stream->frames;
    v.sampleRate = stream->rate;
    v.stream = std::move(stream);
    return startVoice(std::move(v));
}

void Mixer::pumpStreams() {
    std::lock_guard pump(m_pumpMutex);
    std::unique_lock lock(m_mutex);
    for (auto it = m_streams.begin(); it != m_streams.end();) {
        const auto id = it->first;
        auto stream = it->second;
        auto* voice = findVoice(id);
        if (!voice) {
            it = m_streams.erase(it);
            lock.unlock();
            stream.reset();
            lock.lock();
            continue;
        }
        ++it;
        const auto cursor = static_cast<std::size_t>(voice->cursor);
        const bool loop = voice->wraps();
        lock.unlock();
        Stream::Window next;
        const bool ok = stream->load(next, cursor, loop);
        if (!ok)
            stop(id);
        lock.lock();
        if (ok)
            stream->pages.swap(next);
    }
}
} // namespace splitter
