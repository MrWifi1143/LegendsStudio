# Quests: the Quest Builder and the quest library

How quests are made in Legends Studio, for both games, and why it works this way. (Asked 2026-11-19: "a more
streamlined easy way to make quests".)

## What there was

Arceus already had native quests in Studio (v0.14): a request list entry (`quest_list_sub.bin`), its title and
objective labels, triggers that start / move / end it when an NPC is talked to, new message lines and markers. It is
powerful (the game's own request board, the Arc Phone list), but a quest takes many manual steps across several panels,
every step of it is a trigger edit, and it is Arceus-only: Z-A's missions are native code and its new NPCs can't be
added as scene data.

Since then the recomps gained a Lua mod API (Legends Lua, `docs/lua-api.md` in the recomp): new characters the game
makes (`npc.spawn`), talk events, the game's message window (Z-A), items, Pokémon, the party and boxes, story values,
storage per save, an overlay (drawing, menus) - the same in both games. A quest is a small state machine over those.

## The design

```
Studio: Quest Builder (a form)  ──writes──>  <mod>/lua/quests/<id>.json   (the source, read back by the Studio)
                                             <mod>/lua/quests/<id>.lua    quest.define{...}  (generated)
                                             <mod>/lua/quests.lua         the loader: includes every quest
Recomp: Legends Lua plugin  ──built in──>   lib/quest.lua  (the quest library: `quest` in every mod)
```

**The Quest Builder** (Studio, both games; Level > Quest Builder, docked beside Scripts) is one form per quest:

* **The quest**: id, title, description (shown in the offer window).
* **The giver**: a new character placed where the level view's camera looks (name, look, facing), or one another script
  already makes (a Studio NPC, by name). Arceus: the area its places are in is taken from the open area.
* **What the giver says**: offering it, accepted, not now, while it's on, handing it in, afterwards, not yet - one row
  per page of talk.
* **Steps** from templates, each with an objective (the tracker's text; empty = the library's wording) and lines:

  | kind | done when | games |
  |---|---|---|
  | talk | the player talks to a character (the giver or one of the quest's own) | both |
  | go | the player is within a radius of a place | both |
  | collect | the player walks over each of N spots (they sparkle) | both |
  | catch | more of a species in the party + boxes than when the step began | both |
  | show | the player talks to a character with a species in the party | both |
  | item | the player talks to a character with N of an item in the bag (taken) | Arceus counts the bag (`Bag:GetItemNum`); Z-A has no count reader yet: it takes the player's word |
  | battle | talking to a character starts a wild battle (an event encounter); done when it ends not lost | Arceus |
  | time | it is night (or day) | Z-A (`IsDayTime`); Arceus has no clock reader yet |
  | wait | N seconds of play | both |
  | custom | the mod's own code calls `quest.advance(id)` | both |

* **Characters**: the quest's own (made while it is on), picked as a step's "who".
* **Rewards**: items (Z-A shows the game's own "You obtained..." window), Pokémon (into the first empty box slot),
  money (Arceus: `Misc():AddGold`; Z-A: the player's money in place, the runtime's `game.work("money")`).
* **What it needs first**: a story value (Z-A `SYS_WORK_PHASE`, Arceus `WPHA_STORY`), other quests done; no Accept
  window (taken at once).
* **Arceus: the game's own request** (optional, `formats/questnative.h`, CLI `--mod <romfs dir> questnative <quest.json>
  <lua dir>`): made anew each time the quest is saved, under the same `sub_9NN` name - a copy of sub_001 with one stage
  per step (progress 1 offered, 10 x step, 10 x (steps + 1) handed back, 255 done), each stage's objective (the step's
  text, else the library's wording, wrapped at 44), the description wrapped at 58 (its outline and the request board;
  the Pokémon and money rewards said after it, "Also: Eevee (Lv. 5), 500 money."), the client, the **rewards box** (the
  items as the game's `item_add` rewards, the money a `money_add` row - the game's `quest_end` gives both; the box draws
  only items), a `poke_add` preset per reward Pokémon (`bin/pokemon/data/poke_add.bin`, `lzq_<name>_<n>`, a copy of
  `event_092`: species, form 0, level; the library adds it with the game's `poke_add` when the request is done), a
  **guidance marker** per stage (a trigger zone with no trigger, `pos_<area>_new_N`, at the giver / the step's character
  / the place / the first spot; needs the quest's area), and two events, `ev_lzq_<name>_start` / `_end` (copies of
  ev_sub001_0010 / _0030): the game's Request / COMPLETE banner (`CallMssnStart` / `CallMssnEnd` - the event waits while
  it's up), 60 frames, then `quest_start TRUE` / `quest_end TRUE`. The Lua gets `native = {id, events = true, rewards =
  true}` and each Pokémon's `preset`. Rows: the request's per-stage lists are made as long as needed
  (`QuestData::set_rows`: copies of empty template rows, then the copied request's other rows taken out).
  Learned the hard way (2026-11-22): banners called from field code never close; an event returning the frame its
  banner closed crashed the game (the banner's text fetch) - the 60 frames fix it; the editor's event code has no
  `Wait()` (raw `_G.coroutine.yield()` loops); a `poke_add` row run by `quest_end` inside the event gives nothing (the
  library runs it from the field); a text reward row with a label of ours crashed the list (only the game's own reward
  labels draw). Shiny reward Pokémon: no preset field - the library gives the Pokémon and the money then. Z-A has its
  own (its sub_quest.bin).
* **Z-A: the game's side missions** (optional, "The game's side missions"): the quest gets an entry of its own in
  `ik_event/bin/quest/sub_quest.bin` (Map > X > Side), written anew with every save (`formats/za_questbin.cpp`):
  * id `sub_0NNN` and its progress in the save's spare work `SYS_WORK_QUEST_NNN` - the pool 204..256 (but 250, a dev
    trigger's) and 301..307, works the save has already and no quest of the game uses; picked from the mod's name and
    the quest's id (so two mods rarely pick the same one; the runtime logs it when they do) and kept on later saves;
  * its number in the list (NNN), title, description (wrapped for the list's box), client (a `common/namelist` line
    labelled `sub_NNN`, the entry's msg field), rewards shown (money, items), opened from phase 30600 (the story's side
    missions) or the quest's own story value;
  * one stage per step: 10 x step with its goal (`msg_subquest_purpose_NNN_<10 x step>`: the step's objective, or the
    library's words), 10 x (steps + 1) "Return to <giver>" when it's handed in, 255 done; a stage's "done" condition
    is a value the library never sets, so the game never moves it on by itself; a step's **Map marker** (a game
    object: `npc_...`, `pos_...`, `mj_...`) gives that stage the map's guidance marker;
  * the texts in every language's `questlist_sub` / `namelist` (the quest's own words in all of them).
  The library sets the work as the quest goes and shows the game's SIDE MISSION / COMPLETE banners (lua-api.md
  "Quests"). CLI: `questgen <json> za <lua dir>` with `--mod <romfs>` and `"native": "auto"` (or `true`) in the JSON.
* **Save** writes the three files; a running game reloads its scripts within half a second. **Play here** saves and
  starts the game with the mod, the player put in front of the giver. The level view marks the giver, the
  characters, each place (with its radius) and each spot.

**The library** (`contrib/legendslua/lib/quest.lua` in the recomps, the same file in both; built into the plugin, so
quests need nothing in the mod but their own files - `include("lib/quest.lua")` returns it, and every mod has `quest`):

* `quest.define{...}` takes the table the Builder writes (or one written by hand) and runs it: the giver made in the
  world (Arceus: when the player is in its area), a **!** over a giver with a quest to take, **?** over one to hand in to.
* **Talking**: Z-A - the game's own message window (each page in the runtime's own-text labels, one coroutine of the
  game's, A between pages); Arceus - a dialogue box drawn on the overlay with the speaker's name (A for the next page;
  the player held meanwhile), as Arceus has no own-text window yet. The offer is a window (gui): the description, the
  first objective, the rewards, **Accept** / **Not now** (controller, mouse or keyboard).
* **Progress per save**: the quest's state in the mod's per-save storage (`save_<n>/lzr_moddata/<mod>.lua`, inside the
  save's own folder): not started, on (which step, collected spots, a catch's starting count, a wait's time left), ready
  to hand in, done. It follows the game's save (the mod API's version 8): held until the game saves, written at the
  save's commit - quit without saving and the quest is where the save has it, with the rewards it gave.
* **The tracker**: a panel at the top right (title, objective, n/m) and a marker - a diamond over where to go with the
  metres to it, held at the screen's edge when it is off screen; a collect step's spots sparkle when near.
* **The journal**: J on the keyboard, R + d-pad down on a controller, or `quest journal` in the console - the quests on
  now (pick one to track it) and the ones done; the tracker on / off.
* **Events** for other scripts: `quest_started`, `quest_step`, `quest_progress`, `quest_done`. Console: `quests`,
  `quest start|next|done|reset|track <id>`, `quest step <id> <n>`.

**Why Lua and not native quest data**: the same quest runs in both games; nothing in the game's data is replaced, so
quests from several mods don't collide; the steps the native data can't express (a place to reach, spots to find, a
catch) are a few lines each; and Z-A, where native quests can't be added as data, gets them too. The Arceus request
list entry keeps the native look where it is cheap.

## Limits (2026-11-19)

* Z-A: no battles from a script. (Bag counts and money: the runtime's `game.work("item:<id>")` / `game.work("money")`,
  2026-11-22.)
* Z-A native side missions: the game's guidance points only at objects of its own placement data, so the quest's own
  characters and places have no map marker (the library's diamond stays); no field objective text (the game shows
  none for side missions); the work pool holds 59 quests over all mods; completed mod side missions count in the
  list's "n/m" completed - and so possibly for the story's "complete three side missions" goal.
* Arceus: no clock reader (no time step), no own-text message window (the overlay box stands in).
* The map: neither game's map shows the quest's marker (the tracker's marker is drawn over the game).
* Z-A: a quest character made with the nearest townsperson's look (its own model's station gone, e.g. at night) once
  crashed the game in its spawn (newnpc); seen once in a test, not traced.
