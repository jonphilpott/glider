// drawing.cpp - see drawing.hpp.
#include "drawing.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <filesystem>

#include "box.hpp"
#include "imgui_stdlib.h"
#include "theme.hpp"

// -------------------------------------------------------------- reading ---

static SCM item(SCM vector, int n) { return scm_c_vector_ref(vector, n); }

// An f64vector is a row of doubles in memory, so read it directly, not one at a time
// through Scheme. A drawing can have tens of thousands of shapes.
static std::vector<float> read_numbers(SCM f64vector) {
    const double* from = (const double*)SCM_BYTEVECTOR_CONTENTS(f64vector);
    const size_t count = SCM_BYTEVECTOR_LENGTH(f64vector) / sizeof(double);
    std::vector<float> out(from, from + count);
    scm_remember_upto_here_1(f64vector);  // don't let it be freed before we've finished
    return out;
}

// Dividing by zero in Scheme can give "infinity" or "not a number". Such a shape can't be
// drawn, and could upset ImGui, as could one the size of a planet.
static bool sensible(const std::vector<float>& numbers) {
    return std::all_of(numbers.begin(), numbers.end(), [](float f) { return std::isfinite(f) && std::fabs(f) < 1e7f; });
}

DrawingPtr read_drawing(SCM plain) {
    auto d = std::make_shared<Drawing>();
    d->width = (float)std::clamp(scm_to_double(item(plain, 0)), 0.0, 4000.0);
    d->height = (float)std::clamp(scm_to_double(item(plain, 1)), 0.0, 4000.0);
    d->original = Kept(plain);
    for (SCM l = item(plain, 2); scm_is_pair(l); l = scm_cdr(l)) {
        SCM from = scm_car(l);
        Shape s;
        s.kind = scm_to_int(item(from, 0));
        const std::vector<float> matrix = read_numbers(item(from, 1));
        s.n = read_numbers(item(from, 2));
        if (matrix.size() != 6 || !sensible(matrix) || !sensible(s.n)) continue;
        std::copy(matrix.begin(), matrix.end(), s.matrix);
        s.fill = scm_to_int64(item(from, 3));
        s.stroke = scm_to_int64(item(from, 4));
        s.weight = (float)scm_to_double(item(from, 5));
        if (!std::isfinite(s.weight)) continue;
        if (s.kind == Shape::Text || s.kind == Shape::Cells) s.extra = from_scheme(item(from, 6));
        d->shapes.push_back(std::move(s));
    }
    return d;
}

// ------------------------------------------------------------- painting ---

// 1, 2 and 3 are ink, grey and paper, looked up now so that they follow dark mode.
// Others are 2^32 + 0xRRGGBBAA.
static ImU32 colour(long long c) {
    if (c == 1) return theme().ink;
    if (c == 2) return theme().ink3;
    if (c == 3) return theme().paper;
    return IM_COL32((c >> 24) & 255, (c >> 16) & 255, (c >> 8) & 255, c & 255);
}

namespace {

struct Painter {
    ImDrawList* draw;
    ImVec2 at;
    float zoom;
    const float* m = nullptr;    // the current shape's matrix
    float size = 1;              // how much that and the zoom enlarge things, on average
    std::vector<ImVec2> points;  // the outline being built, in screen pixels

    // Where does this point of the shape go on the screen?
    ImVec2 place(float x, float y) const {
        return ImVec2(at.x + zoom * (m[0] * x + m[2] * y + m[4]), at.y + zoom * (m[1] * x + m[3] * y + m[5]));
    }
    void add(float x, float y) { points.push_back(place(x, y)); }

    // How many straight lines does it take to look like a circle? Few enough to be quick,
    // but enough that they never stray more than a quarter of a pixel from the truth.
    int steps(float radius) const {
        const float r = std::fabs(radius) * size;
        if (r < 1) return 8;
        return std::clamp((int)std::ceil(3.14159265f / std::acos(1 - 0.25f / r)), 8, 720);
    }

    void add_arc(float x, float y, float rx, float ry, float start, float end) {
        const float part = std::min(1.0f, std::fabs(end - start) / 6.2831853f);
        const int count = std::max(2, (int)std::ceil(steps(std::max(std::fabs(rx), std::fabs(ry))) * part));
        for (int i = 0; i <= count; ++i) {
            const float a = start + (end - start) * i / count;
            add(x + rx * std::cos(a), y + ry * std::sin(a));
        }
    }

    // A bezier curve is a blend of its four points, starting out as all of the first
    // and ending up as all of the last.
    void add_curve(const float* p) {
        float length = 0;  // roughly, which tells us how many pieces to cut it into
        for (int i = 0; i < 3; ++i) length += std::hypot(p[2 * i + 2] - p[2 * i], p[2 * i + 3] - p[2 * i + 1]);
        const int count = std::clamp((int)std::sqrt(length * size) * 2, 4, 200);
        for (int i = 1; i <= count; ++i) {
            const float t = (float)i / count, u = 1 - t;
            const float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
            add(a * p[0] + b * p[2] + c * p[4] + d * p[6], a * p[1] + b * p[3] + c * p[5] + d * p[7]);
        }
    }

    void fill_outline(ImU32 ink) {
        if (points.size() < 3) return;
        // ImGui cuts a polygon into triangles, which for a complicated outline takes a time
        // that goes up with the square of the number of points. 1500 is plenty to look at.
        std::vector<ImVec2> fewer;
        const std::vector<ImVec2>* use = &points;
        if (points.size() > 1500) {
            for (size_t i = 0; i < 1500; ++i) fewer.push_back(points[i * points.size() / 1500]);
            use = &fewer;
        }
        std::vector<ImVec2> outline = *use;
        // It also expects to go round clockwise, or the edges come out ragged. The sign of
        // the area says which way round we are (the "shoelace formula").
        float area = 0;
        for (size_t i = 0, j = outline.size() - 1; i < outline.size(); j = i++)
            area += (outline[j].x - outline[0].x) * (outline[i].y - outline[0].y) - (outline[i].x - outline[0].x) * (outline[j].y - outline[0].y);
        if (std::fabs(area) < 0.01f) return;
        if (area < 0) std::reverse(outline.begin(), outline.end());
        draw->AddConcavePolyFilled(outline.data(), (int)outline.size(), ink);
    }

    void stroke_outline(ImU32 ink, float thickness, bool closed) {
        if (points.size() < 2) return;
        // Pixels are drawn around their centres, so half a pixel over makes thin lines crisp.
        for (ImVec2& p : points) p = ImVec2(p.x + 0.5f, p.y + 0.5f);
        if (closed && points.size() > 4000) {
            points.push_back(points[0]);
            closed = false;
        }
        // ImGui can't take more than about 16000 at once, so do a long line in stretches,
        // each beginning where the last one stopped.
        for (size_t from = 0; from + 1 < points.size(); from += 3999) {
            const size_t count = std::min<size_t>(4000, points.size() - from);
            draw->AddPolyline(&points[from], (int)count, ink, thickness, closed ? ImDrawFlags_Closed : 0);
        }
    }

    // ImGui writes text level and upright. So write it at 0, 0, and then move the corners
    // of all the letters to where our matrix says they should be.
    void write(const Shape& s) {
        const std::string* t = s.extra.text();
        if (!t || t->empty()) return;
        const float natural = s.n[2] > 0 ? s.n[2] : ImGui::GetStyle().FontSizeBase;
        // Ask for letters the size they'll end up, so they're sharp, within reason.
        const float pixels = std::clamp(natural * size, 1.0f, 300.0f), shrink = natural / pixels;
        ImFont* font = fonts().sans ? fonts().sans : ImGui::GetFont();
        const char *begin = t->data(), *end = begin + t->size();
        const float shift = s.n[3] > 0 ? s.n[3] * font->CalcTextSizeA(pixels, FLT_MAX, 0, begin, end).x : 0;

        const int first = draw->VtxBuffer.Size;
        const ImVec4 everywhere(-1e6f, -1e6f, 1e6f, 1e6f);  // it's cut to size later
        font->RenderText(draw, pixels, ImVec2(0, 0), colour(s.fill ? s.fill : 1), everywhere, begin, end);
        for (int i = first; i < draw->VtxBuffer.Size; ++i) {
            ImVec2& p = draw->VtxBuffer[i].pos;
            p = place(s.n[0] + (p.x - shift) * shrink, s.n[1] + p.y * shrink);
        }
    }

    void cells(const Shape& s) {
        const GridPtr* g = s.extra.grid();
        if (!g || (*g)->width <= 0 || (*g)->height <= 0) return;
        const Grid& grid = **g;
        if ((size_t)grid.width * grid.height > grid.cells.size()) return;
        const ImU32 ink = colour(s.fill ? s.fill : 1);
        const float w = s.n[2] / grid.width, h = s.n[3] / grid.height;
        for (int y = 0; y < grid.height; ++y)
            for (int x = 0; x < grid.width;) {
                const size_t row = (size_t)y * grid.width;
                const uint8_t shade = grid.shade(row + x);
                if (!shade) {
                    ++x;
                    continue;
                }
                int end = x;  // a run of neighbours as one shape, as in draw_grid
                while (end < grid.width && grid.shade(row + end) == shade) ++end;
                const float left = s.n[0] + x * w, right = s.n[0] + end * w, top = s.n[1] + y * h;
                draw->AddQuadFilled(place(left, top), place(right, top), place(right, top + h), place(left, top + h),
                                    faded(ink, shade));
                x = end;
            }
    }

    void paint(const Shape& s) {
        // 1. Nothing to do if there are too few numbers.
        static const size_t needed[] = {4, 6, 4, 5, 4, 5, 8, 2, 8, 4, 4};
        if (s.kind < 0 || s.kind > Shape::Cells || s.n.size() < needed[s.kind]) return;
        m = s.matrix;
        // The "determinant" says how many times bigger the matrix makes an area. Its square
        // root is how many times bigger it makes a length.
        size = zoom * std::sqrt(std::fabs(m[0] * m[3] - m[1] * m[2]));
        if (!(size > 0) || !std::isfinite(size)) return;  // squashed flat
        const float thickness = std::max(0.5f, s.weight * size);
        const float* n = s.n.data();
        points.clear();

        // 2. Upright rectangles, and grids of them, are best left to ImGui, which keeps
        //    their edges exactly on the pixels.
        const bool upright = m[1] == 0 && m[2] == 0;
        if (s.kind == Shape::Rect && upright) {
            ImVec2 p = place(n[0], n[1]), q = place(n[0] + n[2], n[1] + n[3]);
            if (p.x > q.x) std::swap(p.x, q.x);  // drawn backwards, or flipped over
            if (p.y > q.y) std::swap(p.y, q.y);
            if (s.fill) draw->AddRectFilled(p, q, colour(s.fill));
            if (s.stroke) draw->AddRect(p, q, colour(s.stroke), 0, thickness);
            return;
        }
        if (s.kind == Shape::Text) return write(s);
        if (s.kind == Shape::Cells) return cells(s);
        if (s.kind == Shape::Point) {
            if (s.stroke) draw->AddCircleFilled(place(n[0], n[1]), std::max(0.7f, thickness / 2), colour(s.stroke));
            return;
        }

        // 3. Everything else becomes a list of points...
        bool closed = true;
        const float quarter = 1.5707963f;
        switch (s.kind) {
            case Shape::Line:
                closed = false;
                [[fallthrough]];
            case Shape::Polygon:
                for (size_t i = 0; i + 1 < s.n.size(); i += 2) add(n[i], n[i + 1]);
                break;
            case Shape::Rect:
                add(n[0], n[1]), add(n[0] + n[2], n[1]), add(n[0] + n[2], n[1] + n[3]), add(n[0], n[1] + n[3]);
                break;
            case Shape::RoundedRect: {
                const float x = std::min(n[0], n[0] + n[2]), y = std::min(n[1], n[1] + n[3]);
                const float w = std::fabs(n[2]), h = std::fabs(n[3]);
                const float r = std::clamp(n[4], 0.0f, std::min(w, h) / 2);
                add_arc(x + w - r, y + h - r, r, r, 0, quarter);
                add_arc(x + r, y + h - r, r, r, quarter, 2 * quarter);
                add_arc(x + r, y + r, r, r, 2 * quarter, 3 * quarter);
                add_arc(x + w - r, y + r, r, r, 3 * quarter, 4 * quarter);
                break;
            }
            case Shape::Ellipse:
                add_arc(n[0], n[1], n[2], n[3], 0, 4 * quarter);
                points.pop_back();  // the last is the first again
                break;
            case Shape::Arc:
                closed = false;
                add_arc(n[0], n[1], n[2], n[2], n[3], n[4]);
                break;
            case Shape::Curve:
            case Shape::ClosedCurve:
                closed = s.kind == Shape::ClosedCurve;
                add(n[0], n[1]);
                for (size_t i = 0; i + 7 < s.n.size(); i += 6) add_curve(n + i);
                if (closed) points.pop_back();
                break;
        }
        // 4. ...which is filled in, then outlined.
        if (s.fill) fill_outline(colour(s.fill));
        if (s.stroke) stroke_outline(colour(s.stroke), thickness, closed);
    }
};

}  // namespace

void paint_drawing(const Drawing& drawing, ImVec2 at, float zoom) {
    ImDrawList* draw = ImGui::GetWindowDrawList();
    // One extra pixel, so that an outline drawn right at the edge survives.
    draw->PushClipRect(ImVec2(at.x - 1, at.y - 1),
                       ImVec2(at.x + drawing.width * zoom + 1, at.y + drawing.height * zoom + 1), true);
    Painter painter{draw, at, zoom};
    for (const Shape& s : drawing.shapes) painter.paint(s);
    draw->PopClipRect();
}

// -------------------------------------------------------------- saving ---

std::string save_svg(const Drawing& drawing, const std::string& file) {
    static SCM saver = scheme_procedure("glider-save-svg");
    TimeLimit limit(5000);  // a drawing of 200,000 shapes takes a while to write out
    return from_scheme_text(scm_car(scm_call_2(saver, drawing.original.get(), to_scheme_text(file))));
}

static bool exists(const std::string& file) {
    std::error_code ec;  // asking this way means it can't throw
    return std::filesystem::exists(file, ec);
}

// "view-1" becomes drawings/view-1.svg, or drawings/view-1-2.svg if that's taken, and so on.
static std::string unused_name(const std::string& name) {
    std::string clean;
    for (char c : name) clean += std::isalnum((unsigned char)c) || c == '-' || c == '_' ? c : '-';
    std::string file = "drawings/" + clean + ".svg";
    for (int i = 2; exists(file); ++i) file = "drawings/" + clean + "-" + std::to_string(i) + ".svg";
    return file;
}

void svg_saver(const Drawing& drawing, const std::string& name) {
    // There's only ever one of these on show, so it can remember what's typed itself.
    static std::string suggested_for, file, message;
    static int last_frame = -1;
    const int frame = ImGui::GetFrameCount();
    if (suggested_for != name || last_frame < frame - 1) {  // it has just appeared
        suggested_for = name;
        file = unused_name(name);
        message.clear();
    }
    last_frame = frame;

    ImGui::PushID("svg");
    const float width = 200 * ui_scale();
    ImGui::SetNextItemWidth(width);
    const bool enter = ImGui::InputText("##file", &file, ImGuiInputTextFlags_EnterReturnsTrue);
    underline(width);
    ImGui::SameLine();
    const std::string whole = file.size() > 4 && file.compare(file.size() - 4, 4, ".svg") == 0 ? file : file + ".svg";
    // Say so before writing over something. Enter alone won't do it.
    const bool taken = exists(whole);
    const bool pressed = pill(taken ? "Replace SVG" : "Save SVG");
    if ((pressed || (enter && !taken)) && !file.empty()) {
        std::string error = save_svg(drawing, whole);
        message = error.empty() ? "Saved " + whole : error;
        if (error.empty()) file = unused_name(name);  // ready for the next one
    }
    if (!message.empty()) ImGui::TextDisabled("%s", message.c_str());
    ImGui::PopID();
}
