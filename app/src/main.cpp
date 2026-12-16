/*
 * WheelPad app - opening it starts the bundled wheelpad.elf (a Logitech G29 as a virtual
 * DualSense) through the console's ELF loader, then shows whether that worked.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The screen is drawn once. WheelPad runs as its own process, so closing the app from the
 * PS button leaves it running; opening the app again restarts it (a new copy replaces the
 * old one).
 */

#include "demo_renderer.hpp"
#include "launcher.h"

#include <array>
#include <string_view>

namespace
{
using ps5::demo::Canvas;
using ps5::demo::Color;

constexpr std::string_view version = "VERSION 2.3.0";
constexpr const char *payload_path = "/app0/assets/wheelpad.elf";
constexpr int loader_port = 9021;

struct Line
{
    std::string_view text;
    Color color;
};

struct Screen
{
    std::string_view status;
    Color status_color;
    std::array<Line, 7> lines;
};

constexpr Screen running{
    "WHEELPAD IS RUNNING",
    Color::green,
    {{
        {"1. SET THE G29 SWITCH TO PS4 AND PLUG IN ITS USB CABLE.", Color::white},
        {"2. WHEN G29 CONNECTED SHOWS UP PRESS CROSS ON THE WHEEL.", Color::white},
        {"3. START A GAME. ITS PRESET LOADS BY ITSELF.", Color::white},
        {"YOU CAN CLOSE THIS APP NOW. WHEELPAD KEEPS RUNNING.", Color::cyan},
        {"PRESETS: /DATA/WHEELPROBE/PRESETS", Color::grey},
        {"OPEN THIS APP AGAIN TO RESTART WHEELPAD.", Color::grey},
        {"TO STOP IT CREATE THE FILE /DATA/WHEELPROBE/STOP", Color::grey},
    }},
};

constexpr Screen reinstall(std::string_view problem)
{
    return {"WHEELPAD DID NOT START",
            Color::red,
            {{{problem, Color::white}, {"INSTALL THE WHEELPAD ZIP AGAIN.", Color::white}}}};
}

constexpr Screen no_loader{
    "WHEELPAD DID NOT START",
    Color::red,
    {{
        {"NO ELF LOADER ANSWERED ON PORT 9021.", Color::white},
        {"START ETAHEN OR ANOTHER ELF LOADER", Color::white},
        {"THEN OPEN WHEELPAD AGAIN.", Color::white},
    }},
};

constexpr Screen send_failed{
    "WHEELPAD DID NOT START",
    Color::red,
    {{
        {"THE ELF LOADER CLOSED THE CONNECTION EARLY.", Color::white},
        {"CLOSE THIS APP AND OPEN IT AGAIN.", Color::white},
    }},
};

const Screen *shown = &running;

void draw_screen(Canvas &canvas) noexcept
{
    canvas.clear(Color::background);
    canvas.text(120, 90, "WHEELPAD", 14, Color::white);
    canvas.text(120, 230, "LOGITECH G29 AS A DUALSENSE IN EVERY GAME", 5, Color::grey);
    canvas.text(1800 - 30 * static_cast<unsigned>(version.size()), 230, version, 5, Color::grey);
    canvas.rectangle(120, 300, 1680, 6, Color::white);
    canvas.text(120, 360, shown->status, 8, shown->status_color);

    unsigned y = 480;
    for (const Line &line : shown->lines)
    {
        if (line.text.empty())
            continue;
        canvas.text(120, y, line.text, 5, line.color);
        y += 70;
    }
}
} // namespace

int main()
{
    const launch_result result = launch_payload(payload_path, loader_port);
    static const Screen missing = reinstall("THIS APP IS MISSING ASSETS/WHEELPAD.ELF.");
    static const Screen damaged = reinstall("ASSETS/WHEELPAD.ELF IS DAMAGED.");
    switch (result)
    {
    case LAUNCH_OK:
        shown = &running;
        break;
    case LAUNCH_NO_PAYLOAD:
        shown = &missing;
        break;
    case LAUNCH_BAD_PAYLOAD:
        shown = &damaged;
        break;
    case LAUNCH_NO_LOADER:
        shown = &no_loader;
        break;
    case LAUNCH_SEND_FAILED:
        shown = &send_failed;
        break;
    }
    ps5::demo::run(draw_screen, result == LAUNCH_OK ? "WheelPad started" : "WheelPad did not start");
}
