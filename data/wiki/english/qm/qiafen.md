## What this controls

Chat auto replies: when a public chat message matches keywords you set, it answers with a preset line. It only sends normal chat messages — it does not parse or execute commands and does not change server behavior.

## In game

When someone mentions a keyword in public chat, the reply appears in public chat. When several rules match at once, one is picked at random; if a single reply lists several candidates separated by |, another random roll happens, so the same keyword can get different answers.

## How to tune it

The master switch is at the top. Below it, the rule list shows each rule as a keyword title plus its reply; select a row to edit the title and reply in the input fields underneath. Use the pencil to focus the selected rule's title and the plus to add a rule. Delete a rule with its trash button. "Trigger limits" below the list holds "Reply with dummy" and "Auto reply cooldown".

- Separate trigger words with commas, semicolons or vertical bars, full-width or half-width punctuation both fine; with several words written, matching any one counts.
- "Rename + 恰" is a per-rule option: after that rule replies successfully, the character "Qia" (恰) is appended to your (or your dummy's) name; if the name already ends with it, nothing is added.
- "Mode" chooses how the keyword is matched: "Literal" treats the trigger as plain text (multiple triggers separated by punctuation), while "Regular expression" treats it as a regex and also accepts `/pattern/i` form. This is per rule because regex syntax changes the meaning of plain trigger words.
- With "Reply with dummy" on and the dummy connected, replies are sent from the dummy.
- "Auto reply cooldown" runs 0–30 seconds, default 3 seconds, shared globally: after one reply goes out, every other keyword also has to wait for the cooldown to end.

## Watch out

- Only public chat is matched; team messages, whispers and system messages never trigger, and your own messages plus anything starting with / are skipped.
- A single reply is capped at about 256 bytes and long text gets truncated; all rules together are capped at about 4096 bytes.
- Very common keywords turn into a fixed reflex; the cooldown only throttles, it cannot stop a reply every single time.
- Trigger and reply must both be filled; a rule with either side missing does nothing, and the panel shows a red hint.

## Related

- [Auto reply](tclient:auto-reply)
- [Block words](qm:block_words)
