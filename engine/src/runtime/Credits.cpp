#include "splitter/runtime/Credits.hpp"

namespace splitter {

namespace {

/// Markup-safe version of plain text, with line breaks kept.
std::string escape(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        case '\n':
            out += "<br/>";
            break;
        default:
            out += c;
        }
    }
    return out;
}

// RmlUi has no default style sheet, so every element's display is set here.
constexpr std::string_view kStyle = R"(
body {
    display: block; width: 100%; height: 100%; z-index: 100;
    font-family: Inter; font-size: 16dp; color: #e9e7f0;
    background-color: #0c0f18fa;
}
div, p, h1, h2 { display: block; }
#credits-scroll {
    position: absolute; left: 0; right: 0; top: 0; bottom: 64dp;
    overflow-y: auto;
}
#credits-page { width: 760dp; max-width: 92%; margin: 36dp auto 24dp auto; }
h1 { font-size: 36dp; text-align: center; color: #f6c84c; }
.subtitle { text-align: center; font-size: 15dp; color: #9aa0b4; margin-top: 4dp; }
h2 {
    font-size: 22dp; color: #f6c84c; margin-top: 30dp; padding-bottom: 6dp;
    border-bottom: 1dp #f6c84c55;
}
.section { margin-top: 18dp; text-align: center; }
.section-heading { font-size: 14dp; color: #9aa0b4; }
.section-line { font-size: 18dp; margin-top: 2dp; }
.notice { margin-top: 14dp; padding: 12dp 14dp; background-color: #ffffff0c; border-radius: 6dp; }
.notice-name { font-size: 18dp; color: #ffffff; }
.notice-meta { font-size: 13dp; color: #9aa0b4; margin-top: 2dp; }
.notice-credit { font-size: 14dp; color: #ffd98a; margin-top: 8dp; }
.notice-text { font-size: 11dp; color: #b9bdca; margin-top: 8dp; }
#credits-close {
    display: block; position: absolute; bottom: 12dp; left: 50%;
    width: 180dp; margin-left: -90dp; height: 40dp; line-height: 40dp;
    text-align: center; font-size: 18dp;
    background-color: #2f4470; border-radius: 8dp; cursor: pointer;
}
#credits-close:hover { background-color: #46639e; }
#credits-close:active { background-color: #f6c84c; color: #1f2d4a; }
scrollbarvertical { width: 10dp; margin-right: 4dp; }
scrollbarvertical slidertrack { background-color: #ffffff10; border-radius: 5dp; }
scrollbarvertical sliderbar { background-color: #ffffff44; border-radius: 5dp; min-height: 30dp; }
scrollbarvertical sliderarrowdec, scrollbarvertical sliderarrowinc { height: 0; }
)";

void appendMeta(std::string& out, const LicenseNotice& notice, std::string_view separator) {
    bool first = true;
    for (const std::string_view part : {notice.version, notice.license, notice.url}) {
        if (!part.empty()) {
            if (!first) {
                out += separator;
            }
            out += part;
            first = false;
        }
    }
}

} // namespace

std::vector<LicenseNotice> creditNotices(const GameCredits& credits) {
    std::vector<LicenseNotice> out;
    for (const CreditLicense& license : credits.licenses) {
        out.push_back(license.view());
    }
    for (const LicenseNotice& notice : linkedLicenses()) {
        out.push_back(notice);
    }
    return out;
}

std::string creditsRml(std::string_view title, const GameCredits& credits,
                       std::span<const LicenseNotice> notices) {
    std::string out = "<rml>\n<head>\n<title>Credits</title>\n<style>";
    out += kStyle;
    out += "</style>\n</head>\n<body>\n<div id=\"credits-scroll\"><div id=\"credits-page\">\n";
    out += "<h1>" + escape(title) + "</h1>\n<p class=\"subtitle\">Credits</p>\n";
    for (const CreditSection& section : credits.sections) {
        out += "<div class=\"section\"><p class=\"section-heading\">" + escape(section.heading) +
               "</p>";
        for (const std::string& line : section.lines) {
            out += "<p class=\"section-line\">" + escape(line) + "</p>";
        }
        out += "</div>\n";
    }
    out += "<h2>Licenses</h2>\n";
    out += "<p class=\"notice-meta\">This game includes the software and assets below, "
           "used under their licenses.</p>\n";
    for (const LicenseNotice& notice : notices) {
        std::string meta;
        appendMeta(meta, notice, "  ·  ");
        out += "<div class=\"notice\"><p class=\"notice-name\">" + escape(notice.name) + "</p>";
        out += "<p class=\"notice-meta\">" + escape(meta) + "</p>";
        if (!notice.credit.empty()) {
            out += "<p class=\"notice-credit\">" + escape(notice.credit) + "</p>";
        }
        if (!notice.text.empty()) {
            out += "<p class=\"notice-text\">" + escape(notice.text) + "</p>";
        }
        out += "</div>\n";
    }
    out += "</div></div>\n<div id=\"";
    out += kCreditsCloseId;
    out += "\">Back</div>\n</body>\n</rml>\n";
    return out;
}

std::string creditsText(std::string_view title, const GameCredits& credits,
                        std::span<const LicenseNotice> notices) {
    const std::string rule(72, '=');
    std::string out(title);
    out += "\nCredits and third-party notices\n";
    for (const CreditSection& section : credits.sections) {
        out += "\n" + section.heading + "\n";
        for (const std::string& line : section.lines) {
            out += "  " + line + "\n";
        }
    }
    out += "\nThis game includes the software and assets below, used under their licenses.\n";
    for (const LicenseNotice& notice : notices) {
        out += "\n" + rule + "\n";
        out += notice.name;
        out += "\n";
        std::string meta;
        appendMeta(meta, notice, "\n");
        out += meta + "\n";
        if (!notice.credit.empty()) {
            out += "\n";
            out += notice.credit;
            out += "\n";
        }
        if (!notice.text.empty()) {
            out += "\n";
            out += notice.text;
            out += "\n";
        }
    }
    return out;
}

} // namespace splitter
