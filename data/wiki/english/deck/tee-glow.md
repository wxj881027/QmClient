## What this controls

A smooth radial outer-glow halo around a Tee's silhouette, colored by team, so sides are readable in a fight. It changes no skins and no hitboxes and only affects your own screen.

## In game

Grouped players glow in their team color (red/blue in teamplay modes); the halo fades smoothly outward from the outline without filling the interior of translucent tees.

Teamless players follow "Team 0 glow": off, their Tee's body color (falling back to the skin's main color when custom colors are off), a color picked in "Team 0 glow color", or rainbow. The rainbow hue cycles every ten seconds with a different phase per player, so a teamless crowd shows a spread of colors, not one.

Super players never glow.

With the warlist enabled and a match found, the list color is drawn instead and the team glow yields.

## How to tune it

The master switch "Team tee glow" is off by default. Turning it on reveals the live preview and controls: "Team tee glow intensity" defaults to 80% and "Team tee glow halo size" to 40%. Intensity sets how strong the halo is, size how far it spreads. The "Team 0 glow color" row appears directly beneath "Team 0 glow" when set to "Custom color".

## Watch out

Setting either intensity or halo size to 0 hides the glow while the master switch still looks on — it works, it just looks broken.

Larger halo sizes cover more pixels on screen and cost more fill rate in crowded rooms.

"Team 0 glow" set to "Off" gives teamless players no glow at all — the setting working, not a missed draw.

## Related

- [Player preview](deck:tee-identity)
- [Tee appearance](qm:skin_appearance)
