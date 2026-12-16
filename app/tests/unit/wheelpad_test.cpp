// WheelPad app - Tests of the link to WheelPad and of the screens, against a WheelPad in memory.
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The simulated WheelPad (src/wheelpad/demo.cpp) runs WheelPad's real control
// service (payload/wheelpad_ctl.c) on the built-in presets, so what a screen
// saves is checked by the same code that checks it on the console.

#include "concept_fixture.hpp"
#include "concepts/concepts.hpp"
#include "wheelpad/link.hpp"

#include <gtest/gtest.h>

#include <string>

namespace
{

namespace wp = hui::wheelpad;
using hui::Action;
using hui::Direction;
using hui::testing::ConceptFixture;

// Every test binary run starts on a simulated WheelPad, so no test reaches for a socket.
const bool kSimulated = (wp::use_transport(wp::make_demo_transport()), true);

// Asks the simulated WheelPad directly.
wp::Reply ask(const std::string &request)
{
    wp::Link &link = wp::link();
    const unsigned ticket = link.ask(request);
    wp::Reply reply;
    EXPECT_TRUE(link.answered(ticket, &reply));
    return reply;
}

TEST(WheelpadReplies, ParsesOkErrAndSilence)
{
    EXPECT_FALSE(wp::parse_reply("").answered);
    const wp::Reply ok = wp::parse_reply("OK\nversion=3.0.0\n");
    EXPECT_TRUE(ok.answered);
    EXPECT_TRUE(ok.ok);
    EXPECT_EQ(ok.body, "version=3.0.0\n");
    const wp::Reply err = wp::parse_reply("ERR no preset gta7\n");
    EXPECT_FALSE(err.ok);
    EXPECT_EQ(err.error, "no preset gta7");
    EXPECT_EQ(wp::parse_reply("HTTP/1.1 400\r\n").error, "an answer this app does not understand");
}

TEST(WheelpadReplies, ParsesStatusInputAndList)
{
    wp::Status status;
    ASSERT_TRUE(wp::parse_status(
        "version=3.0.0\nwheel=1\ntitle=PPSA99016\npreset=mariokart\nmode=auto\nrate=250\n", &status));
    EXPECT_EQ(status.version, "3.0.0");
    EXPECT_TRUE(status.wheel);
    EXPECT_EQ(status.title, "PPSA99016");
    EXPECT_EQ(status.preset, "mariokart");
    EXPECT_EQ(status.rate, 250);

    wp::Input input;
    ASSERT_TRUE(wp::parse_input("wheel=1\nsteer=-125\ngas=50\nheld=00000200\nbuttons=00004000\nlx=60\n",
                                &input));
    EXPECT_EQ(input.steer, -125);
    EXPECT_EQ(input.gas, 50);
    EXPECT_EQ(input.held, 0x200u);
    EXPECT_EQ(input.buttons, 0x4000u);
    EXPECT_EQ(input.lx, 60);
    EXPECT_EQ(input.ly, 128); // not sent: centre

    const auto list = wp::parse_list("default\t\nmariokart\tPPSA99016,CUSA12345\n\ngta6\tPPSA38500\n");
    ASSERT_EQ(list.size(), 3u);
    EXPECT_EQ(list[0].name, "default");
    EXPECT_TRUE(list[0].titles.empty());
    ASSERT_EQ(list[1].titles.size(), 2u);
    EXPECT_EQ(list[1].titles[1], "CUSA12345");
}

TEST(WheelpadReplies, ComparesVersions)
{
    EXPECT_LT(wp::compare_versions("2.3.0", "3.0.0"), 0);
    EXPECT_LT(wp::compare_versions("3.0", "3.0.1"), 0);
    EXPECT_EQ(wp::compare_versions("3.0.0", "3.0.0"), 0);
    EXPECT_GT(wp::compare_versions("3.10.0", "3.9.9"), 0);
    EXPECT_LT(wp::compare_versions("", "1.0.0"), 0);
}

TEST(WheelpadLink, FindsTheSimulatedWheelPad)
{
    wp::use_transport(wp::make_demo_transport());
    wp::Link &link = wp::link();
    link.update(0.016f);
    link.update(0.016f);
    ASSERT_TRUE(link.online());
    EXPECT_EQ(link.status().version, wp::Link::bundled_version());
    EXPECT_EQ(link.status().title, "PPSA99016");
    EXPECT_EQ(link.status().preset, "mariokart");
    ASSERT_EQ(link.presets().size(), 3u);
    EXPECT_EQ(link.presets()[0].name, "default");

    link.want_input();
    link.update(0.016f);
    EXPECT_TRUE(link.input().wheel);
    EXPECT_GT(link.input().gas, 40);

    // A change: the preset list is asked for again.
    const unsigned before = link.presets_serial();
    const unsigned ticket = link.ask("ASSIGN CUSA00001 gta6");
    link.update(0.016f);
    wp::Reply reply;
    ASSERT_TRUE(link.answered(ticket, &reply));
    EXPECT_TRUE(reply.ok) << reply.error;
    link.update(0.016f);
    EXPECT_GT(link.presets_serial(), before);
}

class WheelpadScreens : public ConceptFixture
{
  protected:
    WheelpadScreens()
    {
        wp::use_transport(wp::make_demo_transport());
    }
};

TEST_F(WheelpadScreens, EditorSavesSteeringAsItChanges)
{
    auto screen = hui::concepts::make_presets(context_);
    screen->enter();
    send(*screen, idle(), 0.3f);
    // In use, default, gta6, mariokart: open Mario Kart's menu, then Edit.
    for (int i = 0; i < 3; ++i)
        send(*screen, nav(Direction::down), 0.05f);
    send(*screen, press(Action::confirm), 0.3f);
    send(*screen, press(Action::confirm), 0.3f);
    // The editor opens on "Full lock at": two steps right is 40 -> 60 degrees.
    send(*screen, nav(Direction::right), 0.05f);
    send(*screen, nav(Direction::right), 0.6f);

    const wp::Reply saved = ask("GET mariokart");
    ASSERT_TRUE(saved.ok) << saved.error;
    EXPECT_NE(saved.body.find("steer_range = 60\n"), std::string::npos) << saved.body;
    EXPECT_NE(saved.body.find("title = PPSA99016\n"), std::string::npos) << "its game stays";

    // Undo puts the file back.
    send(*screen, press(Action::back), 0.3f);
    const wp::Reply after = ask("GET mariokart");
    EXPECT_NE(after.body.find("steer_range = 60\n"), std::string::npos)
        << "back leaves the editor and keeps the change";
}

TEST_F(WheelpadScreens, PresetChoiceForcesAPreset)
{
    auto screen = hui::concepts::make_presets(context_);
    screen->enter();
    send(*screen, idle(), 0.3f);
    // The first row picks the preset in use: Auto, Default, GTA 6, ...
    send(*screen, nav(Direction::right), 0.05f);
    send(*screen, nav(Direction::right), 0.3f);
    wp::link().update(0.016f);
    wp::link().refresh();
    wp::link().update(0.016f);
    EXPECT_EQ(wp::link().status().mode, "gta6");
    EXPECT_EQ(wp::link().status().preset, "gta6");
}

TEST_F(WheelpadScreens, GamesGivesTheRunningGameAPreset)
{
    auto screen = hui::concepts::make_games(context_);
    screen->enter();
    send(*screen, idle(), 0.3f);
    // Focus starts on "Its preset" for PPSA99016 (Mario Kart's); the menu
    // lists gta6, mariokart, then Default: choose GTA 6.
    send(*screen, press(Action::confirm), 0.3f);
    send(*screen, press(Action::confirm), 0.3f);
    const wp::Reply list = ask("LIST");
    ASSERT_TRUE(list.ok);
    EXPECT_NE(list.body.find("gta6\tPPSA38500,PPSA99016\n"), std::string::npos) << list.body;
    EXPECT_NE(list.body.find("mariokart\t\n"), std::string::npos) << list.body;
}

} // namespace
