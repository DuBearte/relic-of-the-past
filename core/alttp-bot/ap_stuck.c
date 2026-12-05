#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ap_stuck.h"
#include "ap_cheat.h"
#include "ap_report.h"
#include "ap_macro.h"
#include "ap_map.h"
#include "ap_plan.h"
#include "ap_snes.h"

#define AP_STUCK_MAX 512
#define AP_STUCK_WALK_RECENT 600 // frames: a walk that gave up this recently explains the failure
#define AP_STUCK_FORGET_AFTER 3  // runs without failing before an entry is dropped (likely fixed)

struct ap_stuck_entry {
    char goal[160];
    char task[96];
    struct xy link;
    struct xy target;
    bool has_walk;
    unsigned fails;
    unsigned runs;
    unsigned quiet_runs;  // earlier runs since it last failed; 0 once it fails this run
    bool seen_this_run;
};

static struct ap_stuck_entry entries[AP_STUCK_MAX];
static size_t n_entries;
static struct xy walk_link, walk_target;
static uint64_t walk_frame;
static bool walk_set;

// Getting loose: walks that give up with Link on the same spot, one after another, mean Link
// himself cannot move (caught on an edge, wedged into a solid tile), not that the targets are
// out of reach. Every goal would then fail in turn. After AP_UNSTICK_AFTER such walks the bot
// stops planning and tries to get loose (see ap_unstick_tick).
#define AP_UNSTICK_AFTER 3
#define AP_UNSTICK_SAME_SPOT 4   // px: failures this close count as the same spot
#define AP_UNSTICK_MOVED 12      // px: moving this far from the spot counts as loose
#define AP_UNSTICK_STEP_FRAMES 16
#define AP_UNSTICK_NUDGE_RANGE 48

static struct xy same_spot;
static int same_spot_fails;
static int unstick_frame = -1; // frame within the wiggle, or -1 when not wiggling
static int unstick_tries;

void
ap_stuck_note_walk(struct xy link, struct xy target) {
    if (same_spot_fails > 0 && XYL1DIST(link, same_spot) <= AP_UNSTICK_SAME_SPOT) {
        same_spot_fails++;
    } else {
        same_spot = link;
        same_spot_fails = 1;
    }
    walk_link = link;
    walk_target = target;
    walk_frame = ap_frame;
    walk_set = true;
}

// Tabs and newlines separate fields and lines in the file; keep them out of the text.
static void
copy_field(char * dst, size_t size, const char * src) {
    size_t i = 0;
    for (; src[i] != '\0' && i + 1 < size; i++)
        dst[i] = (src[i] == '\t' || src[i] == '\n') ? ' ' : src[i];
    dst[i] = '\0';
}

static struct ap_stuck_entry *
find_or_add(const char * goal) {
    for (size_t i = 0; i < n_entries; i++)
        if (strcmp(entries[i].goal, goal) == 0) return &entries[i];
    if (n_entries == AP_STUCK_MAX) return NULL;
    struct ap_stuck_entry * e = &entries[n_entries++];
    memset(e, 0, sizeof *e);
    copy_field(e->goal, sizeof e->goal, goal);
    return e;
}

// With ap_stuck_save_states(n), the first failure of each goal in a run saves a game state named
// stuck-<frame> (BotSave), so the spot can be replayed from that file; at most n per run. Off by
// default (the app keeps no such files).
static int stuck_states_max;

void
ap_stuck_save_states(int max) {
    stuck_states_max = max;
}

static void
save_stuck_state(const char * goal_text) {
    static int saved;
    if (saved >= stuck_states_max || ap_emu == NULL || ap_emu->save == NULL) return;
    char name[32];
    snprintf(name, sizeof name, "stuck-%08lu", (unsigned long) ap_frame);
    if (ap_emu->save(name) == 0) {
        saved++;
        LOGB("Stuck: saved state %s for goal %s", name, goal_text);
    }
}

void
ap_stuck_record(const struct ap_goal * goal, const struct ap_task * task) {
    char goal_text[160];
    snprintf(goal_text, sizeof goal_text, PRIGOAL, PRIGOALF(goal));
    struct ap_stuck_entry * e = find_or_add(goal_text);
    if (e == NULL) return;
    e->fails++;
    ap_report_goal_failed(!e->seen_this_run);
    if (!e->seen_this_run) {
        e->seen_this_run = true;
        e->runs++;
        save_stuck_state(goal_text);
    }
    e->quiet_runs = 0;
    copy_field(e->task, sizeof e->task, task != NULL ? ap_print_task(task) : "-");
    e->has_walk = walk_set && ap_frame - walk_frame < AP_STUCK_WALK_RECENT;
    if (e->has_walk) {
        e->link = walk_link;
        e->target = walk_target;
    }
}

unsigned
ap_stuck_past_runs(const struct ap_goal * goal) {
    char goal_text[160];
    snprintf(goal_text, sizeof goal_text, PRIGOAL, PRIGOALF(goal));
    for (size_t i = 0; i < n_entries; i++) {
        const struct ap_stuck_entry * e = &entries[i];
        if (strcmp(e->goal, goal_text) == 0)
            return e->runs - (e->seen_this_run ? 1 : 0);
    }
    return 0;
}

// Line format, tab separated: fails, runs, quiet runs, link, target, failing task, goal. Files
// written before the quiet-runs column have six fields.
void
ap_stuck_import(const char * filename) {
    FILE * f = fopen(filename, "r");
    if (f == NULL) return;
    char line[512];
    size_t dropped = 0;
    while (fgets(line, sizeof line, f) != NULL) {
        if (line[0] == '#' || line[0] == '\n') continue;
        char * fields[7];
        char * cursor = line;
        size_t n = 0;
        for (; n < 7 && cursor != NULL; n++) fields[n] = strsep(&cursor, "\t");
        if (n < 6) continue;
        unsigned quiet = 0;
        char ** rest = &fields[2];
        if (n == 7) {
            quiet = (unsigned) strtoul(fields[2], NULL, 10);
            rest = &fields[3];
        }
        // This is a new run: one more run without (yet) failing.
        if (++quiet >= AP_STUCK_FORGET_AFTER) {
            dropped++;
            continue;
        }
        rest[3][strcspn(rest[3], "\n")] = '\0';
        struct ap_stuck_entry * e = find_or_add(rest[3]);
        if (e == NULL) break;
        e->fails = (unsigned) strtoul(fields[0], NULL, 10);
        e->runs = (unsigned) strtoul(fields[1], NULL, 10);
        e->quiet_runs = quiet;
        unsigned lx, ly, tx, ty;
        e->has_walk = sscanf(rest[0], "%x,%x", &lx, &ly) == 2 && sscanf(rest[1], "%x,%x", &tx, &ty) == 2;
        if (e->has_walk) {
            e->link = XY(lx, ly);
            e->target = XY(tx, ty);
        }
        copy_field(e->task, sizeof e->task, rest[2]);
    }
    fclose(f);
    LOG("stuck report: %zu places carried over, %zu dropped after %d runs without failing",
        n_entries, dropped, AP_STUCK_FORGET_AFTER);
}

static int
by_fails(const void * a, const void * b) {
    const struct ap_stuck_entry * x = a;
    const struct ap_stuck_entry * y = b;
    return (y->fails > x->fails) - (y->fails < x->fails);
}

void
ap_stuck_export(const char * filename) {
    FILE * f = fopen(filename, "w");
    if (f == NULL) return;
    qsort(entries, n_entries, sizeof entries[0], by_fails);
    fprintf(f, "# ALttP bot stuck report: every goal the bot failed, most failures first.\n");
    fprintf(f, "# Entries that do not fail for %d runs in a row are dropped.\n", AP_STUCK_FORGET_AFTER);
    fprintf(f, "# fails\truns\tquiet runs\tlink (x,y)\twalking to (x,y)\tfailing task\tgoal\n");
    for (size_t i = 0; i < n_entries; i++) {
        const struct ap_stuck_entry * e = &entries[i];
        char link[24] = "-", target[24] = "-";
        if (e->has_walk) {
            snprintf(link, sizeof link, PRIXY, PRIXYF(e->link));
            snprintf(target, sizeof target, PRIXY, PRIXYF(e->target));
        }
        fprintf(f, "%u\t%u\t%u\t%s\t%s\t%s\t%s\n", e->fails, e->runs, e->quiet_runs, link, target, e->task, e->goal);
    }
    fprintf(f, "# end\n");
    fclose(f);
}

// Link's footprint (the four points ap_link_tile_attr checks) is all walkable at this spot.
static bool
spot_walkable(struct xy at, struct xy tl, struct xy br) {
    for (int dy = 0; dy <= 8; dy += 8) {
        for (int dx = 0; dx <= 8; dx += 8) {
            struct xy p = XY(at.x + dx, at.y + dy);
            if (!XYIN(p, tl, br) || !ap_map_walkable(p)) return false;
        }
    }
    return true;
}

// Last resort: move Link to the nearest walkable spot, as the bot's other cheats do with RAM.
static bool
nudge_link(struct xy link) {
    if (!ap_cheat_on(AP_CHEAT_TELEPORT)) {
        LOGB("Unstuck: teleport cheat is off; Link stays at " PRIXY, PRIXYF(link));
        return false;
    }
    struct xy tl, br;
    ap_map_bounds(&tl, &br);
    for (int r = 8; r <= AP_UNSTICK_NUDGE_RANGE; r += 4) {
        for (int dy = -r; dy <= r; dy += 4) {
            for (int dx = -r; dx <= r; dx += 4) {
                if (ABS(dx) != r && ABS(dy) != r) continue; // only the ring at distance r
                if (!spot_walkable(XY(link.x + dx, link.y + dy), tl, br)) continue;
                *(uint16_t *) (uintptr_t) ap_ram.link_x = CAST16(*ap_ram.link_x + dx);
                *(uint16_t *) (uintptr_t) ap_ram.link_y = CAST16(*ap_ram.link_y + dy);
                ap_cheat_count(AP_CHEAT_TELEPORT);
                LOGB("Unstuck: moved Link by (%d, %d) to a walkable spot", dx, dy);
                return true;
            }
        }
    }
    LOGB("Unstuck: no walkable spot within %d px of " PRIXY, AP_UNSTICK_NUDGE_RANGE, PRIXYF(link));
    return false;
}

bool
ap_unstick_tick(uint16_t * joypad) {
    static const uint16_t steps[] = {
        SNES_DOWN_MASK, SNES_LEFT_MASK, SNES_RIGHT_MASK, SNES_UP_MASK,
        SNES_DOWN_MASK | SNES_LEFT_MASK, SNES_DOWN_MASK | SNES_RIGHT_MASK,
        SNES_UP_MASK | SNES_LEFT_MASK, SNES_UP_MASK | SNES_RIGHT_MASK,
    };
    const int n_steps = (int) (sizeof steps / sizeof *steps);
    struct xy link = ap_link_xy();

    if (unstick_frame < 0) {
        if (same_spot_fails < AP_UNSTICK_AFTER) return false;
        unstick_tries++;
        unstick_frame = 0;
        LOGB("Link has not moved from " PRIXY " for %d walks; trying to get loose (try %d)",
             PRIXYF(same_spot), same_spot_fails, unstick_tries);
    }

    if (XYL1DIST(link, same_spot) > AP_UNSTICK_MOVED) {
        LOGB("Unstuck: Link got loose, now at " PRIXY, PRIXYF(link));
        same_spot_fails = 0;
        unstick_frame = -1;
        unstick_tries = 0;
        return false;
    }
    if (unstick_frame < n_steps * AP_UNSTICK_STEP_FRAMES) {
        *joypad = steps[unstick_frame++ / AP_UNSTICK_STEP_FRAMES];
        return true;
    }

    // Walking in every direction did not help.
    unstick_frame = -1;
    same_spot_fails = 0;
    if (unstick_tries >= 2) {
        nudge_link(link);
        unstick_tries = 0;
    }
    return false;
}
