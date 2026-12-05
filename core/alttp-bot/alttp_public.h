#ifndef __ALTTP_PUBLIC_H__
#define __ALTTP_PUBLIC_H__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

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
// in ap_plan.c: leave manual mode and retry every goal, dropped ones included
void ap_plan_resume(void);

#ifdef __cplusplus
}
#endif

#endif
