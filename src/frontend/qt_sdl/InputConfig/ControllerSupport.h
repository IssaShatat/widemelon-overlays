// Controller names and the recommended controller layout.
// Copyright (C) 2026 WideMelon contributors
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <map>
#include <string>

#include <QString>

#include <SDL2/SDL.h>

class EmuInstance;

namespace ControllerSupport
{

// Describes a joystick mapping value the way the controller labels it
// ("Cross", "L2", "D-pad up") when SDL knows the controller, and falls back
// to "Button 3" / "Axis 2 +" when it does not.
QString describeMapping(int mapping, SDL_GameController* pad);

// The connected controller's name, or an empty string when there is none.
QString controllerName(EmuInstance* instance);

// True when at least one DS button is mapped to the controller.
bool hasControllerMappings(EmuInstance* instance);

// The recommended layout for the given controller, keyed by config name
// ("A", "Left", "HK_ZoomIn", ...). Empty when SDL has no mapping for it.
// DS buttons sit where they do on a DS; the mod functions go on the buttons a
// DS does not have:
//   L2 / R2      zoom out / zoom in (both together: reset)
//   L3           show or hide the touch screen
//   R3           tap at the pointer
//   touchpad     change this screen's style (PlayStation controllers)
std::map<std::string, int> recommendedLayout(SDL_GameController* pad);

// Writes the recommended layout to the instance's config and reloads input.
// Returns false when there is no controller SDL can describe.
bool applyRecommendedLayout(EmuInstance* instance);

}
