/* @layer core-game-hooks @kind native */
// Bridge between the ALttP randomizer bot (core/alttp-bot, from github.com/zbanks/alttp) and the
// game core. Upstream, the bot was linked into a patched Snes9x and given two things: a pointer
// for any SNES address, and the joypad word for each frame. This file supplies both from the
// decompiled core instead.
//
// Memory: the core keeps work RAM in g_ram with the SNES layout, so banks 7E/7F (and the low
// 8 KiB WRAM mirror in banks 00-3F) map straight onto it. The bot also reads a dozen ROM tables
// (hitboxes, entrance coordinates, overworld tile attributes). The core does not keep the ROM,
// so the host hands it over once with WasmBotSetRomFile, and LoROM addresses index that copy.
// Anything else reads as zeroes.
//
// Input: the core's input word is the SNES joypad word with its 16 bits in reverse order
// (NMI_ReadJoypads undoes it), so the filter reverses, lets the bot edit, and reverses back.
//
// The bot is off until WasmBotEnable(1). Off, BotBridge_FilterInput returns its input unchanged.
#include "game_hooks_internal.h"
#include <stdlib.h>
#include <sys/stat.h>
#include "../alttp-bot/alttp_public.h"
#include "../alttp-bot/ap_cheat.h"
#include "src/load_gfx.h"
#include "dungeon_item_ids.h"

#ifdef BOT_LAYOUT_PAD
// Determinism run (#54): an unused global that moves every later address. Kept alive by the export.
uint8 g_bot_layout_pad[BOT_LAYOUT_PAD];
extern uint8 g_bot_layout_pad_path[];
EMSCRIPTEN_KEEPALIVE
int WasmBotLayoutPad(void) { return (int)sizeof(g_bot_layout_pad) + g_bot_layout_pad[0] + g_bot_layout_pad_path[0]; }
#endif

static uint8 *g_bot_rom;
static uint32 g_bot_rom_size;
static bool g_bot_enabled;
static bool g_bot_initialized;
static uint32 g_bot_frame;
static uint32 g_bot_menu_frame;
static bool g_bot_skip_pending;
static const char *g_bot_info;
static uint8 g_bot_zeroes[0x10000];

// The bot's overworld walkability check copies the game's Overworld_GetTileAttributeAtLocation,
// reading the map16->map8 table (0F8000) and the map8->tile attribute table (0FFD94) from the ROM.
// The core runs on its own extracted copies of those tables, which need not match the ROM handed to
// the bot (a different region, or the core's own fixes), so both ranges read the core's tables:
// the bot then sees the same collision the game does.
#define BOT_MAP16_TO_MAP8 0x0f8000
#define BOT_MAP8_TO_TILEATTR 0x0ffd94
#define BOT_MAP8_TO_TILEATTR_SIZE 0x200

// The overworld hole tables (ap_snes.h over_hle_*) are read from the core's own assets, so they are
// right whichever ROM the bot was handed.
#define BOT_HOLE_POS 0x1bb800
#define BOT_HOLE_AREA 0x1bb826
#define BOT_HOLE_ENTRANCE 0x1bb84c

static uint8_t *BotCoreTable(uint32_t addr) {
  if (addr >= BOT_HOLE_POS && addr - BOT_HOLE_POS < kFallHole_Pos_SIZE)
    return (uint8_t *)kFallHole_Pos + (addr - BOT_HOLE_POS);
  if (addr >= BOT_HOLE_AREA && addr - BOT_HOLE_AREA < kFallHole_Area_SIZE)
    return (uint8_t *)kFallHole_Area + (addr - BOT_HOLE_AREA);
  if (addr >= BOT_HOLE_ENTRANCE && addr - BOT_HOLE_ENTRANCE < kFallHole_Entrances_SIZE)
    return (uint8_t *)kFallHole_Entrances + (addr - BOT_HOLE_ENTRANCE);
  if (addr >= BOT_MAP16_TO_MAP8 && addr - BOT_MAP16_TO_MAP8 < kMap16ToMap8_SIZE)
    return (uint8_t *)GetMap16toMap8Table() + (addr - BOT_MAP16_TO_MAP8);
  if (addr >= BOT_MAP8_TO_TILEATTR && addr - BOT_MAP8_TO_TILEATTR < BOT_MAP8_TO_TILEATTR_SIZE)
    return (uint8_t *)GetMap8toTileAttr() + (addr - BOT_MAP8_TO_TILEATTR);
  return NULL;
}

// The bot's ROM table addresses (ap_snes.h) are the Japan 1.0 ROM's. When the bot is handed a USA
// ROM (country byte 01 in the header), the tables that moved between the two are read at their
// USA addresses. Each range is a JP table and the distance it moved, found by locating the table's
// contents in the USA ROM (the sprite hitbox tables match zelda3's kSpriteHitbox_*, the chest table
// is the one the asset extractor reads at 01E96E, the entrance coordinates the ones it reads at
// 02CF59/02D063, and the per-area overlay table lines up with the large-area quadrants).
typedef struct BotRomShift { uint32 jp, size; int32 delta; } BotRomShift;
static const BotRomShift kBotUsaShifts[] = {
  { 0x01e96c, 168 * 3, +2 },       // dungeon_chests
  { 0x02ccbd, 0x214, +0x29c },     // entrance_ys, entrance_xs
  { 0x02eb29, 0x80 * 2, +0x29c },  // over_overlay_map16s
  { 0x06f735, 6 * 0x20, -6 },      // hitbox_x_lo .. hitbox_height
};

static bool BotRomIsUsa(void) {
  return g_bot_rom != NULL && g_bot_rom_size > 0x7fd9 && g_bot_rom[0x7fd9] == 0x01;
}

static uint32_t BotRomAddress(uint32_t addr) {
  if (!BotRomIsUsa())
    return addr;
  uint32 a = addr & 0x7fffff;
  for (size_t i = 0; i < sizeof kBotUsaShifts / sizeof kBotUsaShifts[0]; i++) {
    const BotRomShift *s = &kBotUsaShifts[i];
    if (a >= s->jp && a < s->jp + s->size)
      return (uint32_t)((int32_t)addr + s->delta);
  }
  return addr;
}

static uint8_t *BotBase(uint32_t addr) {
  addr = BotRomAddress(addr);
  uint32 bank = (addr >> 16) & 0xff;
  uint32 off = addr & 0xffff;
  uint8_t *core_table = BotCoreTable(addr & 0x7fffff);
  if (core_table != NULL)
    return core_table;
  if (bank == 0x7e || bank == 0x7f)
    return &g_ram[addr - 0x7e0000];
  if ((bank & 0x7f) < 0x40 && off < 0x2000)
    return &g_ram[off];
  if (off & 0x8000) {
    uint32 linear = (bank & 0x7f) * 0x8000 + (off & 0x7fff);
    if (g_bot_rom != NULL && linear < g_bot_rom_size)
      return &g_bot_rom[linear];
  }
  static int warned;
  if (warned < 16) {
    warned++;
    printf("[bot] unmapped read at %06x\n", addr);
  }
  return g_bot_zeroes;
}

// The bot's named snapshots: a whole game state, written through the core's own save-state code
// (a spare slot, then renamed) so loading one runs the same fix-ups as the app's Load State
// (WasmLoadState). A bare name goes to BOT_STATE_DIR/<name>.sav; a name with a slash is a path.
// Next to each state the bot's map and stuck report at that moment are written (<path>.map,
// <path>.stuck), so a run can start from the state with what the bot knew then; the bot's own
// stuck-<frame> states skip them (the run's final map serves). 0 on success.
#define BOT_STATE_DIR "/bot_states"
#define BOT_STATE_SLOT 99
#define BOT_STATE_SLOT_FILE "saves/save99.sav"
void WasmLoadState(int slot);

static void BotStatePath(char *out, size_t size, const char *name) {
  if (strchr(name, '/') != NULL) {
    snprintf(out, size, "%s", name);
  } else {
    mkdir(BOT_STATE_DIR, 0777);
    snprintf(out, size, BOT_STATE_DIR "/%s.sav", name);
  }
}

static int BotSave(const char *name) {
  char path[256], extra[272];
  BotStatePath(path, sizeof path, name);
  mkdir("saves", 0777);
  SaveLoadSlot(kSaveLoad_Save, BOT_STATE_SLOT);
  if (rename(BOT_STATE_SLOT_FILE, path) != 0)
    return -1;
  if (g_bot_initialized && strncmp(name, "stuck-", 6) != 0) {
    snprintf(extra, sizeof extra, "%s.map", path);
    ap_map_export(extra);
    snprintf(extra, sizeof extra, "%s.stuck", path);
    ap_stuck_export(extra);
  }
  printf("[bot] saved state %s\n", path);
  return 0;
}

static int BotLoad(const char *name) {
  char path[256];
  BotStatePath(path, sizeof path, name);
  FILE *in = fopen(path, "rb");
  if (in == NULL)
    return -1;
  mkdir("saves", 0777);
  FILE *out = fopen(BOT_STATE_SLOT_FILE, "wb");
  if (out == NULL) {
    fclose(in);
    return -1;
  }
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, in)) > 0)
    fwrite(buf, 1, n, out);
  fclose(in);
  fclose(out);
  WasmLoadState(BOT_STATE_SLOT);
  remove(BOT_STATE_SLOT_FILE);
  printf("[bot] loaded state %s\n", path);
  return 0;
}

// Relic's grant ids, as armed in the chest override table (item_overrides.c), translated into the
// alttpr receive ids the bot's item model was written for. Native ids (below 0x4C) are the same in
// both. The virtual families are Relic's own (upgrade_grants.c, progressive_grants.c,
// prize_grants.c, dungeon_item_ids.h, foreign_item.c); each maps to the alttpr id of the same
// kind. Only the kind matters to the bot: needed, junk, or a dungeon key.
#define BOT_SEED_CRYSTAL 0x20
#define BOT_SEED_NOT_OURS 0x5A
static int BotSeedAlttprId(int item, int *palace) {
  *palace = -1;
  if (item < 0)
    return -1;
  if (item < 0x4c)
    return item;
  if (item >= DUNGEON_ITEM_VIRT_FIRST && item <= DUNGEON_ITEM_VIRT_LAST) {
    int kind = DungeonItemKindOfId((uint8)item), pal = DungeonItemPalaceOfId((uint8)item);
    if (kind < 0 || kind >= DUNGEON_ITEM_KIND_COUNT || pal >= DUNGEON_ITEM_PALACE_COUNT)
      return -1;
    *palace = pal;
    return kDungeonItemNativeId[kind];
  }
  switch (item) {
  case 0x62: return 0x5e;  // progressive blade
  case 0x63: return 0x5f;  // progressive shield
  case 0x64: return 0x61;  // progressive gloves
  case 0x65: return 0x60;  // progressive armor
  case 0x66: return 0x64;  // progressive bow
  case 0x82: return 0x14;  // progressive ocarina
  }
  if (item >= 0x60 && item <= 0x61)
    return 0x4e;  // magic meter upgrade
  if (item >= 0x50 && item <= 0x5f)
    return 0x4c;  // bomb / arrow capacity
  if (item >= 0x67 && item <= 0x76)
    return 0x36;  // wallet: rupees
  if (item >= 0x77 && item <= 0x7a)
    return 0x4c;  // progressive capacity
  if (item >= 0x7b && item <= 0x81)
    return BOT_SEED_CRYSTAL;
  if (item >= 0xb0 && item <= 0xbf)
    return BOT_SEED_NOT_OURS;  // another world's item
  return -1;
}

static int BotSeedChestItem(uint16_t room, uint8_t slot, int *palace) {
  *palace = -1;
  if (room == 0xffff)
    return GameHook_PeekChestOverride(-1, 0);
  return BotSeedAlttprId(GameHook_PeekChestOverride(room, slot), palace);
}

// The game's totals for the bot's coverage report, from the core's own tables: overworld areas from
// the small/large area table (a large area takes four indexes: its own, +1, +8, +9), the room ids
// of the room layout table (0x000-0x127; the entries after them are blank padding, and which of the
// rest are unused is not recorded anywhere, so every id counts), and the chest table (room id, low
// 15 bits; a chest's slot is its order among that room's entries).
#define BOT_GAME_ROOMS 0x128
static int BotGameTotals(struct ap_game_totals *out) {
  memset(out->area_head, 0xff, sizeof out->area_head);
  for (int i = 0; i < AP_GAME_AREAS && i < (int)kOverworldMapIsSmall_SIZE; i++) {
    if (out->area_head[i] != 0xff)
      continue;
    out->area_head[i] = (uint8)i;
    if (!kOverworldMapIsSmall[i]) {
      static const int kParts[] = { 1, 8, 9 };
      for (int k = 0; k < 3; k++)
        if (i + kParts[k] < AP_GAME_AREAS)
          out->area_head[i + kParts[k]] = (uint8)i;
    }
  }
  memset(out->room_used, 0, sizeof out->room_used);
  int n_rooms = (int)(kDungeonRoomOffs_SIZE / sizeof(uint16));
  for (int r = 0; r < n_rooms && r < BOT_GAME_ROOMS; r++)
    out->room_used[r] = 1;
  out->n_chests = 0;
  for (uint32 i = 0; i + 3 <= kDungeonRoomChests_SIZE && out->n_chests < AP_GAME_CHESTS_MAX; i += 3) {
    uint16 room = WORD(kDungeonRoomChests[i]) & 0x7fff;
    uint8 slot = 0;
    for (int k = 0; k < out->n_chests; k++)
      slot += out->chest_room[k] == room;
    out->chest_room[out->n_chests] = room;
    out->chest_slot[out->n_chests] = slot;
    out->n_chests++;
  }
  return 0;
}

// Map a room before Link enters it (roadmap item 6): build it into WRAM with the same loader the
// navigation queries use, stand Link in its middle, let the bot map it, then restore every byte of
// WRAM, so the running game never sees it and runs stay deterministic.
static uint8 g_bot_prebuild_backup[sizeof(g_ram)];
static int BotPrebuildRoom(uint16_t room) {
  if (room >= 0x128 || !player_is_indoors)
    return -1;
  memcpy(g_bot_prebuild_backup, g_ram, sizeof(g_ram));
  NavLoadRoomIntoWram(room);
  link_x_coord = (uint16)((room & 0xf) * 0x200 + 0x100);
  link_y_coord = (uint16)((room >> 4) * 0x200 + 0x100);
  ap_map_prebuild_here();
  memcpy(g_ram, g_bot_prebuild_backup, sizeof(g_ram));
  return 0;
}

// The current room's pushable blocks: the misc objects Dungeon_LoadRoom drew from movable_block_datas
// (DrawObjects_PushableBlock). A block whose replacement state is not 0 has been pushed.
#define BOT_MOVABLE_BLOCK_TABLE_END 0x18c
static int BotPushBlocks(struct ap_push_block *out, int max) {
  int n = 0;
  for (int k = 0; k < (dung_index_of_torches_start >> 1) && n < max; k++) {
    uint16 slot = dung_object_pos_in_objdata[k];
    if (slot >= BOT_MOVABLE_BLOCK_TABLE_END || (slot & 3) != 0 || movable_block_datas[slot >> 2].room != dungeon_room_index)
      continue;
    uint16 pos = dung_object_tilemap_pos[k];
    uint16 tile = (pos & 0x1fff) >> 1;
    out[n].x = (uint16)((tile & 63) * 8);
    out[n].y = (uint16)((tile >> 6) * 8);
    out[n].lower = (pos & 0x2000) != 0;
    out[n].pushed = dung_replacement_tile_state[k] != 0;
    n++;
  }
  return n;
}

static struct ap_snes9x g_bot_emu = {
  .push_blocks = BotPushBlocks,
  .game_totals = BotGameTotals,
  .prebuild_room = BotPrebuildRoom,
  .base = BotBase,
  .seed_chest_item = BotSeedChestItem,
  .save = BotSave,
  .load = BotLoad,
  .info_string_ptr = &g_bot_info,
};

static void BotSkipIntro(void);

static uint16 Reverse16(uint16 v) {
  uint16 r = 0;
  for (int i = 0; i < 16; i++, v >>= 1)
    r = (uint16)((r << 1) | (v & 1));
  return r;
}

static bool BotInMenus(void) {
  return main_module_index == MODULE_INTRO || main_module_index == MODULE_FILE_SELECT ||
         main_module_index == MODULE_ATTRACT;
}

// Before a save is loaded, the bot (which only plays) would sit on the title screen forever. Tap
// Start through the title and the attract demo, and on file select to load the highlighted file.
// Copy, erase and name entry are left alone; the spawn choice that follows a file with progress takes
// its first entry (A). The intro skip waits for the file's own story state.
#define BOT_SNES_START 0x1000
#define BOT_SNES_A 0x0080
#define BOT_MODULE_SPAWN_SELECT 0x1b  // Module1B_SpawnSelect: "Start from Link's House / Sanctuary"
#define BOT_MODULE_LOAD_FILE 5  // Module05_LoadFile: the chosen file is in WRAM from here on

int BotBridge_FilterInput(int inputs) {
  if (!g_bot_enabled)
    return inputs;
  if (BotInMenus()) {
    g_bot_skip_pending = true;
    return (g_bot_menu_frame++ & 8) ? Reverse16(BOT_SNES_START) : 0;
  }
  if (main_module_index == BOT_MODULE_SPAWN_SELECT)
    return (g_bot_menu_frame++ & 8) ? Reverse16(BOT_SNES_A) : 0;
  if (g_bot_skip_pending && main_module_index >= BOT_MODULE_LOAD_FILE) {
    g_bot_skip_pending = false;
    BotSkipIntro();
  }
  uint16 joypad = Reverse16((uint16)inputs);
  uint8 sword_before = link_sword_type;
  ap_tick(g_bot_frame++, &joypad);
  // The bot's cheats can hand Link a sword by writing the inventory byte; the game only loads a
  // sword's graphics when one is received or an area loads, so load them here or the swing draws
  // with whatever tiles were there.
  if (link_sword_type != sword_before)
    DecompressSwordGraphics();
  return Reverse16(joypad);
}

// Load the user's ROM from the module filesystem. A copier header (512 bytes) is skipped.
EMSCRIPTEN_KEEPALIVE
int WasmBotSetRomFile(const char *path) {
  FILE *f = fopen(path, "rb");
  if (f == NULL)
    return 0;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  long skip = (size % 0x8000) == 512 ? 512 : 0;
  uint8 *buf = malloc(size - skip);
  if (buf == NULL) {
    fclose(f);
    return 0;
  }
  fseek(f, skip, SEEK_SET);
  size_t got = fread(buf, 1, size - skip, f);
  fclose(f);
  free(g_bot_rom);
  g_bot_rom = buf;
  g_bot_rom_size = (uint32)got;
  return 1;
}

// The bot was written for alttpr's Open mode, which has no rainy-night intro; the core only plays
// Standard. Enabling the bot during the intro moves the story to where Open mode starts: Zelda
// rescued (progress 2, which also ends the rain and sets the castle to its after-escape state) and
// Uncle gone from the house (flag 0x10). Uncle's own flag (0x01) stays clear, so he still waits in
// the secret passage with his item. A follower left from the intro (Zelda's telepathy, 5, or Zelda
// herself, 1) is dropped. The new state shows from the next area load.
// Behind the intro_skip cheat switch (ap_cheat.h); off, the bot plays the rainy-night intro.
static void BotSkipIntro(void) {
  if (sram_progress_indicator >= 2 || !ap_cheat_on(AP_CHEAT_INTRO_SKIP))
    return;
  ap_cheat_count(AP_CHEAT_INTRO_SKIP);
  sram_progress_indicator = 2;
  sram_progress_flags |= 0x10;
  if (follower_indicator == 1 || follower_indicator == 5)
    follower_indicator = 0;
  if (savegame_map_icons_indicator < 1)
    savegame_map_icons_indicator = 1;
  printf("[bot] skipped the intro: story set to Open mode's start\n");
}

// Turn the bot on or off. The first enable initializes it, which needs the ROM loaded first.
EMSCRIPTEN_KEEPALIVE
int WasmBotEnable(int on) {
  if (on && g_bot_rom == NULL)
    return 0;
  if (on && BotInMenus())
    g_bot_skip_pending = true;
  else if (on)
    BotSkipIntro();
  if (on && !g_bot_initialized) {
    ap_init(&g_bot_emu);
    g_bot_initialized = true;
    g_bot_frame = 0;
  } else if (on && !g_bot_enabled) {
    ap_plan_resume();  // turning the bot back on wakes it from manual mode, if it gave up
  }
  g_bot_enabled = on != 0;
  return 1;
}

// Write what the bot has learned for the host to keep: its map (every screen, node and tile it has
// seen) to AP_MAP_FILE and its stuck report (failed goals, counted across runs) to AP_STUCK_FILE.
// Each is written to a temporary file and renamed, so neither is ever half written. The next run
// imports both on its first tick. Returns 0 before the bot has run.
EMSCRIPTEN_KEEPALIVE
int WasmBotExportMemory(void) {
  if (!g_bot_initialized || g_bot_frame == 0)
    return 0;
  ap_cheat_print();
  ap_report_print();
  ap_map_export(AP_MAP_FILE ".tmp");
  ap_stuck_export(AP_STUCK_FILE ".tmp");
  return rename(AP_MAP_FILE ".tmp", AP_MAP_FILE) == 0 && rename(AP_STUCK_FILE ".tmp", AP_STUCK_FILE) == 0 ? 1 : 0;
}

// Turn one of the bot's cheats on or off by name (ap_cheat.c: health, bombs, arrows, hammer,
// gloves, lamp, sword, hookshot, teleport, intro_skip, seed_read, bigkeys, or all). 0 for an unknown name.
EMSCRIPTEN_KEEPALIVE
int WasmBotSetCheat(const char *name, int on) { return ap_cheat_set(name, on != 0) ? 1 : 0; }

// One line per cheat: its name, on or off, and how often it changed something this run.
EMSCRIPTEN_KEEPALIVE
const char *WasmBotCheatReport(void) {
  static char report[1024];
  ap_cheat_report(report, sizeof report);
  return report;
}

// The headless runner (tooling/bot-runner): run |frames| game frames on the bot's input alone, with
// nothing drawn and no wall-clock pacing. Returns the frames run.
EMSCRIPTEN_KEEPALIVE
int WasmBotRunFrames(int frames) {
  for (int i = 0; i < frames; i++)
    ZeldaRunFrame(BotBridge_FilterInput(0));
  return frames;
}

// Seed the bot's own random choices (its retry directions), so a run repeats exactly. The game's
// randomness lives in WRAM and already repeats from the same start.
EMSCRIPTEN_KEEPALIVE
void WasmBotSeed(unsigned seed) { srand(seed); }

// Frames the bot has ticked this run.
EMSCRIPTEN_KEEPALIVE
int WasmBotFrame(void) { return (int)g_bot_frame; }

// Send the bot to the map node with these game ids (ap_plan_goto). 1 on success.
EMSCRIPTEN_KEEPALIVE
int WasmBotGoTo(int room, int index, int node_type) {
  return g_bot_initialized && ap_plan_goto((uint16_t)room, (uint8_t)index, (uint8_t)node_type) == 0 ? 1 : 0;
}

// With 1 the host picks every check (WasmBotGoTo) and the bot only explores on its own.
EMSCRIPTEN_KEEPALIVE
void WasmBotSetHostPicksChecks(int on) { ap_plan_host_picks_checks = on != 0; }

// With 1, a host request that walks Link out of a dungeon is followed by a pause in the bot's own
// exploring, so it does not walk straight back in before the host's next request.
EMSCRIPTEN_KEEPALIVE
void WasmBotSetHoldAfterExit(int on) { ap_plan_hold_after_exit = on != 0; }

// WasmBotGoTo for a transition, choosing the one closest to map coordinate |near| along its edge.
EMSCRIPTEN_KEEPALIVE
int WasmBotGoToNear(int room, int index, int node_type, int near) {
  return g_bot_initialized && ap_plan_goto_near((uint16_t)room, (uint8_t)index, (uint8_t)node_type, near) == 0 ? 1 : 0;
}

// WasmBotGoToNear for a way out of an underworld room, given the room to reach (-1 = not given): a
// door or staircase known to lead there is picked whatever way it faces.
EMSCRIPTEN_KEEPALIVE
int WasmBotGoToward(int room, int index, int node_type, int near, int to_room) {
  return g_bot_initialized && ap_plan_goto_toward((uint16_t)room, (uint8_t)index, (uint8_t)node_type, near, to_room) == 0 ? 1 : 0;
}

// Stop working on the node asked for with WasmBotGoTo.
EMSCRIPTEN_KEEPALIVE
void WasmBotGoToCancel(void) { ap_plan_goto_cancel(); }

// 1 while the node asked for with WasmBotGoTo is being worked on, 2 while it is still asked for but
// the bot can't plan a way there now (it explores instead), 0 once reached or given up.
EMSCRIPTEN_KEEPALIVE
int WasmBotGoToActive(void) {
  if (ap_plan_goto_working()) return 1;
  return ap_plan_goto_active() ? 2 : 0;
}

// Where Link is, for a host planner: 0x10000 | underworld room indoors, else the overworld area.
EMSCRIPTEN_KEEPALIVE
int WasmBotWhere(void) { return player_is_indoors ? 0x10000 | dungeon_room_index : overworld_screen_index; }

// Map rooms next to Link's before he enters them (default on); see BotPrebuildRoom.
EMSCRIPTEN_KEEPALIVE
void WasmBotSetPrebuild(int on) { ap_map_prebuild_enabled = on != 0; }

// Save a state named stuck-<frame> at the first failure of each goal, at most |max| per run (0, the
// default, saves none). For the headless runner; each state is a file in BOT_STATE_DIR.
EMSCRIPTEN_KEEPALIVE
void WasmBotSaveStuckStates(int max) { ap_stuck_save_states(max); }

// Save or load a bot snapshot by name or path (see BotSave). 1 on success.
EMSCRIPTEN_KEEPALIVE
int WasmBotSaveState(const char *name) { return BotSave(name) == 0 ? 1 : 0; }

EMSCRIPTEN_KEEPALIVE
int WasmBotLoadState(const char *name) { return BotLoad(name) == 0 ? 1 : 0; }

// Where Link is and what he carries, one line, for the runner's "[bot] start:" report (a checkpoint
// is checked by it). Inventory bytes are the save's (0x7EF340 on).
EMSCRIPTEN_KEEPALIVE
const char *WasmBotStartLine(void) {
  static char line[256];
  static const struct { const char *name; uint16 at; } kItems[] = {
    { "bow", 0x340 }, { "hookshot", 0x342 }, { "bombs", 0x343 }, { "firerod", 0x345 }, { "icerod", 0x346 },
    { "lamp", 0x34a }, { "hammer", 0x34b }, { "flute", 0x34c }, { "book", 0x34e }, { "somaria", 0x350 },
    { "cape", 0x352 }, { "mirror", 0x353 }, { "gloves", 0x354 }, { "boots", 0x355 }, { "flippers", 0x356 },
    { "moonpearl", 0x357 }, { "sword", 0x359 }, { "shield", 0x35a },
  };
  int n = player_is_indoors ? snprintf(line, sizeof line, "room %x", dungeon_room_index)
                            : snprintf(line, sizeof line, "area %x", overworld_screen_index);
  n += snprintf(line + n, sizeof line - n, ", Link at %x,%x, hearts %d", link_x_coord, link_y_coord, g_ram[0xf36c] / 8);
  for (size_t i = 0; i < sizeof kItems / sizeof *kItems && n < (int)sizeof line - 16; i++) {
    uint8 v = g_ram[0xf000 + kItems[i].at];
    if (v != 0) n += snprintf(line + n, sizeof line - n, ", %s %d", kItems[i].name, v);
  }
  return line;
}

EMSCRIPTEN_KEEPALIVE
int WasmBotIsEnabled(void) { return g_bot_enabled ? 1 : 0; }

// The bot's one-line status text (what it is waiting for or doing), or an empty string.
EMSCRIPTEN_KEEPALIVE
const char *WasmBotGetInfo(void) { return g_bot_info != NULL ? g_bot_info : ""; }
