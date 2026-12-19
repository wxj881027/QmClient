## What this controls

A keyboard and mouse texture overlaid on the game view, lighting up with real key presses — an input display for stream viewers. It reads input and draws only; it never intercepts or rewrites keys.

## In game

The overlay appears online and in replays. Opening a menu or the scoreboard hides it. The regular layout checks `input_overlay.json` for changes every 0.5 seconds and keeps the last working layout if parsing fails.

## Bongo Tee

Turn on "Show inputs", then enable "Bongo Tee". This option is off by default. Your Tee sits behind a white desk that fades at the edges and looks toward the crosshair. With full motion enabled, the Tee breathes and leans slightly as you aim. Key presses and clicks move the hands and light up the controls. Replays use recorded inputs.

Leave "Skin" empty to follow the active Tee's skin and colors when switching between your player and dummy. Enter a skin name such as twinbop to keep the same appearance, or clear the field to follow the active Tee again. Expressions and gaze always follow the active Tee. With "Skin transition animation" enabled, Bongo Tee's body follows the same transition.

Use "Size" to scale the whole desk, or drag it and scroll in the HUD editor. The editor saves each layout separately. Turn off Bongo Tee to return to the regular keyboard and mouse. With key press counts enabled, the desk only labels keys you have pressed.

## How to tune it

1. Tick "Show inputs", then scale with "Keyboard size" and "Mouse size" (1–200%) separately; the mouse usually goes smaller.
2. Lower "Opacity" to calm the overlay; drag it in the HUD editor to place it, with the default leaning bottom right.
3. "Show key press counts" adds a counter on each key: you can change the key press count color, its font size (50–200%) and the prefix text ("Key press count label"); "Reset key press counts" zeroes everything.

## Watch out

- The overlay covers map and HUD, so start small before scaling up. Adjust its position in the HUD editor, then recheck after changing resolution.
- A broken layout file makes the whole overlay disappear; the log carries the input_overlay parse errors. Keep a copy before editing.
- Counts only accumulate while the window is active and you are online: switching out, the editor, chat and the console do not count, held-key repeats do not count, replays never count — and only keys declared in the layout are counted.

## Related

- [Streamer mode](qm:streamer)
- [HUD settings](tclient:hud)
