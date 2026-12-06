<!-- Copyright (C) 2026 WideMelon contributors -->
<!-- SPDX-License-Identifier: GPL-3.0-or-later -->

# Touch overlay

The touch overlay plays DS games on one screen. The top screen fills the
window and the touchscreen appears as floating glass panels only when it is
needed. Each kind of screen has its own layout: battle commands and moves are
split into separate buttons stacked in the right-hand widescreen band, menus
and the Pokédex get a card beside the action, and naming screens get a large
centred keyboard with the game dimmed behind it.

Screens are recognised from a small picture of the touchscreen, never from game
memory, so ROM hacks that move memory around work the same as the original game.

## Turning it on

**View > Touch overlay > Enable touch overlay** (on by default). The overlay needs
the OpenGL renderer.

## Teaching screens

The overlay shows a generic card for screens it has not seen before. Teach it
each screen once, while that screen is on the touchscreen:

1. On the overworld: **View > Touch overlay > Teach this screen as > Hide (idle screen)**.
   After this, the overlay stays hidden while you walk around and appears for
   everything else.
2. In battle, on the command screen: **Battle: commands**.
3. On the move list: **Battle: moves**.
4. In the X menu, the Pokédex and naming screens: **Menu**, **Pokedex / summary**, **Keyboard**.

Teaching a screen also saves a picture of it in the `snapshots` folder.
**Forget taught screens** starts over.

## Controls

| Action | Mouse | Controller |
| --- | --- | --- |
| Tap a panel | Click | Move the cursor with the right stick, press the *tap at cursor* hotkey |
| Show or hide the overlay | View > Touch overlay > Show/hide now | *Show/hide touch overlay* hotkey |

Set the hotkeys in **Config > Input and hotkeys > General hotkeys**:
*Show/hide touch overlay* (for example L2) and *Touch overlay: tap at cursor*
(for example R3 or R1). The cursor appears when the right stick moves and fades
after a few seconds; moving the mouse hands control back to the mouse.

## Customising layouts

**View > Touch overlay > Open overlay folder** opens the folder with:

- `overlay_layouts.json`: every layout and its panels. For each panel, `src` is
  the region of the 256×192 touchscreen in DS pixels; `anchor` (`left`, `right`,
  `top`, `bottom`, corners or `center`) places it; `dx`, `dy` and `height` are
  fractions of the window height; `radius` is the corner radius; `accent` is the
  glow colour. Restart after editing. Delete the file to get the defaults back.
- `overlay_screens.json`: the taught screens.
- `snapshots/`: touchscreen pictures, useful for measuring `src` regions.

The default battle regions follow Pokémon Black 2's battle touchscreen. Hacks
that redraw the battle screen may need their `src` regions adjusted from a
snapshot.
