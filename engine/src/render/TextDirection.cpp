#include "render/TextDirection.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <vector>

namespace splitter {

namespace {

enum class Kind { Neutral, Digit, Separator, Sign, Left, Right, Mark };

struct Letter {
    std::string_view bytes;
    Uint32 code = 0;
    Kind kind = Kind::Neutral;
};

Kind kindOf(Uint32 c) {
    const auto within = [c](Uint32 first, Uint32 last) { return c >= first && c <= last; };
    if (within('0', '9') || within(0x0660, 0x0669) || within(0x06F0, 0x06F9)) {
        return Kind::Digit;
    }
    if (c == '.' || c == ',' || c == ':' || c == '/' || c == 0xA0 || c == 0x202F || c == 0x066B ||
        c == 0x066C) {
        return Kind::Separator; // part of a number when between digits
    }
    if (c == '%' || c == '$' || c == 0xA3 || c == 0xA5 || c == 0x20AC || c == 0x066A) {
        return Kind::Sign; // part of a number when next to it
    }
    if (within(0x0300, 0x036F)) {
        return Kind::Mark; // stays with the letter before it
    }
    if (within(0x0590, 0x08FF) || c == 0x200F || within(0xFB1D, 0xFDFF) || within(0xFE70, 0xFEFE) ||
        within(0x10800, 0x10FFF) || within(0x1E800, 0x1EFFF)) {
        return Kind::Right;
    }
    if (within('A', 'Z') || within('a', 'z') || c == 0x200E ||
        (c >= 0xC0 && c != 0xD7 && c != 0xF7 && !within(0x2000, 0x2BFF) &&
         !within(0x3000, 0x3004))) {
        return Kind::Left;
    }
    return Kind::Neutral;
}

/// Brackets face the other way in right-to-left text. Those in a run that is turned around twice
/// must not.
std::string_view mirrored(std::string_view bracket) {
    static constexpr std::string_view pairs[] = {"(", ")", "[", "]", "{", "}", "<", ">", "«", "»"};
    for (std::size_t i = 0; i < std::size(pairs); ++i) {
        if (pairs[i] == bracket) {
            return pairs[i ^ 1];
        }
    }
    return bracket;
}

/// The end of the left-to-right run that starts at `start`.
std::size_t runEnd(const std::vector<Letter>& line, std::size_t start) {
    bool words = false;
    std::size_t end = start;
    for (std::size_t i = start; i < line.size(); ++i) {
        const Kind kind = line[i].kind;
        if (kind == Kind::Right) {
            break;
        }
        const bool touching = i == end;
        if (kind == Kind::Left && (words || i == start)) {
            words = true;
            end = i + 1;
        } else if (kind == Kind::Digit && (words || touching || i == end + 1)) {
            end = i + 1; // the one between was a separator, or the loop would have ended
        } else if ((kind == Kind::Sign || kind == Kind::Mark) && touching) {
            end = i + 1;
        } else if (!words && !(kind == Kind::Separator && touching)) {
            break;
        }
    }
    return end;
}

void appendLine(std::string& out, std::string_view text) {
    std::vector<Letter> line;
    const char* at = text.data();
    std::size_t left = text.size();
    while (left > 0) {
        const char* start = at;
        const Uint32 c = SDL_StepUTF8(&at, &left);
        line.push_back({{start, static_cast<std::size_t>(at - start)}, c, kindOf(c)});
    }
    const auto first = std::find_if(line.begin(), line.end(), [](const Letter& l) {
        return l.kind == Kind::Right || (l.kind == Kind::Left && l.code != 0x200E);
    });
    if (first == line.end() || first->kind != Kind::Right) {
        out += text;
        return;
    }
    for (std::size_t i = 0; i < line.size();) {
        const bool signedNumber =
            line[i].kind == Kind::Sign && i + 1 < line.size() && line[i + 1].kind == Kind::Digit;
        if (line[i].kind != Kind::Left && line[i].kind != Kind::Digit && !signedNumber) {
            out += line[i++].bytes;
            continue;
        }
        const std::size_t end = runEnd(line, i);
        for (std::size_t last = end; last > i;) {
            std::size_t base = last - 1;
            while (base > i && line[base].kind == Kind::Mark) {
                --base;
            }
            out += mirrored(line[base].bytes);
            for (std::size_t mark = base + 1; mark < last; ++mark) {
                out += line[mark].bytes;
            }
            last = base;
        }
        i = end;
    }
}

} // namespace

std::string prepareRightToLeft(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    // Hebrew, the first of them, starts with the byte D6 in UTF-8.
    if (std::none_of(text.begin(), text.end(),
                     [](char c) { return static_cast<unsigned char>(c) >= 0xD6; })) {
        out = text;
        return out;
    }
    while (true) {
        const std::size_t end = text.find('\n');
        appendLine(out, text.substr(0, end));
        if (end == std::string_view::npos) {
            return out;
        }
        out += '\n';
        text.remove_prefix(end + 1);
    }
}

} // namespace splitter
