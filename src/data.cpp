// Sequences on ordinary wires. Only the drawn curve is part of the document.
#include "data.hpp"
#include "theme.hpp"
#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <iomanip>
#include <sstream>

namespace {

struct History : Box {
    std::deque<double> samples;
    History() {
        about = "Collects recent numbers in order. Connect the list to a plot.";
        add_input("sample", Type::Number, "append a number");
        add_input("clear", Type::Bang, "forget all samples before taking the next one");
        add_output("values", Type::List, "oldest first", Flow::Value);
        add_setting("length", 128., "how many values to keep, from 1 to 16384");
        tucked = {"length"};
    }
    void process(Context& ctx) override {
        if (arrived.count(1)) samples.clear();
        if (arrived.count(0) && input(0)->number() && std::isfinite(*input(0)->number()))
            samples.push_back(*input(0)->number());
        wake(ctx);
    }
    void wake(Context& ctx) override {
        size_t count = (size_t)std::clamp(num("length"), 1., 16384.);
        while (samples.size() > count)
            samples.pop_front();
        ctx.emit(0, ListPtr(std::make_shared<List>(samples.begin(), samples.end())));
    }
    bool draw_face(float) override {
        ImGui::Text("%zu sample%s", samples.size(), samples.size() == 1 ? "" : "s");
        ImGui::SameLine();
        if (ImGui::SmallButton("clear")) {
            samples.clear();
            fire = true;
        }
        return false;
    }
};

struct Graph : Box {
    std::vector<double> values;
    double low = -1, high = 1;
    int previous = -1;
    Graph() {
        add_setting("width", 270., "plot width");
        add_setting("height", 120., "plot height");
        resizable = true;
    }
    virtual bool editable() const { return false; }
    bool draw_face(float zoom) override {
        float w = std::clamp(num("width"), min_box_width, max_box_width) * zoom;
        float h = (num("height") > 0 ? std::clamp(num("height"), min_box_height, max_box_height) : 120.) * zoom;
        h = std::max(12.f * zoom, h - ImGui::GetTextLineHeightWithSpacing());
        ImVec2 a = ImGui::GetCursorScreenPos();
        if (editable())
            ImGui::InvisibleButton("##curve", {w, h});
        else
            ImGui::Dummy({w, h});
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRect(a, {a.x + w, a.y + h}, theme().line);
        if (values.empty()) {
            ImGui::TextDisabled("Waiting for a list of numbers");
            return false;
        }
        int last = (int)values.size() - 1;
        ImVec2 mouse = ImGui::GetMousePos();
        int index = (int)std::round(std::clamp((mouse.x - a.x) / w, 0.f, 1.f) * last);
        bool changed = false;
        if (editable() && ImGui::IsItemActive()) {
            double v = 1 - 2 * std::clamp((mouse.y - a.y) / h, 0.f, 1.f);
            // Fill in all the samples skipped between mouse events.
            if (previous >= 0 && previous != index) {
                double start = values[previous];
                int step = previous < index ? 1 : -1;
                for (int i = previous + step; i != index; i += step)
                    values[i] = start + (v - start) * (i - previous) / (index - previous);
            }
            values[index] = v;
            previous = index;
            changed = true;
        } else
            previous = -1;
        auto y = [&](double v) {
            return a.y + h * (low == high ? 0.5f : float(((long double)high - v) / ((long double)high - low)));
        };
        if (low <= 0 && high >= 0) draw->AddLine({a.x, y(0)}, {a.x + w, y(0)}, theme().line);
        // For dense plots draw both extremes of each column so spikes survive.
        int columns = std::min(last + 1, std::max(2, int(w)));
        ImVec2 before{};
        for (int i = 0; i < columns; ++i) {
            auto begin = values.begin() + i * values.size() / columns;
            auto end = values.begin() + (i + 1) * values.size() / columns;
            auto range = std::minmax_element(begin, end);
            float x = a.x + (columns == 1 ? w / 2 : w * i / (columns - 1));
            if (i) draw->AddLine(before, {x, y(*begin)}, theme().ink, 1.5f);
            if (*range.first != *range.second)
                draw->AddLine({x, y(*range.first)}, {x, y(*range.second)}, theme().ink);
            before = {x, y(*(end - 1))};
            if (columns < 24) draw->AddCircleFilled(before, 2 * zoom, theme().ink);
        }
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
            ImGui::Text("[%d]  %.6g", index, values[index]);
        else
            ImGui::Text("%zu   %.4g .. %.4g", values.size(), low, high);
        return changed;
    }
};

struct Plot : Graph {
    Plot() {
        about = "Plots a list of numbers. Hover for the index and value.";
        add_input("values", Type::List, "a sequence of finite numbers");
    }
    void process(Context&) override {
        values.clear();
        if (!input(0)->list()) return;
        for (const Value& v : **input(0)->list()) {
            if (!v.number() || !std::isfinite(*v.number())) {
                values.clear();
                return;
            }
            values.push_back(*v.number());
        }
        if (values.empty()) return;
        auto range = std::minmax_element(values.begin(), values.end());
        low = *range.first;
        high = *range.second;
    }
};

struct Curve : Graph {
    std::string encoded;
    Curve() {
        about = "Draw a curve from -1 to 1. Its points are saved with the document.";
        add_setting("points", "", "space-separated values, up to 4096 points");
        add_input("send", Type::Bang, "send the curve again");
        add_output("values", Type::List, "samples from left to right", Flow::Value);
        tucked = {"points"};
        values.assign(64, 0);
        fire = true;
    }
    bool editable() const override { return true; }
    void restored() override {
        encoded = str("points");
        std::istringstream in(encoded);
        values.clear();
        double v;
        while (values.size() < 4096 && in >> v && std::isfinite(v))
            values.push_back(std::clamp(v, -1., 1.));
        if (values.empty()) values.assign(64, 0);
        previous = -1;
    }
    void wake(Context& ctx) override {
        if (encoded != str("points")) restored();
        ctx.emit(0, ListPtr(std::make_shared<List>(values.begin(), values.end())));
    }
    void process(Context& ctx) override { wake(ctx); }
    bool draw_face(float zoom) override {
        if (!Graph::draw_face(zoom)) return false;
        std::ostringstream out;
        out << std::setprecision(17);
        for (double v : values)
            out << v << ' ';
        encoded = out.str();
        *setting("points") = encoded;
        return true;
    }
};

template <class T> std::unique_ptr<Box> create() { return std::make_unique<T>(); }
} // namespace

const std::vector<BoxKind>& data_boxes() {
    static const std::vector<BoxKind> kinds = {
        {"history", create<History>, "data"}, {"plot", create<Plot>, "data"}, {"curve", create<Curve>, "data"}};
    return kinds;
}
