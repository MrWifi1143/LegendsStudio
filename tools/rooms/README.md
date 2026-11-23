# Example rooms (own content)

- `mkshowcase.py <out dir>`: "Studio Cafe", the Room Builder's showcase - a 12 x 9 m cafe (wallpaper, wainscot, baseboards,
  chair rail, crown molding, ceiling beams, windows, two paintings, a counter, two tables) with procedural textures, as
  `cafe.glb` + `collision.json`. Its room file is `cafe.json` (Hotel Z's lobby door in, Hotel Z's elevator door models,
  Hotel Z chairs and teapots, two people, an item ball).
- `mkroom.py <out dir> [w d h]`: a plain 10 x 8 m test room (`room.glb` + `collision.json` + `room.json`).

Build: `python3 mkshowcase.py <dir>`, copy `cafe.json` beside it, then Tools > Room Builder (or
`legends-studio-cli --mod mods/<mod>/romfs <romfs> room <dir>/cafe.json`).
