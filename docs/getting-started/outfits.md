# Outfits

New clothes for the player: a recolour of one of the game's pieces, or your own model, sold in the game's clothing shop and
worn from the wardrobe like any other piece.

## Make an outfit

**Tools > Outfit Builder...** (a mod must be open).

1. **Add item** and pick its slot (top, bottoms, hat, shoes...).
2. **Base**: the game's piece it starts from.
3. Name it, name its colour, set a price and up to three colours.
4. Optional: **Model** (a GLB fitted to the game's body - export the base first to see the fit) and **Texture**.
5. **Shop**: sold in the clothing shop. **Start**: owned from the start (no need to buy it).
6. **Build into the mod**.

The list is kept in `mods/<mod>/outfits.ini`; the command line does the same:
`legends-studio-cli --mod mods/<mod>/romfs <romfs> outfits build mods/<mod>/outfits.ini`.

## In the game

- Arceus: the clothier in Jubilife Village (Anthe) sells it; your wardrobe at home has it once bought.
- Z-A: the boutique sells it; the Outfit screen (X, then the outfit tab) has it once bought.
- Items marked **Start** are given by a small script the build writes (`lua/studio_outfits.lua`); that needs Legends Lua,
  which comes with the recomp and switches itself on for a mod with scripts.

## Limits

- Custom models need fitting to the game's skeleton; the Arceus female body's long hair can show below a helmet.
- Z-A: a custom model's files sit beside the base piece's (a folder of its own makes the game wait forever).
