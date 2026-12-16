// WheelPad app - The list of screens, in switcher order.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "concepts/concepts.hpp"

namespace hui::app
{

std::span<const ConceptFactory> concept_registry()
{
    static constexpr ConceptFactory kFactories[] = {
        concepts::make_status,
        concepts::make_test,
        concepts::make_presets,
        concepts::make_games,
    };
    return kFactories;
}

} // namespace hui::app
