#include "ap_plan.h"
#include "ap_blocks.h"
#include "ap_stuck.h"

#define AP_PATH_MAX_STEPS 1024
#define AP_PLAN_MAX_PASSES 256
#define AP_CHEST_MAX_FRAMES 300
#define AP_PAST_FAIL_PENALTY 3000
#define AP_KILL_PATH_RETRY_FRAMES 60
#define AP_MANTLE_PUSH_TURNS 900   // the slide takes about 290 frames of pushing
#define AP_LEVER_PULL_TURNS 480
#define AP_LEVER_CYCLE 60          // walk up into the lever for a third of it, then pull
// How long a boss-room fight waits for a boss (or heart container) to show up (roadmap 15, #24).
#define AP_BOSS_WAIT_FRAMES 600 // a fight keeps trying to path to its enemy this long
#define AP_PAST_FAIL_MAX_RUNS 3
// With the seed's placements known (ap_item_seed_active), every goal but a chest holding a needed
// item is pushed back by AP_SEED_NEEDED_LEAD, and a chest holding junk by AP_SEED_JUNK_PENALTY more.
#define AP_SEED_NEEDED_LEAD 3000
#define AP_SEED_JUNK_PENALTY 3000
#include "ap_item.h"
#include "ap_map.h"
#include "ap_snes.h"
#include <limits.h>

#define GOAL_SCORE_UNSATISFIABLE    (INT_MAX-1)
#define GOAL_SCORE_GT_LIMIT         (INT_MAX)
#define GOAL_SCORE_COMPLETE         (-2)
#define AP_BOMB_STEP_BACK_FRAMES 20
#define AP_BOMB_FUSE_FRAMES 300
static int ap_goal_score(struct ap_goal * goal, int max_cost);

const char * const ap_goal_type_names[] = {
#define X(type) [CONCAT(GOAL_, type)] = #type,
AP_GOAL_TYPE_LIST
#undef X
};

const char * const ap_task_type_names[] = {
#define X(type) [CONCAT(TASK_, type)] = #type,
AP_TASK_TYPE_LIST
#undef X
};

static struct ap_goal _ap_goal_list = {.next = &_ap_goal_list, .prev = &_ap_goal_list};
struct ap_goal * ap_goal_list = &_ap_goal_list;
static struct ap_goal * ap_active_goal = NULL;
// The goal the host asked for (ap_plan_goto): taken ahead of the rest while it can be scored.
static struct ap_goal * ap_forced_goal = NULL;
// Frame until which the bot leaves its own explore goals alone: the host just walked Link out of a
// dungeon, and the nearest unexplored way is often the dungeon's door; walking back in before the
// host's next request undoes the step (#171). Cleared by the host's next request.
static uint64_t ap_hold_explore_until = 0;
#define AP_HOLD_EXPLORE_FRAMES 900
// With a host planner (roadmap item 9) the bot does not pick checks itself: its own chest, NPC and
// item goals wait, and only exploring, pickups and scripts remain as its fallback.
bool ap_plan_host_picks_checks = false;
// Set by the host before a request out of a dungeon it has written off (no check of it left to go
// for): once Link is out, the bot leaves its own explore goals alone for a while (#171).
bool ap_plan_hold_after_exit = false;
static struct ap_task _ap_task_list = {.next = &_ap_task_list, .prev = &_ap_task_list};
struct ap_task * ap_task_list = &_ap_task_list;
static bool ap_new_goals = true;

// Goals dropped after repeated failures. They are not gone for good: when nothing else is left,
// they are put back (up to AP_GOAL_RETRY_ROUNDS times) since a failure is often a one-off (an enemy
// in the way, a bad approach) rather than a real block.
static struct ap_goal _ap_goal_dropped = {.next = &_ap_goal_dropped, .prev = &_ap_goal_dropped};
#define AP_GOAL_RETRY_ROUNDS 3
static int ap_goal_retry_round;

static int ap_goal_count[_GOAL_TYPE_MAX];
static int ap_goal_completed[_GOAL_TYPE_MAX];

// A goal to walk up to someone who then follows Link (Zelda in her cell), rather than a check.
static bool
goal_is_follower(const struct ap_goal * goal) {
    return goal->type == GOAL_NPC && goal->node != NULL && goal->node->sprite_type == 0x76;
}

static bool
goal_is_push(const struct ap_goal * goal) {
    return goal->type == GOAL_SCRIPT && goal->node != NULL && goal->node->script->type == SCRIPT_PUSH;
}

static bool
goal_is_pull(const struct ap_goal * goal) {
    return goal->type == GOAL_SCRIPT && goal->node != NULL && goal->node->script->type == SCRIPT_PULL;
}

// A check the host picks (ap_plan_host_picks_checks): the bot leaves it alone until it is asked for.
// Fetching a follower is not a check, so the host never asks for it and the bot does it itself.
static bool
goal_waits_for_host(const struct ap_goal * goal) {
    return ap_plan_host_picks_checks && goal != ap_forced_goal && !goal_is_follower(goal) &&
        (goal->type == GOAL_CHEST || goal->type == GOAL_NPC || goal->type == GOAL_ITEM);
}

// Make a node's goal again after it was completed. One that is still listed, or was given up on,
// is left as it is.
void
ap_goal_renew(enum ap_goal_type type, struct ap_node * node)
{
    for (struct ap_goal * goal = _ap_goal_dropped.next; goal != &_ap_goal_dropped; goal = goal->next) {
        if (goal->type == type && goal->node == node)
            return;
    }
    struct ap_goal * goal = ap_goal_add(type, node);
    if (goal != NULL)
        LOGB("Goal made again: " PRIGOAL, PRIGOALF(goal));
}

void
ap_print_goals(bool no_limit)
{
    FILE * f = fopen("goals.txt", "w+");
    assert(f != NULL);
    fprintf(f, "Goal list: (current index=%#x)\n", XYMAPSCREEN(ap_link_xy()));
    int max_score = GOAL_SCORE_GT_LIMIT;
    for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
        // A follower to fetch (or a mantle to push with her) is never cut off by a nearer goal's score: she is fetched first when
        // Link is in her room (ap_goal_evaluate), however the other goals score.
        int score = ap_goal_score(goal, goal_is_follower(goal) || goal_is_push(goal) ? GOAL_SCORE_GT_LIMIT : max_score);
        goal->last_score = score;
        char score_str[16];
        if (score == GOAL_SCORE_COMPLETE) {
            snprintf(score_str, sizeof(score_str), TERM_GREEN("compl"));
        } else if (score == GOAL_SCORE_UNSATISFIABLE) {
            snprintf(score_str, sizeof(score_str), TERM_RED("unsat"));
        } else if (score == GOAL_SCORE_GT_LIMIT) {
            snprintf(score_str, sizeof(score_str), TERM_BLUE("limit"));
        } else {
            // A goal that waits for the host must not set the limit: it would hide every goal
            // that scores worse, and then nothing is left once it is passed over.
            if (!no_limit && !goal_waits_for_host(goal)) {
                max_score = MIN(score, max_score);
            }
            snprintf(score_str, sizeof(score_str), TERM_BLUE("%5d"), score);
        }
        fprintf(f, "    " TERM_BOLD("*") " %s " PRIGOAL, score_str, PRIGOALF(goal));
        if (goal->type == GOAL_EXPLORE) {
            if (goal->node != NULL && goal->node->adjacent_node != NULL) {
                fprintf(f, " to %s %p", goal->node->adjacent_node->name, goal->node);
            } else {
                fprintf(f, " to umapped %p", goal->node);
            }
        } else {
            if (goal->node != NULL && goal->node->screen != NULL) {
                fprintf(f, " on %s", goal->node->screen->name);
            }
        }
        fprintf(f, " Needs: %s", ap_req_print(&goal->req));
        fprintf(f, "\n");
    }
    fprintf(f, "\n");
    fprintf(f, "Stats: ");
    for (int i = 0; i < _GOAL_TYPE_MAX; i++) {
        fprintf(f, "%s %d/%d", ap_goal_type_names[i], ap_goal_completed[i], ap_goal_count[i]);
        if (i != _GOAL_TYPE_MAX - 1) {
            fprintf(f, ", ");
        }
    }

    fprintf(f, "\n");
    fflush(f);
    rewind(f);
    static char buf[4096];
    size_t rc;
    while (ap_debug && (rc = fread(buf, 1, sizeof(buf), f)) > 0) {
        fwrite(buf, 1, rc, stdout);
    }
    fclose(f);
}

static struct ap_goal *
ap_goal_append()
{
    struct ap_goal * goal = calloc(1, sizeof *goal);
    assert(goal != NULL);

    LL_INIT(goal);
    LL_PUSH(ap_goal_list, goal);
    //ap_graph_init(&goal->graph, goal->name);
    ap_req_init(&goal->req);
    ap_new_goals = true;
    return goal;
}

struct ap_goal *
ap_goal_add(enum ap_goal_type type, struct ap_node * node)
{
    for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
        if (goal->type == type && goal->node == node)
            return NULL;
    }
    struct ap_goal * goal = ap_goal_append();
    goal->type = type;
    goal->node = node;
    goal->past_runs = -1;
    snprintf(goal->name, sizeof goal->name, PRIGOAL, PRIGOALF(goal));
    if (type == GOAL_EXPLORE) {
        LOG("New explore, attr: %#x", node->tile_attr);
    } else if (type == GOAL_SCRIPT) {
        if (goal->node->script->start_item == INVENTORY_BOMBS) {
            ap_req_require(&goal->req, 0, REQUIREMENT_BOMBS);
        }
        if (goal->node->script->start_item == INVENTORY_BOW) {
            ap_req_require(&goal->req, 0, REQUIREMENT_BOW); // bow and arrows (#22)
        }
        if (goal->node->script->type == SCRIPT_KILLALL) {
            ap_req_require(&goal->req, 0, REQUIREMENT_SWORD);
        }
    }
    /*
        if (!(type == GOAL_NPC && node->sprite_type == 0x73 && node->sprite_subtype == 0x100)) {
            // Don't do anything but explore until we get sword from uncle
            ap_req_require(&goal->req, 0, REQUIREMENT_SWORD);
        }
        */
    if (type == GOAL_NPC && node->sprite_type == 0x16 && node->sprite_subtype == 0x0000) {
        // Sahashrala needs the green pendant before giving us an item
        ap_req_require(&goal->req, 0, REQUIREMENT_GREEN_PENDANT);
    }
    if (type == GOAL_EXPLORE) {
        uint16_t attrs = ap_tile_attrs[node->tile_attr];
        if (attrs & TILE_ATTR_SWIM) {
            ap_req_require(&goal->req, 0, REQUIREMENT_FLIPPERS);
        }
        if (attrs & TILE_ATTR_BONK) {
            ap_req_require(&goal->req, 0, REQUIREMENT_BOOTS);
        }
        if (node->tile_attr == 0x55) {
            ap_req_require(&goal->req, 0, REQUIREMENT_GLOVES_1);
        }
        // Doors the bot would otherwise walk into without what they need. Kept while exploring is the
        // bot's own fallback (roadmap item 9: to go once explore goals take requirements from the
        // dataset's connections instead).
        if (strcmp(node->name, "door 0x24") == 0) {
            // Castle door to Agahnim
            ap_req_require(&goal->req, 0, REQUIREMENT_MASTER_SWORD);
        }
        if (strcmp(node->name, "door 0x09") == 0) {
            // Desert Palace
            ap_req_require(&goal->req, 0, REQUIREMENT_BOOK);
        }
        if (strcmp(node->name, "door 0x63") == 0) {
            // Big-bomb Fairy
            ap_req_require(&goal->req, 0, REQUIREMENT_FIVESIX_CRYSTALS);
        }
    }
    ap_goal_count[goal->type]++;
    return goal;
}

static struct ap_task *
ap_task_append()
{
    struct ap_task * task = NONNULL(calloc(1, sizeof *task));
    LL_INIT(task);
    LL_PUSH(ap_task_list, task);
    return task;
}

static struct ap_task *
ap_task_prepend()
{
    struct ap_task * task = NONNULL(calloc(1, sizeof *task));
    LL_INIT(task);
    LL_PREPEND(ap_task_list, task);
    return task;
}

const char *
ap_print_task(const struct ap_task * task)
{
    static char sbuf[2048];
    char * buf = sbuf;
    buf += sprintf(buf, "%s %s", ap_task_type_names[task->type], task->name);
    switch (task->type) {
    case TASK_GOTO_POINT:
    case TASK_OPEN_CHEST:
    case TASK_LIFT_POT:
    case TASK_TRANSITION:
    case TASK_STEP_OFF_SWITCH:
    case TASK_TALK_NPC:
        buf += sprintf(buf, " [node=" PRINODE "]", PRINODEF(task->node));
        break;
    case TASK_SCRIPT_SEQUENCE:
    case TASK_SCRIPT_KILLALL:
    case TASK_SCRIPT_KILLDROPS:
    case TASK_SCRIPT_PUSH:
    case TASK_SCRIPT_PULL:
        if (task->node != NULL) {
            buf += sprintf(buf, " [script=%s start_tl=" PRIXYV "]", task->node->script->name, PRIXYVF(task->node->script->start_tl));
        }
        break;
    case TASK_SET_INVENTORY:
        buf += sprintf(buf, " [item=%#x]", task->item);
        break;
    case TASK_BOMB:
        buf += sprintf(buf, " [bomb=%s]", task->node->name);
        break;
    case TASK_COLLECT_DROP:
        buf += sprintf(buf, " [sprite #%u type %#x]", task->item, task->direction);
        break;
    case TASK_HOOKSHOT:
        buf += sprintf(buf, " [%s from " PRIXY " to " PRIXY "]", dir_names[task->direction],
                       PRIXYF(task->xy), PRIXYF(task->xy_to));
        break;
    case TASK_NONE:
        break;
    }
    return sbuf;
}

void
ap_print_tasks()
{
    if (!ap_debug) return; // debug output only (ap_debug); it is heavy and slows the game
    if (ap_active_goal == NULL) {
        printf("Current Goal: " PRIGOAL "\n", PRIGOALF(ap_active_goal));
    }
    printf("Task List:\n");
    for (struct ap_task * task = ap_task_list->next; task != ap_task_list; task = task->next) {
        printf("    > " PRITASK "\n", PRITASKF(task));
    }
    printf("\n");
}

static int
ap_task_follow_targets(struct ap_task * task, uint16_t * joypad)
{
    enum ap_inventory equip = *ap_ram.current_item;
    int rc = ap_follow_targets(joypad, &equip);
    if (rc != RC_INPR) return rc;
    uint8_t hook_dir;
    struct xy hook_from, hook_to;
    if (ap_hook_take_request(&hook_dir, &hook_from, &hook_to)) {
        // At the edge of a gap the path crosses with the hookshot: equip it, fire, then walk on
        // (state 0 plans the walk again from wherever Link lands).
        struct ap_task * new_task = ap_task_prepend();
        new_task->type = TASK_HOOKSHOT;
        new_task->direction = hook_dir;
        new_task->xy = hook_from;
        new_task->xy_to = hook_to;
        snprintf(new_task->name, sizeof new_task->name, "hookshot over gap");
        if (*ap_ram.current_item != INVENTORY_HOOKSHOT) {
            new_task = ap_task_prepend();
            new_task->type = TASK_SET_INVENTORY;
            new_task->item = INVENTORY_HOOKSHOT;
            snprintf(new_task->name, sizeof new_task->name, "set hookshot");
        }
        LOGB("Hookshot hop: fire %s from " PRIXY " to land at " PRIXY,
             dir_names[hook_dir], PRIXYF(hook_from), PRIXYF(hook_to));
        task->state = 0;
        task->timeout = 1;
        return RC_INPR;
    }
    if (equip != *ap_ram.current_item) {
        struct ap_task * new_task = ap_task_prepend(); 
        new_task->type = TASK_SET_INVENTORY;
        new_task->item = equip;
        snprintf(new_task->name, sizeof new_task->name, "equip to follow_targets");

        task->state = 0;
        task->timeout = 1;
    }
    return rc;
}

// The killall the bot adds before walking into an anti-fairy ring; only it skips the sprites the
// game ignores for a clear (a room script's killall keeps its old targets).
#define AP_RING_KILLALL "killall (anti-fairy ring)"
#define AP_BY_ANTIFAIRY_PX 28

// The game's own test for a clear room (Sprite_CheckIfRoomIsClear) skips sprites with bit 0x40 of
// their flags (0x0F60, kept in ap_ram.sprite_hitbox_idx): anti-fairies, for one.
static bool
ap_sprite_counts_for_clear(size_t i)
{
    return ap_sprites[i].active && !(ap_ram.sprite_hitbox_idx[i] & 0x40);
}

static bool
ap_room_has_clear_enemies(const struct ap_screen * screen)
{
    for (size_t i = 0; i < 16; i++) {
        if (ap_sprite_counts_for_clear(i) && (ap_sprites[i].attrs & SPRITE_ATTR_ENMY) &&
                XYIN(ap_sprites[i].tl, screen->tl, screen->br))
            return true;
    }
    return false;
}

// An anti-fairy circle (sprite 0x82) spins round this node, about 10 px out from its middle.
static bool
ap_node_ringed(const struct ap_node * node)
{
    const int m = 16;
    for (size_t i = 0; i < 16; i++) {
        if (ap_sprites[i].type != 0x82 || !ap_sprites[i].active) continue;
        if (ap_sprites[i].br.x + m >= node->tl.x && ap_sprites[i].tl.x <= node->br.x + m &&
            ap_sprites[i].br.y + m >= node->tl.y && ap_sprites[i].tl.y <= node->br.y + m)
            return true;
    }
    return false;
}

// return -1 for failure, 0 for success, 1 for in-progress
// Armos Knights (#139): with a bow and arrows Link keeps to the room's bottom row, lines up under
// the nearest knight and shoots up, about three arrows a knight. The sword fight traded a heart
// for every hit and was lost on every seed. Returns AP_ARMOS_NOT_HERE when this does not apply (no knight, no
// bow or no arrows left: then the sword fight goes on).
#define AP_ARMOS_NOT_HERE INT_MIN
#define AP_ARMOS_ROW_Y 0xC8      // Link's row, from the top of the room's screen
#define AP_ARMOS_MIN_X 0x30
#define AP_ARMOS_MAX_X 0xC8
#define AP_ARMOS_AIM_PX 4
#define AP_ARMOS_DRIFT_PX 12     // turning up to aim moves Link up a little; step back past this
static int
ap_armos_by_bow(struct ap_task * task, uint16_t * joypad, struct ap_screen * screen)
{
    if (!ap_ram.inventory_base[INVENTORY_BOW] || *ap_ram.inventory_quiver == 0) return AP_ARMOS_NOT_HERE;
    struct xy link = ap_link_xy();
    int target = -1;
    int target_cx = 0;
    for (size_t i = 0; i < 16; i++) {
        if (ap_sprites[i].type != 0x53 || !ap_sprites[i].active) continue;
        if (!XYIN(ap_sprites[i].tl, screen->tl, screen->br)) continue;
        int cx = (ap_sprites[i].tl.x + ap_sprites[i].br.x) / 2;
        if (target < 0 || ABS(cx - (link.x + 8)) < ABS(target_cx - (link.x + 8))) {
            target = (int) i;
            target_cx = cx;
        }
    }
    if (target < 0) return AP_ARMOS_NOT_HERE;
    task->timeout = 2;
    if (*ap_ram.current_item != INVENTORY_BOW) {
        struct ap_task * new_task = ap_task_prepend();
        new_task->type = TASK_SET_INVENTORY;
        new_task->item = INVENTORY_BOW;
        snprintf(new_task->name, sizeof new_task->name, "set bow for the Armos Knights");
        return RC_INPR;
    }
    int want_x = MIN(MAX(target_cx - 8, (int) screen->tl.x + AP_ARMOS_MIN_X), (int) screen->tl.x + AP_ARMOS_MAX_X);
    int want_y = screen->tl.y + AP_ARMOS_ROW_Y;
    if (link.y < want_y - AP_ARMOS_DRIFT_PX) {
        JOYPAD_SET(DOWN);
    } else if (link.x < want_x - 1) {
        JOYPAD_SET(RIGHT);
    } else if (link.x > want_x + 1) {
        JOYPAD_SET(LEFT);
    } else if (ABS(target_cx - (link.x + 8)) <= AP_ARMOS_AIM_PX) {
        if (*ap_ram.link_direction != 0) JOYPAD_SET(UP);
        else JOYPAD_MASH(Y, 0x08);
    }
    return RC_INPR;
}

// A Freezor (Ice Palace, room 0x0E) takes no sword damage, only fire, and that room's shutters
// open once it is gone (#171). In the wall it ignores shots (sprite_main.c, Sprite_A1_Freezor);
// it comes out when Link stands within 16 px of it across, then slides toward him. So: with the
// Fire Rod in hand, line up across to wake it, then walk at it and shoot once lined up, in range,
// facing it, with floor all the way (a statue between them takes the shot, and the meter ran dry
// on it). Returns AP_ARMOS_NOT_HERE when there is none, RC_FAIL (needing the rod) without the rod
// or the magic for a shot.
#define AP_FIRE_AIM_PX 4
#define AP_FIRE_RANGE_PX 64
#define AP_FIRE_MIN_PX 24 // closer, the shot starts beyond it
#define AP_FIRE_STAND_PX 40
#define AP_FIRE_TOUCH_PX 6 // gap between Link's body and its box
#define AP_FIRE_RETRY_FRAMES 4
#define AP_FIRE_MAGIC 4 // the rod's cost at half magic; a full-cost shot is 8
#define AP_FIRE_REPLAN_FRAMES 16
#define AP_FREEZOR_WAKE_PX 12 // the game's own range is 16
#define AP_FREEZOR_MOVING 2 // its AI state once out of the wall

static void
ap_fire_step(uint16_t * joypad, uint8_t facing)
{
    if (facing == 0) JOYPAD_SET(UP);
    else if (facing == 2) JOYPAD_SET(DOWN);
    else if (facing == 4) JOYPAD_SET(LEFT);
    else JOYPAD_SET(RIGHT);
}

// Floor (walkable tiles) every 8 px from `from` to `to`, which lie on one row or column.
static bool
ap_fire_line_clear(struct xy from, struct xy to)
{
    int steps = MAX(ABS((int) to.x - (int) from.x), ABS((int) to.y - (int) from.y)) / 8;
    for (int i = 1; i < steps; i++) {
        struct xy p = XY(from.x + ((int) to.x - (int) from.x) * i / steps, from.y + ((int) to.y - (int) from.y) * i / steps);
        if (!(ap_tile_attrs[ap_map_attr(p)] & TILE_ATTR_WALK)) return false;
    }
    return true;
}

static int
ap_fire_at_freezor(struct ap_task * task, uint16_t * joypad, struct ap_screen * screen)
{
    static uint32_t replan_at;
    struct xy link = ap_link_xy();
    int target = -1, best = INT_MAX;
    for (size_t i = 0; i < 16; i++) {
        if (!ap_sprites[i].active || !(ap_sprites[i].attrs & SPRITE_ATTR_VFIR)) continue;
        if (!XYIN(ap_sprites[i].tl, screen->tl, screen->br)) continue;
        int d = (int) XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br);
        if (d < best) {
            best = d;
            target = (int) i;
        }
    }
    if (target < 0) return AP_ARMOS_NOT_HERE;
    if (!ap_ram.inventory_base[INVENTORY_FIRE_ROD] || *ap_ram.inventory_magic < AP_FIRE_MAGIC) {
        ap_req_require(&ap_active_goal->req, 0, REQUIREMENT_FIRE_ROD);
        return RC_FAIL;
    }
    task->timeout = 2;
    if (*ap_ram.current_item != INVENTORY_FIRE_ROD) {
        struct ap_task * new_task = ap_task_prepend();
        new_task->type = TASK_SET_INVENTORY;
        new_task->item = INVENTORY_FIRE_ROD;
        snprintf(new_task->name, sizeof new_task->name, "set fire rod for a Freezor");
        return RC_INPR;
    }
    const struct ap_sprite * f = &ap_sprites[target];
    struct xy fc = XY((f->tl.x + f->br.x) / 2, (f->tl.y + f->br.y) / 2);
    struct xy lc = XY(link.x + 8, link.y + 12);
    int dx = (int) fc.x - (int) lc.x;
    int dy = (int) fc.y - (int) lc.y;
    if (f->ai_state != AP_FREEZOR_MOVING) {
        // Still in the wall: step across until lined up, which wakes it.
        if (ABS(dx) > AP_FREEZOR_WAKE_PX) ap_fire_step(joypad, dx < 0 ? 4 : 6);
        return RC_INPR;
    }
    int want = -1; // the game's facing: 0 up, 2 down, 4 left, 6 right
    if (ABS(dx) <= AP_FIRE_AIM_PX && ABS(dy) >= AP_FIRE_MIN_PX && ABS(dy) <= AP_FIRE_RANGE_PX) want = dy < 0 ? 0 : 2;
    else if (ABS(dy) <= AP_FIRE_AIM_PX && ABS(dx) >= AP_FIRE_MIN_PX && ABS(dx) <= AP_FIRE_RANGE_PX) want = dx < 0 ? 4 : 6;
    if (want >= 0 && ap_fire_line_clear(lc, fc)) {
        if (*ap_ram.link_direction != want) ap_fire_step(joypad, (uint8_t) want);
        else JOYPAD_MASH(Y, 0x08);
        return RC_INPR;
    }
    // Its touch costs 4 hearts: step away when it is about to reach Link.
    int gap_x = MAX(0, MAX((int) f->tl.x - ((int) link.x + 15), (int) link.x - (int) f->br.x));
    int gap_y = MAX(0, MAX((int) f->tl.y - ((int) link.y + 23), (int) link.y + 8 - (int) f->br.y));
    if (gap_x + gap_y < AP_FIRE_TOUCH_PX) {
        if (ABS(dx) >= ABS(dy)) ap_fire_step(joypad, dx < 0 ? 6 : 4);
        else ap_fire_step(joypad, dy < 0 ? 2 : 0);
        replan_at = 0;
        return RC_INPR;
    }
    // Walk to a spot AP_FIRE_STAND_PX from it, straight across or up/down, with floor all the
    // way to it (it comes on toward Link, so the spot is planned again every few frames).
    if (ap_frame >= replan_at) {
        replan_at = ap_frame + AP_FIRE_REPLAN_FRAMES;
        static const int8_t ox[4] = { 0, 0, -1, 1 }, oy[4] = { -1, 1, 0, 0 };
        int best_spot = -1;
        uint32_t best_dist = UINT32_MAX;
        struct xy spot[4];
        for (int j = 0; j < 4; j++) {
            spot[j] = XY(fc.x + ox[j] * AP_FIRE_STAND_PX, fc.y + oy[j] * AP_FIRE_STAND_PX);
            if (!XYIN(spot[j], screen->tl, screen->br)) continue;
            if (!(ap_tile_attrs[ap_map_attr(spot[j])] & TILE_ATTR_WALK) || !ap_fire_line_clear(spot[j], fc)) continue;
            uint32_t d = XYL1DIST(lc, spot[j]);
            if (d < best_dist) {
                best_dist = d;
                best_spot = j;
            }
        }
        if (best_spot < 0) return RC_INPR; // nowhere to shoot from yet: wait for it to move
        struct xy at = XY(spot[best_spot].x - 8, spot[best_spot].y - 12); // Link's own corner
        if (ap_pathfind_box(XY(at.x - 2, at.y - 2), XY(at.x + 2, at.y + 2)) == RC_FAIL) {
            replan_at = ap_frame + AP_FIRE_RETRY_FRAMES;
            return RC_INPR;
        }
    }
    int rc = ap_task_follow_targets(task, joypad);
    JOYPAD_CLEAR(B);
    if (rc == RC_FAIL) replan_at = 0;
    return RC_INPR;
}

static int
ap_task_evaluate(struct ap_task * task, uint16_t * joypad)
{
    int rc;
    struct ap_screen * screen = ap_update_map_screen(false);
    struct xy link = ap_link_xy();
    bool unlockable = false;
    const struct ap_room_tag * unlock_tag = NULL;
    if (task->node != NULL && ap_node_islocked(task->node, &unlockable, &unlock_tag)) {
        if (!unlockable) {
            LOG("Cannot unlock door");
            return RC_FAIL;
        }

        if (task->node->type == NODE_TRANSITION && (ap_door_attrs[task->node->door_type] & (DOOR_ATTR_SKEY | DOOR_ATTR_BKEY))) {
            // pass
        } else if (task->node->type == NODE_TRANSITION && (ap_door_attrs[task->node->door_type] & DOOR_ATTR_BOMB) && task->type != TASK_TRANSITION) {
            // pass
        } else {
            if (task->node->type == NODE_TRANSITION &&
                ((ap_door_attrs[task->node->door_type] & DOOR_ATTR_BOMB) ||
                 (task->node->lock_node != NULL && task->node->lock_node->type == NODE_OVERLAY && task->node->lock_node->overlay_index != 0x5B))) {
                // Try bombing it
                struct ap_node * bomb_node = task->node->lock_node;
                if (bomb_node == NULL) {
                    bomb_node = task->node;
                }

                struct ap_task * new_task = ap_task_prepend(); 
                new_task->type = TASK_GOTO_POINT;
                new_task->node = task->node;
                snprintf(new_task->name, sizeof new_task->name, "goto bombed %s", task->node->name);

                new_task = ap_task_prepend(); 
                new_task->type = TASK_BOMB;
                new_task->node = bomb_node;
                snprintf(new_task->name, sizeof new_task->name, "bomb open");

                new_task = ap_task_prepend(); 
                new_task->type = TASK_SET_INVENTORY;
                new_task->item = INVENTORY_BOMBS;
                snprintf(new_task->name, sizeof new_task->name, "set bombs");

                if (!XYIN(link, bomb_node->tl, bomb_node->br)) {
                    new_task = ap_task_prepend(); 
                    new_task->type = TASK_GOTO_POINT;
                    new_task->node = bomb_node;
                    snprintf(new_task->name, sizeof new_task->name, "goto bomb %s", task->node->name);
                }
            } else if (unlock_tag != NULL && unlock_tag->action == ROOM_ACTION_SWITCH_TOGGLE) {
                // A goto that was under way walks its old targets after the unlock steps have
                // replaced them; start it over so it plans its walk from the switch.
                if (task->type == TASK_GOTO_POINT && ap_room_switch_per_door(screen->dungeon_room))
                    task->state = 0;
                struct ap_task * new_task = ap_task_prepend(); 
                if (task->type != TASK_GOTO_POINT) {
                    new_task->type = TASK_GOTO_POINT;
                    new_task->node = task->node;
                    snprintf(new_task->name, sizeof new_task->name, "goto %s", task->node->name);
                    new_task = ap_task_prepend(); 
                }
                // Prepend an unlock task
                new_task->type = TASK_GOTO_POINT;
                new_task->node = task->node->lock_node;
                snprintf(new_task->name, sizeof new_task->name, "unlock %s", task->node->name);

                // Maybe we need to step off first
                new_task = ap_task_prepend(); 
                new_task->type = TASK_STEP_OFF_SWITCH;
                new_task->node = task->node->lock_node;
                snprintf(new_task->name, sizeof new_task->name, "step off");
            } else if (unlock_tag != NULL &&
                    (unlock_tag->action == ROOM_ACTION_KILL_ENEMY || unlock_tag->action == ROOM_ACTION_CLEAR_LEVEL)) {
                // XXX CLEAR_LEVEL is separate from KILL_ENEMY
                struct ap_task * new_task = ap_task_prepend(); 
                if (task->type != TASK_GOTO_POINT) {
                    new_task->type = TASK_GOTO_POINT;
                    new_task->node = task->node;
                    snprintf(new_task->name, sizeof new_task->name, "goto %s", task->node->name);
                    new_task = ap_task_prepend(); 
                }

                // Prepend an killall task
                new_task->type = TASK_SCRIPT_KILLALL;
                snprintf(new_task->name, sizeof new_task->name, "killall");

                // Spawn the stalfos
                if (task->node->screen->id == 0x1580) {
                    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                        if (node->type == NODE_ITEM && node->tile_attr == 0x74) {
                            new_task = ap_task_prepend(); 
                            new_task->type = TASK_LIFT_POT;
                            new_task->node = node;
                            snprintf(new_task->name, sizeof new_task->name, "spawn");
                            break;
                        }
                    }
                }
            } else {
                LOG("Don't know how to unlock door (%s)", ap_room_tag_print(unlock_tag));
                return RC_FAIL;
            }

            LOGB("Locked/bombable door; prepending open steps");
            *joypad = 0;
            return RC_INPR; // XXX should there be RC_RTRY?
        }
    }

    uint8_t module_index = *ap_ram.module_index;
    uint8_t submodule_index = *ap_ram.submodule_index;
    // Dialog, Textbox, Inventory Screen
    if (module_index == 0x0E) {
        if (submodule_index == 0x01) {
            // Inventory
            if (task->type != TASK_SET_INVENTORY) {
                JOYPAD_MASH(START, 0x01);
            }
        } else {
            // Dialog?
            LOGB("Mashing dialog; submodule = %#x", submodule_index);
            JOYPAD_MASH(A, 0x01);
        }
    }

    switch (task->type) {
    case TASK_STEP_OFF_SWITCH:
        if (!*ap_ram.link_on_switch && task->state < 5) {
            task->state = 5;
            task->timeout = 16;
        }
        switch (task->state) {
        case 0:
            task->timeout = 32;
            task->state++;
            task->state += rand() % 4;
            break;
            // FIXME
            // Going in a random direction means it usually works if we retry a few times
        case 1: JOYPAD_SET(LEFT); return RC_INPR;
        case 2: JOYPAD_SET(RIGHT); return RC_INPR;
        case 3: JOYPAD_SET(UP); return RC_INPR;
        case 4: JOYPAD_SET(DOWN); return RC_INPR;
        case 5:
            if (task->timeout == 1)
                return RC_DONE;
        }
        break;
    case TASK_GOTO_POINT:
        switch (task->state) {
        case 0:
            if (ap_node_ringed(task->node) && ap_room_has_clear_enemies(screen)) {
                // An anti-fairy circle spins round the node (a pot in the Eastern Palace, #65):
                // it can't be walked through or fought, and breaks up once the room's other
                // enemies are dead. Clear the room first, then come back here.
                LOGB("%s is ringed by anti-fairies; clearing the room first", task->node->name);
                struct ap_task * new_task = ap_task_prepend();
                new_task->type = TASK_SCRIPT_KILLALL;
                snprintf(new_task->name, sizeof new_task->name, "%s", AP_RING_KILLALL);
                return RC_INPR;
            }
            rc = ap_pathfind_node(task->node, true, 0);
            if (rc < 0) {
                LOG("ap_pathfind_node failed");
                return RC_FAIL;
            }
            task->timeout = rc + 32;
            task->state++;
        case 1:
        case 2:
            /*
            if (task->state == 2) {
                JOYPAD_CLEAR(A);
                task->state = 1;
            } else if (*ap_ram.push_timer != 0x20) {
                // TODO: Need a way of peaking ahead here to see if we need to use hammer
                // then we can insert a TASK_SET_INVENTORY
                JOYPAD_SET(A);
                task->state = 2;
            } else if (*ap_ram.carrying_bit7) {
                JOYPAD_SET(A);
                task->state = 2;
            }
            */
            rc = ap_task_follow_targets(task, joypad);
            if (rc != RC_INPR) return rc;
        }
        break;
    case TASK_OPEN_CHEST:;
        // The task's timeout counts the planner's turns, and a chest that will not open (a message
        // each press, which the bot then taps through) makes each turn take many frames. Cap the
        // attempt in real frames as well.
        static const struct ap_task * chest_task;
        static uint64_t chest_start;
        if (chest_task != task || task->state == 0) {
            chest_task = task;
            chest_start = ap_frame;
        } else if (ap_frame - chest_start > AP_CHEST_MAX_FRAMES) {
            LOGB("Chest did not open within %d frames; giving up on it for now", AP_CHEST_MAX_FRAMES);
            return RC_FAIL;
        }
        LOG("timeout: %d; state: %d; touching: %x; push: %x; item_recv_method: %x; recving_item: %#x", task->timeout, task->state, *ap_ram.touching_chest, *ap_ram.push_timer, *ap_ram.item_recv_method, *ap_ram.recving_item);
        switch (task->state) {
        case 0:
            task->timeout = 64;
            task->state++;
        case 1:
            JOYPAD_SET(UP);
            if (!(*ap_ram.touching_chest & 0xF) && (*ap_ram.push_timer == 0x20)) {
                break;
            }
            task->state++;
        case 2:
        case 3:
            JOYPAD_CLEAR(UP);
            if (task->state == 2) { JOYPAD_SET(A); task->state = 3; }
            else { JOYPAD_CLEAR(A); task->state = 2; }
            if (*ap_ram.item_recv_method == 1) {
                // A chest past its area's slot count (the Sanctuary's, fifth in the sewers' four)
                // has no item slot to book the find on; the chest is opened all the same.
                if (task->node->item_loc != NULL) ap_item_loc_set_raw(task->node->item_loc, *ap_ram.recving_item);
                task->timeout = 64;
                task->state = 4;
            }
            break;
        case 4:
            if (*ap_ram.item_recv_method != 1) return RC_DONE;
        }
        break;
    case TASK_TALK_NPC:
        LOG("timeout: %d; state: %d; recving: %x; push: %x; item_recv_method: %x; link_state: %x; recving_item: %#x", task->timeout, task->state, *ap_ram.recving_item, *ap_ram.push_timer, *ap_ram.item_recv_method, *ap_ram.link_state, *ap_ram.recving_item);
        // The "receiving" byte keeps the last thing picked up (a rupee from a pot on the way in):
        // only a value that changes during the talk is this NPC's item. Without this the talk
        // with Sahasrahla ended on its first frame, booked as "20 Rupees", and no boots.
        static uint8_t recving_before;
        switch (task->state) {
        case 0:
            // Zelda's text in the cell runs for several boxes before she follows, and so does
            // Sahasrahla's before he hands over the boots
            task->timeout = task->node->sprite_type == 0x76 || task->node->sprite_type == 0x16 ? 900 : 64;
            recving_before = *ap_ram.recving_item;
            task->state++;
        case 1:
            // Walk at the NPC and face it: the game only starts the talk on contact, facing it.
            // (Sahasrahla is not solid: Link came out above him and, pressing Up, walked away.)
            // Only for him: Zelda and Link's uncle are talked to from below, as before.
            if (task->node->sprite_type == 0x16) {
                struct xy at = ap_link_xy();
                int dx = (task->node->tl.x + task->node->br.x) / 2 - (at.x + 8);
                int dy = (task->node->tl.y + task->node->br.y) / 2 - (at.y + 8);
                if (abs(dx) > abs(dy)) { if (dx < 0) JOYPAD_SET(LEFT); else JOYPAD_SET(RIGHT); }
                else if (dy > 0) JOYPAD_SET(DOWN);
                else JOYPAD_SET(UP);
            } else {
                JOYPAD_SET(UP);
            }
            JOYPAD_MASH(A, 1);
            if (*ap_ram.link_state == LINK_STATE_RECVING_ITEM || *ap_ram.link_state == LINK_STATE_RECVING_ITEM2 || *ap_ram.recving_item != recving_before) {
                // Holding item (uncle)
                LOGB("holding item");
                // Zelda's node holds no item; a stale "receiving" byte must not be booked on it.
                if (task->node->item_loc != NULL) ap_item_loc_set_raw(task->node->item_loc, *ap_ram.recving_item);
                task->timeout = 128;
                task->state++;
            }
            if (task->node->sprite_type == 0x73) {
                // Return success early from the uncle
                return RC_DONE;
            }
            if (task->node->sprite_type == 0x76) {
                // Zelda hands nothing over; she follows once her text is through
                if (*ap_ram.sram_tagalong == 1 || *ap_ram.sram_progress1 >= 2) return RC_DONE;
            }
            break;
        case 2:
            JOYPAD_CLEAR(UP);
            if (*ap_ram.link_state != LINK_STATE_RECVING_ITEM && *ap_ram.link_state != LINK_STATE_RECVING_ITEM2) {
                return RC_DONE;
            }
            break;
        }
        break;
    case TASK_LIFT_POT:
        switch (task->state) {
        case 0:
            rc = ap_pathfind_node(task->node, true, 0);
            if (rc < 0) {
                LOG("ap_pathfind_node failed");
                return RC_FAIL;
            }
            task->timeout = rc + 32;
            task->state++;
        case 1:
        case 2:
            if (*ap_ram.carrying_bit7 && ap_eyegore() >= 0) return RC_DONE; // kept, to throw at it
            if (task->state == 1) { JOYPAD_SET(A); task->state = 2; }
            else { JOYPAD_CLEAR(A); task->state = 1; }
            rc = ap_task_follow_targets(task, joypad);
            if (rc != RC_INPR) return rc;
        }
        break;
    case TASK_TRANSITION:
        INFO("cross: st=%d timeout=%d dir=%s", task->state, task->timeout, dir_names[task->direction]);
        switch (task->state) {
        case 0:
            task->timeout = 200;
            task->state++;
        case 1:
        case 2:
            if (screen != task->node->screen) {
                task->timeout = 8;
                task->state = 3;
            } else {
                // A rock in a doorway, or the bush over a hole: lift it while walking into it.
                bool liftable = task->node->tile_attr == 0x55 || (ap_tile_attrs[task->node->tile_attr] & TILE_ATTR_LFT0);
                if (liftable && *ap_ram.push_timer != 0x20) {
                    JOYPAD_SET(A);
                    if (task->state == 1) {
                        task->timeout += 500;
                        task->state = 2;
                    }
                }
                // Link cannot walk out through a door with a pot over his head (he stops on the
                // threshold): throw it first. He kept one from a house's pots and stayed inside.
                if (*ap_ram.carrying_bit7) JOYPAD_MASH(A, 0x01);
                ap_joypad_setdir(joypad, task->direction);
                break;
            }
        case 3:
        case 4:
            if (submodule_index == 0x10) {
                task->timeout++;
                break;
            }
            if (task->node->tile_attr == 0x55 && *ap_ram.push_timer != 0x20) {
                LOG("Push timer in transition!");
                JOYPAD_SET(A);
                if (task->state == 3) {
                    task->timeout += 500;
                    task->state = 4;
                }
            }
            if (task->timeout == 1) {
                if (screen != task->node->screen) {
                    ap_map_record_transition_from(task->node);
                    return RC_DONE;
                    //LOG("transition: %p %p %p", screen, task->node->screen, task->node->adjacent_screen[0]);
                    //LOG("transition: %s; %s; -", screen->name, task->node->screen->name);
                    //if (screen == task->node->adjacent_screen[0]) return RC_DONE;
                }
                LOG("Failed to transition in time");
                return RC_FAIL;
            }
        }
        break;
    case TASK_SET_INVENTORY:
        INFO("inv to %u", task->item);
        if (*ap_ram.module_index != 0x0E && *ap_ram.current_item == task->item) {
            return RC_DONE;
        }
        switch (task->state) {
        case 0:
            task->timeout = 200;
            task->state++;
        case 1:
            if (*ap_ram.module_index != 0x0E) {
                if (task->timeout & 1) {
                    JOYPAD_SET(START);
                }
                break;
            }
            task->state++;
        case 2:
            if (*ap_ram.current_item != task->item) {
                if (task->timeout & 1) {
                    // XXX: Actually navigate to the right item
                    JOYPAD_SET(LEFT);
                }
                break;
            }
            task->state++;
        case 3: 
            if (task->timeout & 1) {
                JOYPAD_SET(START);
            }
        }
        break;
    case TASK_BOMB:;
        static uint64_t bomb_placed_at;
        bool active_bomb = false;
        for (size_t i = 0; i < N_ANCILLIA; i++) {
            if (ap_ancillia[i].type == 0x07) {
                active_bomb = true;
                break;
            }
        }
        switch (task->state) {
        case 0:
            if (*ap_ram.current_item != INVENTORY_BOMBS) {
                LOG("Bombs not equipped");
                return RC_FAIL;
            }
            if (*ap_ram.inventory_bombs == 0) {
                LOG("No bombs in inventory");
                return RC_FAIL;
            }
            task->timeout = 200;
            task->state++;
            if (task->node != NULL && task->node->adjacent_direction) {
                ap_joypad_setdir(joypad, task->node->adjacent_direction);
            }
            break;
        case 1:
            JOYPAD_SET(Y);
            task->state++;
            break;
        case 2:
            JOYPAD_CLEAR(Y);
            if (active_bomb) {
                task->state++;
                task->timeout = AP_BOMB_FUSE_FRAMES;  // the fuse and blast run about 200 frames from here
                bomb_placed_at = ap_frame;
            }
            break;
        case 3:
            // Step back from the bomb: standing by it when it goes off costs a heart.
            if (active_bomb && ap_frame - bomb_placed_at < AP_BOMB_STEP_BACK_FRAMES
                    && task->node != NULL && task->node->adjacent_direction) {
                static const uint8_t away[] = { 0, 2, 1, 4, 3 };
                ap_joypad_setdir(joypad, away[task->node->adjacent_direction]);
            }
            if (!active_bomb) {
                ap_update_map_screen(true);  // the blast may have opened a wall: re-read the room
                return RC_DONE;
            }
            break;
        }
        break;
    case TASK_COLLECT_DROP:;
        // A detour to a refill lying nearby (#22). Never fails the goal: if the drop is gone or
        // out of reach, just carry on with the walk it interrupted.
        size_t drop = task->item;
        if (drop >= N_SPRITES || ap_sprites[drop].type != task->direction || !ap_sprites[drop].active)
            return RC_DONE;
        if (task->state == 0) {
            rc = ap_pathfind_sprite(drop);
            if (rc < 0) return RC_DONE;
            task->timeout = rc + 32;
            task->state = 1;
        }
        rc = ap_task_follow_targets(task, joypad);
        if (rc != RC_INPR) return RC_DONE;
        break;
    case TASK_HOOKSHOT:;
        // The planner only runs while Link is on the ground: it does not see the hook in flight
        // or Link being pulled (state 0x13). It sees the press, then Link standing somewhere.
        bool hook_out = false;
        for (size_t i = 0; i < N_ANCILLIA; i++) {
            if (ap_ancillia[i].type == 0x1F) {
                hook_out = true;
                break;
            }
        }
        bool hook_moved = XYL1DIST(link, task->xy) >= 16;
        switch (task->state) {
        case 0:
            if (ap_ram.inventory_base[INVENTORY_HOOKSHOT] == 0) {
                LOG("No hookshot in inventory");
                return RC_FAIL;
            }
            if (*ap_ram.current_item != INVENTORY_HOOKSHOT) {
                LOG("Hookshot not equipped");
                return RC_FAIL;
            }
            task->timeout = 200;
            task->item = 0; // presses so far
            task->state++;
            // fallthrough
        case 1:
            // Face the gap. Link turns on the first frame of a press, before he moves much.
            if ((uint8_t) (*ap_ram.link_direction / 2 + 1) != task->direction) {
                ap_joypad_setdir(joypad, task->direction);
                break;
            }
            task->state++;
            break; // one frame with Y up, so the next press is a fresh one
        case 2:
            LOGB("Hookshot: firing %s from " PRIXY " (press %d)", dir_names[task->direction], PRIXYF(link), task->item + 1);
            JOYPAD_SET(Y);
            task->item++;
            task->state++;
            task->wait = 0;
            break;
        case 3:
            if (hook_moved) {
                LOGB("Hookshot: landed at " PRIXY " (aimed for " PRIXY ")", PRIXYF(link), PRIXYF(task->xy_to));
                ap_update_map_screen(true);
                return RC_DONE;
            }
            if (hook_out) break; // still flying, or coming back without a catch
            if (++task->wait < 24) break;
            // Nothing happened, or the hook came back without catching anything
            if (task->item < 2) {
                task->state = 1;
                break;
            }
            LOGB("Hookshot: hook did not carry Link from " PRIXY " %s", PRIXYF(task->xy), dir_names[task->direction]);
            ap_hook_note_failed(task->xy, task->direction);
            return RC_FAIL;
        }
        break;
    case TASK_SCRIPT_SEQUENCE:
        switch (task->state) {
        case 0:
            rc = ap_set_script(task->node->script);
            if (rc < 0) {
                LOG("ap_set_script failed: %s", task->node->script->sequence);
                return RC_FAIL;
            }
            task->timeout = rc + 32;
            task->state++;
        case 1:
            rc = ap_task_follow_targets(task, joypad);
            if (rc != RC_INPR) return rc;
        }
        break;
    case TASK_SCRIPT_PULL:;
        // Link stands below the lever. The game starts the pull on a frame he touches it with A
        // and down held, and he touches it on one pixel row only: walk up into it, grab with A
        // (so down no longer walks him off that row), then add down. Repeated if it did not take.
        int lever = ap_lever_to_pull();
        if (lever < 0) {
            LOGB("Lever pulled");
            return RC_DONE;
        }
        if (task->state == 0) {
            task->timeout = AP_LEVER_PULL_TURNS;
            task->state = 1;
            task->wait = 0;
        }
        int turn = task->wait++ % AP_LEVER_CYCLE;
        if (turn < AP_LEVER_CYCLE / 3) {
            JOYPAD_SET(UP);
        } else {
            JOYPAD_SET(A);
            if (turn >= AP_LEVER_CYCLE / 2)
                JOYPAD_SET(DOWN);
        }
        break;
    case TASK_SCRIPT_PUSH:;
        // Link stands left of the mantle: hold right until the game has slid it all the way. It
        // moves only while he walks straight into it at full speed, so nothing else is pressed.
        int mantle = ap_mantle_to_push();
        if (mantle < 0) {
            LOGB("Mantle pushed aside");
            return RC_DONE;
        }
        if (!ap_mantle_can_be_pushed()) {
            LOGB("The mantle does not move: Zelda is not following or the lamp is missing");
            return RC_FAIL;
        }
        if (task->state == 0) {
            task->timeout = AP_MANTLE_PUSH_TURNS;
            task->state = 1;
        }
        if (task->timeout % 60 == 0) {
            LOGB("Pushing the mantle: counter %#x, mantle " PRIXY " x " PRIXY ", Link " PRIXY, ap_ram.sprite_g[mantle],
                 PRIXYF(ap_sprites[mantle].tl), PRIXYF(ap_sprites[mantle].br), PRIXYF(ap_link_xy()));
        }
        JOYPAD_SET(RIGHT);
        break;
    case TASK_SCRIPT_KILLALL:
    case TASK_SCRIPT_KILLDROPS:
        if (*ap_ram.inventory_sword == 0) {
            ap_req_require(&ap_active_goal->req, 0, REQUIREMENT_SWORD);
            return RC_FAIL;
        }
        if (task->state == -100) {
            if (task->timeout == 1) {
                ap_update_map_screen(true);
                return RC_DONE;
            }
            break;
        }
        if (ap_ram.overlord_types[7] == 0x19) {
            if (*ap_ram.room_chest_state & 0x80) {
                return RC_DONE;
            }
            // Wait for armos knights to spawn
            //task->timeout = 2;
            //if (!ap_sprites[0].active) {
            //    break;
            //}
        }
        if (task->type == TASK_SCRIPT_KILLALL && ap_ram.overlord_types[7] == 0x19) {
            rc = ap_armos_by_bow(task, joypad, screen);
            if (rc != AP_ARMOS_NOT_HERE) return rc;
        }
        if (task->type == TASK_SCRIPT_KILLALL) {
            rc = ap_fire_at_freezor(task, joypad, screen);
            if (rc != AP_ARMOS_NOT_HERE) return rc;
        }
        bool no_sword = false;
        if (task->state == 0 || task->timeout == 1) {
            size_t target = -1;
            for (size_t i = 0; i < 16; i++) {
                if (!ap_sprites[i].active)
                    continue;
                if (!XYIN(ap_sprites[i].tl, screen->tl, screen->br))
                    continue;
                if (task->type == TASK_SCRIPT_KILLDROPS && ap_sprites[i].drop == 0)
                    continue;
                if (task->type == TASK_SCRIPT_KILLALL && strcmp(task->name, AP_RING_KILLALL) == 0 && !ap_sprite_counts_for_clear(i))
                    continue; // e.g. anti-fairies: the sword can't kill them, and the room is clear without
                // One beside an anti-fairy is taken only when no other is left: the sword can't
                // stop the anti-fairy, and the walk to that enemy goes through it.
                bool by_antifairy = false;
                for (size_t j = 0; j < 16 && !by_antifairy; j++)
                    by_antifairy = ap_sprites[j].active && ap_sprites[j].type == 0x82
                        && XYL1DIST(ap_sprites[i].tl, ap_sprites[j].tl) <= AP_BY_ANTIFAIRY_PX;
                if (by_antifairy && target != (size_t)-1) continue;
                target = i;
                if (!by_antifairy) break;
            }
            if (target != (size_t)-1) LOGB("Targeting sprite #%zu (type %#x)", target, ap_sprites[target].type);
            if (target == (size_t)-1 && task->type == TASK_SCRIPT_KILLALL && XYINDOORS(screen->tl)
                    && ap_room_is_boss_room(screen) && !ap_room_boss_beaten(screen)
                    && task->state < AP_BOSS_WAIT_FRAMES / 2) {
                // A boss room whose boss is not beaten yet: the boss may still be on its way in
                // (Armos Knights come from an overlord), or its heart container is still to be
                // picked up. Look again every 2 frames for a while.
                task->timeout = 2;
                task->state++;
                break;
            }
            if (target == (size_t)-1) {
                // Almost done; wait ~120 frames for loot to drop
                LOG("Done killing; waiting 128 frames for loot to drop");
                task->state = -100;
                task->timeout = 128;
                break;
            }
            if (ap_sprites[target].type == 0x83 && !*ap_ram.carrying_bit7 && ap_eyegore() < 0) { // not while a fetch is on, or just failed
                // A green Eyegore: a thrown pot beats the sword (see ap_throw_at_eyegore). Fetch
                // the nearest pot that is still there and has no anti-fairies round it.
                struct ap_node * pot = NULL;
                struct xy link = ap_link_xy();
                for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                    if (node->type != NODE_ITEM || !(ap_tile_attrs[ap_map_attr(node->tl)] & TILE_ATTR_LFT0)) continue;
                    if (ap_node_ringed(node)) continue;
                    if (pot == NULL || XYL1DIST(link, node->tl) < XYL1DIST(link, pot->tl)) pot = node;
                }
                if (pot != NULL) {
                    LOGB("Fetching %s to throw at the Eyegore (damage bucket %d)", pot->name, ap_ram.enemy_damage[0x83 * 16 + 3]);
                    ap_pot_for_eyegore();
                    struct ap_task * new_task = ap_task_prepend();
                    new_task->type = TASK_LIFT_POT;
                    new_task->node = pot;
                    snprintf(new_task->name, sizeof new_task->name, "lift %s", pot->name);
                    task->state = 0;
                    task->timeout = 0;
                    return RC_INPR;
                }
            }
            if (ap_sprites[target].type == 0x83 && !*ap_ram.carrying_bit7) ap_fight_eyegore();
            if (ap_sprites[target].attrs & SPRITE_ATTR_VBOW) {
                if (!ap_ram.inventory_base[INVENTORY_BOW] || *ap_ram.inventory_quiver == 0) {
                    // Only arrows hurt it; come back with a bow and arrows (#22).
                    ap_req_require(&ap_active_goal->req, 0, REQUIREMENT_BOW);
                    return RC_FAIL;
                }
                if (*ap_ram.current_item != INVENTORY_BOW) {
                    struct ap_task * new_task = ap_task_prepend(); 
                    new_task->type = TASK_SET_INVENTORY;
                    new_task->item = INVENTORY_BOW;
                    snprintf(new_task->name, sizeof new_task->name, "set bow to kill %zu", target);

                    task->state = 0;
                    task->timeout = 0;
                    return RC_INPR;
                }
                if (ap_sprites[target].type == 0x84) {
                    ap_bow_for_eyegore((int) target); // the walk's reflex aims and shoots
                } else {
                    JOYPAD_MASH(Y, 0x08);
                }

                no_sword = true;
            }
            rc = ap_pathfind_sprite(target);
            if (rc == RC_FAIL) {
                // Knocked into a spot the pathfinder reads as blocked, or the enemy is passing
                // a wall: try again for a while before giving up the whole fight.
                static const struct ap_task * retry_task;
                static uint32_t retry_since;
                if (retry_task != task) {
                    retry_task = task;
                    retry_since = ap_frame;
                }
                if (ap_frame - retry_since < AP_KILL_PATH_RETRY_FRAMES) {
                    task->state = 0;
                    task->timeout = 0;
                    return RC_INPR;
                }
                LOG("ap_pathfind_sprite failed");
                return RC_FAIL;
            }
            task->timeout = MIN(20, MAX(8, rc));
            task->state++;
        } 
        if (task->state == 8000) { // Actual timeout
            LOG("timeout");
            return RC_FAIL;
        }
        rc = ap_task_follow_targets(task, joypad);
        if (rc == RC_FAIL) {
            LOG("ap_follow_targets failed");
            return RC_FAIL;
        }
        if (no_sword) {
            JOYPAD_CLEAR(B);
        }
        break;
    case TASK_NONE:
    default:
        LOG("unknown task type %d", task->type);
        assert_bp(false);
        return RC_FAIL;
    }
    if (task->timeout-- <= 0) {
        LOG("task timeout: " PRITASK, PRITASKF(task));
        return RC_FAIL;
    }
    return RC_INPR;
}

// A pot in the room of a chest the host asked for that a floor switch reveals, while no switch is
// known there: the switch may be under the pot (the Eastern Palace Big Key Chest's is under pot
// 0x72 in room 0xB8, #96). Such pots are worth walking to from another screen.
static bool
ap_pickup_serves_forced(const struct ap_goal * goal)
{
    if (ap_forced_goal == NULL || ap_forced_goal->type != GOAL_CHEST || goal->node == NULL)
        return false;
    const struct ap_screen * chest_screen = ap_forced_goal->node->screen;
    if (chest_screen->dungeon_room == (uint16_t) -1 || goal->node->screen->dungeon_room != chest_screen->dungeon_room)
        return false;
    bool unlockable = false;
    const struct ap_room_tag * tag = NULL;
    return ap_node_islocked(ap_forced_goal->node, &unlockable, &tag) && !unlockable && tag != NULL &&
        (tag->action == ROOM_ACTION_SWITCH_TOGGLE || tag->action == ROOM_ACTION_SWITCH_HOLD);
}

static int
ap_goal_score(struct ap_goal * goal, int max_score)
{
    assert(goal != NULL);

    struct ap_screen * screen = ap_update_map_screen(false);

    /*
    bool is_accessible = false;
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (node->type == NODE_TRANSITION && node->adjacent_node != NULL) {
            is_accessible = true;
            break;
        }
    }
    if (!is_accessible) {
        return GOAL_SCORE_UNSATISFIABLE;
    }
    */
    if (!ap_req_is_satisfied(&goal->req)) {
        return GOAL_SCORE_UNSATISFIABLE;
    }

    int score = 0;

    if (*ap_ram.inventory_sword == 0 && goal->type != GOAL_NPC) {
        score += 10000;
    }
    /*
    if (*ap_ram.inventory_sword == 0 && !(goal->node == NULL || goal->node->sprite_type == 0x73 || goal->node->sprite_subtype == 0x100)) {
        //score += 1000000;
        return GOAL_SCORE_UNSATISFIABLE;
    }
    */

    //if (goal->type != GOAL_SCRIPT && goal->type != GOAL_NPC) {
    //    score += 1000000;
    //}
    score += goal->attempts * 100; //1000000;
    // Goals that failed in earlier runs go after everything else nearby: each such run costs as
    // much as crossing a few screens. They are still tried, just later.
    if (goal->past_runs < 0)
        goal->past_runs = (int) ap_stuck_past_runs(goal);
    score += MIN(goal->past_runs, AP_PAST_FAIL_MAX_RUNS) * AP_PAST_FAIL_PENALTY;
    switch (goal->type) {
    case GOAL_PICKUP:
        score += 0;
        if (goal->node->screen != screen && !ap_pickup_serves_forced(goal)) {
            return GOAL_SCORE_UNSATISFIABLE;
        }
        if (ap_map_attr(goal->node->tl) == 0x27) {
            return GOAL_SCORE_COMPLETE;
        }
        break;
    case GOAL_CHEST:;
        // Walking at it now would only bump the blocks the puzzle script is about to push.
        if (ap_blocks_pending(goal->node->screen)) {
            return GOAL_SCORE_UNSATISFIABLE;
        }
        uint8_t attr = goal->node->tile_attr;
        assert(attr >= 0x58 && attr <= 0x5D);
        assert(goal->node->screen->dungeon_room != (uint16_t) -1);
        uint16_t room_state = ap_ram.sram_room_state[goal->node->screen->dungeon_room];
        if (room_state & (1 << (attr - 0x58 + 4))) {
            return GOAL_SCORE_COMPLETE;
        }
        // A big chest opens only with its dungeon's big key; until then it is out of reach.
        if (goal->node->chest_type == 1 && goal->node->screen->dungeon_id < 16 &&
                !(*ap_ram.sram_dungeon_bigkeys & (1 << (15 - goal->node->screen->dungeon_id)))) {
            return GOAL_SCORE_UNSATISFIABLE;
        }
        break;
    case GOAL_NPC:
        //score += 1000;
        // Zelda in her cell: done once she follows Link
        // ... or once she has been taken to the Sanctuary (the game's progress byte is 2 or more).
        if (goal_is_follower(goal) && (*ap_ram.sram_tagalong == 1 || *ap_ram.sram_progress1 >= 2)) return GOAL_SCORE_COMPLETE;
        break;
    case GOAL_SCRIPT:
        // A lever to pull: done once it is down.
        if (goal_is_pull(goal) && goal->node->screen->dungeon_room == screen->dungeon_room && ap_lever_to_pull() < 0)
            return GOAL_SCORE_COMPLETE;
        // ... and only worth pulling from its own room: it opens that room's shutters, and from
        // the far side of them Link would walk back through just to pull it.
        if (goal_is_pull(goal) && goal->node->screen->dungeon_room != screen->dungeon_room)
            return GOAL_SCORE_GT_LIMIT;
        // A mantle to push: done once it stands aside, and nothing to do in the room without it.
        if (goal_is_push(goal) && goal->node->screen->dungeon_room == screen->dungeon_room && ap_mantle_to_push() < 0)
            return GOAL_SCORE_COMPLETE;
        break;
    case GOAL_EXPLORE:
        //if (goal->node->screen->name[0] != 'H') {
        //    score += 100000;
        //}
        //if (goal->node->type != NODE_SWITCH)
            //score += 1000;
        // A crossing the host asked for is walked through even when it is already explored: it is
        // done once Link stands on the far side.
        if (goal->node->adjacent_node != NULL
                && (goal != ap_forced_goal || goal->node->adjacent_node->screen == screen)) {
            return GOAL_SCORE_COMPLETE;
        }
        break;
    case GOAL_ITEM:
        if (ap_ram.inventory_base[goal->item]) {
            return GOAL_SCORE_COMPLETE;
        } else {
            return GOAL_SCORE_UNSATISFIABLE;
        }
        break;
    default:
        return GOAL_SCORE_UNSATISFIABLE;
        break;
    }

    /*
    if (ap_graph_is_blocked(&goal->graph)) {
        return GOAL_SCORE_UNSATISFIABLE;
    }
    */

    if (ap_item_seed_active()) {
        int seed = goal->type == GOAL_CHEST ? ap_item_seed_value(goal->node) : AP_SEED_NEUTRAL;
        if (seed != AP_SEED_NEEDED) score += AP_SEED_NEEDED_LEAD;
        if (seed == AP_SEED_JUNK) score += AP_SEED_JUNK_PENALTY;
    }

    if (goal->node != NULL) {
        //struct xy link = ap_link_xy();
        //int heuristic = ap_path_heuristic(link, goal->node->tl, goal->node->br);
        int max_distance = max_score - score;
        if (max_distance <= 0) {
            return GOAL_SCORE_GT_LIMIT;
        }
        int distance = ap_pathfind_node(goal->node, false, max_distance);
        if (distance < 0) {
            return GOAL_SCORE_UNSATISFIABLE;
        } else if (distance > max_distance) {
            return GOAL_SCORE_GT_LIMIT;
        }
        score += distance;
    }

    return score;
}

static void
ap_goal_complete(struct ap_goal * goal)
{
    assert(goal != NULL);
    LOG(TERM_BOLD("Completed goal: ") TERM_GREEN(PRIGOAL), PRIGOALF(goal));
    if (goal == ap_forced_goal) {
        LOGB("Reached the requested node: " PRIGOAL, PRIGOALF(goal));
        ap_forced_goal = NULL;
        if (ap_plan_hold_after_exit && goal->type == GOAL_EXPLORE && goal->node != NULL && XYINDOORS(goal->node->screen->tl)
                && !*ap_ram.in_building) {
            ap_hold_explore_until = ap_frame + AP_HOLD_EXPLORE_FRAMES;
            LOGB("Out of the dungeon on request; holding own explore goals for the host");
        }
    }

    switch (goal->type) {
    case GOAL_PICKUP:
    case GOAL_CHEST:
    case GOAL_NPC:
    case GOAL_SCRIPT:
        ((struct ap_script *) goal->node->script)->spent = true;
        //LL_EXTRACT(goal->node->node_parent, goal->node);
        //free(goal->node);
        break;
    default:
        break;
    }
    ap_goal_completed[goal->type]++;

    LL_EXTRACT(goal);
    //ap_graph_mark_done(&goal->graph);
    //free(goal);
    if (ap_active_goal == goal)
        ap_active_goal = NULL;
}

// The boss's prize (pendant or crystal) warps Link out of the palace while he walks to the last
// drop (#139). A walk from the boss room that ends outdoors can only be that warp (any other way
// out is several rooms long, and the walk fails as soon as Link leaves the room): the pickup is
// done, not failed or stuck.
static bool
ap_prize_warped(const struct ap_goal * goal)
{
    return goal != NULL && goal->type == GOAL_PICKUP && goal->node != NULL
        && !*ap_ram.in_building && *ap_ram.module_index != 0x07
        && ap_room_is_boss_room(goal->node->screen);
}

static void
ap_goal_fail(struct ap_goal * goal)
{
    assert(goal != NULL);
    assert_bp(false);
    LOG(TERM_BOLD("Failed goal: ") TERM_RED(PRIGOAL), PRIGOALF(goal));
    goal->attempts++;
    if (goal->attempts > 3) {
        LOG(TERM_BOLD("Permafailing goal: ") TERM_RED(TERM_BOLD(PRIGOAL)), PRIGOALF(goal));
        if (goal == ap_forced_goal) {
            LOGB("Gave up on the requested node: " PRIGOAL, PRIGOALF(goal));
            ap_forced_goal = NULL;
        }
        LL_EXTRACT(goal);
        LL_PUSH(&_ap_goal_dropped, goal);
        //ap_graph_extract(&goal->graph);
    }
    if (ap_active_goal == goal)
        ap_active_goal = NULL;
}

// Whether the goal asked for with ap_plan_goto had its "no path" checked against fresh distances.
static bool ap_forced_goal_rechecked = false;

static void
ap_goal_evaluate()
{
    // The forced refresh may add nodes (and so goals), but with nothing new to plan this frame its
    // node-to-node distances go unused: on a large overworld area they are hundreds of local
    // pathfinds, every idle frame (the survey's timeouts, #153). Defer them to their first reader.
    ap_map_defer_distances = true;
    struct ap_screen * link_screen = ap_update_map_screen(true);
    ap_map_defer_distances = false;
    if (ap_active_goal == NULL && !ap_new_goals)
        return;
    if (link_screen != NULL && link_screen->distances_stale)
        ap_map_screen_update_distances(link_screen);
    ap_print_goals(false);

retry_new_goal:;
    int min_score = INT_MAX;
    struct ap_goal * min_goal = NULL;
    struct ap_goal * follower_here = NULL;
    for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
        int score = goal->last_score; // ap_goal_score(goal);
        if (score == GOAL_SCORE_COMPLETE) {
            struct ap_goal * g = goal;
            goal = goal->prev;
            ap_goal_complete(g);
            continue;
        }
        if (score == GOAL_SCORE_UNSATISFIABLE || score == GOAL_SCORE_GT_LIMIT) {
            continue;
        }
        if (goal_waits_for_host(goal)) {
            continue;
        }
        if (goal->type == GOAL_EXPLORE && goal != ap_forced_goal && ap_frame < ap_hold_explore_until) {
            continue;
        }
        assert(score >= 0);
        if (goal_is_follower(goal) && goal->node != NULL
                && goal->node->screen == link_screen) {
            follower_here = goal;
        }
        if (goal_is_push(goal) && ap_mantle_can_be_pushed() && link_screen != NULL
                && goal->node->screen->dungeon_room == link_screen->dungeon_room) {
            follower_here = goal;
        }
        if (goal_is_pull(goal) && link_screen != NULL && goal->node->screen == link_screen) {
            follower_here = goal;
        }
        if (score < min_score) {
            min_score = score;
            min_goal = goal;
        }
    }
    // A block puzzle on Link's screen goes first: the walk to the requested goal would bump the
    // blocks out of place (room 0x3a: Link pushed the block up the corridor instead of into the pit).
    if (ap_forced_goal != NULL && !(link_screen != NULL && ap_blocks_pending(link_screen))) {
        int forced = ap_goal_score(ap_forced_goal, GOAL_SCORE_GT_LIMIT);
        if (forced == GOAL_SCORE_COMPLETE) {
            ap_goal_complete(ap_forced_goal);
        } else if (forced != GOAL_SCORE_UNSATISFIABLE && forced != GOAL_SCORE_GT_LIMIT) {
            min_goal = ap_forced_goal;
        } else if (forced == GOAL_SCORE_UNSATISFIABLE && !ap_forced_goal_rechecked) {
            // The cached distances of screens Link left may be stale: redo them once and score again.
            ap_forced_goal_rechecked = true;
            ap_map_update_all_distances();
            LOGB("Requested goal has no path; recomputed all screen distances");
            goto retry_new_goal;
        } else {
            LOG("Requested goal passed over (%s): " PRIGOAL, forced == GOAL_SCORE_UNSATISFIABLE ? "no path" : "too far", PRIGOALF(ap_forced_goal));
            // The chest may be waiting on a switch under one of its room's pots: lift those first.
            int pot_score = INT_MAX;
            for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
                if (goal->type != GOAL_PICKUP || !ap_pickup_serves_forced(goal)) continue;
                // last_score is capped at the best goal's score; these need their own distance.
                int score = ap_goal_score(goal, GOAL_SCORE_GT_LIMIT);
                if (score < 0 || score == GOAL_SCORE_UNSATISFIABLE || score == GOAL_SCORE_GT_LIMIT) continue;
                if (score < pot_score) {
                    pot_score = score;
                    min_goal = goal;
                }
            }
            // No way to the chest yet inside a dungeon (a small key, a switch elsewhere): explore
            // that dungeon first instead of walking out on the nearest goal outside it (#96).
            uint8_t dungeon = ap_forced_goal->node->screen->dungeon_id;
            if (pot_score == INT_MAX && dungeon < 16 && min_goal != NULL && min_goal->node != NULL &&
                    min_goal->node->screen->dungeon_id != dungeon) {
                int best = INT_MAX;
                for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
                    if (goal->node == NULL || goal->node->screen->dungeon_id != dungeon) continue;
                    if (goal->type != GOAL_EXPLORE && goal->type != GOAL_PICKUP && goal->type != GOAL_SCRIPT) continue;
                    int score = ap_goal_score(goal, GOAL_SCORE_GT_LIMIT);
                    if (score < 0 || score == GOAL_SCORE_UNSATISFIABLE || score == GOAL_SCORE_GT_LIMIT) continue;
                    if (score < best) {
                        best = score;
                        min_goal = goal;
                    }
                }
            }
        }
    }
    // A follower waiting in the room Link stands in is fetched before the host's next request:
    // the request would walk him out, and nothing brings him back for her. The same goes for a
    // mantle he can push with her, and for a lever on his screen: the way on is behind them.
    if (follower_here != NULL) min_goal = follower_here;
    ap_active_goal = min_goal;
    if (min_goal == NULL && _ap_goal_dropped.next != &_ap_goal_dropped && ap_frame >= ap_hold_explore_until
            && ap_goal_retry_round < AP_GOAL_RETRY_ROUNDS) {
        ap_goal_retry_round++;
        int n = 0;
        while (_ap_goal_dropped.next != &_ap_goal_dropped) {
            struct ap_goal * g = _ap_goal_dropped.next;
            LL_EXTRACT(g);
            g->attempts = 0;
            LL_PUSH(ap_goal_list, g);
            n++;
        }
        LOGB("No goals left; retrying %d dropped goals (round %d of %d)", n, ap_goal_retry_round, AP_GOAL_RETRY_ROUNDS);
        ap_new_goals = true;
        return;
    }
    if (min_goal == NULL && ap_plan_host_picks_checks) {
        // The host steers: stay awake between its requests. Manual mode would stop the map from
        // updating, and a goal that only shows once Link stands in a room (a key carrier to
        // kill) would never be made.
        static uint64_t said_at = 0;
        if (said_at == 0 || ap_frame - said_at >= 600) {
            said_at = ap_frame;
            LOGB("No goals available; waiting for the host's next request");
        }
        ap_new_goals = false;
        return;
    }
    if (min_goal == NULL) {
        //ap_new_goals = false;
        ap_manual_mode = true;
        ap_print_map_full();
        LOGB("No goals available; falling back to manual mode");
        //assert_bp(false);
        return;
    }

    LOG(TERM_BOLD("Active goal: ") TERM_BLUE(PRIGOAL), PRIGOALF(min_goal));

    while (LL_PEEK(ap_task_list) != NULL) {
        free(LL_POP(ap_task_list));
    }
    assert(ap_task_list->next == ap_task_list);
    assert(ap_task_list->prev == ap_task_list);
    struct ap_task * task = NULL;
    
    // Get to point
    switch (min_goal->type) {
    case GOAL_CHEST:
    case GOAL_PICKUP:
    case GOAL_NPC:
    case GOAL_SCRIPT:
    case GOAL_EXPLORE:;
        // For debugging: set inventory
        //task = ap_task_prepend(); 
        //task->type = TASK_SET_INVENTORY;
        //task->item = 0x4;

        struct ap_node * node = min_goal->node;
        int rc = ap_pathfind_node(node, true, 0);
        if (rc < 0) {
            ap_goal_fail(min_goal);
            ap_active_goal = NULL;
            goto retry_new_goal;
        }

        uint64_t iter = node->pgsearch.iter;
        int path_len = 0;
        while (node->pgsearch.from != NULL) {
            // A path's back-links should end at Link; a loop among them would add tasks until
            // memory ran out and the game crashed. No real path is anywhere near this long.
            if (++path_len > AP_PATH_MAX_STEPS) {
                LOGB("Path to the goal loops back on itself; dropping it");
                while (LL_PEEK(ap_task_list) != NULL)
                    free(LL_POP(ap_task_list));
                ap_goal_fail(min_goal);
                ap_active_goal = NULL;
                goto retry_new_goal;
            }
            assert_bp(node->pgsearch.iter == iter);
            if (node->screen == node->pgsearch.from->screen) {
                task = ap_task_prepend(); 
                task->type = TASK_GOTO_POINT;
                task->node = node;
                snprintf(task->name, sizeof task->name, "goto point onscreen");
            } else {
                task = ap_task_prepend(); 
                task->type = TASK_TRANSITION;
                task->node = node->pgsearch.from;
                task->direction = node->pgsearch.from->adjacent_direction;
                snprintf(task->name, sizeof task->name, "transition %s", dir_names[task->direction]);
            }
            node = node->pgsearch.from;
        }
    default:;
    }

    switch (min_goal->type) {
    case GOAL_PICKUP:
        task = ap_task_append();
        task->type = TASK_LIFT_POT;
        task->node = min_goal->node;
        snprintf(task->name, sizeof task->name, "item");
        break;
    case GOAL_CHEST:
        task = ap_task_append();
        task->type = TASK_OPEN_CHEST;
        task->node = min_goal->node;
        snprintf(task->name, sizeof task->name, "chest");
        break;
    case GOAL_EXPLORE:
        if (min_goal->node->adjacent_direction == 0)
            break;
        task = ap_task_append(); 
        task->type = TASK_TRANSITION;
        task->node = min_goal->node;
        task->direction = min_goal->node->adjacent_direction;
        snprintf(task->name, sizeof task->name, "final transition %s", dir_names[task->direction]);
        break;
    case GOAL_NPC:
        task = ap_task_append();
        task->type = TASK_TALK_NPC;
        task->node = min_goal->node;
        snprintf(task->name, sizeof task->name, "npc");
        break;
    case GOAL_SCRIPT:;
        int item = min_goal->node->script->start_item;
        if (item > 0) {
            assert(item <= 0xff && ap_inventory_names[item] != NULL);
            task = ap_task_append();
            task->type = TASK_SET_INVENTORY;
            task->item = item;
            snprintf(task->name, sizeof task->name, "start item: %s", ap_inventory_names[item]);
        }
        task = ap_task_append();
        task->node = min_goal->node;
        enum script_type script_type = task->node->script->type;
        switch (task->node->script->type) {
        case SCRIPT_SEQUENCE: task->type = TASK_SCRIPT_SEQUENCE; break;
        case SCRIPT_KILLALL: task->type = TASK_SCRIPT_KILLALL; break;
        case SCRIPT_KILLDROPS: task->type = TASK_SCRIPT_KILLDROPS; break;
        case SCRIPT_PUSH: task->type = TASK_SCRIPT_PUSH; break;
        case SCRIPT_PULL: task->type = TASK_SCRIPT_PULL; break;
        default: assert(0);
        }
        snprintf(task->name, sizeof task->name, "script");
        break;
    default:
        LOG("Invalid goal type: %d", min_goal->type);
        assert_bp(false);
        break;
    }
}

// Leave manual mode (entered when no goal was left) and look at every goal again, dropped ones
// included, with a fresh set of retry rounds.
void
ap_plan_resume(void)
{
    ap_manual_mode = false;
    ap_goal_retry_round = 0;
    while (_ap_goal_dropped.next != &_ap_goal_dropped) {
        struct ap_goal * g = _ap_goal_dropped.next;
        LL_EXTRACT(g);
        g->attempts = 0;
        LL_PUSH(ap_goal_list, g);
    }
    ap_new_goals = true;
}

// A walk to a bombable door that gets stuck usually means the wall was never seen as locked (the
// lock check reads the door tile's attribute) and so was never bombed. Bomb it from where Link
// stands, then walk again. Once per door, so a real block still fails the goal.
static bool
ap_try_bomb_through(struct ap_task * task)
{
    struct ap_node * node = task->node;
    if (task->type != TASK_GOTO_POINT || node == NULL || node->type != NODE_TRANSITION)
        return false;
    if (!(ap_door_attrs[node->door_type] & DOOR_ATTR_BOMB) || node->bomb_tried)
        return false;
    if (*ap_ram.inventory_bombs == 0)
        return false;
    node->bomb_tried = true;
    LOGB("Stuck on the way to bombable door %s (door type %#x, tile attr %#x, locked_xy " PRIXY " attr %#x); bombing it",
         node->name, node->door_type, node->tile_attr, PRIXYF(node->locked_xy),
         XYEQ(node->locked_xy, XY(0, 0)) ? 0 : ap_map_attr(node->locked_xy));

    task->state = 0;
    task->timeout = 0;
    struct ap_task * new_task = ap_task_prepend();
    new_task->type = TASK_BOMB;
    new_task->node = node;
    snprintf(new_task->name, sizeof new_task->name, "bomb stuck door");
    new_task = ap_task_prepend();
    new_task->type = TASK_SET_INVENTORY;
    new_task->item = INVENTORY_BOMBS;
    snprintf(new_task->name, sizeof new_task->name, "set bombs");
    return true;
}

#define AP_DROP_REACH_PX 64 // detour for a needed refill this close to Link
#ifndef AP_DROP_RUPEES
#define AP_DROP_RUPEES 1 // rupees pay for shop restocks
#endif
#define AP_DROP_GUARD_PX 48 // ...unless an enemy is this close to it

// Is this refill sprite worth a detour now? Only what the bot is short of (#22).
static bool
ap_drop_needed(uint8_t type)
{
    switch (type) {
    case 0xD9: case 0xDA: case 0xDB: // rupees: always useful for shops
        return AP_DROP_RUPEES && *ap_ram.inventory_rupees < 999;
    case 0xDC: case 0xDD: case 0xDE: // bombs
        return *ap_ram.inventory_bombs < 10 + *ap_ram.bomb_upgrades;
    case 0xE1: case 0xE2: // arrows
        return ap_ram.inventory_base[INVENTORY_BOW] && *ap_ram.inventory_quiver < 30 + *ap_ram.arrow_upgrades;
    case 0xDF: case 0xE0: // magic
        return *ap_ram.inventory_magic < 0x80;
    default:
        return false;
    }
}

// While walking somewhere, pick up a needed refill lying close by, then carry on.
static void
ap_maybe_collect_drop(void)
{
    struct ap_task * task = LL_PEEK(ap_task_list);
    if (task == NULL || (task->type != TASK_GOTO_POINT && task->type != TASK_TRANSITION))
        return;
    struct xy link = ap_link_xy();
    struct ap_screen * screen = ap_update_map_screen(false);
    if (screen == NULL) return;
    static uint8_t skip_type[N_SPRITES];
    static uint32_t skip_until[N_SPRITES];
    for (size_t i = 0; i < N_SPRITES; i++) {
        uint8_t type = ap_sprites[i].type;
        if (type == 0 || !ap_sprites[i].active || !ap_drop_needed(type)) continue;
        if (skip_type[i] == type && ap_frame < skip_until[i]) continue;
        if (!XYIN(ap_sprites[i].tl, screen->tl, screen->br)) continue;
        if (XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br) > AP_DROP_REACH_PX) continue;
        // Not while an enemy guards it: the detour would walk into it (#19).
        bool guarded = false;
        for (size_t j = 0; j < N_SPRITES && !guarded; j++) {
            if (ap_sprites[j].type == 0 || !ap_sprites[j].active || !(ap_sprites[j].attrs & SPRITE_ATTR_ENMY)) continue;
            struct xy mid = XY((ap_sprites[i].tl.x + ap_sprites[i].br.x) / 2, (ap_sprites[i].tl.y + ap_sprites[i].br.y) / 2);
            guarded = XYL1BOXDIST(mid, ap_sprites[j].tl, ap_sprites[j].br) <= AP_DROP_GUARD_PX;
        }
        if (guarded) continue;
        // One try per drop: if it does not work out, leave it for a while.
        skip_type[i] = type;
        skip_until[i] = ap_frame + 600;
        task->state = 0; // the interrupted walk plans again afterwards
        struct ap_task * new_task = ap_task_prepend();
        new_task->type = TASK_COLLECT_DROP;
        new_task->item = (uint8_t) i;
        new_task->direction = type;
        snprintf(new_task->name, sizeof new_task->name, "collect drop");
        LOG("Collecting drop %#x (sprite #%zu) on the way", type, i);
        return;
    }
}

void
ap_plan_evaluate(uint16_t * joypad)
{
    ap_maybe_collect_drop();
    // Each pass finishes or fails a task, or waits. A frame never needs many: past the cap the
    // planner is going round in circles, so stop for this frame instead of hanging the game.
    for (int pass = 0;; pass++) {
        if (pass == AP_PLAN_MAX_PASSES) {
            LOGB("Planner made no progress after %d passes this frame; waiting a frame", pass);
            goto done;
        }
        if (ap_active_goal == NULL) {
            ap_goal_evaluate();
            if (ap_active_goal == NULL) goto done;
            ap_print_tasks();
        }

        struct ap_task * task = LL_PEEK(ap_task_list);
        if (task == NULL) {
            ap_goal_complete(ap_active_goal);
            task = LL_PEEK(ap_task_list);
            if (task == NULL) goto done;
        }

        enum rc rc = ap_task_evaluate(task, joypad);
        if (rc != RC_INPR) {
            ap_print_tasks();
        }
        switch (rc) {
        case RC_DONE:
            LOG("task complete: " TERM_GREEN(PRITASK), PRITASKF(task));
            free(LL_POP(ap_task_list));
            break;
        case RC_FAIL:
            LOG("task failed: " TERM_RED(PRITASK), PRITASKF(task));
            if (ap_try_bomb_through(task))
                break;
            if (ap_prize_warped(ap_active_goal)) {
                LOGB("The boss's prize took Link out of the palace: " PRIGOAL, PRIGOALF(ap_active_goal));
                ap_goal_complete(ap_active_goal);
                break;
            }
            ap_stuck_record(ap_active_goal, task);
            ap_goal_fail(ap_active_goal);
            break;
        case RC_INPR:;
            goto done;
        }
    }

done:;
    // Debug
    const char *goal_name = "(no goal)";
    if (ap_active_goal != NULL) {
        goal_name = ap_goal_type_names[ap_active_goal->type];
    }
    const char *task_name = "(no task)";
    int task_timeout = 0;
    if (LL_PEEK(ap_task_list) != NULL) {
        task_name = ap_task_type_names[LL_PEEK(ap_task_list)->type];
        task_timeout = LL_PEEK(ap_task_list)->timeout;
    }
    struct ap_screen * screen = ap_update_map_screen(NULL);
    INFO("Plan: %s via %s (%d)", goal_name, task_name, task_timeout);
}

void
ap_plan_init()
{
}

struct goto_search {
    uint16_t room;
    uint8_t index;
    uint8_t type;
    int near;                 // with a transition: the map coordinate along its edge to be closest to (-1 = any)
    int to_room;              // with a transition out of an underworld room: the room to reach (-1 = not given)
    struct ap_node * found;
    bool found_reachable;
    bool found_leads;         // the found node is known to lead to to_room
};

static int
along_edge(const struct ap_node * node) {
    struct xy mid = XYMID(node->tl, node->br);
    return (node->adjacent_direction == DIR_U || node->adjacent_direction == DIR_D) ? mid.x : mid.y;
}

// A transition that leads somewhere unknown beats one that is mapped; then, given |near|, the
// closest along its edge.
static bool
goto_better(const struct goto_search * q, const struct ap_node * node, bool reachable, bool leads) {
    if (q->found == NULL) return true;
    // A node known to lead to the room asked for beats one that only faces the right way.
    if (q->found_leads != leads) return leads;
    // A node Link can walk to beats one he cannot (the same exit on a floor he is not on).
    if (q->found_reachable != reachable) return reachable;
    bool found_open = q->found->adjacent_node == NULL, node_open = node->adjacent_node == NULL;
    if (found_open != node_open) return node_open;
    if (q->near < 0) return false;
    return abs(along_edge(node) - q->near) < abs(along_edge(q->found) - q->near);
}

// Several nodes can share game ids (a room's door and stairs both face up); a transition that does
// not lead anywhere known yet is preferred, since walking to it finds something new.
// An overworld area index lies on a screen when the screen covers that area's 0x200 px square (a
// large area's screen covers four indexes).
static bool
goto_room_matches(const struct ap_screen * screen, const struct ap_node * node, uint16_t room) {
    if (!(room & AP_GAME_ROOM_OW) || XYINDOORS(screen->tl)) return node->game_room == room;
    uint16_t area = room & 0x7F;
    struct xy at = XY((area & 7) * 0x200 + 0x100, ((area >> 3) & 7) * 0x200 + 0x100 + (area >= 0x40 ? 0x1000 : 0));
    return XYIN(at, screen->tl, screen->br);
}

// The underworld room a transition is known to lead to: where its far side is, or for a staircase
// not yet taken the room header's destination. -1 when not known.
static int
goto_leads_to(const struct ap_node * node) {
    if (node->adjacent_node != NULL && node->adjacent_direction != 0) return node->adjacent_node->game_room;
    if (node->game_to_room != 0) return node->game_to_room - 1;
    return -1;
}

static void
goto_find(const struct ap_screen * screen, void * ctx) {
    struct goto_search * q = ctx;
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (!goto_room_matches(screen, node, q->room)) continue;
        if (q->type == AP_GOTO_ENTRANCE) {
            if (node->game_entrance != q->index + 1) continue;
        } else if (q->type == AP_GOTO_HOLE) {
            if (node->game_hole != q->index + 1) continue;
        } else if (node->type != q->type) {
            continue;
        }
        // An exit to the overworld (attr 0x8E/0x8F) never leads to another underworld room. Its far
        // side is unknown when the run starts inside (a checkpoint), and matched by index alone it
        // walked Link out of the Palace of Darkness toward its boss room (#32).
        if (q->type == NODE_TRANSITION && q->to_room >= 0 && !(q->to_room & AP_GAME_ROOM_OW) &&
                (node->tile_attr == 0x8E || node->tile_attr == 0x8F))
            continue;
        bool leads = false;
        if (q->type == NODE_TRANSITION && q->to_room >= 0 && XYINDOORS(screen->tl)) {
            int to = goto_leads_to(node);
            // A way out to the overworld (to_room is AP_GAME_ROOM_OW | area): its far side lies on
            // that area, which a large area's screen shares with three other indexes.
            const struct ap_node * far = node->adjacent_node;
            if ((q->to_room & AP_GAME_ROOM_OW) && far != NULL && !XYINDOORS(far->screen->tl))
                leads = goto_room_matches(far->screen, far, (uint16_t) q->to_room);
            else
                leads = to == q->to_room;
            // A door or staircase known to lead somewhere else (another part of this room, the
            // overworld, a third room) is not the way to the room asked for, whatever way it faces
            if (to >= 0 && !leads) continue;
        }
        if (!leads && q->type != AP_GOTO_ENTRANCE && q->type != AP_GOTO_HOLE && node->game_index != q->index) continue;
        bool reachable = ap_pathfind_node(node, false, INT_MAX / 2) >= 0;
        if (goto_better(q, node, reachable, leads)) {
            q->found = node;
            q->found_reachable = reachable;
            q->found_leads = leads;
        }
    }
}

// Go to the node with these game ids (ap_map.h: room or AP_GAME_ROOM_OW | area, slot or direction,
// node type): a chest is opened, a transition is walked to and through. The host's planner picks
// checks this way (roadmap item 9). Returns 0, or -1 when the map has no such node.
int
ap_plan_goto(uint16_t game_room, uint8_t game_index, uint8_t node_type) {
    return ap_plan_goto_near(game_room, game_index, node_type, -1);
}

int
ap_plan_goto_near(uint16_t game_room, uint8_t game_index, uint8_t node_type, int near) {
    return ap_plan_goto_toward(game_room, game_index, node_type, near, -1);
}

// The nearest crossing Link can walk to that lands him on `screen`, or NULL (also when he already
// stands on it).
static struct ap_node *
goto_way_onto(struct ap_screen * screen) {
    if (screen == NULL || screen == ap_update_map_screen(false))
        return NULL;
    struct ap_node * best = NULL;
    int best_distance = INT_MAX;
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        struct ap_node * from = node->adjacent_node;
        if (node->type != NODE_TRANSITION || from == NULL || from->screen == screen)
            continue;
        int distance = ap_pathfind_node(from, false, INT_MAX);
        if (distance >= 0 && distance < best_distance) {
            best = from;
            best_distance = distance;
        }
    }
    return best;
}

// ap_plan_goto_near for a way out of an underworld room, given the room to reach: a door or
// staircase known to lead there wins whatever way it faces (a staircase to the room on the left
// faces up), and one known to lead anywhere else is never picked.
int
ap_plan_goto_toward(uint16_t game_room, uint8_t game_index, uint8_t node_type, int near, int to_room) {
    struct goto_search q = { .room = game_room, .index = game_index, .type = node_type, .near = near, .to_room = to_room };
    ap_map_for_each_screen(goto_find, &q);
    if (q.found == NULL) {
        LOGB("No node with game id room %#x index %u type %u in the map", game_room, game_index, node_type);
        return -1;
    }
    // A way out the bot cannot walk to yet (a room it only knows from the prebuilt map) is refused,
    // so the host tries the step before it now instead of waiting for this one to be given up.
    if (q.found->type == NODE_TRANSITION && to_room >= 0 && ap_pathfind_node(q.found, false, INT_MAX) < 0) {
        static uint32_t distances_at = UINT32_MAX;
        if (distances_at != ap_frame) {
            distances_at = ap_frame;
            ap_map_update_all_distances();
        }
        if (ap_pathfind_node(q.found, false, INT_MAX) < 0) {
            LOGB("No way yet to %s on %s (game room %#x index %u)", q.found->name, q.found->screen->name, game_room, game_index);
            // Go and stand on its screen instead when Link is not there yet: what shuts the way
            // (a key carrier to kill, a mantle to push) only shows once he is.
            // Only while Zelda follows: there the way on is the only way (the brain keeps her
            // indoors). Anywhere else the host does better with the step before this one; from
            // the Eastern Palace checkpoint this detour cost every chest of the dungeon.
            struct ap_node * way_in = *ap_ram.sram_tagalong == 1 ? goto_way_onto(q.found->screen) : NULL;
            // Link already stands in its dungeon room: what shuts the way is here (the Eastern
            // Palace's room 0x99: the key for the staircase door is on an enemy in the room; room
            // 0xd8: the door is on the room's next screen, behind enemies to kill). Ask for it
            // anyway; the bot does the room's other goals while it has no path.
            struct ap_screen * at = ap_update_map_screen(false);
            bool here = XYINDOORS(q.found->screen->tl) && XYINDOORS(at->tl) && q.found->screen->dungeon_room == at->dungeon_room;
            if (way_in == NULL && !here)
                return -1;
            if (way_in != NULL) {
                LOGB("Going onto its screen through %s on %s", way_in->name, way_in->screen->name);
                q.found = way_in;
                q.found_leads = false;
            }
        }
    }
    enum ap_goal_type type = GOAL_EXPLORE;
    if (q.found->type == NODE_CHEST) type = GOAL_CHEST;
    else if (q.found->type == NODE_SPRITE) type = GOAL_NPC;
    struct ap_goal * goal = NULL;
    for (struct ap_goal * g = ap_goal_list->next; g != ap_goal_list; g = g->next) {
        if (g->node == q.found) goal = g;
    }
    if (goal == NULL) goal = ap_goal_add(type, q.found);
    if (goal == NULL) return -1;
    ap_forced_goal = goal;
    ap_forced_goal_rechecked = false;
    ap_hold_explore_until = 0;
    ap_active_goal = NULL;
    ap_new_goals = true;
    ap_manual_mode = false;
    LOGB("Going to %s on %s (game room %#x index %u%s)", q.found->name, q.found->screen->name, game_room, game_index,
        q.found_leads ? ", leads to the room asked for" : "");
    return 0;
}

// Whether a node the host asked for (ap_plan_goto) is still being worked on.
bool
ap_plan_goto_active(void) {
    return ap_forced_goal != NULL;
}

// Whether the bot is working on the node asked for (it is the active goal) rather than passing it
// over because it can't plan a way there now.
bool
ap_plan_goto_working(void) {
    if (ap_forced_goal == NULL || ap_active_goal == NULL) return false;
    // A script on the screen of the node asked for (kill the key carrier in the room of the
    // locked door) is work on it as well.
    return ap_active_goal == ap_forced_goal ||
        (ap_active_goal->type == GOAL_PICKUP && ap_pickup_serves_forced(ap_active_goal)) ||
        (ap_active_goal->type == GOAL_SCRIPT && ap_active_goal->node != NULL && ap_forced_goal->node != NULL
            && ap_active_goal->node->screen == ap_forced_goal->node->screen);
}

// Stop working on the node asked for with ap_plan_goto (the host gave up on it).
void
ap_plan_goto_cancel(void) {
    if (ap_forced_goal == NULL) return;
    LOGB("Host gave up on " PRIGOAL, PRIGOALF(ap_forced_goal));
    ap_forced_goal = NULL;
    struct ap_task * task;
    while ((task = LL_PEEK(ap_task_list)) != NULL)
        free(LL_POP(ap_task_list));
    ap_active_goal = NULL;
    ap_new_goals = true;
}

// Drop the goal being worked on without counting it as failed, so the planner picks again (a new
// script node, such as a block puzzle, can make the current walk pointless).
void
ap_plan_interrupt(void) {
    struct ap_task * task;
    while ((task = LL_PEEK(ap_task_list)) != NULL)
        free(LL_POP(ap_task_list));
    ap_active_goal = NULL;
    ap_new_goals = true;
}
