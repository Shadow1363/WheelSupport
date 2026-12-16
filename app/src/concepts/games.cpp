// WheelPad app - Screen "Games": which preset each game gets.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A preset lists the games (title IDs) it is for; in auto, WheelPad uses the
// preset that lists the running game, else Default. This screen shows those
// lists turned around, game by game: the running game first, then every game
// that has a preset, and a way to add one by its title ID.

#include "concepts/concepts.hpp"

#include "concepts/wheel/look.hpp"
#include "core/tween.hpp"
#include "ui/components/form.hpp"
#include "ui/components/input_prompt.hpp"
#include "ui/components/menu.hpp"
#include "ui/components/toast.hpp"
#include "ui/widgets.hpp"
#include "wheelpad/shared.hpp"

#include <algorithm>
#include <cctype>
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
constexpr Rect kSide{1000.0f, kTop + 10.0f, kRight - 1000.0f, 560.0f};

enum Id
{
    kRunning = 1,
    kForRunning,
    kAdd,
    kGameBase = 100,
};

constexpr int kNoneTag = 1000; // "Default" in the preset menu
constexpr int kRemoveTag = 1001;

constexpr const char *kTechniques[] = {
    "LIST gives every preset with its games; ASSIGN moves a game to another preset",
    "A game is in one preset's list at most: assigning it removes it from the others",
    "Title IDs are four capital letters and five digits, as the console names games",
};

constexpr ui::Hint kHints[] = {
    {ui::Button::dpad, "Move"},
    {ui::Button::cross, "Choose"},
};

constexpr app::TourStep kTour[] = {
    {1.2f, 0, Direction::none, "games"},
    {0.3f, action_bit(Action::confirm), Direction::none},
    {0.6f, 0, Direction::none, "games-menu"},
    {0.4f, action_bit(Action::back), Direction::none},
};

struct Game
{
    std::string title;
    std::string preset;
};

class GamesScreen final : public app::Concept
{
  public:
    explicit GamesScreen(app::Context &context) : context_(context)
    {
        toasts_.style.theme = theme();
        toasts_.style.anchor = ui::ToastAnchor::bottom_right;
        toasts_.style.margin = 120.0f;
        prompt_.style.theme = theme();
        prompt_.style.frosted = false;
        prompt_.keyboard.style.bindings = ui::KeyboardBindings::standard();
        menu_.style.theme = theme();
        menu_.style.side = ui::MenuSide::right;
        menu_.set_bounds({0.0f, 0.0f, gfx::kVirtualWidth, gfx::kVirtualHeight});
        build();
    }

    const app::ConceptInfo &info() const override
    {
        static const app::ConceptInfo kInfo{
            "games",
            "Games",
            "Which preset each game gets in auto",
            "src/concepts/games.cpp",
            audio::SoundSet::glass,
            Color::rgb(0x4c8dff),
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
        if (link.presets_serial() != shown_serial_ || link.status().title != shown_title_)
            build();

        wheelpad::Reply reply;
        if (change_.done(link, reply))
        {
            const std::string problem = reply_problem(reply);
            if (problem.empty())
                toasts_.push(ui::StatusKind::success, success_);
            else
                toasts_.push(ui::StatusKind::warning, "Not done", problem);
        }

        if (prompt_.is_open())
        {
            if (prompt_.handle(input, feedback) == ui::Event::activated)
                typed(prompt_.text(), feedback);
        }
        else if (menu_.is_open())
        {
            if (menu_.handle(input, feedback) == ui::Event::activated)
                chose(link, menu_.items()[static_cast<std::size_t>(menu_.focus())].tag);
        }
        else if (form_.handle(input, feedback) == ui::Event::activated)
        {
            activated(link, form_.changed_id(), feedback);
        }
        form_.update(dt);
        menu_.update(dt);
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
        draw_header(paint, "Games", "Which preset each game gets", link, clock_);
        if (link.online())
        {
            form_.draw(canvas);
            draw_side(paint);
        }
        else
        {
            draw_offline_card(paint, {kMargin, kTop, 900.0f, 560.0f}, link);
        }
        draw_hints(frame.scene, context_.fonts, look, kHints);
        frame.scene.pop_opacity();
        ui::Canvas above{frame.overlay, context_.fonts, 0, clock_};
        menu_.draw(above);
        prompt_.draw(above);
        toasts_.draw(above);
    }

    std::span<const app::TourStep> tour() const override
    {
        return kTour;
    }

  private:
    void restyle()
    {
        if (styled_ && reduced_ == context_.settings.reduced_motion)
            return;
        styled_ = true;
        reduced_ = context_.settings.reduced_motion;
        ui::FormStyle style;
        style.theme = theme();
        style.reduced_motion = reduced_;
        style.label_ratio = 0.42f;
        style.compact = true;
        form_.style = style;
        form_.set_bounds(kForm);
        toasts_.style.reduced_motion = reduced_;
    }

    // Which preset lists the title, or "".
    static std::string preset_for(const std::string &title)
    {
        for (const wheelpad::PresetEntry &entry : wheelpad::link().presets())
        {
            if (std::find(entry.titles.begin(), entry.titles.end(), title) != entry.titles.end())
                return entry.name;
        }
        return {};
    }

    void build()
    {
        const wheelpad::Link &link = wheelpad::link();
        const int focus = form_.row_count() > 0 ? form_.focus_id() : 0;
        games_.clear();
        for (const wheelpad::PresetEntry &entry : link.presets())
        {
            for (const std::string &title : entry.titles)
                games_.push_back({title, entry.name});
        }
        std::sort(games_.begin(), games_.end(),
                  [](const Game &a, const Game &b) { return a.title < b.title; });

        const std::string &running = link.status().title;
        form_.clear();
        form_.add_header("Running now");
        form_.add_value(kRunning, "Game", running.empty() ? "None" : running);
        const std::string current = running.empty() ? std::string() : preset_for(running);
        ui::FormRow &use = form_.add_action(kForRunning, "Its preset");
        use.text = running.empty() ? "-" : current.empty() ? "Default" : preset_label(current);
        use.chevron = true;
        use.description = running.empty() ? "Start a game to give it a preset here"
                                           : "Choose the preset WheelPad uses for " + running;
        form_.set_disabled(kForRunning, running.empty());
        form_.add_header("Games with a preset");
        for (std::size_t i = 0; i < games_.size(); ++i)
        {
            ui::FormRow &row =
                form_.add_action(kGameBase + static_cast<int>(i), games_[i].title);
            row.text = preset_label(games_[i].preset);
            row.chevron = true;
            row.description = "Give it another preset, or take it off";
        }
        form_.add_action(kAdd, "Add a game by title ID").description =
            "Four letters and five digits, as in PPSA01234";
        restyled_bounds();
        // A game that just started takes the focus: giving it a preset is the likely next step.
        const bool started = running != shown_title_ && !running.empty();
        if (focus != 0 && form_.row(focus) != nullptr && !started)
            form_.focus_row(focus, true);
        else
            form_.focus_row(running.empty() ? kAdd : kForRunning, true);
        shown_serial_ = link.presets_serial();
        shown_title_ = running;
    }

    void restyled_bounds()
    {
        form_.set_bounds(kForm);
    }

    void draw_side(ui::Painter &paint) const
    {
        const ui::Theme &look = paint.theme();
        const Rect inside = paint.surface(kSide, look.radius_card, look.surface, look.outline, 1.0f);
        const float x = inside.x + 44.0f;
        const float width = inside.w - 88.0f;
        float y = inside.y + 64.0f;
        paint.label("HOW AUTO PICKS", x, y, 19.0f, look.text_muted);
        y += 56.0f;
        y = paragraph(paint,
                      "Each preset can list games. With the preset set to Auto, WheelPad uses "
                      "the one that lists the running game, and Default for every other game.",
                      x, y, 25.0f, width, look.text);
        y += 20.0f;
        y = paragraph(paint,
                      "A game's title ID shows on the Status screen while it runs. Games run "
                      "through an emulator have the emulator's ID.",
                      x, y, 23.0f, width, look.text_muted);
        y += 20.0f;
        char text[64];
        std::snprintf(text, sizeof(text), "%zu game%s with a preset", games_.size(),
                      games_.size() == 1 ? "" : "s");
        paint.body(text, x, y, 25.0f, look.accent);
    }

    // The menu of presets for one title.
    void open_presets(const std::string &title, bool removable, app::Feedback &feedback)
    {
        title_ = title;
        const std::string current = preset_for(title);
        std::vector<ui::MenuItem> items;
        const auto &presets = wheelpad::link().presets();
        for (std::size_t i = 0; i < presets.size(); ++i)
        {
            if (presets[i].name == "default")
                continue;
            ui::MenuItem item;
            item.label = preset_label(presets[i].name);
            item.shortcut = presets[i].name == current ? "Now" : "";
            item.tag = static_cast<int>(i);
            items.push_back(std::move(item));
        }
        ui::MenuItem none;
        none.label = "Default";
        none.shortcut = current.empty() ? "Now" : "";
        none.tag = kNoneTag;
        items.push_back(std::move(none));
        if (removable)
        {
            items.push_back({"", "", true});
            ui::MenuItem remove;
            remove.label = "Take it off";
            remove.danger = true;
            remove.tag = kRemoveTag;
            items.push_back(std::move(remove));
        }
        menu_.set_items(std::move(items));
        menu_.open({kForm.x + kForm.w - 120.0f, kTop + 120.0f, 10.0f, 10.0f}, feedback);
    }

    void activated(wheelpad::Link &link, int id, app::Feedback &feedback)
    {
        if (id == kForRunning && !link.status().title.empty())
        {
            open_presets(link.status().title, false, feedback);
        }
        else if (id == kAdd)
        {
            prompt_.style.max_length = 9;
            prompt_.style.auto_capital = true;
            prompt_.style.allow_empty = false;
            prompt_.set_title("Title ID of the game");
            prompt_.field.set_placeholder("PPSA01234");
            prompt_.open(feedback, link.status().title);
        }
        else if (id >= kGameBase && id - kGameBase < static_cast<int>(games_.size()))
        {
            open_presets(games_[static_cast<std::size_t>(id - kGameBase)].title, true, feedback);
        }
    }

    void typed(std::string text, app::Feedback &feedback)
    {
        for (char &c : text)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (!ctl_valid_title(text.c_str()))
        {
            toasts_.push(ui::StatusKind::warning, "Not a title ID",
                         "Four letters and five digits, as in PPSA01234");
            return;
        }
        open_presets(text, false, feedback);
    }

    void chose(wheelpad::Link &link, int tag)
    {
        const auto &presets = link.presets();
        if (tag == kNoneTag || tag == kRemoveTag)
        {
            success_ = title_ + (tag == kRemoveTag ? " taken off" : " uses Default");
            change_.start(link, "ASSIGN " + title_ + " none");
        }
        else if (tag >= 0 && tag < static_cast<int>(presets.size()))
        {
            const std::string &name = presets[static_cast<std::size_t>(tag)].name;
            success_ = title_ + " uses " + preset_label(name);
            change_.start(link, "ASSIGN " + title_ + " " + name);
        }
    }

    app::Context &context_;
    ui::Form form_;
    ui::Menu menu_;
    ui::InputPrompt prompt_;
    ui::ToastStack toasts_;
    std::vector<Game> games_;
    std::string title_; // the game the menu is about
    std::string success_;
    Request change_;
    float clock_ = 0.0f;
    float age_ = 0.0f;
    bool styled_ = false;
    bool reduced_ = false;
    unsigned shown_serial_ = ~0u;
    std::string shown_title_ = "?";
};

} // namespace

std::unique_ptr<app::Concept> make_games(app::Context &context)
{
    return std::make_unique<GamesScreen>(context);
}

} // namespace hui::concepts
