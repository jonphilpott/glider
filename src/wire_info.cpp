// Wire inspection runs on the UI thread. The only audio data we read is a
// completed capture handed back by the unit.
#include "wire_info.hpp"
#include "audio.hpp"
#include "inspector.hpp"
#include "script.hpp"
#include "theme.hpp"

#include <algorithm>
#include <cmath>

namespace {
void plot(const float* data, int n) {
    if (n < 2) return;
    ImGui::PlotLines("##trace", data, n, 0, nullptr, FLT_MAX, FLT_MAX, {240 * ui_scale(), 60 * ui_scale()});
}

void scope(Box::SoundPort sound) {
    // One pointer can hover only one wire. Retain the last complete capture
    // while the device is filling the next one.
    static std::weak_ptr<Unit> previous;
    static int channel = -1;
    static float samples[Unit::preview_size];
    static bool ready = false;
    if (!sound.unit) return;
    if (previous.lock() != sound.unit || channel != sound.number) {
        previous = sound.unit;
        channel = sound.number;
        ready = false;
    }
    if (sound.unit->preview(channel, samples)) ready = true;
    if (ready)
        plot(samples, Unit::preview_size);
    else
        ImGui::TextDisabled("Waiting for audio");
}

// Sample at most 256 points, even when a buffer contains several minutes.
template <class Read> void preview(size_t size, Read read) {
    float samples[256];
    size_t n = std::min<size_t>(size, 256);
    if (n < 2) return;
    for (size_t i = 0; i < n; ++i) {
        samples[i] = read(i * (size - 1) / (n - 1));
        if (!std::isfinite(samples[i])) return;
    }
    plot(samples, (int)n);
}

void show_value(const Value& value) {
    ImGui::TextUnformatted(brief(value).c_str());
    if (value.grid()) {
        const Grid& g = **value.grid();
        if (!g.width || !g.height) return;
        // Limit the draw calls as well as the on-screen size.
        Grid small;
        small.width = std::min(96, g.width);
        small.height = std::min(96, g.height);
        small.values = g.values;
        for (int y = 0; y < small.height; ++y)
            for (int x = 0; x < small.width; ++x)
                small.cells.push_back(
                    g.cells[(size_t)y * g.height / small.height * g.width + (size_t)x * g.width / small.width]);
        float scale = 120 * ui_scale() / std::max(g.width, g.height);
        ImVec2 size(g.width * scale, g.height * scale);
        draw_grid(small, ImGui::GetCursorScreenPos(), size.x, size.y);
        ImGui::Dummy(size);
    } else if (value.list()) {
        const auto& list = **value.list();
        preview(list.size(), [&](size_t i) { return list[i].number() ? *list[i].number() : NAN; });
    } else if (value.thing()) {
        SCM parts = scm_call_1(scheme_procedure("glider-buffer-parts"), to_scheme(value));
        if (scm_is_false(parts)) return;
        SCM channels = scm_c_vector_ref(parts, 1);
        if (!scm_c_vector_length(channels)) return;
        SCM samples = scm_c_vector_ref(channels, 0);
        if (!scm_is_true(scm_f32vector_p(samples))) return;
        scm_t_array_handle handle;
        size_t n;
        ssize_t stride;
        const float* p = scm_f32vector_elements(samples, &handle, &n, &stride);
        preview(n, [&](size_t i) { return p[(ssize_t)i * stride]; });
        scm_array_handle_release(&handle);
    }
}

void explain_source(Box& box, const Port& port) {
    std::string label = output_path(box, port.key);
    ImGui::TextUnformatted(label.c_str());
    if (port.type == Type::Signal) {
        if (box.unit) scope(box.sound_port(true, port.key));
        return;
    }
    auto out = box.last_out.find(port.key);
    if (out == box.last_out.end()) {
        ImGui::TextDisabled("Nothing sent yet");
        return;
    }
    show_value(out->second);
    if (ImGui::GetIO().KeyCtrl && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) inspect(label, out->second);
    auto it = box.traces.find(port.key);
    if (it == box.traces.end() || it->second.recent.empty()) return;
    const auto& trace = it->second;
    const auto& latest = trace.recent.back();
    ImGui::TextDisabled("%.5f s   wave %llu", latest.time, latest.wave);
    float numbers[64];
    int n = 0;
    for (const auto& item : trace.recent)
        if (item.number && std::isfinite(float(*item.number))) numbers[n++] = float(*item.number);
    if (latest.number) plot(numbers, n);
    if (latest.event) {
        ImGui::TextDisabled("Recent events");
        int shown = 0;
        for (auto i = trace.recent.rbegin(); i != trace.recent.rend() && shown < 4; ++i) {
            if (!i->event) continue;
            if (i->number)
                ImGui::Text("%.5f s    %g", i->time, *i->number);
            else
                ImGui::Text("%.5f s", i->time);
            ++shown;
        }
    }
    if (!trace.inputs.empty()) {
        ImGui::TextDisabled("Inputs received for this output");
        for (const auto& p : box.inputs) {
            auto origin = trace.inputs.find(p.key);
            if (origin != trace.inputs.end()) ImGui::Text("%s from %s", p.name.c_str(), origin->second.c_str());
        }
    }
    ImGui::TextDisabled(SHORTCUT_KEY "+click to inspect a copy");
}
} // namespace

void show_wire_info(const Group& group, const Wire& wire) {
    auto sources = wire_sources(group, wire);
    ImGui::BeginTooltip();
    ImGui::PushTextWrapPos(320 * ui_scale());
    const auto* target = group.find(wire.to_box);
    if (target)
        for (auto& p : target->inputs)
            if (p.key == wire.to_key) ImGui::TextDisabled("To %s.%s", target->name.c_str(), p.name.c_str());
    if (sources.empty()) ImGui::TextDisabled("No source connected");
    for (auto src : sources) {
        ImGui::Separator();
        explain_source(*src.box, *src.port);
    }
    ImGui::PopTextWrapPos();
    ImGui::EndTooltip();
}
