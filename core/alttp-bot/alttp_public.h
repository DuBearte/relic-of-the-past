#ifndef __ALTTP_PUBLIC_H__
#define __ALTTP_PUBLIC_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stdint.h>

// The game's own totals, for the bot's coverage report (ap_report.c). The host fills them from the
// game's tables. Area and room indexes are the game's (overworld area 0x00-0x7F, underworld room).
#define AP_GAME_AREAS 0x80
#define AP_GAME_ROOMS 0x140
#define AP_GAME_CHESTS_MAX 256
struct ap_game_totals {
    // The area each overworld area index belongs to (a large area's four indexes share its top-left
    // one), or 0xFF for an index that is no area.
    uint8_t area_head[AP_GAME_AREAS];
    // Rooms with their own layout in the game data.
    uint8_t room_used[AP_GAME_ROOMS];
    // Every chest in the game's chest table, in table order: its room and its index in that room.
    uint16_t chest_room[AP_GAME_CHESTS_MAX];
    uint8_t chest_slot[AP_GAME_CHESTS_MAX];
    int n_chests;
};

// A pushable block of the room Link is in (ap_blocks.c), in the game's room coordinates.
struct ap_push_block {
    uint16_t x, y;      // top-left, pixels, within the 512 px room
    uint8_t lower;      // on the lower layer (BG1)
    uint8_t pushed;     // already pushed this visit (a block moves once)
};
#define AP_PUSH_BLOCKS_MAX 16

struct ap_snes9x {
    uint8_t * (*base)(uint32_t addr);
    int (*save)(const char * filename);
    int (*load)(const char * filename);
    const char ** info_string_ptr;
    // Optional (NULL = unknown seed). The current seed's item in chest |slot| (tile - 0x58) of
    // underworld room |room|, as an alttpr receive id (the ids recv_item_map reads; 0x20 for a
    // crystal, 0x5A for an item that is not for this player), or -1 when unknown. For a dungeon
    // item, |palace| gets the dungeon it belongs to (palace index), else -1. Called with room
    // 0xFFFF it returns >= 0 when the seed's placements are available at all.
    int (*seed_chest_item)(uint16_t room, uint8_t slot, int * palace);
    // Optional (NULL = no coverage report): fill |out| with the game's totals; 0 on success.
    int (*game_totals)(struct ap_game_totals * out);
    // Optional (NULL = rooms are only mapped by walking in): build underworld room |room| into game
    // memory as if Link stood in it, call ap_map_prebuild_here, then put game memory back exactly.
    // 0 on success.
    int (*prebuild_room)(uint16_t room);
    // Optional (NULL = no block puzzles): fill |out| with the current room's pushable blocks; count.
    int (*push_blocks)(struct ap_push_block * out, int max);
};

// in ap_snes.c
void ap_init(struct ap_snes9x * emu);
// in alttp.c
void ap_tick(uint32_t frame, uint16_t * joypad);
// The bot's map memory: imported from this file on the first tick, written by ap_map_export.
#define AP_MAP_FILE "/alttp_bot_map.txt"
// Its stuck report (failed goals, counted across runs), imported and exported alongside.
#define AP_STUCK_FILE "/alttp_bot_stuck.txt"
// in ap_map.c and ap_stuck.c
void ap_map_export(const char * filename);
void ap_stuck_export(const char * filename);
// in ap_stuck.c: save a game state at the first failure of each goal, at most |max| per run
void ap_stuck_save_states(int max);
// in ap_report.c: print the run report and the coverage report (map against the game's totals)
void ap_report_print(void);
// in ap_map_nodes.c: map the room game memory currently holds (no sprites), for prebuild_room
void ap_map_prebuild_here(void);
// in ap_map_nodes.c: whether rooms next to Link's are mapped before he enters them (default on)
extern bool ap_map_prebuild_enabled;
// in ap_plan.c: go to the map node with these game ids (ap_map.h); 0, or -1 if the map lacks it
int ap_plan_goto(uint16_t game_room, uint8_t game_index, uint8_t node_type);
// The same, picking among matching transitions the one closest to map coordinate |near| along its edge
int ap_plan_goto_near(uint16_t game_room, uint8_t game_index, uint8_t node_type, int near);
// in ap_plan.c: ap_plan_goto_near for a way out of an underworld room toward room |to_room| (-1 = not given)
int ap_plan_goto_toward(uint16_t game_room, uint8_t game_index, uint8_t node_type, int near, int to_room);
// in ap_plan.c: the host picks every check (ap_plan_goto); the bot's own check goals wait
extern bool ap_plan_host_picks_checks;
extern bool ap_plan_hold_after_exit;
// in ap_plan.c: stop working on the node asked for with ap_plan_goto
void ap_plan_goto_cancel(void);
// in ap_plan.c: true while the node asked for with ap_plan_goto is not yet reached or given up
bool ap_plan_goto_active(void);
// in ap_plan.c: true while that node is the goal the bot is working on (not passed over)
bool ap_plan_goto_working(void);
// in ap_plan.c: leave manual mode and retry every goal, dropped ones included
void ap_plan_resume(void);

#ifdef __cplusplus
}
#endif

#endif
