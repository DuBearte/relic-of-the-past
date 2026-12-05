#include "ap_cheat.h"
#include <stdio.h>
#include <string.h>

static const char * const cheat_names[_AP_CHEAT_MAX] = {
    [AP_CHEAT_HEALTH] = "health",
    [AP_CHEAT_BOMBS] = "bombs",
    [AP_CHEAT_ARROWS] = "arrows",
    [AP_CHEAT_HAMMER] = "hammer",
    [AP_CHEAT_GLOVES] = "gloves",
    [AP_CHEAT_LAMP] = "lamp",
    [AP_CHEAT_SWORD] = "sword",
    [AP_CHEAT_HOOKSHOT] = "hookshot",
    [AP_CHEAT_TELEPORT] = "teleport",
    [AP_CHEAT_INTRO_SKIP] = "intro_skip",
    [AP_CHEAT_SEED_READ] = "seed_read",
    [AP_CHEAT_BIGKEYS] = "bigkeys",
};

static bool cheat_on[_AP_CHEAT_MAX] = {
    [AP_CHEAT_HEALTH] = true,
    [AP_CHEAT_BOMBS] = false,  // off since roadmap 13 (#22): the bot only plans what it carries
    [AP_CHEAT_ARROWS] = false,
    [AP_CHEAT_HAMMER] = true,
    [AP_CHEAT_GLOVES] = true,
    [AP_CHEAT_LAMP] = true,
    [AP_CHEAT_SWORD] = true,
    [AP_CHEAT_HOOKSHOT] = false,  // a test switch for the hookshot hops
    [AP_CHEAT_TELEPORT] = true,
    [AP_CHEAT_INTRO_SKIP] = true,
    [AP_CHEAT_SEED_READ] = true,
    [AP_CHEAT_BIGKEYS] = false,  // a test switch: reach rooms behind big-key doors (roadmap 15 tests)
};
static unsigned long cheat_count[_AP_CHEAT_MAX];

bool
ap_cheat_on(enum ap_cheat cheat) {
    return cheat < _AP_CHEAT_MAX && cheat_on[cheat];
}

void
ap_cheat_count(enum ap_cheat cheat) {
    if (cheat < _AP_CHEAT_MAX) cheat_count[cheat]++;
}

bool
ap_cheat_write8(enum ap_cheat cheat, uint8_t * addr, uint8_t value) {
    if (!ap_cheat_on(cheat) || *addr == value) return false;
    *addr = value;
    cheat_count[cheat]++;
    return true;
}

bool
ap_cheat_set(const char * name, bool on) {
    if (name == NULL) return false;
    if (strcmp(name, "all") == 0) {
        for (int i = 0; i < _AP_CHEAT_MAX; i++) cheat_on[i] = on;
        return true;
    }
    for (int i = 0; i < _AP_CHEAT_MAX; i++) {
        if (strcmp(name, cheat_names[i]) == 0) {
            cheat_on[i] = on;
            return true;
        }
    }
    return false;
}

void
ap_cheat_report(char * buf, size_t size) {
    if (size == 0) return;
    buf[0] = '\0';
    size_t used = 0;
    for (int i = 0; i < _AP_CHEAT_MAX && used < size; i++) {
        int n = snprintf(buf + used, size - used, "cheat %-10s %-3s %lu\n",
            cheat_names[i], cheat_on[i] ? "on" : "off", cheat_count[i]);
        if (n < 0) break;
        used += (size_t) n;
    }
}

void
ap_cheat_print(void) {
    for (int i = 0; i < _AP_CHEAT_MAX; i++) {
        printf("[bot] cheat %-10s %-3s %lu\n", cheat_names[i], cheat_on[i] ? "on" : "off", cheat_count[i]);
    }
}
