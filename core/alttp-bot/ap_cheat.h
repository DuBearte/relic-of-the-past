#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The bot's cheats: every place it changes game state the player could not. Each has a runtime
// switch and a counter of how often it actually changed something (a write to a byte that already
// held the value does not count). The goal is to turn them all off; the counts show how far off
// that is. Switches default to the old behaviour (all on but the hookshot).

enum ap_cheat {
    AP_CHEAT_HEALTH,      // refill hearts every frame (alttp.c)
    AP_CHEAT_BOMBS,       // 10 bombs (alttp.c)
    AP_CHEAT_ARROWS,      // 10 arrows (alttp.c)
    AP_CHEAT_HAMMER,      // the hammer (alttp.c)
    AP_CHEAT_GLOVES,      // power glove (alttp.c)
    AP_CHEAT_LAMP,        // the lamp (alttp.c)
    AP_CHEAT_SWORD,       // fighter's sword when swordless (alttp.c)
    AP_CHEAT_HOOKSHOT,    // the hookshot (alttp.c); off by default
    AP_CHEAT_TELEPORT,    // move a stuck Link to a walkable spot (ap_stuck.c nudge_link)
    AP_CHEAT_INTRO_SKIP,  // jump the story to Open mode's start (game-hooks/bot_bridge.c)
    AP_CHEAT_SEED_READ,   // read the seed's chest items ahead of opening them (ap_item.c)
    AP_CHEAT_BIGKEYS,     // every dungeon's big key (alttp.c); off by default, a test switch
    _AP_CHEAT_MAX,
};

bool ap_cheat_on(enum ap_cheat cheat);
// Count one use that changed something.
void ap_cheat_count(enum ap_cheat cheat);
// If |cheat| is on and *addr != value, write value and count it. True if it wrote.
bool ap_cheat_write8(enum ap_cheat cheat, uint8_t * addr, uint8_t value);

// Switch by name ("health", "bombs", ..., or "all"). Returns false for an unknown name.
bool ap_cheat_set(const char * name, bool on);
// One line per cheat: "cheat <name> on|off <count>". Writes at most |size| bytes, always terminated.
void ap_cheat_report(char * buf, size_t size);
// Print the report to stdout with the [bot] prefix.
void ap_cheat_print(void);
