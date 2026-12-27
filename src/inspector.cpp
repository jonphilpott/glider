// inspector.cpp - click your way into a value: a list, then a grid inside it, then...
#include "inspector.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "box.hpp"
#include "drawing.hpp"
#include "imgui.h"
#include "script.hpp"
#include "theme.hpp"

namespace {

// One step on the way in. The last one is what's showing.
struct Step {
    std::string label;
    Value value;
    std::vector<std::pair<std::string, Value>> parts;  // what can be clicked
};
std::vector<Step> path;

Step make_step(const std::string& label, const Value& v) {
    Step step{label, v, {}};
    if (auto* l = v.list()) {
        // Enough to be useful without grinding to a halt on a list of a million.
        for (size_t i = 0; i < (*l)->size() && i < 200; ++i) step.parts.push_back({std::to_string(i), (**l)[i]});
    } else if (auto* t = v.thing()) {
        static SCM look = listener_procedure("glider-inspect");
        TimeLimit limit(run_limit);
        for (SCM p = scm_call_1(look, (*t)->it.get()); scm_is_pair(p); p = scm_cdr(p))
            step.parts.push_back({from_scheme_text(scm_caar(p)), from_scheme(scm_cdar(p))});
    }
    return step;
}

void draw_big_grid(const Grid& grid) {
    if (grid.width <= 0 || grid.height <= 0) return;
    float cell = 320 * ui_scale() / std::max(grid.width, grid.height);
    ImVec2 at = ImGui::GetCursorScreenPos(), size(cell * grid.width, cell * grid.height);
    ImGui::GetWindowDrawList()->AddRect(at, ImVec2(at.x + size.x, at.y + size.y), theme().line);
    draw_grid(grid, at, size.x, size.y);
    ImGui::Dummy(size);
    ImVec2 mouse = ImGui::GetIO().MousePos;
    int x = (int)std::floor((mouse.x - at.x) / cell), y = (int)std::floor((mouse.y - at.y) / cell);
    if (ImGui::IsItemHovered() && x >= 0 && y >= 0 && x < grid.width && y < grid.height)
        ImGui::Text("column %d, row %d: %s", x, y, cell_text(grid, (size_t)y * grid.width + x).c_str());
    else
        ImGui::TextDisabled("%d of %d cells aren't empty",
                            (int)std::count_if(grid.cells.begin(), grid.cells.end(), [](uint8_t c) { return c > 0; }),
                            (int)grid.cells.size());
}

}  // namespace

void inspect(const std::string& label, const Value& v) { path = {make_step(label, v)}; }

void draw_inspector() {
    if (path.empty()) return;
    const float s = ui_scale();
    ImGui::SetNextWindowSize(ImVec2(380 * s, 460 * s), ImGuiCond_FirstUseEver);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
    bool open = true;
    if (ImGui::Begin("Inspector", &open, ImGuiWindowFlags_NoCollapse)) {
        // 1. The way back out.
        size_t keep = path.size();
        for (size_t i = 0; i + 1 < path.size(); ++i) {
            ImGui::PushID((int)i);
            if (pill(path[i].label.c_str())) keep = i + 1;
            ImGui::PopID();
            ImGui::SameLine();
        }
        path.resize(keep);
        const Step& now = path.back();
        ImGui::PushFont(fonts().bold, 0);
        ImGui::TextUnformatted(now.label.c_str());
        ImGui::PopFont();

        // 2. The value itself.
        ImGui::PushFont(fonts().mono, 0);
        ImGui::PushTextWrapPos(0);
        if (auto* n = now.value.number()) ImGui::Text("%.17g", *n);
        else if (auto* t = now.value.text()) ImGui::TextUnformatted(t->c_str(), t->c_str() + std::min<size_t>(t->size(), 20000));
        else ImGui::TextUnformatted(brief(now.value).c_str());
        if (auto* g = now.value.grid()) draw_big_grid(**g);
        if (auto* d = now.value.drawing()) {
            draw_value(now.value, 4 * s, ImGui::GetContentRegionAvail().x);  // as wide as it will go
            svg_saver(**d, "drawing");
        }

        // 3. What's inside it. Hold on to the click until the loop is over, since
        //    going deeper changes the list we're reading.
        int chosen = -1;
        for (size_t i = 0; i < now.parts.size(); ++i) {
            ImGui::PushID((int)i);
            std::string row = now.parts[i].first + "   " + brief(now.parts[i].second);
            std::replace(row.begin(), row.end(), '\n', ' ');
            if (ImGui::Selectable("##row")) chosen = (int)i;
            ImGui::SameLine(0, 0);
            ImGui::TextUnformatted(row.c_str());
            ImGui::PopID();
        }
        if (auto* l = now.value.list())
            if ((*l)->size() > now.parts.size()) ImGui::TextDisabled("...and %d more", (int)((*l)->size() - now.parts.size()));
        if (chosen >= 0) {
            auto part = now.parts[chosen];  // a copy, as the original may move
            path.push_back(make_step(part.first, part.second));
        }
        ImGui::PopTextWrapPos();
        ImGui::PopFont();
    }
    ImGui::End();
    ImGui::PopStyleVar();
    if (!open) path.clear();
}
