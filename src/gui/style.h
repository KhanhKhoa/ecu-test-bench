#pragma once
// Look of the application: colors, fonts, icons and the few widgets all pages share.
#include "imgui.h"
#include <string>

// Segoe Fluent Icons (Windows 11) and Segoe MDL2 Assets (Windows 10) use the same code points.
#define ICON_SETUP "\uE713"
#define ICON_TRACE "\uE9D9"
#define ICON_SEND "\uE724"
#define ICON_DIAG "\uE95E"
#define ICON_FLASH "\uE896"
#define ICON_CODE "\uE943"
#define ICON_NET "\uE968"
#define ICON_PLAY "\uE768"
#define ICON_STOP "\uE71A"
#define ICON_PAUSE "\uE769"
#define ICON_FOLDER "\uE8B7"
#define ICON_SAVE "\uE74E"
#define ICON_ADD "\uE710"
#define ICON_CLOSE "\uE711"
#define ICON_DELETE "\uE74D"
#define ICON_REFRESH "\uE72C"
#define ICON_EDIT "\uE70F"
#define ICON_OK "\uE73E"
#define ICON_ERROR "\uE783"
#define ICON_LIGHT "\uE706"
#define ICON_DARK "\uE708"
#define ICON_MORE "\uE712"
#define ICON_COPY "\uE8C8"
#define ICON_CHECK "\uE9D5"
#define ICON_DOWN "\uE70D"

namespace ui {
inline float scale = 1;  // display scaling
inline bool light = false;
inline ImVec4 text, dim, accent, green, red, amber, side, card, border, hover;
inline ImFont *bold = nullptr, *mono = nullptr;

inline ImVec4 rgb(unsigned c, float a = 1) { return ImVec4((c >> 16 & 255) / 255.f, (c >> 8 & 255) / 255.f, (c & 255) / 255.f, a); }
inline ImVec4 fade(ImVec4 c, float a) { c.w = a; return c; }

inline void theme(bool l) {
    light = l;
    ImVec4 bg = rgb(l ? 0xFAFAFB : 0x17191D), frame = rgb(l ? 0xFFFFFF : 0x22252B), popup = rgb(l ? 0xFFFFFF : 0x22252B);
    text = rgb(l ? 0x1F2328 : 0xE4E6EA);
    dim = rgb(l ? 0x656D76 : 0x8D949E);
    accent = rgb(l ? 0x2563EB : 0x3F7DF0);
    green = rgb(l ? 0x1A7F45 : 0x4FC67F);
    red = rgb(l ? 0xCF2F2A : 0xF0716A);
    amber = rgb(l ? 0x9A6200 : 0xE5AE4D);
    side = rgb(l ? 0xF1F2F4 : 0x111316);
    card = rgb(l ? 0xFFFFFF : 0x1C1F24);
    border = rgb(l ? 0xD3D7DC : 0x363B45);
    hover = rgb(l ? 0xE7E9EC : 0x2B2F37);
    l ? ImGui::StyleColorsLight() : ImGui::StyleColorsDark();
    auto& c = ImGui::GetStyle().Colors;
    c[ImGuiCol_Text] = text;
    c[ImGuiCol_TextDisabled] = dim;
    c[ImGuiCol_WindowBg] = bg;
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_PopupBg] = popup;
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = c[ImGuiCol_TableBorderLight] = c[ImGuiCol_TableBorderStrong] = border;
    c[ImGuiCol_FrameBg] = c[ImGuiCol_Button] = frame;
    c[ImGuiCol_FrameBgHovered] = c[ImGuiCol_FrameBgActive] = c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = hover;
    c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = border;
    c[ImGuiCol_Header] = c[ImGuiCol_TextSelectedBg] = fade(accent, 0.25f);
    c[ImGuiCol_CheckMark] = c[ImGuiCol_PlotHistogram] = c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = c[ImGuiCol_NavCursor] = accent;
    c[ImGuiCol_InputTextCursor] = text;
    c[ImGuiCol_TableHeaderBg] = c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_TableRowBgAlt] = l ? ImVec4(0, 0, 0, 0.025f) : ImVec4(1, 1, 1, 0.02f);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = border;
    c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = dim;
}

inline void init(const std::string& fontDir, float s, bool (*exists)(const std::string&)) {
    scale = s;
    auto& io = ImGui::GetIO();
    static const ImWchar priv[] = {0xE000, 0xF8FF, 0};
    std::string icons;
    for (const char* n : {"SegoeIcons.ttf", "segmdl2.ttf"}) if (icons.empty() && exists(fontDir + n)) icons = fontDir + n;
    auto load = [&](const char* file, float size) -> ImFont* {
        if (!exists(fontDir + file)) return nullptr;
        ImFontConfig c;
        c.GlyphExcludeRanges = priv;  // the icon font owns this range
        ImFont* f = io.Fonts->AddFontFromFileTTF((fontDir + file).c_str(), size, &c);
        if (f && !icons.empty()) {
            ImFontConfig m;
            m.MergeMode = true;
            m.GlyphOffset = ImVec2(0, size * 0.19f);
            io.Fonts->AddFontFromFileTTF(icons.c_str(), size * 0.94f, &m);
        }
        return f;
    };
    auto loadMono = [&]() -> ImFont* {  // sits lower in the line, so that it is centered in input fields like the other font
        if (!exists(fontDir + "consola.ttf")) return nullptr;
        ImFontConfig c;
        c.GlyphOffset = ImVec2(0, 1);
        return io.Fonts->AddFontFromFileTTF((fontDir + "consola.ttf").c_str(), 16, &c);
    };
    ImFont* base = load("segoeui.ttf", 17);
    if (!base) base = io.Fonts->AddFontDefault();
    bold = load("seguisb.ttf", 17);
    if (!bold) bold = base;
    mono = loadMono();
    if (!mono) mono = base;
    auto& st = ImGui::GetStyle();
    st.WindowRounding = st.WindowBorderSize = 0;
    st.ChildRounding = st.PopupRounding = 8;
    st.FrameRounding = st.GrabRounding = 5;
    st.FrameBorderSize = st.ChildBorderSize = st.PopupBorderSize = 1;
    st.FramePadding = ImVec2(10, 5);
    st.ItemSpacing = ImVec2(8, 8);
    st.CellPadding = ImVec2(8, 4);
    st.WindowPadding = ImVec2(12, 10);
    st.ScrollbarSize = 11;
    st.ScaleAllSizes(s);
    st.FontScaleDpi = s;
}

inline void dimText(const std::string& s) { ImGui::TextColored(dim, "%s", s.c_str()); }
inline void wrapped(const ImVec4& c, const std::string& s) {
    ImGui::PushStyleColor(ImGuiCol_Text, c);
    ImGui::TextWrapped("%s", s.c_str());
    ImGui::PopStyleColor();
}
inline void tip(const std::string& s) { if (!s.empty() && ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", s.c_str()); }

// Shortens text that is wider than w. Paths lose their beginning, because the end tells them apart.
inline std::string fit(const std::string& s, float w, bool path = false) {
    if (ImGui::CalcTextSize(s.c_str()).x <= w) return s;
    auto inside = [](char c) { return ((unsigned char)c & 0xC0) == 0x80; };  // UTF-8 continuation
    std::string t = s;
    while (!t.empty() && ImGui::CalcTextSize((t + "...").c_str()).x > w) {
        if (path) do t.erase(0, 1); while (!t.empty() && inside(t[0]));
        else { while (inside(t.back())) t.pop_back(); t.pop_back(); }
    }
    return path ? "..." + t : t + "...";
}
inline std::string count(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }

inline bool check(const char* label, bool* v) {
    float h = ImGui::GetFrameHeight(), b = 18 * scale, gap = 7 * scale;
    float tw = ImGui::CalcTextSize(label, nullptr, true).x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool r = ImGui::InvisibleButton(label, ImVec2(b + (tw > 0 ? gap + tw : 0), h), ImGuiButtonFlags_EnableNav);
    if (r) *v = !*v;
    auto* d = ImGui::GetWindowDrawList();
    ImVec2 q(p.x, p.y + (h - b) / 2), e(q.x + b, q.y + b);
    if (*v) {
        d->AddRectFilled(q, e, ImGui::GetColorU32(accent), 4 * scale);
        ImVec2 k[] = {{q.x + b * 0.24f, q.y + b * 0.52f}, {q.x + b * 0.43f, q.y + b * 0.70f}, {q.x + b * 0.77f, q.y + b * 0.32f}};
        d->AddPolyline(k, 3, ImGui::GetColorU32(rgb(0xFFFFFF)), 0, 2 * scale);
    } else {
        d->AddRectFilled(q, e, ImGui::GetColorU32(ImGui::IsItemHovered() ? ImGuiCol_FrameBgHovered : ImGuiCol_FrameBg), 4 * scale);
        d->AddRect(q, e, ImGui::GetColorU32(dim), 4 * scale);
    }
    if (tw > 0) {
        std::string t(label);
        t = t.substr(0, t.find("##"));
        d->AddText(ImVec2(e.x + gap, p.y + (h - ImGui::GetFontSize()) / 2), ImGui::GetColorU32(ImGuiCol_Text), t.c_str());
    }
    return r;
}

inline bool filled(const char* label, const ImVec4& c, float w) {
    ImGui::PushStyleColor(ImGuiCol_Button, c);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, fade(c, 0.85f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, fade(c, 0.7f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, rgb(0xFFFFFF));
    bool r = ImGui::Button(label, ImVec2(w * scale, 0));
    ImGui::PopStyleColor(5);
    return r;
}
// The one main action of a page.
inline bool primary(const char* label, float w = 0) { return filled(label, accent, w); }
inline bool danger(const char* label, float w = 0) { return filled(label, rgb(light ? 0xCF2F2A : 0xB63E38), w); }
// Small secondary action: icon only, explained by its tooltip.
inline bool icon(const char* ic, const char* tooltip) {
    ImGui::PushID(tooltip);
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, dim);
    float h = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));
    bool r = ImGui::Button(ic, ImVec2(h, h));
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);
    ImGui::PopID();
    tip(tooltip);
    return r;
}
// Mutually exclusive choice.
inline bool segmented(const char* id, std::initializer_list<const char*> names, int& v) {
    ImGui::PushID(id);
    int i = 0, old = v;
    for (auto* n : names) {
        if (i) ImGui::SameLine(0, 2 * scale);
        bool on = v == i;
        ImGui::PushStyleColor(ImGuiCol_Button, on ? fade(accent, 0.18f) : ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_Border, on ? accent : border);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? text : dim);
        if (ImGui::Button(n)) old = i;
        ImGui::PopStyleColor(3);
        i++;
    }
    ImGui::PopID();
    bool ch = old != v;
    v = old;
    return ch;
}
// Combo box with a light arrow instead of the filled triangle.
inline bool beginCombo(const char* id, const char* preview) {
    bool r = ImGui::BeginCombo(id, preview, ImGuiComboFlags_NoArrowButton);
    if (!r) {  // while it is open, the current window is the list
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        float s = ImGui::GetFontSize() * 0.62f;
        ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), s, ImVec2(b.x - s - 9 * scale, (a.y + b.y - s) / 2 + scale), ImGui::GetColorU32(dim), ICON_DOWN);
    }
    return r;
}
inline void beginCard(const char* title) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, card);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * scale, 12 * scale));
    ImGui::BeginChild(title, ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_NavFlattened);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::AlignTextToFramePadding();
    ImGui::PushFont(bold, 0);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
}
inline void endCard() { ImGui::EndChild(); ImGui::Dummy(ImVec2(0, 2 * scale)); }
// Form label; the next item starts in a fixed column. x > 0: second column on the same line.
inline void label(const char* t, float x = 0, float w = 150) {
    float p = ImGui::GetStyle().WindowPadding.x + 4 * scale;
    if (x > 0) ImGui::SameLine(p + x * scale);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(dim, "%s", t);
    ImGui::SameLine(p + (x + w) * scale);
}
// Moves the cursor so that an item of width w ends at the right edge.
inline void right(float w) {
    ImGui::SameLine();
    float free = ImGui::GetContentRegionAvail().x - w;
    if (free > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + free);
}
inline float buttonW(const char* t) { return ImGui::CalcTextSize(t, nullptr, true).x + 2 * ImGui::GetStyle().FramePadding.x; }
// Text in the middle of an empty page, optionally with the action that fills it.
inline bool empty(const char* title, const char* hint, const char* button = nullptr) {
    auto a = ImGui::GetContentRegionAvail();
    float x0 = ImGui::GetCursorPosX();
    auto mid = [&](float w) { ImGui::SetCursorPosX(x0 + (a.x > w ? (a.x - w) / 2 : 0)); };
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + a.y * 0.3f);
    ImGui::PushFont(bold, 0);
    mid(ImGui::CalcTextSize(title).x);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    mid(ImGui::CalcTextSize(hint).x);
    ImGui::TextColored(dim, "%s", hint);
    if (!button) return false;
    ImGui::Dummy(ImVec2(0, 4 * scale));
    mid(buttonW(button));
    return primary(button);
}
// Same shape as the small sizes of app.ico.
inline void logo(float size) {
    float s = size * scale;
    ImVec2 p = ImGui::GetCursorScreenPos();
    auto at = [&](float x, float y) { return ImVec2(p.x + s * x, p.y + s * y); };
    auto* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, at(1, 1), ImGui::GetColorU32(rgb(0x2F6BEA)), s * 0.22f);
    float w = s * 0.146f;
    d->AddLine(at(0.32f, 0.19f), at(0.32f, 0.81f), IM_COL32_WHITE, w);
    d->AddLine(at(0.32f, 0.57f), at(0.71f, 0.19f), IM_COL32_WHITE, w);
    d->AddLine(at(0.46f, 0.43f), at(0.72f, 0.81f), IM_COL32_WHITE, w);
    ImGui::Dummy(ImVec2(s, s));
}
inline bool navItem(const char* ic, const char* name, bool sel, bool busy) {
    ImVec2 p = ImGui::GetCursorScreenPos(), sz(ImGui::GetContentRegionAvail().x, 34 * scale);
    bool r = ImGui::InvisibleButton(name, sz, ImGuiButtonFlags_EnableNav);
    auto* d = ImGui::GetWindowDrawList();
    bool hot = ImGui::IsItemHovered();
    if (sel || hot) d->AddRectFilled(p, ImVec2(p.x + sz.x, p.y + sz.y), ImGui::GetColorU32(sel ? fade(accent, 0.16f) : hover), 6 * scale);
    float y = p.y + (sz.y - ImGui::GetFontSize()) / 2;
    d->AddText(ImVec2(p.x + 11 * scale, y), ImGui::GetColorU32(sel ? accent : dim), ic);
    d->AddText(ImVec2(p.x + 40 * scale, y), ImGui::GetColorU32(sel ? text : hot ? text : dim), name);
    if (busy) d->AddCircleFilled(ImVec2(p.x + sz.x - 14 * scale, p.y + sz.y / 2), 4 * scale, ImGui::GetColorU32(green));
    return r;
}
}  // namespace ui
