// WheelPad app - What the screens share: theme, header, hints, names of the wheel's controls.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/concept.hpp"
#include "ui/components/component.hpp"
#include "ui/glyphs.hpp"
#include "ui/theme.hpp"
#include "wheelpad/link.hpp"

#include <span>
#include <string>
#include <string_view>

namespace hui::concepts::wheel
{

constexpr float kMargin = 96.0f;
constexpr float kRight = gfx::kVirtualWidth - kMargin;
constexpr float kTop = 290.0f;    // where a screen's content starts
constexpr float kBottom = 940.0f; // ... and ends, above the hints

// The app's look: dark navy and the logo's royal blue.
const ui::Theme &theme();

// Paints the page.
void begin_frame(app::Frame &frame, const ui::Theme &theme);

// "WHEELPAD", the screen's title and summary, and on the right whether WheelPad answers.
void draw_header(ui::Painter &paint, const char *title, const char *summary,
                 const wheelpad::Link &link, float clock);

// The hint row at the bottom right (L1/R1 to change screens is added).
void draw_hints(gfx::DrawList &list, const ui::Fonts &fonts, const ui::Theme &theme,
                std::span<const ui::Hint> hints);

// Explains how to start WheelPad, for screens that need it.
void draw_offline_card(ui::Painter &paint, const gfx::Rect &r, const wheelpad::Link &link);

// Lines of running text wrapped to a width; returns the baseline after the last.
float paragraph(ui::Painter &paint, std::string_view text, float x, float y, float size,
                float width, gfx::Color color, float leading = 1.4f);

// "Cross", "Left paddle", "Dial clockwise": a wheel control (SRC_*) for people.
const char *source_label(int source);
// "Cross", "L1", "Right stick left", "Nothing": a DualSense target name for people.
std::string target_label(std::string_view name);
// "l1+r1" -> "L1 + R1".
std::string targets_label(std::string_view names);

// "PPSA99016 (Mario Kart)" style text for a title, the preset name when known.
std::string preset_label(std::string_view name);

// A small toast-ready reason from an answer: "" for success.
std::string reply_problem(const wheelpad::Reply &reply);

// One request a screen waits for. start() queues it; done() turns true once,
// in the frame its answer is there.
struct Request
{
    unsigned ticket = 0;

    void start(wheelpad::Link &link, std::string request)
    {
        ticket = link.ask(std::move(request));
    }
    bool waiting() const
    {
        return ticket != 0;
    }
    bool done(wheelpad::Link &link, wheelpad::Reply &reply)
    {
        if (ticket == 0 || !link.answered(ticket, &reply))
            return false;
        ticket = 0;
        return true;
    }
};

} // namespace hui::concepts::wheel
