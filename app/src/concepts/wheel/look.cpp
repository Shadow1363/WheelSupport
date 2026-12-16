// WheelPad app - What the screens share: theme, header, hints, names of the wheel's controls.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "concepts/wheel/look.hpp"

#include "ui/widgets.hpp"
#include "wheelpad/shared.hpp"

#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstring>

namespace hui::concepts::wheel
{

using gfx::Color;
using gfx::Rect;

const ui::Theme &theme()
{
    static const ui::Theme kTheme = []
    {
        ui::Theme t = ui::default_theme();
        for (const ui::Theme &candidate : ui::themes())
        {
            if (std::string_view(candidate.id) == "hazard")
                t = candidate;
        }
        t.id = "wheelpad";
        t.name = "WheelPad";
        t.backdrop.colors[0] = Color::rgb(0x050819);
        t.backdrop.colors[1] = Color::rgb(0x0a1030);
        t.backdrop.colors[2] = Color::rgb(0x2a55ff);
        t.page = Color::rgb(0x070b20);
        t.surface = Color::rgb(0x0f1638);
        t.surface_high = Color::rgb(0x1b2657);
        t.text = Color::rgb(0xf2f5ff);
        t.text_muted = Color::rgb(0x9aa6d8);
        t.primary = Color::rgb(0x2a55ff);
        t.on_primary = Color::rgb(0xffffff);
        t.secondary = Color::rgb(0x0f1638);
        t.on_secondary = Color::rgb(0xf2f5ff);
        t.accent = Color::rgb(0x4c8dff);
        t.outline = Color::rgb(0x2b3772);
        t.focus = Color::rgb(0x7fa6ff);
        t.corner = ui::Corner::round;
        t.radius = 14.0f;
        t.radius_card = 22.0f;
        return t;
    }();
    return kTheme;
}

void begin_frame(app::Frame &frame, const ui::Theme &look)
{
    frame.backdrop = look.backdrop;
    frame.scene.rounded_rect({0, 0, gfx::kVirtualWidth, gfx::kVirtualHeight}, 0,
                             look.page.with_alpha(0.86f));
}

float paragraph(ui::Painter &paint, std::string_view text, float x, float y, float size,
                float width, Color color, float leading)
{
    const ui::FontRef &font = paint.font(ui::FontRole::regular);
    for (const std::string &line : font.font->wrap(text, size, width))
    {
        paint.body(line, x, y, size, color);
        y += size * leading;
    }
    return y;
}

void draw_header(ui::Painter &paint, const char *title, const char *summary,
                 const wheelpad::Link &link, float clock)
{
    const ui::Theme &look = paint.theme();
    const Color ink = paint.page_text();
    const Color quiet = paint.page_text_muted();
    paint.label("WHEELPAD", kMargin, 104.0f, 19.0f, look.accent);
    paint.heading(title, kMargin - 2.0f, 172.0f, 58.0f, ink);
    paint.body(summary, kMargin, 214.0f, 23.0f, quiet);

    const char *state = "LOOKING FOR WHEELPAD";
    Color dot = gfx::mix(look.text_muted, look.text, 0.5f + 0.5f * std::sin(clock * 5.0f));
    if (link.online())
    {
        state = link.status().wheel ? "WHEEL CONNECTED" : "WHEELPAD RUNNING";
        dot = link.status().wheel ? look.success : look.warning;
    }
    else if (link.starting())
    {
        state = "STARTING WHEELPAD";
    }
    else if (link.state() == wheelpad::LinkState::offline)
    {
        state = "WHEELPAD NOT RUNNING";
        dot = look.danger;
    }
    const float width = paint.label_width(state, 21.0f) + 76.0f;
    const Rect pill{kRight - width, 94.0f, width, 56.0f};
    paint.surface(pill, 28.0f, look.surface, look.outline, 1.0f);
    paint.fill({pill.x + 24.0f, pill.cy() - 8.0f, 16.0f, 16.0f}, 8.0f, dot);
    paint.label(state, pill.x + 52.0f, pill.cy() + 8.0f, 21.0f, look.text);
    if (link.online())
    {
        const wheelpad::Status &status = link.status();
        char text[96];
        std::snprintf(text, sizeof(text), "WheelPad %s%s%s",
                      status.version.empty() ? "" : status.version.c_str(),
                      status.title.empty() ? "" : "  \xC2\xB7  ", status.title.c_str());
        paint.body(text, kRight, 196.0f, 21.0f, quiet, gfx::Align::right);
    }
}

void draw_hints(gfx::DrawList &list, const ui::Fonts &fonts, const ui::Theme &look,
                std::span<const ui::Hint> hints)
{
    ui::Hint row[10];
    int count = 0;
    for (const ui::Hint &hint : hints)
    {
        if (count < 9)
            row[count++] = hint;
    }
    row[count++] = {ui::Button::l1, "Screen", ui::Button::r1};
    ui::GlyphStyle glyphs = look.dark ? ui::GlyphStyle::dark() : ui::GlyphStyle::light();
    glyphs.label = look.text;
    ui::draw_hints(list, fonts, glyphs, row, count, kRight, true);
}

void draw_offline_card(ui::Painter &paint, const Rect &r, const wheelpad::Link &link)
{
    const ui::Theme &look = paint.theme();
    const Rect inside = paint.surface(r, look.radius_card, look.surface, look.outline, 1.0f);
    const float x = inside.x + 40.0f;
    const float width = inside.w - 80.0f;
    float y = inside.y + 72.0f;
    if (link.state() == wheelpad::LinkState::checking)
    {
        paint.heading("Looking for WheelPad", x, y, 36.0f, look.text);
        paragraph(paint, "Asking whether WheelPad runs on this console.", x, y + 54.0f, 24.0f,
                  width, look.text_muted);
        return;
    }
    if (link.starting())
    {
        paint.heading("Starting WheelPad", x, y, 36.0f, look.text);
        paragraph(paint,
                  link.start_state() == wheelpad::StartState::sending
                      ? "Sending wheelpad.elf to etaHEN's ELF loader on port 9021."
                      : "Sent. Waiting for WheelPad to answer; the console shows its notice.",
                  x, y + 54.0f, 24.0f, width, look.text_muted);
        return;
    }
    paint.heading("Start WheelPad first", x, y, 36.0f, look.text);
    y = paragraph(paint,
                  "WheelPad turns the G29 into a DualSense. This app sets it up: presets, games, "
                  "the wheel test. It does not answer yet.",
                  x, y + 54.0f, 24.0f, width, look.text_muted);
    if (link.start_state() == wheelpad::StartState::failed)
        y = paragraph(paint, link.start_error(), x, y + 6.0f, 24.0f, width, look.danger);
    const char *const kSteps[] = {
        "Press X on \"Start WheelPad\": the app sends it to etaHEN's ELF loader.",
        "Or send wheelpad.elf yourself (port 9021), or let your autoloader load it.",
        "Already running an older WheelPad? Start this one: it takes over.",
    };
    y += 20.0f;
    int number = 1;
    for (const char *step : kSteps)
    {
        const Rect badge{x, y - 29.0f, 40.0f, 40.0f};
        paint.surface(badge, 20.0f, look.surface_high, look.outline, 1.0f);
        char text[4];
        std::snprintf(text, sizeof(text), "%d", number++);
        paint.label(text, badge.cx(), badge.cy() + 8.0f, 22.0f, look.text, gfx::Align::center);
        y = paragraph(paint, step, x + 62.0f, y, 24.0f, width - 62.0f, look.text) + 16.0f;
    }
}

const char *source_label(int source)
{
    static const char *const kNames[SRC_COUNT] = {
        "Cross",        "Circle",      "Square",     "Triangle",        "D-pad up",
        "D-pad right",  "D-pad down",  "D-pad left", "Left paddle",     "Right paddle",
        "L2 button",    "R2 button",   "Share",      "Options",         "L3",
        "R3",           "PS",          "Dial press", "Dial clockwise",  "Dial anticlockwise",
        "Minus",        "Plus",        "Gas pedal",  "Brake pedal",     "Clutch pedal",
    };
    return source >= 0 && source < SRC_COUNT ? kNames[source] : "?";
}

std::string target_label(std::string_view name)
{
    static const struct
    {
        const char *name;
        const char *label;
    } kLabels[] = {
        {"cross", "Cross"},
        {"circle", "Circle"},
        {"square", "Square"},
        {"triangle", "Triangle"},
        {"up", "D-pad up"},
        {"right", "D-pad right"},
        {"down", "D-pad down"},
        {"left", "D-pad left"},
        {"l1", "L1"},
        {"r1", "R1"},
        {"l2", "L2"},
        {"r2", "R2"},
        {"l3", "L3"},
        {"r3", "R3"},
        {"options", "Options"},
        {"create", "Create"},
        {"ps", "PS"},
        {"touchpad", "Touchpad"},
        {"rs_left", "Right stick left"},
        {"rs_right", "Right stick right"},
        {"rs_up", "Right stick up"},
        {"rs_down", "Right stick down"},
        {"ls_up", "Left stick up"},
        {"ls_down", "Left stick down"},
        {"none", "Nothing"},
    };
    for (const auto &entry : kLabels)
    {
        if (name == entry.name)
            return entry.label;
    }
    return std::string(name);
}

std::string targets_label(std::string_view names)
{
    std::string out;
    while (!names.empty())
    {
        const std::size_t plus = names.find('+');
        if (!out.empty())
            out += " + ";
        out += target_label(names.substr(0, plus));
        names = plus == std::string_view::npos ? std::string_view() : names.substr(plus + 1);
    }
    return out.empty() ? "Nothing" : out;
}

std::string preset_label(std::string_view name)
{
    if (name == "default")
        return "Default";
    if (name == "mariokart")
        return "Mario Kart";
    if (name == "gta6")
        return "GTA 6";
    return std::string(name);
}

std::string reply_problem(const wheelpad::Reply &reply)
{
    if (reply.ok)
        return {};
    if (!reply.answered)
        return "WheelPad did not answer";
    std::string reason = reply.error;
    if (!reason.empty())
        reason[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(reason[0])));
    return reason;
}

} // namespace hui::concepts::wheel
