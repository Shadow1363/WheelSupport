// WheelPad app - Factories of every screen in the app.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "app/concept.hpp"

#include <memory>

namespace hui::concepts
{

// One function per screen, each defined in its own file in this directory.
// To add one: write the file, declare its factory here and list it in
// registry.cpp. WheelPad's screens, in L1 / R1 order.
std::unique_ptr<app::Concept> make_status(app::Context &context);
std::unique_ptr<app::Concept> make_test(app::Context &context);
std::unique_ptr<app::Concept> make_presets(app::Context &context);
std::unique_ptr<app::Concept> make_games(app::Context &context);

} // namespace hui::concepts
