## What this controls

A second outlet for server system messages and Echo messages: this text becomes short on-screen popups, managed by a small queue on the render layer. The data still comes from the chat stream.

## In game

Taken-over sentences no longer appear in the chat box; each popup stays up for the "Notification hold time" (500–10000 ms, default 2500 ms) and leaves with the animation. Repeated identical text merges into an x2, x3 counter instead of stacking up. When the queue exceeds "Max visible notifications" (1–8, default 3), the oldest one is dropped outright. Echo colors are fixed when a popup is queued; changing chat colors later does not retroactively recolor old popups. Popup position and edge margins are dragged in the HUD editor.

## How to tune it

| Goal | Setting |
| --- | --- |
| Use popups at all | Turn on "Enable HUD notification bar" |
| Take over server messages | Also turn on "Take over server information" |
| Pick server categories | Under "Take over server information", tick important prompts, unknown messages, basic information and help/usage messages |
| See Echo too | Also turn on "Take over Echo messages" |
| Keep them out of the way | Drop the hold time to 1500–2000 ms and "Max visible notifications" to 2 |
| Change the look | Open "Personal adjustments" for background color, popup animation, hold time, text size, max visible notifications and edge margin |

## Watch out

- Category filters are always active inside "Take over server information". Important prompts and unknown messages are taken over by default; basic information (join/leave, version, rules) and help/usage messages stay in the chat box until you tick their switches.
- Popup and chat are either/or — a taken-over sentence is not in the chat box; look for the original in the console.
- Compatible solo-zone prompts from custom servers are always detected when server messages are taken over; there is no separate switch.
- In demos and recordings, popups follow the chat display setting used for that output; when chat is hidden, popups stay out of the recording too.

## Related

- [Zen mode](qm:focus_mode)
- [Word filter](qm:block_words)
