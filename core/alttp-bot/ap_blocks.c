#include <stdlib.h>
#include <string.h>
#include "ap_blocks.h"
#include "ap_map_internal.h"
#include "ap_plan.h"

#define BLOCKS_MAX 5          // blocks searched together (5^5 configurations)
#define GRID_MAX 32           // 16 px cells per side of a room cell (512 px)
#define SEQUENCE_MAX 200
#define REACH_SLACK 8         // Link stands within this many px of a target box

struct blocks_search {
    const struct ap_screen * screen;
    struct xy origin;         // top-left of cell (0, 0); the lattice blocks sit on
    int w, h;
    bool floor[GRID_MAX][GRID_MAX];
    bool pit[GRID_MAX][GRID_MAX];  // a block pushed here falls and is gone (PushBlock_CheckForPit)
    int n;
    int home[BLOCKS_MAX];     // cell index of each unpushed block
    const struct ap_node * targets[16];
    int n_targets;
};

static const int8_t step_dx[5] = { 0, 0, 0, -1, 1 };   // by DIR_U..DIR_R
static const int8_t step_dy[5] = { 0, -1, 1, 0, 0 };
static const char step_char[5] = { 0, '^', 'v', '<', '>' };
static const uint8_t back_dir[5] = { 0, DIR_D, DIR_U, DIR_R, DIR_L };
static const char push_char[5] = { 0, 'n', 's', 'w', 'e' };   // ap_set_script: line up, then push

static struct xy
cell_xy(const struct blocks_search * q, int cell) {
    return XY(q->origin.x + (cell % q->w) * 16, q->origin.y + (cell / q->w) * 16);
}

static bool
cell_floor(const struct blocks_search * q, struct xy tl) {
    for (int dy = 0; dy < 16; dy += 8) {
        for (int dx = 0; dx < 16; dx += 8) {
            struct xy p = XY(tl.x + dx, tl.y + dy);
            if (!XYIN(p, q->screen->tl, q->screen->br)) return false;
            if (!(ap_tile_attrs[ap_map_attr(p)] & TILE_ATTR_WALK)) return false;
        }
    }
    return true;
}

static bool
cell_pit(const struct blocks_search * q, struct xy tl) {
    for (int dy = 0; dy < 16; dy += 8) {
        for (int dx = 0; dx < 16; dx += 8) {
            struct xy p = XY(tl.x + dx, tl.y + dy);
            if (!XYIN(p, q->screen->tl, q->screen->br) || ap_map_attr(p) != 0x20) return false;
        }
    }
    return true;
}

// Where block |b| is in configuration |config| (base-5 digits: 0 home, 1-4 pushed that way); -1
// once it was pushed into a pit.
static int
block_cell(const struct blocks_search * q, int config, int b) {
    for (int i = 0; i < b; i++) config /= 5;
    int dir = config % 5;
    int cell = q->home[b];
    if (dir == 0) return cell;
    cell += step_dx[dir] + step_dy[dir] * q->w;
    return q->pit[cell / q->w][cell % q->w] ? -1 : cell;
}

static int
block_at(const struct blocks_search * q, int config, int cell) {
    for (int b = 0; b < q->n; b++)
        if (block_cell(q, config, b) == cell) return b;
    return -1;
}

static bool
in_grid(const struct blocks_search * q, int cell, int dir) {
    int x = cell % q->w + step_dx[dir], y = cell / q->w + step_dy[dir];
    return x >= 0 && y >= 0 && x < q->w && y < q->h;
}

static bool
open_cell(const struct blocks_search * q, int config, int cell) {
    return q->floor[cell / q->w][cell % q->w] && block_at(q, config, cell) < 0;
}

// A chest's node is the spot below it where Link stands to open it; Link must stand on that spot.
// Anything else just has to be reached.
static bool
near_node(const struct blocks_search * q, int cell, const struct ap_node * node) {
    struct xy tl = cell_xy(q, cell);
    if (node->type == NODE_CHEST)
        return ABSDIFF(tl.x, node->tl.x) <= REACH_SLACK && ABSDIFF(tl.y, node->tl.y) <= REACH_SLACK;
    struct xy grown_tl = XYOP1(node->tl, - REACH_SLACK), grown_br = XYOP1(node->br, + REACH_SLACK);
    return tl.x + 15 >= grown_tl.x && tl.x <= grown_br.x && tl.y + 15 >= grown_tl.y && tl.y <= grown_br.y;
}

static bool
at_target(const struct blocks_search * q, int cell) {
    for (int t = 0; t < q->n_targets; t++)
        if (near_node(q, cell, q->targets[t])) return true;
    return false;
}

// Cells Link can walk to from |start| with every block where it is.
static void
walk_reach(const struct blocks_search * q, int start, bool * seen) {
    int cells = q->w * q->h;
    int queue[GRID_MAX * GRID_MAX];
    int head = 0, tail = 0;
    memset(seen, 0, (size_t) cells);
    seen[start] = true;
    queue[tail++] = start;
    while (head < tail) {
        int cell = queue[head++];
        for (int dir = DIR_U; dir <= DIR_R; dir++) {
            if (!in_grid(q, cell, dir)) continue;
            int next = cell + step_dx[dir] + step_dy[dir] * q->w;
            if (seen[next] || !open_cell(q, 0, next)) continue;
            seen[next] = true;
            queue[tail++] = next;
        }
    }
}

// Breadth-first over (Link's cell, block configuration). Returns the goal state or -1; |from| and
// |move| let the path be read back (a push is stored as its direction + 4).
static int
search(struct blocks_search * q, int start, int * from, uint8_t * move) {
    int configs = 1;
    for (int b = 0; b < q->n; b++) configs *= 5;
    int cells = q->w * q->h;
    int states = cells * configs;
    int * queue = malloc(sizeof(int) * (size_t) states);
    if (queue == NULL) return -1;
    for (int i = 0; i < states; i++) from[i] = -2;
    int head = 0, tail = 0, goal = -1;
    from[start] = -1;
    queue[tail++] = start;
    while (head < tail && goal < 0) {
        int state = queue[head++];
        int link = state % cells, config = state / cells;
        if (config != 0 && at_target(q, link)) {
            goal = state;
            break;
        }
        for (int dir = DIR_U; dir <= DIR_R; dir++) {
            if (!in_grid(q, link, dir)) continue;
            int next = link + step_dx[dir] + step_dy[dir] * q->w;
            int next_config = config;
            int b = block_at(q, config, next);
            // The game pushes a block the way Link last moved: he walks into it when he can, either
            // getting here moving that way or stepping back and walking in again (fill_script). With
            // no room to step back (room 0x3a: a wall behind him) he turns and leans on it.
            if (b >= 0) {
                int digit = config;
                for (int i = 0; i < b; i++) digit /= 5;
                if (digit % 5 != 0 || !in_grid(q, next, dir)) continue;
                int dest = next + step_dx[dir] + step_dy[dir] * q->w;
                if (!open_cell(q, config, dest) && !(q->pit[dest / q->w][dest % q->w] && block_at(q, config, dest) < 0)) continue;
                int scale = 1;
                for (int i = 0; i < b; i++) scale *= 5;
                next_config = config + dir * scale;
            } else if (!q->floor[next / q->w][next % q->w]) {
                continue;
            }
            int next_state = next_config * cells + next;
            if (from[next_state] != -2) continue;
            from[next_state] = state;
            move[next_state] = (uint8_t) (next_config != config ? dir + 4 : dir);
            queue[tail++] = next_state;
        }
    }
    free(queue);
    return goal;
}

// Chests, switches and doors on the screen that Link can't walk to past the blocks.
static bool
collect_targets(struct blocks_search * q, struct ap_screen * screen, int start) {
    static bool seen[GRID_MAX * GRID_MAX];
    walk_reach(q, start, seen);
    q->n_targets = 0;
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        bool wanted = node->type == NODE_CHEST || node->type == NODE_SWITCH || node->type == NODE_TRANSITION;
        if (!wanted || q->n_targets >= (int) ARRAYLEN(q->targets)) continue;
        bool reached = false;
        for (int cell = 0; cell < q->w * q->h && !reached; cell++) reached = seen[cell] && near_node(q, cell, node);
        if (!reached) q->targets[q->n_targets++] = node;
    }
    return q->n_targets > 0;
}

static bool
collect_blocks(struct blocks_search * q, struct ap_screen * screen, struct xy link) {
    struct ap_push_block blocks[AP_PUSH_BLOCKS_MAX];
    int count = ap_emu->push_blocks(blocks, AP_PUSH_BLOCKS_MAX);
    uint16_t room = screen->dungeon_room;
    q->n = 0;
    for (int i = 0; i < count && q->n < BLOCKS_MAX; i++) {
        if (blocks[i].pushed) continue;
        struct xy tl = XY(0x4000 + (room & 0xF) * 0x800 + blocks[i].x + (blocks[i].lower ? 0 : 0x200),
                          (room >> 4) * 0x200 + blocks[i].y);
        if (!XYIN(tl, screen->tl, screen->br) || (tl.x & 0x200) != (link.x & 0x200)) continue;
        if (q->n == 0) q->origin = XY(screen->tl.x + ((tl.x - screen->tl.x) & 15), screen->tl.y + ((tl.y - screen->tl.y) & 15));
        int cx = (tl.x - q->origin.x) / 16, cy = (tl.y - q->origin.y) / 16;
        q->home[q->n++] = cy * GRID_MAX + cx;  // fixed up once w is known
    }
    return q->n > 0;
}

static int
link_start_cell(const struct blocks_search * q, struct xy link) {
    int cx = (link.x - q->origin.x + 8) / 16, cy = (link.y - q->origin.y + 8) / 16;
    if (cx < 0 || cy < 0 || cx >= q->w || cy >= q->h) return -1;
    return cy * q->w + cx;
}

// The pushes as a script sequence (ap_set_script letters) into |script|; false if too long.
static bool
fill_script(struct ap_script * script, struct blocks_search * q, int start, int goal, int * from, uint8_t * move) {
    char reversed[SEQUENCE_MAX];
    int len = 0;
    for (int s = goal; from[s] >= 0 && len < SEQUENCE_MAX - 3; s = from[s]) {
        if (move[s] > 4) {
            int dir = move[s] - 4;
            int prev = from[s];
            bool walked_in = from[prev] >= 0 && move[prev] % 4 == dir % 4;
            int cells = q->w * q->h, link = prev % cells;
            bool can_step_back = in_grid(q, link, back_dir[dir]) &&
                open_cell(q, prev / cells, link + step_dx[back_dir[dir]] + step_dy[back_dir[dir]] * q->w);
            reversed[len++] = push_char[dir];
            if (!walked_in && can_step_back) {
                // Step back and walk into the block, so the game sees Link move that way.
                reversed[len++] = step_char[dir];
                reversed[len++] = step_char[back_dir[dir]];
            }
        } else {
            reversed[len++] = step_char[move[s]];
        }
    }
    if (len >= SEQUENCE_MAX - 3) return false;
    char * sequence = NONNULL(calloc((size_t) len + 1, 1));
    for (int i = 0; i < len; i++) sequence[i] = reversed[len - 1 - i];
    free((char *) script->sequence);
    script->sequence = sequence;
    script->start_tl = cell_xy(q, start % (q->w * q->h));
    return true;
}

static void
add_script(struct ap_screen * screen, struct blocks_search * q, int start, int goal, int * from, uint8_t * move) {
    struct ap_script * script = NONNULL(calloc(1, sizeof *script));
    if (!fill_script(script, q, start, goal, from, move)) {
        free(script);
        return;
    }
    script->start_item = -1;
    script->type = SCRIPT_SEQUENCE;
    snprintf(script->name, sizeof script->name, "Push blocks %#x", screen->dungeon_room);
    const char * sequence = script->sequence;

    struct ap_node * node = NONNULL(calloc(1, sizeof *node));
    node->type = NODE_SCRIPT;
    node->tl = script->start_tl;
    node->br = XYOP1(script->start_tl, + 15);
    node->script = script;
    snprintf(node->name, sizeof node->name, "Script: %s", script->name);
    LOGB("Block puzzle in room %#x: pushing from " PRIXY " with \"%s\"", screen->dungeon_room, PRIXYF(script->start_tl), sequence);
    ap_screen_add_raw_node(screen, node);
    ap_plan_interrupt();
}

bool
ap_blocks_pending(const struct ap_screen * screen) {
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next)
        if (node->type == NODE_SCRIPT && ap_blocks_is_script(node->script) && !node->script->spent) return true;
    return false;
}

// A block script of ours, or a hand-written script (ap_scripts) that still owns this room's puzzle.
static bool
has_block_script(struct ap_screen * screen) {
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next)
        if (node->type == NODE_SCRIPT && node->script->type == SCRIPT_SEQUENCE) return true;
    return false;
}

// Search from where Link and the blocks are now. With |script| NULL a new script node is added;
// otherwise |script| is rewritten in place. Returns false when Link isn't on the grid yet; *found
// tells whether a plan was made.
static bool
solve(struct ap_screen * screen, struct ap_script * script, bool * found) {
    static struct blocks_search q;
    *found = false;
    struct xy link = ap_link_xy();
    if (!XYIN(link, screen->tl, screen->br)) return false;
    memset(&q, 0, sizeof q);
    q.screen = screen;
    if (!collect_blocks(&q, screen, link)) return true;
    q.w = MIN((screen->br.x - q.origin.x + 1) / 16, GRID_MAX);
    q.h = MIN((screen->br.y - q.origin.y + 1) / 16, GRID_MAX);
    for (int b = 0; b < q.n; b++) q.home[b] = (q.home[b] / GRID_MAX) * q.w + q.home[b] % GRID_MAX;
    for (int y = 0; y < q.h; y++)
        for (int x = 0; x < q.w; x++) {
            q.floor[y][x] = cell_floor(&q, cell_xy(&q, y * q.w + x));
            q.pit[y][x] = cell_pit(&q, cell_xy(&q, y * q.w + x));
        }
    for (int b = 0; b < q.n; b++) q.floor[q.home[b] / q.w][q.home[b] % q.w] = true;
    int start = link_start_cell(&q, link);
    if (start < 0 || !q.floor[start / q.w][start % q.w] || block_at(&q, 0, start) >= 0) return false;
    if (!collect_targets(&q, screen, start)) return true;
    int configs = 1;
    for (int b = 0; b < q.n; b++) configs *= 5;
    size_t states = (size_t) q.w * q.h * configs;
    int * from = malloc(sizeof(int) * states);
    uint8_t * move = malloc(states);
    if (from != NULL && move != NULL) {
        // Chests first: a push that opens a door can shut a chest off for good. Then switches and
        // unexplored doors, then doors already known from the other side (room 0x3a: the way on to
        // The Arena is behind a block that goes into a pit).
        const struct ap_node * all[ARRAYLEN(q.targets)];
        int n_all = q.n_targets, goal = -1;
        memcpy(all, q.targets, sizeof all);
        for (int pass = 0; pass < 3 && goal < 0; pass++) {
            q.n_targets = 0;
            for (int t = 0; t < n_all; t++) {
                int rank = all[t]->type == NODE_CHEST ? 0 :
                    all[t]->type == NODE_TRANSITION && all[t]->adjacent_node != NULL ? 2 : 1;
                if (rank == pass) q.targets[q.n_targets++] = all[t];
            }
            if (q.n_targets > 0) goal = search(&q, start, from, move);
        }
        if (goal >= 0 && script == NULL) add_script(screen, &q, start, goal, from, move);
        if (goal >= 0 && script != NULL) fill_script(script, &q, start, goal, from, move);
        *found = goal >= 0;
        if (goal < 0) LOG("Block puzzle in room %#x: no pushes reach the %d unreachable nodes", screen->dungeon_room, n_all);
    }
    free(from);
    free(move);
    return true;
}

bool
ap_blocks_plan(struct ap_screen * screen) {
    if (ap_emu == NULL || ap_emu->push_blocks == NULL || !XYINDOORS(screen->tl) || has_block_script(screen)) return true;
    bool found;
    return solve(screen, NULL, &found);
}

bool
ap_blocks_is_script(const struct ap_script * script) {
    return strncmp(script->name, "Push blocks", 11) == 0;
}

bool
ap_blocks_replan(struct ap_script * script) {
    struct xy link = ap_link_xy();
    struct ap_screen * screen = map_screens[XYMAPSCREEN(link)];
    bool found = false;
    if (screen != NULL && ap_emu != NULL && ap_emu->push_blocks != NULL) solve(screen, script, &found);
    if (found) LOGB("Block puzzle replanned from " PRIXY ": \"%s\"", PRIXYF(script->start_tl), script->sequence);
    return found;
}
