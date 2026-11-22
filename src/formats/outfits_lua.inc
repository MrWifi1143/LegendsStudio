// (generated from tools/outfits/studio_outfits.lua: the start-owned grant script template; keep the two in step)
R"LUA(-- Legends Studio Outfit Builder: this mod's clothes owned from the start (written by Studio's Outfit Builder - edits
-- here are overwritten by its next build). Runs on Legends Lua (the recomp's plugin, switched on in the start screen).
-- The game keeps what the player owns in its own object while playing (the save's blocks are only written from it when
-- the game saves), so the items are put there, every few seconds: a loaded save or a new game gets them as well.
--   Arceus 1.1.1: the dress-up unlock object (vtables 0x70040f0e40 / 0x70040f0e88): from +0x20 one u8 per item index
--   (1 owned) for hats 200, tops 200, bottoms 200, dresses 100 (+4), shoes 200, glasses 100 - the save's
--   KFashionUnlocked* blocks (which store 2 for owned).
--   Z-A 2.0.2: the owned-items object (vtables 0x7003d5a228 / 0x7003d5a278): +0x20 one array of {u32 id, u32 flags}
--   records, each kind a range of it (overall 0, legwear 3000, shoes 3700, gloves 4100, bag 4300, hats 4500, glasses
--   5400, earrings 5700, bottoms 6000, tops 11300) - an item is owned by a record {id, 0x11} in its kind's range.
local GAME = "@GAME@"     -- "pla" / "za"
local GRANTS = {          -- {kind, index (Arceus) / item id (Z-A)}
@GRANTS@
}

local HEAP_LO, HEAP_HI = 0x7240000000, 0x7400000000

-- ---- Arceus
local PLA_VT1, PLA_VT2 = 0x70040f0e40, 0x70040f0e88
local PLA_AT = {hat = 0, top = 200, bottom = 400, overall = 600, shoes = 704, glasses = 904}
local PLA_N = {hat = 200, top = 200, bottom = 200, overall = 100, shoes = 200, glasses = 100}
local pla_obj
local function pla_find()
  if pla_obj and mem.u64(pla_obj) == PLA_VT1 and mem.u64(pla_obj + 8) == PLA_VT2 then return pla_obj end
  pla_obj = nil
  local r = mem.find(HEAP_LO, HEAP_HI, string.pack("<I8I8", PLA_VT1, PLA_VT2), 2) or {}
  if #r == 1 then pla_obj = r[1] end
  return pla_obj
end
local function grant_pla(g)
  local o = pla_find()
  local at, n = PLA_AT[g[1]], PLA_N[g[1]]
  if not o or not at or g[2] >= n then return false end
  local a = o + 0x20 + at + g[2]
  if mem.u8(a) == 0 then mem.w8(a, 1); return true end
  return false
end

-- ---- Z-A
@ZA@

local function check()
  local n = 0
  for _, g in ipairs(GRANTS) do
    local ok = false
    if GAME == "pla" then ok = grant_pla(g) elseif grant_za then ok = grant_za(g) end
    if ok then n = n + 1 end
  end
  if n > 0 then (log or print)(string.format("[studio outfits] %d item(s) given", n)) end
end

if timer and timer.every then timer.every(3, check)
else  -- (an older Legends Lua: its frame callback, every 180 frames)
  local f = 0
  on_frame(function() f = f + 1 if f % 180 == 0 then check() end end)
end
)LUA"
