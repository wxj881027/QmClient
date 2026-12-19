## What this controls

Appearance and content switches for the Dynamic Island at the top of the screen: the Enable Dynamic Island master switch, team display, system media info, the background color, plus two independent countdowns in the same card — the hook countdown and the switch countdown. Where the island sits on screen is managed by the HUD editor; this card only decides how it is drawn and what it shows.

## In game

- "Enable hook countdown": when hooking a player, a countdown ring appears at the midpoint of the hook chain, its color split into three stages by remaining time; with unlimited hooks it changes to a rainbow-flowing infinity symbol or ring.
- "Enable switch countdown": after you or your dummy step on a timed switch, it shows the remaining seconds — "Follow Tee", "Show in Dynamic Island", or both at once. Switches hit by teammates are not shown.
- "Show team": on DDRace maps while you are in a team, the island shows your team number.
- The song title and artist normally expand only for a moment after a track change; tick "Always show song title and artist" to keep them permanently visible.
- "Enable system media control" reads the Windows system media session (MPRIS on Linux); "Show system media info on HUD" decides whether the title and artist are drawn. One is the source, the other is the display, so they are not equivalent.

## How to tune it

1. To customize the look, first turn on "Enable Dynamic Island", then pick a clearly contrasting base in "Background color"; the A in the color picker is the transparency of the whole plate — at 0 even the outer shadow disappears.
2. To see the remaining switch time before committing, enable "Enable switch countdown" and then choose the position to your habit.
3. When neither countdown position is ticked, the master switch is turned off automatically; you then see no countdown — it was not a save failure.
4. Even when you only use NetEase / Spotify / LX Music, tick "Enable system media control" to read the source first, then "Show system media info on HUD"; with the source switch off, no source is read.

## Watch out

- Turning off "Enable Dynamic Island" collapses its island-only rows and keeps their values. "Show team" only affects the Dynamic Island.
- A base color too close to the map, or transparency pushed too low, turns the countdown digits and song title into an unreadable blur.
- The countdowns are hints only; they do not change the actual duration of hooks or switches.

## Related

- [Lyrics](qm:lyrics)
- [TClient HUD](tclient:hud)
