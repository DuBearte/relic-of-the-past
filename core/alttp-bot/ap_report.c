#include "ap_report.h"
#include <stdio.h>
#include <string.h>
#include "alttp_public.h"
#include "ap_macro.h"
#include "ap_map.h"
#include "ap_snes.h"

#define MODULE_DUNGEON 0x07
#define MODULE_OVERWORLD 0x09
#define MODULE_OVERWORLD_SPECIAL 0x0B
#define MODULE_GAME_OVER 0x12
#define SRAM_ROOM_CHEST_BIT 0x10
#define AP_ANCILLA_SLOTS 10
#define AP_ANCILLA_ITEM_RECEIPT 0x22
#define SPRITE_STATE_ACTIVE 0x09
#define SPRITE_STATE_DYING 0x06

static struct {
    unsigned long items;
    unsigned long damage; // in eighths of a heart
    unsigned long deaths;
    unsigned long kills;
    unsigned long goals_failed;
    unsigned long goals_failed_distinct;
    uint8_t rooms_seen[AP_GAME_ROOMS];
    uint8_t areas_seen[AP_GAME_AREAS];
    uint8_t last_health;
    uint8_t last_module;
    uint8_t last_link_state;
    uint8_t last_ancilla[AP_ANCILLA_SLOTS];
    uint8_t last_sprite_state[N_SPRITES];
    bool started;
} run;

void
ap_report_tick(void) {
    uint8_t module = *ap_ram.module_index;
    uint8_t health = *ap_ram.health_current;
    uint8_t state = *ap_ram.link_state;
    if (run.started) {
        if (health < run.last_health) {
            run.damage += run.last_health - health;
            // Say what hit Link: the nearest sprite (enemy or projectile) to where he stood.
            struct xy link = ap_link_xy();
            int best = -1, best_dist = 1 << 30;
            for (int i = 0; i < (int) N_SPRITES; i++) {
                if (ap_sprites[i].type == 0) continue;
                int d = XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br);
                if (d < best_dist) { best_dist = d; best = i; }
            }
            LOG("hit: -%u/8 heart at " PRIXY " by sprite %#x (%d px away)", run.last_health - health,
                PRIXYF(link), best >= 0 ? ap_sprites[best].type : 0, best >= 0 ? best_dist : -1);
        }
        if (module == MODULE_GAME_OVER && run.last_module != MODULE_GAME_OVER) {
            run.deaths++;
            LOG("died: death %lu at " PRIXY, run.deaths, PRIXYF(ap_link_xy()));
        }
        // Every item given to Link (chest, NPC, heart piece, small rupee chest) starts the game's
        // item-receipt effect; the hold-up pose alone misses the small items.
        for (int i = 0; i < AP_ANCILLA_SLOTS; i++) {
            if (ap_ram.ancilla_type[i] == AP_ANCILLA_ITEM_RECEIPT && run.last_ancilla[i] != AP_ANCILLA_ITEM_RECEIPT) run.items++;
        }
        // An enemy going from active to its death animation (sword, arrow, bomb or anything else).
        for (size_t i = 0; i < N_SPRITES; i++) {
            if ((ap_sprites[i].attrs & SPRITE_ATTR_ENMY) && ap_sprites[i].state == SPRITE_STATE_DYING
                    && run.last_sprite_state[i] == SPRITE_STATE_ACTIVE) run.kills++;
        }
    }
    for (size_t i = 0; i < N_SPRITES; i++) run.last_sprite_state[i] = ap_sprites[i].state;
    if (module == MODULE_DUNGEON && *ap_ram.dungeon_room < AP_GAME_ROOMS) {
        run.rooms_seen[*ap_ram.dungeon_room] = 1;
    } else if ((module == MODULE_OVERWORLD || module == MODULE_OVERWORLD_SPECIAL) && *ap_ram.overworld_index < AP_GAME_AREAS) {
        run.areas_seen[*ap_ram.overworld_index] = 1;
    }
    run.last_health = health;
    run.last_module = module;
    run.last_link_state = state;
    for (int i = 0; i < AP_ANCILLA_SLOTS; i++) run.last_ancilla[i] = ap_ram.ancilla_type[i];
    run.started = true;
}

void
ap_report_after_cheats(void) {
    run.last_health = *ap_ram.health_current;
}

void
ap_report_goal_failed(bool first_this_run) {
    run.goals_failed++;
    if (first_this_run) run.goals_failed_distinct++;
}

static int
count_set(const uint8_t * flags, size_t n) {
    int count = 0;
    for (size_t i = 0; i < n; i++) count += flags[i] != 0;
    return count;
}

// Distinct areas among |seen| (indexes), counting a large area once.
static int
count_areas(const uint8_t * seen, const struct ap_game_totals * totals) {
    uint8_t heads[AP_GAME_AREAS] = {0};
    for (int i = 0; i < AP_GAME_AREAS; i++) {
        if (seen[i] && totals->area_head[i] != 0xFF) heads[totals->area_head[i]] = 1;
    }
    return count_set(heads, AP_GAME_AREAS);
}

// What the map holds: its overworld areas (by area index), underworld rooms and chests.
struct map_coverage {
    uint8_t areas[AP_GAME_AREAS];
    uint8_t rooms[AP_GAME_ROOMS];
    uint8_t chests[AP_GAME_ROOMS][8];
};

static void
add_screen(const struct ap_screen * screen, void * ctx) {
    struct map_coverage * cov = ctx;
    if (!XYINDOORS(screen->tl)) {
        // Overworld areas are 0x200 px squares, 8 to a row; the dark world sits 0x1000 px lower.
        int area = ((screen->tl.y & 0xFFF) >> 9) * 8 + (screen->tl.x >> 9) + (screen->tl.y >= 0x1000 ? 0x40 : 0);
        if (area >= 0 && area < AP_GAME_AREAS) cov->areas[area] = 1;
        return;
    }
    if (screen->dungeon_room >= AP_GAME_ROOMS) return;
    cov->rooms[screen->dungeon_room] = 1;
    for (const struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (node->type == NODE_CHEST && node->tile_attr >= 0x58 && node->tile_attr - 0x58 < 8)
            cov->chests[screen->dungeon_room][node->tile_attr - 0x58] = 1;
    }
}

static void
print_coverage(const struct ap_game_totals * t) {
    static struct map_coverage cov;
    const struct ap_game_totals totals = *t;
    memset(&cov, 0, sizeof cov);
    ap_map_for_each_screen(add_screen, &cov);

    uint8_t all_areas[AP_GAME_AREAS];
    memset(all_areas, 1, sizeof all_areas);
    uint8_t rooms_map[AP_GAME_ROOMS] = {0}, rooms_save[AP_GAME_ROOMS] = {0};
    for (int r = 0; r < AP_GAME_ROOMS; r++) {
        if (!totals.room_used[r]) continue;
        rooms_map[r] = cov.rooms[r];
        rooms_save[r] = (ap_ram.sram_room_state[r] & 0xF) != 0;
    }
    int chests_map = 0, chests_opened = 0;
    for (int i = 0; i < totals.n_chests; i++) {
        uint16_t room = totals.chest_room[i];
        uint8_t slot = totals.chest_slot[i];
        if (room >= AP_GAME_ROOMS || slot >= 8) continue;
        chests_map += cov.chests[room][slot];
        chests_opened += (ap_ram.sram_room_state[room] & (SRAM_ROOM_CHEST_BIT << slot)) != 0;
    }
    int areas_total = count_areas(all_areas, &totals);
    int rooms_total = count_set(totals.room_used, AP_GAME_ROOMS);
    printf("[bot] coverage: overworld areas in map %d of %d\n", count_areas(cov.areas, &totals), areas_total);
    printf("[bot] coverage: underworld rooms in map %d of %d (visited in the save %d of %d)\n",
        count_set(rooms_map, AP_GAME_ROOMS), rooms_total, count_set(rooms_save, AP_GAME_ROOMS), rooms_total);
    printf("[bot] coverage: item locations (chests) in map %d of %d (opened in the save %d of %d)\n",
        chests_map, totals.n_chests, chests_opened, totals.n_chests);
}

void
ap_report_print(void) {
    static struct ap_game_totals totals;
    bool have_totals = ap_emu != NULL && ap_emu->game_totals != NULL && ap_emu->game_totals(&totals) == 0;
    printf("[bot] run: frames %lu\n", (unsigned long) ap_frame);
    printf("[bot] run: checks collected (items received) %lu\n", run.items);
    printf("[bot] run: rooms seen %d, overworld areas seen %d\n", count_set(run.rooms_seen, AP_GAME_ROOMS),
        have_totals ? count_areas(run.areas_seen, &totals) : count_set(run.areas_seen, AP_GAME_AREAS));
    printf("[bot] run: damage taken %lu.%03lu hearts, deaths %lu\n", run.damage / 8, (run.damage % 8) * 125, run.deaths);
    printf("[bot] run: enemies killed %lu\n", run.kills);
    printf("[bot] run: goals failed %lu (%lu distinct)\n", run.goals_failed, run.goals_failed_distinct);
    if (have_totals) {
        print_coverage(&totals);
    } else {
        printf("[bot] coverage: the game's totals are not available\n");
    }
}
