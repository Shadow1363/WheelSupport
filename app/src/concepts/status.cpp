// WheelPad app - Screen "Status": does WheelPad run, is the wheel there, which preset drives.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The first screen. It shows what WheelPad reports and starts, updates or
// stops it. When WheelPad does not answer, the right half explains how to
// start it, and a dialog offers to do it once per run of the app.

#include "concepts/concepts.hpp"

#include "concepts/wheel/look.hpp"
#include "core/tween.hpp"
#include "ui/components/dialog.hpp"
#include "ui/components/form.hpp"
#include "ui/components/toast.hpp"
#include "ui/widgets.hpp"

#include <cstdio>
#include <string>

namespace hui::concepts
{

namespace
{

using gfx::Color;
using gfx::Rect;
using namespace wheel;

constexpr Rect kForm{kMargin, kTop, 860.0f, kBottom - kTop};
constexpr Rect kSide{1030.0f, kTop + 10.0f, kRight - 1030.0f, 560.0f};

enum Id
{
    kVersion = 1,
    kWheel,
    kGame,
    kPreset,
    kStart,
    kUpdate,
    kStop,
    kCheck,
};

constexpr const char *kTechniques[] = {
    "Asks WheelPad on 127.0.0.1:47329 for its status every second",
    "Start WheelPad sends the wheelpad.elf in this app to etaHEN's ELF loader (port 9021)",
    "A new WheelPad stops the old one and takes over, so Start also updates",
};

constexpr ui::Hint kHints[] = {
    {ui::Button::dpad, "Move"},
    {ui::Button::cross, "Choose"},
};

constexpr app::TourStep kTour[] = {
    {1.2f, 0, Direction::none, "status"},
    {0.3f, 0, Direction::down},
    {0.2f, 0, Direction::down},
    {0.2f, 0, Direction::down},
    {0.6f, 0, Direction::down, "status-actions"},
};

class StatusScreen final : public app::Concept
{
  public:
    explicit StatusScreen(app::Context &context) : context_(context)
    {
        build_form();
        toasts_.style.theme = theme();
        toasts_.style.anchor = ui::ToastAnchor::bottom_right;
        toasts_.style.margin = 120.0f;
        dialog_.style.theme = theme();
        dialog_.style.frosted = false;
    }

    const app::ConceptInfo &info() const override
    {
        static const app::ConceptInfo kInfo{
            "status",
            "Status",
            "Whether WheelPad runs, the wheel, the game and the preset that drives",
            "src/concepts/status.cpp",
            audio::SoundSet::glass,
            Color::rgb(0x2a55ff),
            kTechniques,
        };
        return kInfo;
    }

    void enter() override
    {
        age_ = 0.0f;
        form_.enter();
        wheelpad::link().refresh();
    }

    void update(const InputFrame &input, float dt, app::Feedback &feedback) override
    {
        clock_ += dt;
        age_ += dt;
        wheelpad::Link &link = wheelpad::link();
        link.update(dt);
        restyle();
        follow_start(link);
        show(link, feedback);

        if (dialog_.is_open())
        {
            if (dialog_.handle(input, feedback) == ui::Event::activated && dialog_.choice() == 0)
                link.start();
        }
        else if (form_.handle(input, feedback) == ui::Event::activated)
        {
            act(form_.changed_id(), link);
        }
        form_.update(dt);
        dialog_.update(dt);
        toasts_.update(dt, feedback);
    }

    void draw(app::Frame &frame) const override
    {
        const ui::Theme &look = theme();
        begin_frame(frame, look);
        ui::Canvas canvas{frame.scene, context_.fonts, 0, clock_};
        ui::Painter paint(frame.scene, context_.fonts, look);
        const wheelpad::Link &link = wheelpad::link();
        frame.scene.push_opacity(tween::cubic_out(age_ / 0.3f));
        draw_header(paint, "Status", "Is WheelPad running, and what drives the wheel now", link,
                    clock_);
        form_.draw(canvas);
        if (link.online())
            draw_now(paint, link);
        else
            draw_offline_card(paint, kSide, link);
        draw_hints(frame.scene, context_.fonts, look, kHints);
        frame.scene.pop_opacity();
        ui::Canvas above{frame.overlay, context_.fonts, 0, clock_};
        dialog_.draw(above);
        toasts_.draw(above);
    }

    std::span<const app::TourStep> tour() const override
    {
        return kTour;
    }

  private:
    void build_form()
    {
        form_.add_header("Now");
        form_.add_value(kVersion, "WheelPad", "-");
        form_.add_value(kWheel, "Wheel", "-");
        form_.add_value(kGame, "Game", "-");
        form_.add_value(kPreset, "Preset in use", "-");
        form_.add_header("WheelPad");
        form_.add_action(kStart, "Start WheelPad").description =
            "Sends wheelpad.elf to etaHEN's ELF loader (port 9021)";
        form_.add_action(kUpdate, "Update WheelPad").description =
            "Starts the version in this app; it takes over from the one that runs";
        form_.add_action(kStop, "Stop WheelPad").description =
            "The wheel stops driving; the DualSense it made goes away";
        form_.row(kStop)->danger = true;
        form_.add_action(kCheck, "Check again").description = "Asks WheelPad for its status now";
    }

    void restyle()
    {
        if (styled_ && reduced_ == context_.settings.reduced_motion)
            return;
        styled_ = true;
        reduced_ = context_.settings.reduced_motion;
        ui::FormStyle style;
        style.theme = theme();
        style.reduced_motion = reduced_;
        style.label_ratio = 0.36f;
        style.compact = true;
        form_.style = style;
        form_.set_bounds(kForm);
        toasts_.style.reduced_motion = reduced_;
    }

    void show(const wheelpad::Link &link, app::Feedback &feedback)
    {
        const bool online = link.online();
        const wheelpad::Status &status = link.status();
        const bool older = online && wheelpad::compare_versions(
                                         status.version, wheelpad::Link::bundled_version()) < 0;
        form_.set_disabled(kStart, online || link.starting());
        form_.set_disabled(kUpdate, !online || link.starting());
        form_.set_disabled(kStop, !online);
        if (ui::FormRow *row = form_.row(kUpdate))
            row->description =
                older ? "WheelPad " + status.version + " runs; this app carries " +
                            wheelpad::Link::bundled_version() + ": update to use it"
                      : "Starts the version in this app again; it takes over from the one that runs";
        if (older && !older_announced_)
        {
            older_announced_ = true;
            toasts_.push(ui::StatusKind::info, "An older WheelPad runs",
                         std::string("Update it to version ") + wheelpad::Link::bundled_version());
        }

        if (shown_state_ != link.state())
        {
            if (link.state() == wheelpad::LinkState::offline)
            {
                form_.focus_row(kStart, false);
                if (!asked_ && !link.starting())
                    ask(feedback);
            }
            else if (online)
            {
                if (dialog_.is_open())
                    dialog_.close(feedback);
                if (shown_state_ == wheelpad::LinkState::offline && !start_announced_)
                    toasts_.push(ui::StatusKind::success, "WheelPad found");
                start_announced_ = false;
                form_.focus_row(older ? kUpdate : kCheck, false);
            }
        }
        shown_state_ = link.state();
        if (!online)
        {
            form_.set_value_text(kVersion, link.starting() ? "Starting" : "Not running");
            for (const int id : {kWheel, kGame, kPreset})
                form_.set_value_text(id, "-");
            return;
        }
        form_.set_value_text(kVersion, status.version.empty() ? "Running" : status.version);
        char text[96];
        if (status.wheel)
            std::snprintf(text, sizeof(text), "Connected, %d reports a second", status.rate);
        else
            std::snprintf(text, sizeof(text), "Not connected: plug in the G29");
        form_.set_value_text(kWheel, text);
        form_.set_value_text(kGame, status.title.empty() ? "None running" : status.title);
        form_.set_value_text(kPreset, preset_label(status.preset) + "  (" + why(status) + ")");
    }

    static std::string why(const wheelpad::Status &status)
    {
        if (!status.mode.empty() && status.mode != "auto")
            return "always used";
        if (status.preset == "default")
            return "no preset lists this game";
        return "picked for this game";
    }

    // The preset as a big card: what drives the wheel right now.
    void draw_now(ui::Painter &paint, const wheelpad::Link &link) const
    {
        const ui::Theme &look = paint.theme();
        const wheelpad::Status &status = link.status();
        const Rect inside = paint.surface(kSide, look.radius_card, look.surface, look.outline, 1.0f);
        const float x = inside.x + 44.0f;
        const float width = inside.w - 88.0f;
        float y = inside.y + 64.0f;
        paint.label("DRIVING WITH", x, y, 19.0f, look.text_muted);
        y += 84.0f;
        paint.heading(preset_label(status.preset), x - 2.0f, y, 72.0f, look.text);
        y += 52.0f;
        paint.body(why(status), x, y, 26.0f, look.accent);
        y += 70.0f;
        paint.fill({x, y - 30.0f, width, 2.0f}, 1.0f, look.outline);
        y += 20.0f;
        paint.label("GAME", x, y, 18.0f, look.text_muted);
        paint.label("WHEEL", x + width * 0.5f, y, 18.0f, look.text_muted);
        y += 44.0f;
        paint.body(status.title.empty() ? "None" : status.title, x, y, 30.0f, look.text);
        paint.body(status.wheel ? "Connected" : "Not connected", x + width * 0.5f, y, 30.0f,
                   status.wheel ? look.success : look.warning);
        y += 76.0f;
        paragraph(paint,
                  "Change the preset, or what it does, on the Presets screen. Assign presets to "
                  "games on the Games screen.",
                  x, y, 23.0f, width, look.text_muted);
    }

    // Asked once per run, the first time WheelPad does not answer.
    void ask(app::Feedback &feedback)
    {
        asked_ = true;
        ui::DialogContent content;
        content.icon = ui::StatusKind::warning;
        content.title = "WheelPad is not running";
        content.body = "It turns the G29 into a DualSense. Start it now: the app sends it to "
                       "etaHEN's ELF loader.";
        content.buttons = {{"Start it", ui::ButtonKind::primary}, {"Not now"}};
        dialog_.open(std::move(content), feedback);
    }

    void act(int id, wheelpad::Link &link)
    {
        switch (id)
        {
        case kStart:
            link.start();
            break;
        case kUpdate:
            link.restart();
            break;
        case kStop:
            link.stop();
            toasts_.push(ui::StatusKind::info, "Stopping WheelPad");
            break;
        case kCheck:
            link.refresh();
            break;
        default:
            break;
        }
    }

    // A toast while WheelPad starts, and one with the outcome.
    void follow_start(const wheelpad::Link &link)
    {
        const wheelpad::StartState now = link.start_state();
        if (now == start_seen_)
            return;
        if (now == wheelpad::StartState::sending)
        {
            toasts_.dismiss(start_toast_);
            start_toast_ = toasts_.push(ui::StatusKind::info, "Starting WheelPad",
                                        "Sending it to the ELF loader", -1.0f);
        }
        else if (start_seen_ != wheelpad::StartState::idle &&
                 start_seen_ != wheelpad::StartState::failed)
        {
            if (now == wheelpad::StartState::failed)
            {
                toasts_.dismiss(start_toast_);
                toasts_.push(ui::StatusKind::warning, "WheelPad did not start", link.start_error());
            }
            else if (now == wheelpad::StartState::idle)
            {
                toasts_.dismiss(start_toast_);
                toasts_.push(ui::StatusKind::success, "WheelPad runs",
                             std::string("Version ") + wheelpad::Link::bundled_version());
                start_announced_ = true;
                older_announced_ = false;
            }
        }
        start_seen_ = now;
    }

    app::Context &context_;
    ui::Form form_;
    ui::Dialog dialog_;
    ui::ToastStack toasts_;
    float clock_ = 0.0f;
    float age_ = 0.0f;
    bool styled_ = false;
    bool reduced_ = false;
    bool asked_ = false;
    bool older_announced_ = false;
    bool start_announced_ = false;
    wheelpad::LinkState shown_state_ = wheelpad::LinkState::checking;
    wheelpad::StartState start_seen_ = wheelpad::StartState::idle;
    int start_toast_ = 0;
};

} // namespace

std::unique_ptr<app::Concept> make_status(app::Context &context)
{
    return std::make_unique<StatusScreen>(context);
}

} // namespace hui::concepts
