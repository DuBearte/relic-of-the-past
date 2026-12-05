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
// in ap_plan.c: leave manual mode and retry every goal, dropped ones included
void ap_plan_resume(void);

#ifdef __cplusplus
}
#endif

#endif
