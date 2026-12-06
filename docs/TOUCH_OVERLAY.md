<!-- Copyright (C) 2026 WideMelon contributors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Touch overlay

The touch overlay plays DS games on one screen. The top screen fills the
window and the touchscreen appears as floating glass panels only when it is
needed. Each kind of screen has its own layout: battle commands and moves are
split into separate buttons stacked in the widescreen side band (clear of the
HP boxes), menus and the Pokédex get a card beside the action, and naming
screens get a large centred keyboard with the game dimmed behind it.

Screens are recognised from a small picture of the touchscreen, never from game
memory, so ROM hacks that move memory around work the same as the original game.
Recognition ignores overall brightness, so screens are still recognised while
they fade in or out.

## Turning it on

**View > Touch overlay > Enable touch overlay** (on by default), or right-click
the game, which also works in fullscreen. The overlay is active when:

- the OpenGL renderer is in use,
- it is the main window (extra windows keep the normal layout),
- the screen is not rotated, and
- no phone is connected as the touchscreen.

The menu says why when the overlay is enabled but inactive.

## Teaching screens

The overlay shows a generic card for screens it has not seen before. Teach it
each screen once, while that screen is on the touchscreen (right-click >
**Teach this screen as**):

1. On the overworld: **Hide (idle screen)**. After this, the overlay stays
   hidden while you walk around and appears for everything else. The
   *teach screen as Hide* hotkey does this without the menu.
2. In battle, on the command screen: **Battle: commands**.
3. On the move list: **Battle: moves**.
4. Bag and party pages in battle: **Battle: bag / party**.
5. The X menu, the Pokédex and naming screens: **Menu**, **Pokedex / summary**, **Keyboard**.

Taught screens are stored per game, so a ROM hack never shares them with its
base game. Teaching a screen also saves a picture of it in `snapshots`.
**Forget taught screens for this game** starts over. The menu shows how the
current screen is recognised (**This screen: …**).

## Controls

| Action | Mouse | Controller |
| --- | --- | --- |
| Tap a panel | Click (drag works too) | Move the cursor with the right stick, press the *tap at cursor* hotkey |
| Show or hide the overlay | Right-click > Show/hide now | *Show/hide touch overlay* hotkey |
| Teach the current screen as hidden | Right-click > Teach this screen as > Hide | *Teach screen as Hide* hotkey |

Set the hotkeys in **Config > Input and hotkeys > General hotkeys**. Suggested
for a DualShock 4: L2 for show/hide, R3 for tap at cursor. The right stick
works on any controller SDL knows (DualShock, DualSense, Xbox, Switch Pro); the
cursor fades after a few seconds, and moving the mouse hands control back to the
mouse. A touch is released automatically if the panel under it goes away.

## Options

Right-click the game (or View > Touch overlay):

- **Panel size**: Small, Medium, Large, Extra large.
- **Battle buttons side**: Right or Left (mirrors every layout).
- **Right stick moves a cursor**: turn off if the right stick is mapped to something else.

## Customising layouts

**Open overlay folder** opens:

- `overlay_layouts.defaults.json`: the built-in layouts, for reference. It is
  rewritten on every start, so do not edit it.
- `overlay_layouts.json` (create it): layout changes for every game. Copy the
  entries you want to change from the defaults file into
  `{"layouts": [ ... ]}`.
- `layouts/<GAMECODE>.json` (create it): changes for one game, for example
  `layouts/IMWE.json`. These win over `overlay_layouts.json`.
- `screens/`: taught screens, one file per game.
- `snapshots/`: touchscreen pictures, useful for measuring regions.

For each panel, `src` is the region of the 256×192 touchscreen in DS pixels;
`anchor` (`left`, `right`, `top`, `bottom`, a corner, or `center`) places it;
`dx`, `dy` and `height` are fractions of the window height; `radius` is the
corner radius; `accent` is the glow colour. Restart the game after editing. If a
file has an error, the overlay says so on screen and uses the defaults.

The default battle regions follow Pokémon Black 2's battle touchscreen. Hacks
that redraw the battle screen may need their `src` regions adjusted from a
snapshot.
