// The Console panel: engine and game log lines, with a level filter.
#include "editor/EditorContext.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

namespace splitter::editor {

void ConsoleBuffer::add(log::Level level, std::string_view text) {
    const std::lock_guard lock(m_mutex);
    if (level == log::Level::Error) {
        ++m_errors;
    }
    m_lines.push_back({level, std::string(text)});
    if (m_lines.size() > kMaxLines) {
        m_lines.pop_front();
    }
}

void ConsoleBuffer::clear() {
    const std::lock_guard lock(m_mutex);
    m_lines.clear();
    m_errors = 0;
}

std::vector<ConsoleBuffer::Line> ConsoleBuffer::lines() const {
    const std::lock_guard lock(m_mutex);
    return {m_lines.begin(), m_lines.end()};
}

std::size_t ConsoleBuffer::errorCount() const {
    const std::lock_guard lock(m_mutex);
    return m_errors;
}

void drawConsolePanel(Context& ctx) {
    if (!ctx.showConsole) {
        return;
    }
    static bool showInfo = true;
    static bool showWarnings = true;
    static bool showErrors = true;
    static std::string filter;
    if (!ImGui::Begin("Console", &ctx.showConsole)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button("Clear")) {
        ctx.console.clear();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Info", &showInfo);
    ImGui::SameLine();
    ImGui::Checkbox("Warnings", &showWarnings);
    ImGui::SameLine();
    ImGui::Checkbox("Errors", &showErrors);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filter", "Filter", &filter);
    ImGui::Separator();

    ImGui::BeginChild("lines", {0.0f, 0.0f}, ImGuiChildFlags_None,
                      ImGuiWindowFlags_HorizontalScrollbar);
    const bool atBottom = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f;
    for (const auto& line : ctx.console.lines()) {
        const bool error = line.level == log::Level::Error;
        const bool warning = line.level == log::Level::Warn;
        if ((error && !showErrors) || (warning && !showWarnings) ||
            (!error && !warning && !showInfo)) {
            continue;
        }
        if (!filter.empty() && line.text.find(filter) == std::string::npos) {
            continue;
        }
        const ImVec4 color = error     ? ImVec4{1.0f, 0.45f, 0.4f, 1.0f}
                             : warning ? ImVec4{1.0f, 0.8f, 0.35f, 1.0f}
                                       : ImVec4{0.85f, 0.85f, 0.85f, 1.0f};
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(line.text.c_str());
        ImGui::PopStyleColor();
    }
    // Follow new lines unless the user has scrolled up to read.
    if (atBottom) {
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
    ImGui::End();
}

} // namespace splitter::editor
