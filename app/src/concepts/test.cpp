// WheelPad app - Screen "Test": the wheel live, and what the DualSense gets from it.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Asks WheelPad for the wheel's state every frame it can (INPUT): the
// steering angle and how fast it turns, the three pedals, every button held,
// and the DualSense state the preset in use makes of them.

#include "concepts/concepts.hpp"

#include "concepts/wheel/look.hpp"
#include "core/tween.hpp"
#include "ui/widgets.hpp"
#include "wheelpad/shared.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace hui::concepts
{

namespace
{

using gfx::Color;
using gfx::Rect;
using namespace wheel;

constexpr float kPi = 3.14159265f;
constexpr Rect kWheelCard{kMargin, kTop, 600.0f, kBottom - kTop};
constexpr Rect kPedalCard{kMargin + 624.0f, kTop, 360.0f, kBottom - kTop};
constexpr float kColumn = kMargin + 1008.0f;
constexpr Rect kButtonCard{kColumn, kTop, kRight - kColumn, 300.0f};
constexpr Rect kPadCard{kColumn, kTop + 324.0f, kRight - kColumn, kBottom - kTop - 324.0f};

// The wheel's controls, short enough for a chip (SRC_* order, the pedals left out).
constexpr const char *kChips[] = {
    "Cross",  "Circle",   "Square", "Triangle", "Up",     "Right",  "Down",   "Left",
    "L paddle", "R paddle", "L2",   "R2",       "Share",  "Options", "L3",    "R3",
    "PS",     "Dial",     "Dial +", "Dial -",   "Minus",  "Plus",
};

constexpr struct
{
    std::uint32_t bit;
    const char *label;
} kPadButtons[] = {
    {PAD_CROSS, "Cross"},   {PAD_CIRCLE, "Circle"},   {PAD_SQUARE, "Square"},
    {PAD_TRIANGLE, "Triangle"}, {PAD_UP, "Up"},       {PAD_RIGHT, "Right"},
    {PAD_DOWN, "Down"},     {PAD_LEFT, "Left"},       {PAD_L1, "L1"},
    {PAD_R1, "R1"},         {PAD_L3, "L3"},           {PAD_R3, "R3"},
    {PAD_OPTIONS, "Options"}, {PAD_CREATE, "Create"}, {PAD_PS, "PS"},
    {PAD_TOUCHPAD, "Touchpad"},
};

constexpr const char *kTechniques[] = {
    "Asks WheelPad for the wheel's state (INPUT on 127.0.0.1:47329) as often as it answers",
    "Steering in tenths of a degree, its speed, pedals in percent, every button held",
    "The right half is what the preset in use sends to the game's DualSense",
};

constexpr app::TourStep kTour[] = {
    {1.5f, 0, Direction::none, "test"},
};

class TestScreen final : public app::Concept
{
  public:
    explicit TestScreen(app::Context &context) : context_(context)
    {
    }

    const app::ConceptInfo &info() const override
    {
        static const app::ConceptInfo kInfo{
            "test",
            "Test",
            "The wheel live: steering, pedals, buttons, and what the game gets",
            "src/concepts/test.cpp",
            audio::SoundSet::glass,
            Color::rgb(0x4c8dff),
            kTechniques,
        };
        return kInfo;
    }

    void enter() override
    {
        age_ = 0.0f;
    }

    void update(const InputFrame & /*input*/, float dt, app::Feedback & /*feedback*/) override
    {
        clock_ += dt;
        age_ += dt;
        wheelpad::Link &link = wheelpad::link();
        link.update(dt);
        link.want_input();
        // Eased toward the reported angle, so 30 answers a second still look smooth.
        const float target = static_cast<float>(link.input().steer) / 10.0f;
        shown_steer_ += (target - shown_steer_) * std::min(1.0f, dt * 18.0f);
    }

    void draw(app::Frame &frame) const override
    {
        const ui::Theme &look = theme();
        begin_frame(frame, look);
        ui::Painter paint(frame.scene, context_.fonts, look);
        const wheelpad::Link &link = wheelpad::link();
        frame.scene.push_opacity(tween::cubic_out(age_ / 0.3f));
        draw_header(paint, "Test", "Turn the wheel, press the pedals and buttons", link, clock_);
        if (!link.online())
        {
            draw_offline_card(paint, {kMargin, kTop, 900.0f, 560.0f}, link);
        }
        else if (!link.input().wheel)
        {
            const Rect r{kMargin, kTop, 900.0f, 300.0f};
            const Rect inside = paint.surface(r, look.radius_card, look.surface, look.outline, 1.0f);
            paint.heading("No wheel", inside.x + 40.0f, inside.y + 76.0f, 36.0f, look.text);
            paragraph(paint,
                      "WheelPad runs but sees no G29. Plug it into a USB port of the console "
                      "and set its switch to PS4 mode.",
                      inside.x + 40.0f, inside.y + 130.0f, 24.0f, inside.w - 80.0f,
                      look.text_muted);
        }
        else
        {
            draw_wheel(paint, frame.scene, link.input());
            draw_pedals(paint, link.input());
            draw_buttons(paint, link.input());
            draw_pad(paint, frame.scene, link.input());
        }
        draw_hints(frame.scene, context_.fonts, look, std::span<const ui::Hint>());
        frame.scene.pop_opacity();
    }

    std::span<const app::TourStep> tour() const override
    {
        return kTour;
    }

  private:
    void draw_wheel(ui::Painter &paint, gfx::DrawList &list, const wheelpad::Input &in) const
    {
        const ui::Theme &look = paint.theme();
        const Rect inside =
            paint.surface(kWheelCard, look.radius_card, look.surface, look.outline, 1.0f);
        paint.label("STEERING", inside.x + 36.0f, inside.y + 54.0f, 19.0f, look.text_muted);

        const float cx = inside.cx();
        const float cy = inside.y + 250.0f;
        const float radius = 170.0f;
        list.ring(cx, cy, radius, 26.0f, look.surface_high);
        // The wheel's top mark, turned with it (the G29 turns 450 degrees each way).
        const float angle = shown_steer_ * kPi / 180.0f;
        const float sweep = std::clamp(angle, -2.0f * kPi, 2.0f * kPi);
        if (std::fabs(sweep) > 0.01f)
            list.arc(cx, cy, radius, 26.0f, -kPi / 2.0f, sweep, look.accent);
        const float mx = cx + std::sin(angle) * (radius - 13.0f);
        const float my = cy - std::cos(angle) * (radius - 13.0f);
        list.circle(mx, my, 22.0f, look.text);
        list.circle(mx, my, 12.0f, look.primary);

        char text[32];
        std::snprintf(text, sizeof(text), "%+.1f\xC2\xB0", static_cast<double>(in.steer) / 10.0);
        paint.heading(text, cx, cy + 20.0f, 64.0f, look.text, gfx::Align::center);
        std::snprintf(text, sizeof(text), "%s", in.steer < -5 ? "LEFT" : in.steer > 5 ? "RIGHT" : "CENTRE");
        paint.label(text, cx, cy + 62.0f, 18.0f, look.text_muted, gfx::Align::center);

        float y = cy + radius + 72.0f;
        std::snprintf(text, sizeof(text), "%d\xC2\xB0/s", std::abs(in.rate));
        paint.label("TURNING", inside.x + 36.0f, y, 18.0f, look.text_muted);
        paint.body(text, (inside.x + inside.w) - 36.0f, y, 24.0f, look.text, gfx::Align::right);
        y += 44.0f;
        // Where the left stick sits: what steering becomes.
        const float stick = (static_cast<float>(in.lx) - 128.0f) / 127.0f;
        std::snprintf(text, sizeof(text), "%+d%%", static_cast<int>(std::lround(stick * 100.0f)));
        paint.label("LEFT STICK", inside.x + 36.0f, y, 18.0f, look.text_muted);
        paint.body(text, (inside.x + inside.w) - 36.0f, y, 24.0f, look.text, gfx::Align::right);
        y += 22.0f;
        const Rect track{inside.x + 36.0f, y, inside.w - 72.0f, 14.0f};
        paint.fill(track, 7.0f, look.surface_high);
        const float mid = track.cx();
        const float end = mid + stick * track.w * 0.5f;
        paint.fill({std::min(mid, end), track.y, std::fabs(end - mid), track.h}, 7.0f, look.accent);
        paint.fill({mid - 1.5f, track.y - 6.0f, 3.0f, track.h + 12.0f}, 1.0f, look.text_muted);
    }

    void draw_pedals(ui::Painter &paint, const wheelpad::Input &in) const
    {
        const ui::Theme &look = paint.theme();
        const Rect inside =
            paint.surface(kPedalCard, look.radius_card, look.surface, look.outline, 1.0f);
        paint.label("PEDALS", inside.x + 36.0f, inside.y + 54.0f, 19.0f, look.text_muted);
        const struct
        {
            const char *name;
            int value;
            Color color;
        } pedals[] = {
            {"Clutch", in.clutch, look.text_muted},
            {"Brake", in.brake, look.danger},
            {"Gas", in.gas, look.success},
        };
        const float width = 64.0f;
        const float gap = (inside.w - 3.0f * width) / 4.0f;
        const float top = inside.y + 100.0f;
        const float height = inside.h - 200.0f;
        for (int i = 0; i < 3; ++i)
        {
            const float x = inside.x + gap + static_cast<float>(i) * (width + gap);
            const Rect bar{x, top, width, height};
            paint.fill(bar, 12.0f, look.surface_high);
            const float amount = static_cast<float>(std::clamp(pedals[i].value, 0, 100)) / 100.0f;
            if (amount > 0.0f)
                paint.fill({x, top + height * (1.0f - amount), width, height * amount}, 12.0f,
                           pedals[i].color);
            char text[16];
            std::snprintf(text, sizeof(text), "%d%%", pedals[i].value);
            paint.body(text, bar.cx(), (bar.y + bar.h) + 40.0f, 24.0f, look.text, gfx::Align::center);
            paint.label(pedals[i].name, bar.cx(), (bar.y + bar.h) + 74.0f, 17.0f, look.text_muted,
                        gfx::Align::center);
        }
    }

    // A grid of chips; lit ones are filled.
    static void chips(ui::Painter &paint, const Rect &area, int columns, int count,
                      const char *const *labels, const bool *lit)
    {
        const ui::Theme &look = paint.theme();
        const float gap = 10.0f;
        const float width = (area.w - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns);
        const float height = 40.0f;
        for (int i = 0; i < count; ++i)
        {
            const float x = area.x + static_cast<float>(i % columns) * (width + gap);
            const float y = area.y + static_cast<float>(i / columns) * (height + gap);
            const Rect chip{x, y, width, height};
            paint.fill(chip, 20.0f, lit[i] ? look.primary : look.surface_high);
            paint.label(labels[i], chip.cx(), chip.cy() + 6.0f, 15.0f,
                        lit[i] ? look.on_primary : look.text_muted, gfx::Align::center);
        }
    }

    void draw_buttons(ui::Painter &paint, const wheelpad::Input &in) const
    {
        const ui::Theme &look = paint.theme();
        const Rect inside =
            paint.surface(kButtonCard, look.radius_card, look.surface, look.outline, 1.0f);
        paint.label("WHEEL BUTTONS", inside.x + 36.0f, inside.y + 54.0f, 19.0f, look.text_muted);
        constexpr int kCount = static_cast<int>(sizeof(kChips) / sizeof(kChips[0]));
        bool lit[kCount];
        for (int i = 0; i < kCount; ++i)
            lit[i] = (in.held & (1u << i)) != 0;
        chips(paint, {inside.x + 36.0f, inside.y + 78.0f, inside.w - 72.0f, 200.0f}, 6, kCount,
              kChips, lit);
    }

    void draw_pad(ui::Painter &paint, gfx::DrawList &list, const wheelpad::Input &in) const
    {
        const ui::Theme &look = paint.theme();
        const Rect inside = paint.surface(kPadCard, look.radius_card, look.surface, look.outline, 1.0f);
        paint.label("THE GAME GETS", inside.x + 36.0f, inside.y + 54.0f, 19.0f, look.text_muted);

        // The two sticks.
        const float radius = 50.0f;
        const float cy = inside.y + 128.0f;
        const float sticks[2][2] = {{static_cast<float>(in.lx), static_cast<float>(in.ly)},
                                    {static_cast<float>(in.rx), static_cast<float>(in.ry)}};
        const char *const names[2] = {"LEFT STICK", "RIGHT STICK"};
        for (int s = 0; s < 2; ++s)
        {
            const float cx = inside.x + 110.0f + static_cast<float>(s) * 170.0f;
            list.circle(cx, cy, radius, look.surface_high);
            list.ring(cx, cy, radius, 2.0f, look.outline);
            const float dx = (sticks[s][0] - 128.0f) / 128.0f * (radius - 16.0f);
            const float dy = (sticks[s][1] - 128.0f) / 128.0f * (radius - 16.0f);
            list.circle(cx + dx, cy + dy, 16.0f, look.accent);
            paint.label(names[s], cx, cy + radius + 28.0f, 15.0f, look.text_muted, gfx::Align::center);
        }
        // L2 and R2.
        const float bx = inside.x + 410.0f;
        const float bw = (inside.x + inside.w) - 36.0f - bx;
        const struct
        {
            const char *name;
            int value;
        } triggers[] = {{"L2", in.l2}, {"R2", in.r2}};
        for (int t = 0; t < 2; ++t)
        {
            const float y = cy - 40.0f + static_cast<float>(t) * 64.0f;
            paint.label(triggers[t].name, bx, y + 14.0f, 17.0f, look.text_muted);
            const Rect bar{bx + 50.0f, y, bw - 50.0f, 18.0f};
            paint.fill(bar, 9.0f, look.surface_high);
            const float amount = static_cast<float>(std::clamp(triggers[t].value, 0, 255)) / 255.0f;
            if (amount > 0.0f)
                paint.fill({bar.x, bar.y, bar.w * amount, bar.h}, 9.0f, look.accent);
        }
        // The buttons.
        constexpr int kCount = static_cast<int>(sizeof(kPadButtons) / sizeof(kPadButtons[0]));
        const char *labels[kCount];
        bool lit[kCount];
        for (int i = 0; i < kCount; ++i)
        {
            labels[i] = kPadButtons[i].label;
            lit[i] = (in.buttons & kPadButtons[i].bit) != 0;
        }
        chips(paint, {inside.x + 36.0f, inside.y + 222.0f, inside.w - 72.0f, 100.0f}, 8, kCount,
              labels, lit);
    }

    app::Context &context_;
    float clock_ = 0.0f;
    float age_ = 0.0f;
    float shown_steer_ = 0.0f;
};

} // namespace

std::unique_ptr<app::Concept> make_test(app::Context &context)
{
    return std::make_unique<TestScreen>(context);
}

} // namespace hui::concepts
