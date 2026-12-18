// Help > Third-Party Licenses: the notices of everything a game built with
// Splitter contains, ready to copy into the game's own credits. Nothing here
// is ever shown to players; the game's author decides where the notices go.
#include "editor/EditorContext.hpp"
#include "splitter/core/Licenses.hpp"

#include <imgui.h>

#include <string>
#include <vector>

namespace splitter::editor {

namespace {

constexpr const char* kDisclaimer =
    "Every game built with Splitter contains the engine and the libraries below. "
    "Their licenses ask that a released game include these notices: for example in "
    "your credits or an About screen, with the full texts in a file shipped beside "
    "the game. Splitter never shows them to players on its own; where they go is up "
    "to you.\n\n"
    "This list is generated from the libraries actually linked into this build and "
    "is provided as a convenience, not legal advice. Check each license yourself, and "
    "add notices for any fonts, art, music, or code your game brings in.";

std::vector<LicenseNotice> shownNotices(bool includeEditor) {
    std::vector<LicenseNotice> out;
    for (const LicenseNotice& n : linkedLicenses()) {
        if (includeEditor || n.part != "editor") {
            out.push_back(n);
        }
    }
    return out;
}

void text(std::string_view s) {
    ImGui::TextUnformatted(s.data(), s.data() + s.size());
}

} // namespace

void drawLicensesWindow(Context& ctx) {
    if (!ctx.showLicenses) {
        return;
    }
    ImGui::SetNextWindowSize(ImVec2{640.0f, 560.0f}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver,
                            ImVec2{0.5f, 0.5f});
    if (!ImGui::Begin("Third-Party Licenses", &ctx.showLicenses)) {
        ImGui::End();
        return;
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(kDisclaimer);
    ImGui::PopTextWrapPos();
    ImGui::Spacing();

    const auto notices = shownNotices(ctx.licensesIncludeEditor);
    if (ImGui::Button("Copy Credit Lines")) {
        ImGui::SetClipboardText(licenseCreditLines(notices).c_str());
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("One line per library, plus credits the licenses require\n"
                          "(FreeType's). For an on-screen credits list.");
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy Full Notices")) {
        ImGui::SetClipboardText(licenseNoticesText(notices).c_str());
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Every license in full, for a text file shipped with the game.\n"
                          "A game writes the same with --headless --write-licenses FILE.");
    }
    ImGui::SameLine();
    ImGui::Checkbox("Include editor libraries", &ctx.licensesIncludeEditor);
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Dear ImGui and ImGuizmo. Only needed if you ship the editor.");
    }
    ImGui::Separator();

    if (ImGui::BeginChild("notices")) {
        for (const LicenseNotice& n : notices) {
            ImGui::PushID(n.name.data(), n.name.data() + n.name.size());
            const std::string header = std::string(n.name) + "  -  " + std::string(n.license);
            const bool open = ImGui::CollapsingHeader(header.c_str());
            if (!n.credit.empty()) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextColored(ImVec4{1.0f, 0.85f, 0.5f, 1.0f}, "Required credit: %.*s",
                                   static_cast<int>(n.credit.size()), n.credit.data());
                ImGui::PopTextWrapPos();
            }
            if (open) {
                ImGui::Indent();
                ImGui::TextDisabled("%.*s  %.*s", static_cast<int>(n.version.size()),
                                    n.version.data(), static_cast<int>(n.url.size()), n.url.data());
                text(n.text);
                ImGui::Unindent();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

} // namespace splitter::editor
