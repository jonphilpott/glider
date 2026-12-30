#include "theme.hpp"

#include <algorithm>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <initializer_list>

#include "imgui_internal.h"  // for ImFontLoader

namespace {

// The same values as the :root block in BuddhaBox's style.css.
const Theme light = {IM_COL32(255, 255, 255, 255), IM_COL32(17, 17, 17, 255),    IM_COL32(85, 85, 85, 255),
                     IM_COL32(154, 154, 154, 255), IM_COL32(226, 226, 226, 255), IM_COL32(247, 247, 245, 255)};
// Inverted: each value is roughly 255 minus the light one.
const Theme dark = {IM_COL32(0, 0, 0, 255),       IM_COL32(238, 238, 238, 255), IM_COL32(170, 170, 170, 255),
                    IM_COL32(112, 112, 112, 255), IM_COL32(45, 45, 45, 255),    IM_COL32(20, 20, 22, 255)};

bool dark_now = false;
float scale_now = 1;

}  // namespace

const Theme& theme() { return dark_now ? dark : light; }
bool is_dark() { return dark_now; }

const Paper papers[5] = {
    {"white", light.paper, dark.paper},
    {"yellow", IM_COL32(255, 244, 170, 255), IM_COL32(62, 54, 8, 255)},
    {"green", IM_COL32(214, 242, 190, 255), IM_COL32(22, 52, 20, 255)},
    {"pink", IM_COL32(255, 214, 226, 255), IM_COL32(68, 24, 42, 255)},
    {"blue", IM_COL32(206, 232, 252, 255), IM_COL32(16, 42, 66, 255)},
};
ImU32 paper_colour(const char* name) {
    for (const Paper& p : papers)
        if (std::strcmp(p.name, name) == 0) return dark_now ? p.dark : p.light;
    return theme().paper;
}
float ui_scale() { return scale_now; }
void set_ui_scale(float scale) {
    scale_now = std::clamp(scale, 0.5f, 4.0f);
    set_dark(dark_now);  // rebuild the style at the new size
}

Fonts& fonts() {
    static Fonts f;
    return f;
}

void set_dark(bool on) {
    dark_now = on;
    const Theme& t = theme();
    auto v = [](ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); };

    ImGuiStyle& s = ImGui::GetStyle();
    s = ImGuiStyle();         // start afresh, as ScaleAllSizes multiplies what is there
    s.ScaleAllSizes(scale_now);
    s.FontSizeBase = 14 * scale_now;
    // ImGui puts the old size back at the end of the frame, so say that it's to stay.
    s._NextFrameFontSizeBase = s.FontSizeBase;
    s.FrameRounding = 0;
    s.PopupRounding = 0;
    s.TabRounding = 0;
    s.WindowBorderSize = 0;
    s.PopupBorderSize = 1;
    s.CircleTessellationMaxError = 0.05f;  // smoother small circles and pill ends

    ImVec4* c = s.Colors;
    const ImVec4 none(0, 0, 0, 0);
    c[ImGuiCol_Text] = v(t.ink);
    c[ImGuiCol_TextDisabled] = v(t.ink3);
    c[ImGuiCol_WindowBg] = c[ImGuiCol_PopupBg] = c[ImGuiCol_MenuBarBg] = v(t.paper);
    c[ImGuiCol_ChildBg] = none;
    c[ImGuiCol_Border] = v(t.ink);
    // Inputs have no box, only the line that underline() draws.
    c[ImGuiCol_FrameBg] = none;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = v(t.wash);
    c[ImGuiCol_Button] = none;
    c[ImGuiCol_ButtonHovered] = v(t.wash);
    c[ImGuiCol_ButtonActive] = v(t.line);
    c[ImGuiCol_Header] = c[ImGuiCol_HeaderHovered] = c[ImGuiCol_HeaderActive] = v(t.line);
    c[ImGuiCol_CheckMark] = v(t.ink);
    c[ImGuiCol_CheckboxSelectedBg] = none;
    c[ImGuiCol_InputTextCursor] = v(t.ink);
    // See-through, because we draw the letters of Scheme underneath it (see syntax.cpp).
    c[ImGuiCol_TextSelectedBg] = v(t.ink);
    c[ImGuiCol_TextSelectedBg].w = 0.18f;
    c[ImGuiCol_Separator] = v(t.line);
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = v(t.paper);
    c[ImGuiCol_TabHovered] = v(t.line);
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = v(t.wash);
    c[ImGuiCol_TabSelectedOverline] = c[ImGuiCol_TabDimmedSelectedOverline] = v(t.ink);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = v(t.paper);
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.5f, 0.5f, 0.5f, 0.35f);
    c[ImGuiCol_NavCursor] = v(t.ink3);
    c[ImGuiCol_ScrollbarBg] = none;
    c[ImGuiCol_ScrollbarGrab] = c[ImGuiCol_ResizeGrip] = v(t.line);
    c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ResizeGripHovered] = v(t.ink3);
    c[ImGuiCol_ScrollbarGrabActive] = c[ImGuiCol_ResizeGripActive] = v(t.ink);
}

// MIXING FONTS IN ONE LINE. When ImGui is asked for a font at size 14, that's the height of a
// whole line, including whatever room the font's designer left above and below the letters.
// Noto Sans leaves plenty and P052 hardly any, so at "the same size" P052's letters are a
// fifth taller. They stand higher too, as its baseline (the line that letters sit on) is in a
// different place. Two corrections put that right:
//   1. Shrink the letters, until a small x is as tall in both. That's `italic_scale`.
//   2. Use the baseline of Noto Sans. ImGui works that out for each size as it's needed, and
//      rounds it to a whole pixel. So we step in there, and do the same sum with Noto Sans's
//      numbers. Moving the letters by a fraction instead would be a pixel out at some sizes.
// Where to find a font: a file, which face inside it (a .ttc file holds several), and how
// much to shrink or stretch its letters so that a small x is as tall as the sans one.
// A scale of 0 means "leave it as it comes, baseline and all".
struct FontFile {
    const char* path;
    int face = 0;
    float scale = 0;
};

#ifdef __APPLE__
// Fonts that come with macOS, so there's nothing to install. The scales are x-height over
// line height, sans divided by the font's own. For Arial that's 0.4642.
static const float sans_ascent = 0.8103f;  // from the top to the baseline, as part of the size
#define MAC "/System/Library/Fonts/"
static const FontFile sans_files[] = {{MAC "Supplemental/Arial.ttf"}};
static const FontFile bold_files[] = {{MAC "Supplemental/Arial Bold.ttf"}};
static const FontFile serif_files[] = {{MAC "Palatino.ttc"}};
static const FontFile heading_italic_files[] = {{MAC "Palatino.ttc", 1, 1.0715f}};  // 0.4642 / 0.4332
static const FontFile italic_files[] = {{MAC "Palatino.ttc", 1, 1.0715f}};
static const FontFile mono_files[] = {{MAC "Menlo.ttc", 0, 0.988f}};                // 0.4642 / 0.4698
static const FontFile mono_bold_files[] = {{MAC "Menlo.ttc", 1, 0.988f}};
#undef MAC
#else
// Ubuntu/Debian paths.
static const float sans_ascent = 0.7849f;
#define NOTO "/usr/share/fonts/truetype/noto/"
#define DEJAVU "/usr/share/fonts/truetype/dejavu/"
#define URW "/usr/share/fonts/opentype/urw-base35/"  // P052 is a free version of Palatino
static const FontFile sans_files[] = {{NOTO "NotoSans-Regular.ttf"}, {DEJAVU "DejaVuSans.ttf"}};
static const FontFile bold_files[] = {{NOTO "NotoSans-Bold.ttf"}, {DEJAVU "DejaVuSans-Bold.ttf"}};
static const FontFile serif_files[] = {{URW "P052-Roman.otf"}, {DEJAVU "DejaVuSerif.ttf"}};
static const FontFile heading_italic_files[] = {{URW "P052-Italic.otf"}, {NOTO "NotoSerif-Italic.ttf"}};
static const FontFile italic_files[] = {{URW "P052-Italic.otf", 0, 0.836f},  // 0.3935 / 0.4710
                                        {NOTO "NotoSerif-Italic.ttf"}};     // already matches Noto Sans
static const FontFile mono_files[] = {{NOTO "NotoSansMono-Regular.ttf"}, {DEJAVU "DejaVuSansMono.ttf"}};
static const FontFile mono_bold_files[] = {{NOTO "NotoSansMono-Bold.ttf"}, {DEJAVU "DejaVuSansMono-Bold.ttf"}};
#undef NOTO
#undef DEJAVU
#undef URW
#endif

// MIXING FONTS IN ONE LINE. When ImGui is asked for a font at size 14, that's the height of a
// whole line, including whatever room the font's designer left above and below the letters.
// Some fonts leave plenty and others hardly any, so at "the same size" one's letters can be a
// fifth taller than another's. They stand at different heights too, as the baseline (the line
// that letters sit on) is in a different place. Two corrections put that right:
//   1. Shrink or stretch the letters, until a small x is as tall in both. That's `scale`.
//   2. Use the baseline of the sans font. ImGui works that out for each size as it's needed,
//      and rounds it to a whole pixel. So we step in there, and do the same sum with the sans
//      font's numbers. Moving the letters by a fraction instead would be a pixel out at some sizes.
static bool baseline_of_sans(ImFontAtlas* atlas, ImFontConfig* source, ImFontBaked* baked, void* data) {
    // "Baked" is ImGui's word for a font made ready at one particular size.
    if (!ImFontAtlasGetFontLoaderForStbTruetype()->FontBakedInit(atlas, source, baked, data)) return false;
    baked->Ascent = std::ceil(sans_ascent * baked->Size);                 // from the top to the baseline
    baked->Descent = std::floor((sans_ascent - 1) * baked->Size);         // and on to the bottom
    return true;
}

// Take the first file that exists from the list.
template <size_t N>
static ImFont* first(const FontFile (&files)[N]) {
    ImGuiIO& io = ImGui::GetIO();
    for (const FontFile& f : files) {
        if (!std::filesystem::exists(f.path)) continue;
        ImFontConfig config;
        config.FontNo = f.face;
        if (f.scale) {
            // ImGui keeps a pointer to the loader, so it has to outlive this function: "static".
            static ImFontLoader loader = *ImFontAtlasGetFontLoaderForStbTruetype();
            loader.FontBakedInit = baseline_of_sans;
            config.FontLoader = &loader;
            config.ExtraSizeScale = f.scale;
        }
        return io.Fonts->AddFontFromFileTTF(f.path, 0, &config);
    }
    return nullptr;
}

void load_fonts() {
    Fonts& f = fonts();
    // The first font added becomes the default, so sans goes first.
    f.sans = first(sans_files);
    f.bold = first(bold_files);
    f.serif = first(serif_files);
    f.heading_italic = first(heading_italic_files);
    f.italic = first(italic_files);
    f.mono = first(mono_files);
    f.mono_bold = first(mono_bold_files);
}

void underline(float width) {
    ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    bool active = ImGui::IsItemActive() || ImGui::IsItemHovered();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(min.x, max.y), ImVec2(min.x + width, max.y),
                                        active ? theme().ink : theme().line);
}

bool pill(const char* label) {
    ImVec2 text = ImGui::CalcTextSize(label);
    ImVec2 size(text.x + text.y * 1.6f, text.y * 1.6f);
    ImVec2 at = ImGui::GetCursorScreenPos();
    // InvisibleButton does the clicking; we do all the drawing ourselves.
    bool clicked = ImGui::InvisibleButton(label, size);
    bool over = ImGui::IsItemHovered();
    // Inside BeginDisabled(), ImGui makes the button unclickable; we grey it.
    bool off = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    ImU32 ink = off ? theme().line : theme().ink;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    ImVec2 end(at.x + size.x, at.y + size.y);
    if (over) draw->AddRectFilled(at, end, theme().ink, size.y / 2);
    draw->AddRect(at, end, ink, size.y / 2);
    draw->AddText(ImVec2(at.x + (size.x - text.x) / 2, at.y + (size.y - text.y) / 2),
                  over ? theme().paper : off ? theme().ink3 : ink, label);
    return clicked;
}

void draw_glider(ImDrawList* draw, ImVec2 at, float size, ImU32 colour) {
    static const int cells[5][2] = {{1, 0}, {2, 1}, {0, 2}, {1, 2}, {2, 2}};
    float c = size / 3;
    for (auto& cell : cells) {
        ImVec2 centre(at.x + (cell[0] + 0.5f) * c, at.y + (cell[1] + 0.5f) * c);
        draw->AddCircleFilled(centre, c * 0.42f, colour);
    }
}
