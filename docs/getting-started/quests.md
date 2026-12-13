# Quests

A quest with a person who gives it, steps (talk to someone, go somewhere, collect things, catch or show a Pokemon, wait
for night...), lines for each, and rewards.

## Make a quest

**Level > Quest Builder** (open a level first, so you can place people and spots where the camera looks).

1. **New quest**: an id, a title and a description.
2. **Giver**: name, look, position (**At the camera**), and their lines: offer, accept, decline, progress, done, after.
3. **Steps**: add them in order; each has a goal text and its own lines. Spots and people use the camera's position.
4. **Rewards**: items, Pokemon, money.
5. **Native**: the quest also appears in the game's own list (Arceus: Requests; Z-A: Side Missions), with the game's
   banners and markers.
6. **Play here** starts the game right there with the mod on.

The quest is saved as `mods/<mod>/lua/quests/<id>.json` and `.lua`; the recomp's built-in quest library runs it. The
command line: `legends-studio-cli --mod mods/<mod>/romfs <romfs> questgen <quest.json> za|pla mods/<mod>/lua`.

## In the game

A "!" over the giver; talk to them (A). The tracker (top right) shows the current step; R + d-pad down (or J) opens the
journal. Progress is kept in your save (written when the game saves).

## Limits

- Z-A: native side missions show on the map and minimap; the field marker is the overlay's diamond.
- Mod quests don't count for the story's own side-mission goals.
- Arceus requests show only once the story opens the request list.
