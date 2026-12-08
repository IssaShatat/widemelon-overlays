<!-- Copyright (C) 2026 WideMelon contributors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Touch screen on one screen

WideMelon can play DS games on a single screen. The top screen fills the
window, and the touch screen comes up beside the action only while a screen
needs it. There is nothing to set up: it works from the first launch and learns
the rest while you play.

## How it behaves

- **Every screen starts as a side panel.** The whole touch screen is shown at
  an even pixel scale on the right-hand side, with a thin outline and a soft
  shadow so it reads as part of the game.
- **It stays away while you walk around.** Once you have walked a couple of
  seconds in each direction (left/right and up/down) on the same touch screen,
  that screen is remembered as the exploration screen and hidden from then on.
- **You choose how any other screen looks, once.** Press the *Change this
  screen's style* button (or right-click the game) while a screen is up to step
  through the styles. The choice is remembered for that screen.

Screens are recognised from a small picture of the touch screen, never from
game memory, so ROM hacks that move memory around behave like the original
game. Recognition ignores overall brightness, so fades do not confuse it.
What is remembered is stored per game; a ROM hack never shares it with its
base game.

## Styles

| Style | What it shows |
| --- | --- |
| Side panel | The whole touch screen beside the action. The default. |
| Small corner | The whole touch screen, smaller, in the bottom corner. |
| Battle buttons | Fight, Pokémon, Bag and Run as separate buttons in a column. |
| Move buttons | The four moves and Cancel as separate buttons in a column. |
| Large, centred | A large touch screen in the middle with the game dimmed, for naming screens and anything that needs room. |
| Hidden | Nothing. Use it for screens that never need a touch. |

The button regions of *Battle buttons* and *Move buttons* follow Pokémon
Black 2's battle touch screen. A hack that redraws those screens may need the
regions adjusted; see [Customising styles](#customising-styles). The side
panel always works, whatever the game draws.

## Controls

Everything here can be put on any key or controller button in
**Config > Controls... > Zoom and touch screen**.

| Function | Keyboard | Recommended controller layout |
| --- | --- | --- |
| Zoom in (hold) | `=` | R2 |
| Zoom out (hold) | `-` | L2 |
| Reset zoom | `0` | L2 + R2 together |
| Show / hide touch screen | `T` | L3 (press the left stick) |
| Tap at the pointer | not set | R3 (press the right stick) |
| Change this screen's style | `Y` | Touchpad click |
| Hide on this screen | not set | not set |

With a mouse, click or drag on the panels. With a controller, the right stick
moves a pointer over the panels and *Tap at the pointer* touches there. The
pointer fades after a few seconds, and moving the mouse hands control back to
the mouse. A touch is released automatically if the panel under it goes away.

### Controller setup

The home page shows the connected controller. **Set up automatically** applies
the recommended layout in one click: the DS buttons in their usual places
(Circle is A, Cross is B, Triangle is X, Square is Y, L1/R1, Options is Start,
Share is Select, D-pad and left stick to move) plus the functions in the table
above. The same button is in **Config > Controls...** as *Use recommended
layout*. The controller column there shows button names (Cross, L2, ...) for
controllers SDL knows and numbers for the rest.

## Zoom

Hold *Zoom in* or *Zoom out* to move the 3D view between 50% and 200%. The
view moves smoothly while the button is held and settles on 100% when you stop
close to it. The zoom level is remembered between sessions.

**Zoom only while exploring** (on by default) returns the view to 100% whenever
a screen other than the exploration screen is up, so battles and menus always
look the way the game intended, and the zoom comes back when you return to
walking around.

Zooming out shows more of the world only where the game draws it. Games stop
drawing a little past the edge of their own view, so far zoom levels can show
empty edges or scenery appearing late. Zooming in is not limited that way.
Zoom applies to 3D drawn on the top screen; 2D layers stay as they are.

## Options

Right-click the game, or use **View > Touch screen**:

- **Show the touch screen over the game**: the main switch. Also on the home
  page.
- **Show or hide it now**: the same as the *Show / hide touch screen* button.
  A different kind of screen cancels a manual show or hide.
- **On this screen, show it as**: the style of the screen that is up now.
- **Size**: Small, Medium, Large, Extra large.
- **Side of the screen**: Right or Left.
- **Right stick moves a pointer**: turn off if the right stick is mapped to
  something else.
- **Zoom only while exploring**.
- **Advanced**: forget what was remembered for this game, save a picture of
  the touch screen, and open the overlay folder.

The touch screen is drawn over the game when the OpenGL renderer is in use, in
the main window, with no screen rotation and no phone connected as the touch
screen. The menu says so when it is switched on but cannot be shown.

## Customising styles

**Advanced > Open overlay folder** opens:

- `overlay_layouts.defaults.json`: the built-in styles, for reference. It is
  rewritten on every start, so do not edit it.
- `overlay_layouts.json` (create it): changes for every game. Copy the entries
  you want to change from the defaults file into `{"layouts": [ ... ]}`.
- `layouts/<GAMECODE>.json` (create it): changes for one game, for example
  `layouts/IMWE.json`. These win over `overlay_layouts.json`.
- `screens/`: what has been remembered, one file per game.
- `snapshots/`: touch screen pictures, useful for measuring regions.

Each style has:

- `id` and `label`: the name used in files and the name shown in the menu. An
  entry with an existing `id` replaces that style; a new `id` adds a style.
- `anchor`: `left`, `right`, `top`, `bottom`, a corner such as `bottom-right`,
  or `center`.
- `size`: how tall the whole touch screen would be, as a fraction of the window
  height. The result is snapped to half-pixel steps so the picture stays even.
- `dx`, `dy`: an offset, as fractions of the window height.
- `gap`: the space between panels, as a fraction of the window height.
- `radius`: the corner radius in pixels at 1080p.
- `dim`: darken the game behind the panels.
- `hidden`: show nothing.
- `panels`: one or more regions. `src` is `[x, y, width, height]` on the
  256×192 touch screen in DS pixels. Panels are stacked in a column in the
  order given.

Restart the game after editing. If a file has an error, a message says so on
screen and the built-in styles are used.

To fit the battle buttons to a hack: open the battle screen, use **Advanced >
Save a picture of the touch screen**, measure each button in the picture, and
put the regions in `layouts/<GAMECODE>.json` under the `battle` and
`battle_moves` ids.
