// WheelPad app - Screen "Presets": which preset drives, and what each one does.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The list: the preset in use (auto, by the game, or one forced), every
// preset with its games, and New. A preset opens a menu: edit, use always,
// use for the running game, duplicate, rename, delete.
//
// The editor: steering and pedal settings as sliders, a DualSense target for
// every wheel control, and a graph of what the steering does, drawn with
// WheelPad's own steering code (payload/wheelpad_map.c) with the wheel's live
// position on it. Changes are saved as they are made, so they apply at once,
// even mid-race; "Undo changes" puts the file back as it was.

#include "concepts/concepts.hpp"

#include "concepts/wheel/look.hpp"
#include "core/tween.hpp"
#include "ui/components/dialog.hpp"
#include "ui/components/form.hpp"
#include "ui/components/input_prompt.hpp"
#include "ui/components/menu.hpp"
#include "ui/components/toast.hpp"
#include "ui/widgets.hpp"
#include "wheelpad/shared.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace hui::concepts
{

namespace
{

using gfx::Color;
using gfx::Rect;
using namespace wheel;

constexpr Rect kForm{kMargin, kTop, 860.0f, kBottom - kTop};
constexpr Rect kSide{1000.0f, kTop + 10.0f, kRight - 1000.0f, 620.0f};
constexpr float kSaveDelay = 0.35f; // seconds after the last change before it is saved

// List rows.
enum ListId
{
    kUse = 1,
    kNew,
    kPresetBase = 100,
};

// Editor rows.
enum EditId
{
    kRange = 1,
    kDead,
    kMinStick,
    kCurve,
    kSpeed,
    kGasFull,
    kBrakeFull,
    kClutchFull,
    kPedalPress,
    kDone,
    kUndo,
    kSourceBase = 100,
};

// The preset menu.
enum MenuTag
{
    kTagEdit = 1,
    kTagAlways,
    kTagAuto,
    kTagForGame,
    kTagDuplicate,
    kTagRename,
    kTagDelete,
};

enum class Asking : unsigned char
{
    none,
    new_name,
    duplicate_name,
    rename,
};

enum class Getting : unsigned char
{
    none,
    edit,
    duplicate,
};

constexpr const char *kTechniques[] = {
    "LIST, GET, PUT, DELETE, RENAME and SET on WheelPad's control service",
    "The editor saves each change a moment after it is made: WheelPad applies it at once",
    "The steering graph runs WheelPad's own steering code over the wheel's angle",
    "WheelPad checks every preset before saving it, as it does for files sent by FTP",
};

constexpr ui::Hint kListHints[] = {
    {ui::Button::dpad, "Move"},
    {ui::Button::cross, "Open"},
};

constexpr ui::Hint kEditHints[] = {
    {ui::Button::dpad, "Move / change"},
    {ui::Button::circle, "Done"},
};

constexpr app::TourStep kTour[] = {
    {1.2f, 0, Direction::none, "presets"},
    {0.3f, 0, Direction::down},
    {0.2f, 0, Direction::down},
    {0.5f, action_bit(Action::confirm), Direction::none},
    {0.6f, 0, Direction::none, "presets-menu"},
    {0.3f, action_bit(Action::confirm), Direction::none},
    {1.0f, 0, Direction::none, "presets-editor"},
    {0.2f, 0, Direction::right},
    {0.2f, 0, Direction::right},
    {0.8f, 0, Direction::none, "presets-editor-changed"},
    {0.4f, action_bit(Action::back), Direction::none},
};

// Lower case, spaces as underscores: what a preset name may be.
std::string tidy_name(std::string text)
{
    for (char &c : text)
    {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (c == ' ')
            c = '_';
    }
    return text;
}

std::string format_preset(const wheel_preset &p)
{
    std::string text(4096, '\0');
    const std::size_t n = preset_format(&p, text.data(), text.size());
    text.resize(std::min(n, text.size() - 1));
    return text;
}

class PresetsScreen final : public app::Concept
{
  public:
    explicit PresetsScreen(app::Context &context) : context_(context)
    {
        toasts_.style.theme = theme();
        toasts_.style.anchor = ui::ToastAnchor::bottom_right;
        toasts_.style.margin = 120.0f;
        dialog_.style.theme = theme();
        dialog_.style.frosted = false;
        prompt_.style.theme = theme();
        prompt_.style.frosted = false;
        prompt_.keyboard.style.bindings = ui::KeyboardBindings::standard();
        menu_.style.theme = theme();
        menu_.style.side = ui::MenuSide::right;
        menu_.set_bounds({0.0f, 0.0f, gfx::kVirtualWidth, gfx::kVirtualHeight});
        for (std::size_t i = 0; i < preset_target_count(); ++i)
        {
            std::uint32_t bits = 0;
            const char *name = preset_target(i, &bits);
            targets_.push_back({name, bits, target_label(name)});
        }
        build_list();
    }

    const app::ConceptInfo &info() const override
    {
        static const app::ConceptInfo kInfo{
            "presets",
            "Presets",
            "Which preset drives, and what each one does: steering, pedals, buttons",
            "src/concepts/presets.cpp",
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
        if (editing_)
            link.want_input(); // the graph shows where the wheel is
        else
            follow_list(link);
        take_answers(link, feedback);

        if (prompt_.is_open())
        {
            const ui::Event event = prompt_.handle(input, feedback);
            if (event == ui::Event::activated)
                named(link, tidy_name(prompt_.text()));
            else if (event == ui::Event::cancelled)
                asking_ = Asking::none;
        }
        else if (dialog_.is_open())
        {
            if (dialog_.handle(input, feedback) == ui::Event::activated && dialog_.choice() == 0)
                change(link, "DELETE " + chosen_, preset_label(chosen_) + " deleted");
        }
        else if (menu_.is_open())
        {
            if (menu_.handle(input, feedback) == ui::Event::activated)
                chose(link, menu_.items()[static_cast<std::size_t>(menu_.focus())].tag, feedback);
        }
        else if (editing_)
        {
            const ui::Event event = form_.handle(input, feedback);
            if (event == ui::Event::changed)
                edited(form_.changed_id());
            else if (event == ui::Event::activated && form_.changed_id() == kUndo)
                undo(link);
            else if ((event == ui::Event::activated && form_.changed_id() == kDone) ||
                     event == ui::Event::cancelled)
                leave_editor(link);
        }
        else
        {
            const ui::Event event = form_.handle(input, feedback);
            if (event == ui::Event::changed && form_.changed_id() == kUse)
                pick_mode(link);
            else if (event == ui::Event::activated)
                activated(link, form_.changed_id(), feedback);
        }

        // A change in the editor is saved a moment after the last one.
        if (editing_ && dirty_)
        {
            save_in_ -= dt;
            if (save_in_ <= 0.0f && !autosave_.waiting())
                save(link);
        }
        form_.update(dt);
        menu_.update(dt);
        dialog_.update(dt);
        prompt_.update(dt);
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
        if (editing_)
        {
            const std::string title = "Editing " + preset_label(edit_.name);
            draw_header(paint, title.c_str(), "Changes apply as you make them, even mid-race",
                        link, clock_);
            form_.draw(canvas);
            draw_graph(paint, frame.scene, link);
            draw_hints(frame.scene, context_.fonts, look, kEditHints);
        }
        else
        {
            draw_header(paint, "Presets", "Which preset drives, and what each one does", link,
                        clock_);
            if (link.online())
            {
                form_.draw(canvas);
                draw_summary(paint, link);
            }
            else
            {
                draw_offline_card(paint, {kMargin, kTop, 900.0f, 560.0f}, link);
            }
            draw_hints(frame.scene, context_.fonts, look, kListHints);
        }
        frame.scene.pop_opacity();
        ui::Canvas above{frame.overlay, context_.fonts, 0, clock_};
        menu_.draw(above);
        dialog_.draw(above);
        prompt_.draw(above);
        toasts_.draw(above);
    }

    std::span<const app::TourStep> tour() const override
    {
        return kTour;
    }

  private:
    struct Target
    {
        const char *name;
        std::uint32_t bits;
        std::string label;
    };

    void restyle()
    {
        if (styled_ && reduced_ == context_.settings.reduced_motion)
            return;
        styled_ = true;
        reduced_ = context_.settings.reduced_motion;
        apply_style();
        toasts_.style.reduced_motion = reduced_;
    }

    void apply_style()
    {
        ui::FormStyle style;
        style.theme = theme();
        style.reduced_motion = reduced_;
        style.label_ratio = editing_ ? 0.46f : 0.42f;
        style.compact = true;
        style.number_width = 120.0f; // "100 %", "260°"
        style.control_width = 360.0f;
        form_.style = style;
        form_.set_bounds(kForm);
    }

    // ---- the list -----------------------------------------------------------------

    const std::vector<wheelpad::PresetEntry> &presets() const
    {
        return wheelpad::link().presets();
    }

    void build_list()
    {
        const int focus = form_.row_count() > 0 ? form_.focus_id() : 0;
        const wheelpad::Link &link = wheelpad::link();
        const std::string &mode = link.status().mode;
        form_.clear();
        form_.add_header("In use");
        std::vector<std::string> options = {"Auto: by the game"};
        int index = 0;
        for (std::size_t i = 0; i < presets().size(); ++i)
        {
            options.push_back(preset_label(presets()[i].name));
            if (presets()[i].name == mode)
                index = static_cast<int>(i) + 1;
        }
        ui::FormRow &use = form_.add_choice(kUse, "Preset", std::move(options), index);
        use.description = "Auto uses the preset that lists the game, else Default";
        use.choice.style.wrap = false;
        form_.add_header("Presets");
        for (std::size_t i = 0; i < presets().size(); ++i)
        {
            const wheelpad::PresetEntry &entry = presets()[i];
            const std::string label = preset_label(entry.name);
            ui::FormRow &row = form_.add_action(kPresetBase + static_cast<int>(i),
                                                label == entry.name ? label
                                                                    : label + "  (" + entry.name + ")");
            row.chevron = true;
            char games[48];
            if (entry.name == "default")
                std::snprintf(games, sizeof(games), "Any other game");
            else if (entry.titles.empty())
                std::snprintf(games, sizeof(games), "No games");
            else
                std::snprintf(games, sizeof(games), "%zu game%s", entry.titles.size(),
                              entry.titles.size() == 1 ? "" : "s");
            row.text = games;
            row.description = "Edit, use, duplicate, rename or delete it";
        }
        form_.add_action(kNew, "New preset").description =
            "Starts from the straight mapping; WheelPad keeps up to 16";
        form_.set_disabled(kNew, presets().size() >= WHEELPAD_CTL_MAX_PRESETS);
        apply_style();
        if (focus != 0 && form_.row(focus) != nullptr)
            form_.focus_row(focus, true);
        shown_serial_ = link.presets_serial();
        shown_mode_ = mode;
    }

    void follow_list(const wheelpad::Link &link)
    {
        if (link.presets_serial() != shown_serial_ ||
            (link.status().mode != shown_mode_ && !change_.waiting()))
            build_list();
    }

    // The text beside the list: the preset in use and how to change it.
    void draw_summary(ui::Painter &paint, const wheelpad::Link &link) const
    {
        const ui::Theme &look = paint.theme();
        const wheelpad::Status &status = link.status();
        const Rect inside = paint.surface(kSide, look.radius_card, look.surface, look.outline, 1.0f);
        const float x = inside.x + 44.0f;
        const float width = inside.w - 88.0f;
        float y = inside.y + 64.0f;
        paint.label("IN USE NOW", x, y, 19.0f, look.text_muted);
        y += 76.0f;
        paint.heading(preset_label(status.preset), x - 2.0f, y, 60.0f, look.text);
        y += 48.0f;
        paint.body(status.mode == "auto" || status.mode.empty()
                       ? (status.title.empty() ? "Auto: no game running"
                                               : "Auto, for " + status.title)
                       : std::string("Always used"),
                   x, y, 26.0f, look.accent);
        y += 76.0f;
        y = paragraph(paint,
                      "A preset says how far to turn the wheel for full lock, how the pedals "
                      "press, and which DualSense button each wheel control becomes.",
                      x, y, 23.0f, width, look.text_muted);
        y += 14.0f;
        paragraph(paint,
                  "Auto picks the preset that lists the running game (its title ID), else "
                  "Default. Assign games on the Games screen.",
                  x, y, 23.0f, width, look.text_muted);
    }

    void pick_mode(wheelpad::Link &link)
    {
        const int index = form_.choice_index(kUse);
        if (index == 0)
            change(link, "SET preset auto", "Auto: by the game");
        else if (index - 1 < static_cast<int>(presets().size()))
        {
            const std::string &name = presets()[static_cast<std::size_t>(index - 1)].name;
            change(link, "SET preset " + name, preset_label(name) + " is used always");
        }
    }

    void activated(wheelpad::Link &link, int id, app::Feedback &feedback)
    {
        if (id == kNew)
        {
            ask_name(Asking::new_name, "Name of the new preset", "", feedback);
            return;
        }
        const int index = id - kPresetBase;
        if (index < 0 || index >= static_cast<int>(presets().size()))
            return;
        chosen_ = presets()[static_cast<std::size_t>(index)].name;
        const wheelpad::Status &status = link.status();
        const bool fixed = chosen_ == "default";
        std::vector<ui::MenuItem> items;
        items.push_back({"Edit", "", false, false, false, false, false, kTagEdit});
        if (status.mode == chosen_)
            items.push_back({"Back to auto", "", false, false, false, false, false, kTagAuto});
        else
            items.push_back({"Use it always", "", false, false, false, false, false, kTagAlways});
        if (!status.title.empty() && !fixed)
        {
            const auto &titles = presets()[static_cast<std::size_t>(index)].titles;
            const bool listed = std::find(titles.begin(), titles.end(), status.title) != titles.end();
            items.push_back({"Use for " + status.title, listed ? "Listed" : "", false, listed,
                             false, false, false, kTagForGame});
        }
        items.push_back({"", "", true});
        items.push_back({"Duplicate", "", false,
                         presets().size() >= WHEELPAD_CTL_MAX_PRESETS, false, false, false,
                         kTagDuplicate});
        items.push_back({"Rename", "", false, fixed, false, false, false, kTagRename});
        items.push_back({"Delete", "", false, fixed, true, false, false, kTagDelete});
        menu_.set_items(std::move(items));
        menu_.open({kForm.x + kForm.w - 120.0f, kTop + 120.0f, 10.0f, 10.0f}, feedback);
    }

    void chose(wheelpad::Link &link, int tag, app::Feedback &feedback)
    {
        switch (tag)
        {
        case kTagEdit:
            getting_ = Getting::edit;
            get_.start(link, "GET " + chosen_);
            break;
        case kTagAlways:
            change(link, "SET preset " + chosen_, preset_label(chosen_) + " is used always");
            break;
        case kTagAuto:
            change(link, "SET preset auto", "Auto: by the game");
            break;
        case kTagForGame:
            change(link, "ASSIGN " + link.status().title + " " + chosen_,
                   preset_label(chosen_) + " is used for " + link.status().title);
            break;
        case kTagDuplicate:
            ask_name(Asking::duplicate_name, "Name of the copy", chosen_ + "_2", feedback);
            break;
        case kTagRename:
            ask_name(Asking::rename, "New name for " + preset_label(chosen_), chosen_, feedback);
            break;
        case kTagDelete:
        {
            ui::DialogContent content;
            content.icon = ui::StatusKind::warning;
            content.title = "Delete " + preset_label(chosen_) + "?";
            content.body = "Its games go back to Default. This cannot be undone.";
            content.buttons = {{"Delete", ui::ButtonKind::primary, true}, {"Cancel"}};
            content.default_button = 1;
            dialog_.open(std::move(content), feedback);
            break;
        }
        default:
            break;
        }
    }

    void ask_name(Asking what, std::string title, std::string initial, app::Feedback &feedback)
    {
        asking_ = what;
        prompt_.style.max_length = PRESET_NAME_LEN - 1;
        prompt_.style.auto_capital = false;
        prompt_.style.allow_empty = false;
        prompt_.set_title(std::move(title));
        prompt_.field.set_placeholder("a-z, 0-9, _ and -");
        prompt_.open(feedback, initial);
    }

    void named(wheelpad::Link &link, const std::string &name)
    {
        const Asking what = asking_;
        asking_ = Asking::none;
        if (!ctl_valid_name(name.c_str()))
        {
            toasts_.push(ui::StatusKind::warning, "Not a preset name",
                         "1-23 of a-z, 0-9, _ and -");
            return;
        }
        for (const wheelpad::PresetEntry &entry : presets())
        {
            if (entry.name == name)
            {
                toasts_.push(ui::StatusKind::warning, "There is a preset " + name);
                return;
            }
        }
        if (what == Asking::new_name)
        {
            wheel_preset p;
            preset_defaults(&p, name.c_str());
            edit_after_ = name;
            change(link, "PUT " + name + "\n" + format_preset(p), "Preset " + name + " made");
        }
        else if (what == Asking::duplicate_name)
        {
            copy_name_ = name;
            getting_ = Getting::duplicate;
            get_.start(link, "GET " + chosen_);
        }
        else if (what == Asking::rename)
        {
            change(link, "RENAME " + chosen_ + " " + name,
                   preset_label(chosen_) + " is now " + name);
        }
    }

    // A request that changes something; the toast says it worked, or why not.
    void change(wheelpad::Link &link, std::string request, std::string success)
    {
        change_.start(link, std::move(request));
        success_ = std::move(success);
    }

    void take_answers(wheelpad::Link &link, app::Feedback & /*feedback*/)
    {
        wheelpad::Reply reply;
        if (change_.done(link, reply))
        {
            const std::string problem = reply_problem(reply);
            if (problem.empty())
            {
                toasts_.push(ui::StatusKind::success, success_);
                if (!edit_after_.empty())
                {
                    chosen_ = edit_after_;
                    getting_ = Getting::edit;
                    get_.start(link, "GET " + edit_after_);
                }
            }
            else
            {
                toasts_.push(ui::StatusKind::warning, "Not done", problem);
                build_list(); // the choice row back to what WheelPad uses
            }
            edit_after_.clear();
        }
        if (get_.done(link, reply))
        {
            const std::string problem = reply_problem(reply);
            if (!problem.empty())
                toasts_.push(ui::StatusKind::warning, "Could not read the preset", problem);
            else if (getting_ == Getting::edit)
                open_editor(reply.body);
            else if (getting_ == Getting::duplicate)
            {
                wheel_preset p;
                preset_defaults(&p, copy_name_.c_str());
                preset_parse(reply.body.c_str(), &p, nullptr, 0);
                p.ntitles = 0; // a game picks one preset: the copy starts with none
                change(link, "PUT " + copy_name_ + "\n" + format_preset(p),
                       "Copied to " + copy_name_);
            }
            getting_ = Getting::none;
        }
        if (autosave_.done(link, reply))
        {
            const std::string problem = reply_problem(reply);
            if (!problem.empty())
                toasts_.push(ui::StatusKind::warning, "Not saved", problem);
        }
    }

    // ---- the editor ---------------------------------------------------------------

    void open_editor(const std::string &text)
    {
        original_ = text;
        preset_defaults(&edit_, chosen_.c_str());
        preset_parse(text.c_str(), &edit_, nullptr, 0);
        editing_ = true;
        dirty_ = false;
        changed_any_ = false;
        build_editor();
        form_.enter();
    }

    int option_for(int source) const
    {
        const std::uint32_t bits = edit_.map[source];
        for (std::size_t i = 0; i < targets_.size(); ++i)
        {
            if (targets_[i].bits == bits)
                return static_cast<int>(i);
        }
        return static_cast<int>(targets_.size()); // a combination: its own option at the end
    }

    std::string combo_label(std::uint32_t bits) const
    {
        std::string names;
        for (const Target &target : targets_)
        {
            if (target.bits != 0 && (bits & target.bits) == target.bits)
            {
                names += names.empty() ? "" : "+";
                names += target.name;
                bits &= ~target.bits;
            }
        }
        return targets_label(names);
    }

    void build_editor()
    {
        form_.clear();
        form_.add_header("Steering");
        auto degrees = [](ui::FormRow &row) { row.unit = "\xC2\xB0"; };
        auto percent = [](ui::FormRow &row) { row.unit = " %"; };
        ui::FormRow *row = &form_.add_slider(kRange, "Lock to lock", static_cast<float>(edit_.steer_range),
                                             30.0f, 900.0f, 10.0f);
        degrees(*row);
        row->description = "Degrees of wheel turn from full left to full right stick";
        row = &form_.add_slider(kDead, "Dead zone", static_cast<float>(edit_.steer_dead), 0.0f,
                                20.0f, 1.0f);
        degrees(*row);
        row->description = "Degrees each side of centre that do nothing";
        row = &form_.add_slider(kMinStick, "First bit of stick",
                                static_cast<float>(edit_.min_stick), 0.0f, 50.0f, 1.0f);
        percent(*row);
        row->description = "Where steering starts, past the game's own dead zone";
        row = &form_.add_slider(kCurve, "Curve", static_cast<float>(edit_.steer_curve), 40.0f,
                                250.0f, 5.0f);
        percent(*row);
        row->description = "100 straight; less is quicker near centre, more is gentler";
        row = &form_.add_slider(kSpeed, "Quick turns", static_cast<float>(edit_.steer_speed), 0.0f,
                                100.0f, 5.0f);
        percent(*row);
        row->description = "Extra stick while the wheel turns fast (at 180\xC2\xB0 a second)";

        form_.add_header("Pedals");
        row = &form_.add_slider(kGasFull, "Gas floored at", static_cast<float>(edit_.gas_full),
                                10.0f, 100.0f, 5.0f);
        percent(*row);
        row->description = "Percent of pedal travel that gives the full trigger";
        row = &form_.add_slider(kBrakeFull, "Brake floored at",
                                static_cast<float>(edit_.brake_full), 10.0f, 100.0f, 5.0f);
        percent(*row);
        row = &form_.add_slider(kClutchFull, "Clutch floored at",
                                static_cast<float>(edit_.clutch_full), 10.0f, 100.0f, 5.0f);
        percent(*row);
        row = &form_.add_slider(kPedalPress, "Pedal as a button at",
                                static_cast<float>(edit_.pedal_press), 5.0f, 95.0f, 5.0f);
        percent(*row);
        row->description = "For a pedal mapped to a button: how far down it presses it";

        form_.add_header("Controls");
        for (int s = 0; s < SRC_COUNT; ++s)
        {
            std::vector<std::string> options;
            for (const Target &target : targets_)
                options.push_back(target.label);
            const int index = option_for(s);
            if (index == static_cast<int>(targets_.size()))
                options.push_back(combo_label(edit_.map[s]));
            ui::FormRow &choice =
                form_.add_choice(kSourceBase + s, source_label(s), std::move(options), index);
            choice.choice.style.wrap = true;
            if (s == SRC_GAS || s == SRC_BRAKE || s == SRC_CLUTCH)
                choice.description = "L2 or R2 press it smoothly; any other is a button";
        }
        form_.add_header("Finish");
        form_.add_action(kDone, "Done").description = "Back to the presets; changes are saved";
        form_.add_action(kUndo, "Undo changes").description =
            "Puts the preset back as it was when you opened it";
        apply_style();
        form_.focus_row(kRange, true);
    }

    void edited(int id)
    {
        const auto value = [&](int row) { return static_cast<int>(std::lround(form_.slider_value(row))); };
        switch (id)
        {
        case kRange:
            edit_.steer_range = value(id);
            break;
        case kDead:
            edit_.steer_dead = value(id);
            break;
        case kMinStick:
            edit_.min_stick = value(id);
            break;
        case kCurve:
            edit_.steer_curve = value(id);
            break;
        case kSpeed:
            edit_.steer_speed = value(id);
            break;
        case kGasFull:
            edit_.gas_full = value(id);
            break;
        case kBrakeFull:
            edit_.brake_full = value(id);
            break;
        case kClutchFull:
            edit_.clutch_full = value(id);
            break;
        case kPedalPress:
            edit_.pedal_press = value(id);
            break;
        default:
            if (id >= kSourceBase && id < kSourceBase + static_cast<int>(SRC_COUNT))
            {
                const int index = form_.choice_index(id);
                if (index < static_cast<int>(targets_.size()))
                    edit_.map[id - kSourceBase] = targets_[static_cast<std::size_t>(index)].bits;
                // The last option of a combination keeps it as it is.
            }
            else
            {
                return;
            }
        }
        dirty_ = true;
        save_in_ = kSaveDelay;
    }

    void save(wheelpad::Link &link)
    {
        dirty_ = false;
        changed_any_ = true;
        autosave_.start(link, "PUT " + std::string(edit_.name) + "\n" + format_preset(edit_));
    }

    void undo(wheelpad::Link &link)
    {
        if (!changed_any_ && !dirty_)
            return;
        dirty_ = false;
        changed_any_ = false;
        preset_defaults(&edit_, edit_.name);
        preset_parse(original_.c_str(), &edit_, nullptr, 0);
        autosave_.start(link, "PUT " + std::string(edit_.name) + "\n" + original_);
        build_editor();
        form_.focus_row(kUndo, true);
        toasts_.push(ui::StatusKind::info, "Changes undone");
    }

    void leave_editor(wheelpad::Link &link)
    {
        if (dirty_)
            save(link);
        if (changed_any_)
            toasts_.push(ui::StatusKind::success, preset_label(edit_.name) + " saved",
                         "WheelPad uses it now");
        editing_ = false;
        const std::string name = edit_.name;
        build_list();
        for (std::size_t i = 0; i < presets().size(); ++i)
        {
            if (presets()[i].name == name)
                form_.focus_row(kPresetBase + static_cast<int>(i), true);
        }
        form_.enter();
    }

    // What the steering does: stick against wheel angle, through WheelPad's own code.
    void draw_graph(ui::Painter &paint, gfx::DrawList &list, const wheelpad::Link &link) const
    {
        const ui::Theme &look = paint.theme();
        const Rect inside = paint.surface(kSide, look.radius_card, look.surface, look.outline, 1.0f);
        paint.label("STEERING", inside.x + 40.0f, inside.y + 56.0f, 19.0f, look.text_muted);
        const float half = static_cast<float>(edit_.steer_range) / 2.0f;
        const float span = std::max(half * 1.35f, 12.0f); // degrees each side shown
        const Rect plot{inside.x + 70.0f, inside.y + 100.0f, inside.w - 120.0f, 330.0f};
        list.rounded_rect(plot, 12.0f, look.surface_high.with_alpha(0.55f));
        list.line(plot.x, plot.cy(), plot.x + plot.w, plot.cy(), 2.0f, look.outline);
        list.line(plot.cx(), plot.y, plot.cx(), plot.y + plot.h, 2.0f, look.outline);
        // Full lock, each side.
        for (const float sign : {-1.0f, 1.0f})
        {
            const float x = plot.cx() + sign * half / span * plot.w * 0.5f;
            list.line(x, plot.y + 8.0f, x, plot.y + plot.h - 8.0f, 2.0f, look.accent.with_alpha(0.35f));
        }

        const auto stick_at = [&](float degrees)
        {
            wheel_input in{};
            in.steer = static_cast<std::uint16_t>(std::clamp(
                32768.0f + degrees * 65536.0f / 900.0f, 0.0f, 65535.0f));
            pad_state out{};
            wheel_map(&in, &edit_, &out);
            return (static_cast<float>(out.lx) - 128.0f) / 127.0f;
        };
        const auto point = [&](float degrees, float stick)
        {
            return std::pair<float, float>{plot.cx() + degrees / span * plot.w * 0.5f,
                                           plot.cy() - std::clamp(stick, -1.0f, 1.0f) * plot.h * 0.46f};
        };
        constexpr int kSteps = 160;
        auto previous = point(-span, stick_at(-span));
        for (int i = 1; i <= kSteps; ++i)
        {
            const float degrees = -span + 2.0f * span * static_cast<float>(i) / kSteps;
            const auto next = point(degrees, stick_at(degrees));
            list.line(previous.first, previous.second, next.first, next.second, 4.0f, look.primary);
            previous = next;
        }
        // The wheel now.
        if (link.online() && link.input().wheel)
        {
            const float degrees = std::clamp(static_cast<float>(link.input().steer) / 10.0f, -span, span);
            const auto at = point(degrees, stick_at(degrees));
            list.circle(at.first, at.second, 13.0f, look.text);
            list.circle(at.first, at.second, 7.0f, look.accent);
        }

        char text[64];
        std::snprintf(text, sizeof(text), "-%d\xC2\xB0", static_cast<int>(std::lround(span)));
        paint.body(text, plot.x, plot.y + plot.h + 34.0f, 20.0f, look.text_muted);
        std::snprintf(text, sizeof(text), "+%d\xC2\xB0", static_cast<int>(std::lround(span)));
        paint.body(text, plot.x + plot.w, plot.y + plot.h + 34.0f, 20.0f, look.text_muted,
                   gfx::Align::right);
        paint.body("wheel", plot.cx(), plot.y + plot.h + 34.0f, 20.0f, look.text_muted,
                   gfx::Align::center);
        paint.body("stick", plot.x - 14.0f, plot.y + 24.0f, 20.0f, look.text_muted, gfx::Align::right);

        float y = plot.y + plot.h + 96.0f;
        std::snprintf(text, sizeof(text), "Full lock at %d\xC2\xB0 each way", edit_.steer_range / 2);
        paint.body(text, inside.x + 40.0f, y, 26.0f, look.text);
        y += 40.0f;
        if (edit_.steer_speed > 0)
            std::snprintf(text, sizeof(text), "Quick turns add up to %d%% of stick", edit_.steer_speed);
        else
            std::snprintf(text, sizeof(text), "Quick turns add nothing");
        paint.body(text, inside.x + 40.0f, y, 23.0f, look.text_muted);
    }

    app::Context &context_;
    ui::Form form_;
    ui::Menu menu_;
    ui::Dialog dialog_;
    ui::InputPrompt prompt_;
    ui::ToastStack toasts_;
    std::vector<Target> targets_;
    float clock_ = 0.0f;
    float age_ = 0.0f;
    bool styled_ = false;
    bool reduced_ = false;
    unsigned shown_serial_ = ~0u;
    std::string shown_mode_;

    std::string chosen_;     // the preset the menu is about
    std::string copy_name_;  // the name a duplicate gets
    std::string edit_after_; // a new preset: opened in the editor once it exists
    std::string success_;
    Asking asking_ = Asking::none;
    Getting getting_ = Getting::none;
    Request change_;
    Request get_;
    Request autosave_;

    bool editing_ = false;
    wheel_preset edit_{};
    std::string original_;
    bool dirty_ = false;
    bool changed_any_ = false;
    float save_in_ = 0.0f;
};

} // namespace

std::unique_ptr<app::Concept> make_presets(app::Context &context)
{
    return std::make_unique<PresetsScreen>(context);
}

} // namespace hui::concepts
