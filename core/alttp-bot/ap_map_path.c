#include "ap_map_internal.h"
#include <inttypes.h>

#ifdef BOT_LAYOUT_PAD
// Determinism run (#54): shift this file's statics (the pathfinder's buffers) as well.
uint8_t g_bot_layout_pad_path[BOT_LAYOUT_PAD / 2 + 24];
#endif

volatile bool save_local_state = false;

// ---- Hookshot hops ----------------------------------------------------------------------------
// How the game's hookshot works (zelda3 src: LinkItem_Hookshot / AncillaAdd_Hookshot in player.c,
// Ancilla1F_Hookshot / Hookshot_CheckTileCollision in ancilla.c / tile_detect.c):
//  - Y fires it in the direction Link faces. The head moves 4 px a frame for 32 frames (~128 px),
//    then comes back. It latches only after its 4th frame out.
//  - Each frame it reads the two tile attributes at its leading edge. It latches ("misc" tiles)
//    on 0x27 hookshot posts, 0x50-0x56 pots/rocks/bushes, 0x58-0x5D and 0x63 chests, 0x67 pegs,
//    0x70-0x7F pots, 0xC0-0xCF torches. Other walls (0x01-0x03, 0x26, 0x43, ...), slopes, stairs
//    and ledges stop it. Pits, deep water and floor do not, so it flies over gaps.
//  - Latched, Link (state 0x13, untouchable) is pulled in a straight line until he is right in
//    front of the target, over pits and water, then dropped back to the ground state there.
// The pathfinder grid is 8 px; a cell (x, y) is Link's 16x16 body with its top-left at that tile.
#define AP_HOOK_MIN_CELLS 2     // target at least this many tiles past the hook's first tile
#define AP_HOOK_MAX_CELLS 14    // and at most this many (the game reaches ~16)
#define AP_HOOK_COST 512        // extra path cost of a hop over walking the same distance
#define AP_ENEMY_COST_STEP 100 // path cost per step of closeness to an enemy (7 steps out)
#define AP_LEDGE_EDGE_COST 4000 // extra cost of standing right above a down-facing ledge (see ap_pathfind_local)

struct ap_hook_failure {
    struct xy from;
    uint8_t dir;
} ap_hook_failures[32];
size_t ap_hook_failure_count;

bool
ap_hook_take_request(uint8_t * dir_out, struct xy * from_out, struct xy * to_out)
{
    if (!ap_hook_request.pending) return false;
    ap_hook_request.pending = false;
    *dir_out = ap_hook_request.dir;
    *from_out = ap_hook_request.from;
    *to_out = ap_hook_request.to;
    return true;
}

void
ap_hook_note_failed(struct xy from, uint8_t dir)
{
    struct ap_hook_failure * f = &ap_hook_failures[ap_hook_failure_count++ % 32];
    f->from = from;
    f->dir = dir;
    LOGB("Hookshot hop " PRIXY " %s marked as not working", PRIXYF(from), dir_names[dir]);
}

bool
ap_hook_failed_before(struct xy from, uint8_t dir)
{
    size_t n = MIN(ap_hook_failure_count, (size_t) 32);
    for (size_t i = 0; i < n; i++) {
        if (ap_hook_failures[i].dir == dir && XYL1DIST(ap_hook_failures[i].from, from) <= 8)
            return true;
    }
    return false;
}

bool
ap_has_hookshot(void)
{
    return ap_ram.inventory_base[INVENTORY_HOOKSHOT] != 0;
}

// The hook latches onto this tile.
bool
ap_hook_latch_tile(uint8_t raw, bool indoors)
{
    if (raw == 0x27) return true;
    if (!indoors && raw == AP_ATTR_OW_HOOK_POST) return true;
    if (raw >= 0x50 && raw <= 0x56) return true;
    if (raw >= 0x58 && raw <= 0x5D) return true;
    if (raw == 0x63 || raw == 0x67) return true;
    if (raw >= 0x70 && raw <= 0x7F) return true;
    if (raw >= 0xC0 && raw <= 0xCF) return true;
    return false;
}

// The hook flies over this tile (TileDetect_ExecuteInner sets none of the bits that stop it).
bool
ap_hook_fly_tile(uint8_t raw, bool indoors)
{
    switch (raw) {
    case 0x01: case 0x02: case 0x03: case 0x26: case 0x43: case 0x46: case 0x57: case 0x44:
        return false; // walls, signs, bonk rocks, spikes
    case 0x04: case 0x0b: case 0x6c: case 0x6d: case 0x6e: case 0x6f:
        return !indoors; // walls indoors only
    case 0x42:
        return indoors; // gravestone outdoors
    case 0x1d: case 0x1e: case 0x1f: case 0x22: case 0x3d: case 0x3e: case 0x3f:
        return false; // stairs
    }
    if (raw >= 0x10 && raw <= 0x13) return false; // slopes
    if (raw >= 0x18 && raw <= 0x1b) return false;
    if (raw >= 0x28 && raw <= 0x2f) return false; // ledges: the hook's ledge handling is not modelled
    if (raw >= 0x30 && raw <= 0x37) return false; // stairs
    if (ap_hook_latch_tile(raw, indoors)) return false;
    if (raw >= 0xF0) return false; // flaggable doors
    return true;
}

// Find a hookshot hop for Link standing at cell `node`, firing in cardinal direction `dir`.
// `st(x, y)` is the pathfinder state. On success returns the landing cell and the hop length.
#define ST(x, y) (base[(int) (y) * stride + (int) (x)])
bool
ap_hook_find_hop(struct point_state * base, int stride, struct xy grid, struct xy node, uint8_t dir,
                 bool indoors, struct xy * land_out, int * cells_out)
{
    int lx = node.x, ly = node.y;
    int dx = dir_dx[dir], dy = dir_dy[dir];
    // First tile line the hook head reads, and the two tiles across the line (Link is 2 tiles wide)
    int line0;
    switch (dir) {
    case DIR_U: line0 = ly - 1; break;
    case DIR_D: line0 = ly + 2; break;
    case DIR_L: line0 = lx - 1; break;
    case DIR_R: line0 = lx + 2; break;
    default: return false;
    }
    int across = (dy != 0) ? lx : ly;
    int step = (dy != 0) ? dy : dx;
    int limit = (dy != 0) ? grid.y : grid.x;
    int target = -1;
    for (int k = 0; k <= AP_HOOK_MAX_CELLS; k++) {
        int line = line0 + k * step;
        if (line < 0 || line >= limit) return false;
        uint8_t t0, t1;
        if (dy != 0) {
            t0 = ST(across, line).raw_tile;
            t1 = ST(across + 1, line).raw_tile;
        } else {
            t0 = ST(line, across).raw_tile;
            t1 = ST(line, across + 1).raw_tile;
        }
        if (ap_hook_latch_tile(t0, indoors) || ap_hook_latch_tile(t1, indoors)) {
            if (k < AP_HOOK_MIN_CELLS) return false;
            target = line;
            break;
        }
        if (!ap_hook_fly_tile(t0, indoors) || !ap_hook_fly_tile(t1, indoors))
            return false;
    }
    if (target < 0) return false;

    // Where Link ends up (worked out from LinkState_Hookshotting's stop offsets), plus one more
    // cell he may overlap: both must be solid ground.
    int land, land2;
    switch (dir) {
    case DIR_U: land = target + 1; land2 = target + 2; break;
    case DIR_D: land = target - 2; land2 = target - 3; break;
    case DIR_L: land = target + 1; land2 = target + 2; break;
    case DIR_R: land = target - 3; land2 = target - 2; break;
    default: return false;
    }
    int lines[2] = { land, land2 };
    for (int i = 0; i < 2; i++) {
        struct xy c = (dy != 0) ? XY(across, lines[i]) : XY(lines[i], across);
        if (c.x < 1 || c.y < 1 || c.x + 1 >= grid.x || c.y + 1 >= grid.y) return false;
        if (ST(c.x, c.y).cost >= (1 << 20)) return false;
        for (int j = 0; j < 4; j++) {
            if (!(ST(c.x + (j & 1), c.y + (j >> 1)).tile_attrs & TILE_ATTR_WALK)) return false;
        }
    }
    // The hop must actually cross something Link cannot walk over, or it is just a slow walk.
    int from_line = (dy != 0) ? ly : lx;
    bool crosses_gap = false;
    for (int line = from_line + step; line != land; line += step) {
        struct xy c = (dy != 0) ? XY(across, line) : XY(line, across);
        if (ST(c.x, c.y).cost >= (1 << 20)) {
            crosses_gap = true;
            break;
        }
    }
    if (!crosses_gap) return false;

    *land_out = (dy != 0) ? XY(across, land) : XY(land, across);
    *cells_out = ABS(land - from_line);
    return true;
}
#undef ST


// People (the priest, Zelda) stop Link with a touch box of 8 by 8 at his feet, not with his whole
// body, so the rows right above and below them are walkable. The search keeps its usual margin
// around them except in one place: when Link has brought Zelda into the Sanctuary by its back door,
// she and the priest stand under that door, and the one row between them and the wall is the way
// out of the doorway. So from the moment Link stands in a doorway right above Zelda (within
// AP_PEOPLE_THIN_REACH pixels; she is a sprite only when she is not his follower) until he is no
// longer above her, people get their touch boxes only.
#define AP_PEOPLE_THIN_REACH 40
static bool
ap_path_people_thin(const struct ap_screen * searched) {
    // Latched from the doorway on: the walk out of it must be planned the same way at every step.
    static const struct ap_screen * since_doorway = NULL;
    struct xy link = ap_link_xy();
    const struct ap_screen * link_screen = map_screens[XYMAPSCREEN(link)];
    bool above_her = false;
    for (size_t i = 0; link_screen != NULL && i < ARRAYLEN(ap_sprites); i++) {
        if (!ap_sprites[i].active || ap_sprites[i].type != AP_SPRITE_ZELDA || ap_sprites[i].state == 0)
            continue;
        int above = ap_sprites[i].hitbox_tl.y - link.y;
        int aside = ABS(ap_sprites[i].hitbox_tl.x - link.x);
        if (above > 0 && above <= AP_PEOPLE_THIN_REACH && aside <= AP_PEOPLE_THIN_REACH)
            above_her = true;
    }
    if (!above_her || since_doorway != link_screen)
        since_doorway = NULL;
    if (above_her && (ap_map_attr(link) & 0xf0) == 0x80)
        since_doorway = link_screen;
    return since_doorway != NULL && searched == since_doorway;
}

int
ap_pathfind_local(struct ap_screen * screen, struct xy start_xy, struct xy destination_tl, struct xy destination_br, bool commit)
{
    if (commit) {
        ap_set_targets(0);
        ap_update_map_screen(true);
    }
    // (after the update above: it is what fills in the sprites for this frame)
    const bool path_people_thin = ap_path_people_thin(screen != NULL ? screen : map_screens[XYMAPSCREEN(start_xy)]);


    if (screen == NULL) {
        screen = map_screens[XYMAPSCREEN(start_xy)];
    } else {
        assert_bp(screen == map_screens[XYMAPSCREEN(start_xy)]);
    }

    if (!XYIN(start_xy, screen->tl, screen->br)) {
        LOG("error: Start " PRIXYV " out of screen", PRIXYVF(start_xy));
        return -1;
    }
    if (!XYIN(destination_tl, screen->tl, screen->br)) {
        LOG("error: TL destination " PRIXYV " out of screen", PRIXYVF(destination_tl));
        assert_bp(false);
        return -1;
    }
    if (!XYIN(destination_br, screen->tl, screen->br)) {
        LOG("error: BR destination " PRIXYV " out of screen", PRIXYVF(destination_br));
        return -1;
    }

    if (commit) {
        //LOG("Starting pathfind in screen " PRIBBV ", start " PRIXYV, PRIBBVF(*screen), PRIXYVF(start_xy));
    }

    start_xy = XYFN2(MAX, start_xy, XYOP1(screen->tl, + 16));
    start_xy = XYFN2(MIN, start_xy, XYOP1(screen->br, - 16));

    struct xy size = XYOP2(screen->br, -, screen->tl);
    struct xy grid = XYOP1(size, / 8 + 1);
    struct xy tl_offset = XYOP1(screen->tl, / 8);

    struct xy src = XYOP2(XYOP1(start_xy, / 8), -, tl_offset);
    struct xy dst_tl = XYOP2(XYOP1(destination_tl, / 8), -, tl_offset);
    struct xy dst_br = XYOP2(XYOP1(destination_br, / 8), -, tl_offset);

    uint32_t distance = ap_path_heuristic(src, dst_tl, dst_br);
    if (distance > (size.x + size.y)) {
        printf("error: invalid target " PRIXYV " x " PRIXYV, PRIXYVF(destination_tl), PRIXYVF(destination_br));
        return -1;
    }
    /*
    if (distance < 8) {
        ap_targets[0] = destination;
        return ap_target_count = 1;
    }
    */

    uint16_t lift_mask = TILE_ATTR_LFT0;
    if (*ap_ram.inventory_gloves >= 1) lift_mask |= TILE_ATTR_LFT1;
    if (*ap_ram.inventory_gloves >= 2) lift_mask |= TILE_ATTR_LFT2;
    if (*ap_ram.inventory_hammer >= 1) lift_mask |= TILE_ATTR_HMMR;

    static struct point_state buf[0x82 * 0x82]; 

    // CORNER is used to identify boundaries of 2x2 tiles (like bushes)
    enum corner {
        CORNER_NONE = 0,
        CORNER_TL,
        CORNER_TR,
        CORNER_BL,
        CORNER_BR,
        CORNER_TA, // Left adjacent squares
        CORNER_BA,
        CORNER_AL, // Top adjacent squares
        CORNER_AR,
        CORNER_AA, // Up-Left diagonally adjacent
    };
    if (grid.x * grid.y > 0x80 * 0x80) {
        printf("error: grid too large: " PRIXY "\n", PRIXYF(grid));
        return -1;
    }

    // Make a state[y][x]
    struct point_state (*state)[grid.x + 2] = (void *) &buf[0x83];

    // Check if cache is valid
    static struct ap_screen *last_pf_screen = NULL;
    static uint32_t last_frame = 0;
    if (false && last_pf_screen == screen && last_frame == ap_frame) {
        for (uint16_t y = 0; y < grid.y; y++) {
            for (uint16_t x = 0; x < grid.x; x++) {
                assert_bp(&state[y][x] == &buf[0x83 + (grid.x + 2) * y + x]);
                state[y][x].from = NULL;
                state[y][x].gscore = (uint32_t) -1;
                state[y][x].fscore = (uint32_t) -1;
            }
        }
    } else {
        last_pf_screen = screen;
        last_frame = ap_frame;

        for (size_t i = 0; i < 0x82 * 0x82; i++) {
            buf[i].ledge = 0xFF;
        } 

        for (uint16_t y = 0; y < grid.y; y++) {
            for (uint16_t x = 0; x < grid.x; x++) {
                assert_bp(&state[y][x] == &buf[0x83 + (grid.x + 2) * y + x]);
                state[y][x].from = NULL;
                state[y][x].hook_dir = DIR_NONE;
                state[y][x].xy = XYOP1(XYOP2(XY(x, y), +, tl_offset), * 8);
                state[y][x].gscore = (uint32_t) -1;
                state[y][x].fscore = (uint32_t) -1;
                state[y][x].cost = 0;
                state[y][x].corner = CORNER_NONE;
                state[y][x].ledge = 0;
                state[y][x].tile_attrs = 0;
            }
        }
        for (uint16_t y = 0; y < grid.y; y++) {
            for (uint16_t x = 0; x < grid.x; x++) {
                uint32_t cost = 0;
                struct xy mapxy = XYOP2(XYOP1(XY(x, y), * 8), +, screen->tl);
                uint8_t raw_tile = ap_map_attr(mapxy);
                uint16_t tile = ap_tile_attrs[raw_tile];
                // Indoors, 0x27 is never a hammer peg (dungeon pegs are 0x70-0x7F replacement tiles):
                // it is a pushed block, an opened chest or a statue. Solid, not hammerable (#5).
                if (raw_tile == 0x27 && XYINDOORS(screen->tl)) tile = 0;
                state[y][x].tile_attrs = tile;
                state[y][x].raw_tile = raw_tile;
                uint8_t ledge_mask = 0;
                uint8_t ledge_dir = DIR_NONE;
                //if (tile & (TILE_ATTR_WALK | TILE_ATTR_DOOR)) {
                if (tile & (TILE_ATTR_WALK)) {
                    cost = 0;
                } else if ((tile & TILE_ATTR_DOOR) && XYL1DIST(XY(x, y), src) <= 3) {
                    cost = 0;
                } else if (tile & TILE_ATTR_LDGE) {
                    cost = (1 << 20); // calculated at search time
                    //cost = 0;
                    assert_bp((raw_tile &~0x7) == 0x28);
                    ledge_mask = 1ul << (raw_tile & 0x7);
                    ledge_dir = (raw_tile & 0x7) + 1;
                } else if (tile & lift_mask) {
                    cost = 20;
                    if (state[y][x].corner == CORNER_NONE && raw_tile != 0x55)  {
                        state[y][x].corner = CORNER_TL;
                        state[y][x+1].corner = CORNER_TR;
                        state[y+1][x].corner = CORNER_BL;
                        state[y+1][x+1].corner = CORNER_BR;
                        if (state[y][x-1].corner == CORNER_NONE) {
                            state[y][x-1].corner = CORNER_TA;
                            state[y+1][x-1].corner = CORNER_BA;
                        }
                        if (state[y-1][x-1].corner == CORNER_NONE) {
                            state[y-1][x-1].corner = CORNER_AA;
                        }
                        if (state[y-1][x-0].corner == CORNER_NONE) {
                            state[y-1][x-0].corner = CORNER_AL;
                        }
                        if (state[y-1][x+1].corner == CORNER_NONE) {
                            state[y-1][x+1].corner = CORNER_AR;
                        }
                    }
                // XXX This was correct; but it breaks caching
                } else if (XYIN(mapxy, destination_tl, destination_br)) {
                    cost = 0;
                } else if (raw_tile == 0x1C) {
                    cost = 1000;
                } else {
                    cost = (1 << 20);
                }

                // Pit collision is weird
                state[y-1][x-1].cost += cost;
                if (!(tile & TILE_ATTR_EDGE)) {
                    state[y-0][x-0].cost += cost;
                    state[y-0][x-1].cost += cost;
                    state[y-1][x-0].cost += cost;
                }

                //state[y+1][x+1].ledge |= ledge_mask;
                //state[y+1][x-0].ledge |= ledge_mask;
                //state[y+1][x-1].ledge |= ledge_mask;
                //state[y+1][x-2].ledge |= ledge_mask;
                //state[y-0][x+1].ledge |= ledge_mask;
                state[y-0][x-0].ledge |= ledge_mask;
                state[y-0][x-1].ledge |= ledge_mask;
                //state[y-0][x-2].ledge |= ledge_mask;
                //state[y-1][x+1].ledge |= ledge_mask;
                state[y-1][x-0].ledge |= ledge_mask;
                state[y-1][x-1].ledge |= ledge_mask;
                //state[y-1][x-2].ledge |= ledge_mask;
                //state[y-2][x+1].ledge |= ledge_mask;
                //state[y-2][x-0].ledge |= ledge_mask;
                //state[y-2][x-1].ledge |= ledge_mask;
                //state[y-2][x-2].ledge |= ledge_mask;
                // Down-facing ledges (0x29 down, 0x2D down-left, 0x2F down-right): the game checks for a
                // ledge a little below Link's 16 px body, so standing one row above the ledge and pressing
                // down (even to fix a 1 px drift) jumps him off. That dropped Link off the Library Yard
                // ramp over and over (#2). Make that row expensive so paths keep a tile of clearance.
                if ((raw_tile == 0x29 || raw_tile == 0x2D || raw_tile == 0x2F) && y >= 2 && x >= 1) {
                    state[y-2][x-1].cost += AP_LEDGE_EDGE_COST;
                    state[y-2][x-0].cost += AP_LEDGE_EDGE_COST;
                }
                // There's something particuarly thorny about 0x2D ledges (LD)
                if (raw_tile == 0x2D) {
                    state[y][x+1].cost += cost;
                    state[y][x+1].ledge |= ledge_mask;
                    state[y][x+2].cost += cost;
                    state[y][x+2].ledge |= ledge_mask;
                }

                /*
                if (ledge_dir != DIR_NONE) {
                    if (ledge_dir == DIR_U || ledge_dir == DIR_LU || ledge_dir == DIR_RU) {
                        state[y-2][x+0].cost += cost;
                        state[y-2][x+0].ledge |= ledge_mask;
                    }
                    if (ledge_dir == DIR_D || ledge_dir == DIR_LD || ledge_dir == DIR_RD) {
                        state[y+1][x+0].cost += cost;
                        state[y+1][x+0].ledge |= ledge_mask;
                    }
                    if (ledge_dir == DIR_L || ledge_dir == DIR_LU || ledge_dir == DIR_LD) {
                        state[y+0][x-2].cost += cost;
                        state[y+0][x-2].ledge |= ledge_mask;
                    }
                    if (ledge_dir == DIR_R || ledge_dir == DIR_RU || ledge_dir == DIR_RD) {
                        state[y+0][x+1].cost += cost;
                        state[y+0][x+1].ledge |= ledge_mask;
                    }
                }
                */

                if (x < 1 || x >= grid.x - 1 ||
                    y < 1 || y >= grid.y - 1) {
                    state[y][x].cost = (1 << 20);
                } else if (x < 3 || x >= grid.x - 3 ||
                           y < 3 || y >= grid.y - 3) {
                    state[y][x].cost += 10000;
                }
            }
        }
        for (uint8_t i = 0; i < 16; i++) {
            if (ap_sprites[i].type == 0) {
                continue;
            }
            // Enemies: costly ground around them, so routes go around (#19). Their hitbox_tl is
            // zeroed by ap_sprites_update (it is only kept for blocking sprites), so use the
            // sprite's own box; before this, no enemy ever got a cost.
            if ((ap_sprites[i].attrs & SPRITE_ATTR_ENMY) && ap_sprites[i].active &&
                    XYIN(ap_sprites[i].tl, screen->tl, screen->br) &&
                    !ap_sprite_is_destination(i, destination_tl, destination_br)) {
                struct xy mid = XY((ap_sprites[i].tl.x + ap_sprites[i].br.x) / 2,
                                   (ap_sprites[i].tl.y + ap_sprites[i].br.y) / 2);
                // Link's cell is his top-left; centre the cost on where his body would touch.
                struct xy center = XYOP1(XYOP2(XYOP2(mid, -, XY(8, 8)), -, screen->tl), / 8);
                for (int dx = -4; dx <= 4; dx++) {
                    for (int dy = -4; dy <= 4; dy++) {
                        struct xy ds = XYOP2(center, +, XY(dx, dy));
                        if (!XYUNDER(ds, grid)) {
                            continue;
                        }
                        state[ds.y][ds.x].cost += MAX(0, 7 - (ABS(dx) + ABS(dy))) * AP_ENEMY_COST_STEP;
                    }
                }
                // An Armos statue that has not come alive (AI state 0; outside the Eastern Palace)
                // is solid and not in the tile map: a wall the size of Link's body round it.
                // Without this Link walked into one on the way to Sahasrahla and stayed there.
                // A woken one is an ordinary enemy (it stands in the way to the palace door).
                if (ap_sprites[i].type == 0x51 && ap_sprites[i].ai_state == 0) {
                    struct xy w_tl = XYOP1(XYOP2(XYOP2(ap_sprites[i].tl, -, XY(15, 15)), -, screen->tl), / 8);
                    struct xy w_br = XYOP1(XYOP2(XYOP2(ap_sprites[i].br, -, XY(1, 1)), -, screen->tl), / 8);
                    struct xy ds;
                    for (ds.x = w_tl.x; ds.x <= w_br.x; ds.x++) {
                        for (ds.y = w_tl.y; ds.y <= w_br.y; ds.y++) {
                            if (XYUNDER(ds, grid)) state[ds.y][ds.x].cost += (1 << 12);
                        }
                    }
                }
            }
            if (!XYIN(ap_sprites[i].hitbox_tl, screen->tl, screen->br)) {
                continue;
            }
            // State 0 is an empty slot: the sprite is gone (Zelda once she follows Link), and
            // its last position must not stay a wall.
            // A follower to fetch (she has a node to talk to: Zelda in her cell, not Zelda in the
            // Sanctuary) is walked into: her own box must not wall off the walk to her. Her map
            // node is no larger than the box, so no cell of it would be left to reach.
            if ((ap_sprites[i].attrs & SPRITE_ATTR_FLLW) && (ap_sprites[i].attrs & SPRITE_ATTR_TALK) &&
                    ap_sprite_is_destination(i, destination_tl, destination_br)) {
                continue;
            }
            // The same for anyone Link walks up to and talks to (Sahasrahla, for the boots), but
            // only on the walk to that very sprite: the pots behind him are not a reason to walk into him.
            if ((ap_sprites[i].attrs & SPRITE_ATTR_TALK) && XYIN(destination_tl, ap_sprites[i].tl, ap_sprites[i].br) &&
                    XYIN(destination_br, ap_sprites[i].tl, ap_sprites[i].br)) {
                continue;
            }
            if ((ap_sprites[i].attrs & (SPRITE_ATTR_BLKF | SPRITE_ATTR_BLKS)) &&
                ap_sprites[i].state != 0x00 &&
                ap_sprites[i].state != 0x0A && // carried
                ap_sprites[i].state != 0x06) { // thrown
                assert_bp(ap_sprites[i].state == 0x08 || 
                        ap_sprites[i].state == 0x09);
                //volatile struct xy center = XYOP1(XYOP2(ap_sprites[i].hitbox_tl, -, screen->tl), / 8);
                //assert_bp(i != 11);
                struct xy hb_tl = XYOP2(ap_sprites[i].hitbox_tl, -, screen->tl);
                struct xy hb_br= XYOP2(ap_sprites[i].hitbox_br, -, screen->tl);
                hb_tl = XYOP1(hb_tl, / 8);
                hb_br = XYOP1(hb_br, / 8);
                hb_tl = XYOP1(hb_tl, -1);
                hb_br = XYOP1(hb_br, +1);
                if (ap_sprites[i].type == AP_SPRITE_PRIEST || ap_sprites[i].type == AP_SPRITE_ZELDA) {
                    if (path_people_thin) {
                        hb_tl.y = (ap_sprites[i].hitbox_tl.y - screen->tl.y) / 8;
                        hb_br.y = (ap_sprites[i].hitbox_br.y - screen->tl.y) / 8;
                    }
                }
                if (ap_sprites[i].type == AP_SPRITE_MANTLE) {
                    // The mantle hangs on the wall and only its lower edge reaches over the floor.
                    // No spare row below it: the row under its edge is the only way along the
                    // wall behind the thrones, and Link does walk it. The door the mantle covers
                    // keeps the spare row, so it still counts as out of reach.
                    bool covered = destination_tl.x <= ap_sprites[i].hitbox_br.x && destination_br.x >= ap_sprites[i].hitbox_tl.x
                        && destination_tl.y <= ap_sprites[i].hitbox_br.y + 8;
                    if (!covered)
                        hb_br.y = (ap_sprites[i].hitbox_br.y - screen->tl.y) / 8;
                }
                /*
                if (i == 11) {
                    LOG(TERM_BOLD("11:") " " PRIXYV, PRIXYVF(center));
                }
                */
                struct xy ds;
                for (ds.x = hb_tl.x; ds.x <= hb_br.x; ds.x++) {
                    for (ds.y = hb_tl.y; ds.y <= hb_br.y; ds.y++) {
                        if (!XYUNDER(ds, grid)) {
                            continue;
                        }
                        state[ds.y][ds.x].cost += (1 << 20);
                    }
                }
            }
        }
    }

    // Hack to round when there is an obstacle nearby
    // Doesn't handle diagonals perfectly, but should be fine?
    if ((start_xy.x & 0x7) != 0 &&
        state[src.y][src.x].cost > state[src.y][src.x+1].cost) {
        src.x += 1;
        if (commit) LOG("Nudged X start");
    }
    if ((start_xy.y & 0x7) != 0 &&
        state[src.y][src.x].cost > state[src.y+1][src.x].cost) {
        src.y += 1;
        if (commit) LOG("Nudged Y start");
    }
    if (save_local_state || commit) {
        ap_print_pathfind_local_state(buf, grid);
    }

    // Hack to nudge starting poing if we are "trapped" (probably inside a sprite)
    if (state[src.y][src.x].cost >= (1 << 20)) {
        const uint32_t min_cost = state[src.y][src.x].cost;
        if (state[src.y-2][src.x-2].cost < min_cost) {
            src.x += -2;
            src.y += -2;
        } else if (state[src.y+2][src.x-2].cost < min_cost) {
            src.x += -2;
            src.y += +2;
        } else if (state[src.y-2][src.x+2].cost < min_cost) {
            src.x += +2;
            src.y += -2;
        } else if (state[src.y+2][src.x+2].cost < min_cost) {
            src.x += +2;
            src.y += +2;
        }
    }

    const bool can_hook = ap_has_hookshot();
    const bool indoors = XYINDOORS(screen->tl);

    static struct pq * pq = NULL;
    if (pq == NULL) {
        pq = pq_create(sizeof(struct xy));
        if (pq == NULL) exit(1);
    }
    pq_clear(pq);
    pq_push(pq, 0, &src);

    struct point_state start_ps = { .xy = start_xy };
    state[src.y][src.x].from = &start_ps;
    state[src.y][src.x].fscore = 0;
    state[src.y][src.x].gscore = 0;
    
    size_t r;
    struct xy final_xy;
    uint64_t min_heuristic = -1;
    for (r = 0; r < 0x80 * 0x80 + 100; r++) {
        struct xy node;
        uint64_t cost;
        int rc = pq_pop(pq, &cost, &node);
        if (rc != 0)
            goto search_failed;
        if (cost != state[node.y][node.x].fscore)
            continue;
        assert_bp(state[node.y][node.x].ledge != 0xFF);
        const struct point_state *const node_state = &state[node.y][node.x];
        for (uint8_t i = 1; i < 9; i++) {
            struct xy neighbor = XYOP2(node, +, dir_dxy[i]);
            const struct point_state *const neighbor_state = &state[neighbor.y][neighbor.x];
            if (neighbor.x >= grid.x || neighbor.y >= grid.y)
                continue;
            assert_bp(state[neighbor.y][neighbor.x].ledge != 0xFF);
            if (state[neighbor.y][neighbor.x].raw_tile == 0x1C)
                continue;

            // Only pick up objects if you are square with them
            if (i == DIR_U || i == DIR_D || i >= 5) {
                if ((state[neighbor.y][node.x].tile_attrs & lift_mask) !=
                    (state[neighbor.y][node.x+1].tile_attrs & lift_mask))
                    continue;
            }
            if (i == DIR_L || i == DIR_R || i >= 5) {
                if ((state[node.y][neighbor.x].tile_attrs & lift_mask) !=
                    (state[node.y+1][neighbor.x].tile_attrs & lift_mask))
                    continue;
            }
            enum corner corner = state[neighbor.y][neighbor.x].corner;
            if (corner != CORNER_NONE) {
                if (i >= 5) continue;
                //if ((neighbor_state - node_state) != (node_state - node_state->from)) continue;
                if ((i == DIR_D || i == DIR_U) && !(corner == CORNER_AL || corner == CORNER_TL || corner == CORNER_BL))
                    continue;
                if ((i == DIR_L || i == DIR_R) && !(corner == CORNER_TA || corner == CORNER_TL || corner == CORNER_TR))
                    continue;
            }
            /*
            // Handle stairs
            if (state[node.y][node.x].raw_tile == 0x3E ||
                state[node.y][node.x].raw_tile == 0x1E) {
                // FIXME: This needs to change now that we've refactored
                // BG1/BG2  to be different screens
                neighbor.x ^= 0x200 / 8;
                //neighbor = XYOP2(neighbor, +, dir_dxy[i]);
                //neighbor = XYOP2(neighbor, +, dir_dxy[i]);
                assert_bp(XYUNDER(neighbor, grid));
            }
            */
            if ((state[neighbor.y][neighbor.x].ledge) && i >= 5) {
                // Stick to cardinal directions near ledges of any kind
                continue;
            }
            // Jump down ledges (disabled)
            uint8_t ledge_mask = 1ul << (i - 1);
            assert(ledge_mask != 0);
            if (false && (state[node.y][node.x].ledge & ledge_mask)) {
                bool fail_ledge = false;
                int iters = 0;
                while (true) {
                    if (!XYUNDER(neighbor, grid)) {
                        fail_ledge = true;
                        break;
                    }
                    if (state[neighbor.y][neighbor.x].raw_tile == 0x1C) {
                        // XXX this is broken now that screens are split by layer
                        assert_bp(neighbor.x & (0x200 / 8));
                        neighbor.x -= 0x200 / 8;
                        neighbor = XYOP2(neighbor, +, dir_dxy[i]);
                        assert_bp(XYUNDER(neighbor, grid));
                    } else if (state[neighbor.y][neighbor.x].cost < (1 << 20) &&
                        state[neighbor.y][neighbor.x].ledge == 0) {
                        break;
                    }
                    if (state[neighbor.y][neighbor.x].tile_attrs & TILE_ATTR_SWIM) {
                        fail_ledge = true;
                        break;
                    }
                    //assert_bp(state[neighbor.y][neighbor.x].ledge != 0xFF);
                    iters++;
                    struct xy next_neighbor = XYOP2(neighbor, +, dir_dxy[i]);
                    if (!XYUNDER(next_neighbor, grid))
                        break;
                    neighbor = next_neighbor;
                }
                if (fail_ledge)
                    continue;
                if (commit) LOG("Ledge %u in %d iters from " PRIXYV " to " PRIXYV, i, iters, PRIXYVF(node), PRIXYVF(neighbor));
                assert_bp(XYUNDER(neighbor, grid));
            } else if (state[node.y][node.x].ledge != 0) {
                continue;
            } else if (state[neighbor.y][neighbor.x].ledge != 0) {
                continue;
            }
            assert_bp(XYUNDER(neighbor, grid));

            uint32_t gscore = state[node.y][node.x].gscore;
            gscore += dir_cost[i];
            if (true || !(state[node.y][node.x].ledge & ledge_mask)) {
                uint32_t step_cost = state[neighbor.y][neighbor.x].cost;
                if (i >= 5) {
                    step_cost = MAX(step_cost, state[neighbor.y][node.x].cost);
                    step_cost = MAX(step_cost, state[node.y][neighbor.x].cost);
                }
                gscore += step_cost;
                //if (!XYIN(neighbor, dst_tl, XYOP1(dst_br, -1))
                //    && XYL1DIST(neighbor, src) > 2) {
                //    gscore += step_cost;
                //}
            }
            if (gscore >= (1 << 20))
                continue;
            if (gscore >= state[neighbor.y][neighbor.x].gscore)
                continue;

            uint32_t heuristic = ap_path_heuristic(neighbor, dst_tl, dst_br);
            if (heuristic == 0) {
                assert_bp(XYIN(neighbor, dst_tl, dst_br));
                final_xy = neighbor;
                state[neighbor.y][neighbor.x].from = &state[node.y][node.x];
                state[neighbor.y][neighbor.x].gscore = gscore;
                state[neighbor.y][neighbor.x].hook_dir = DIR_NONE;
                goto search_done;
            }

            min_heuristic = MIN(heuristic, min_heuristic);
            uint32_t fscore = gscore + heuristic;
            state[neighbor.y][neighbor.x].from = &state[node.y][node.x];
            state[neighbor.y][neighbor.x].gscore = gscore;
            state[neighbor.y][neighbor.x].fscore = fscore;
            state[neighbor.y][neighbor.x].hook_dir = DIR_NONE;
            
            // Issue: neighbor.y == grid.y
            assert_bp(XYUNDER(neighbor, grid));
            assert_bp(state[neighbor.y][neighbor.x].ledge != 0xFF);
            pq_push(pq, fscore, &neighbor);
        }

        // Hookshot hops over gaps (only with the hookshot; see ap_hook_find_hop)
        if (can_hook && node_state->ledge == 0) {
            for (uint8_t d = DIR_U; d <= DIR_R; d++) {
                struct xy land;
                int cells;
                if (!ap_hook_find_hop(&state[0][0], grid.x + 2, grid, node, d, indoors, &land, &cells))
                    continue;
                if (ap_hook_failed_before(node_state->xy, d))
                    continue;
                uint32_t gscore = node_state->gscore + (uint32_t) cells * dir_cost[d] + AP_HOOK_COST
                    + state[land.y][land.x].cost;
                if (gscore >= (1 << 20) || gscore >= state[land.y][land.x].gscore)
                    continue;
                state[land.y][land.x].from = &state[node.y][node.x];
                state[land.y][land.x].gscore = gscore;
                state[land.y][land.x].hook_dir = d;
                uint32_t heuristic = ap_path_heuristic(land, dst_tl, dst_br);
                if (heuristic == 0) {
                    final_xy = land;
                    goto search_done;
                }
                min_heuristic = MIN(heuristic, min_heuristic);
                state[land.y][land.x].fscore = gscore + heuristic;
                pq_push(pq, gscore + heuristic, &land);
            }
        }
    }
    if (commit) LOG("A* timed out, min heuristic: %" PRIu64, (uint64_t) min_heuristic);
    return -1;
search_failed:
    if (commit) LOG("A* failed, min heuristic: %" PRIu64, (uint64_t) min_heuristic);
    return -1;
search_done:;
    //if (commit) LOG("A* done in %zu steps, pq size = %zu", r, pq_size(pq));

    struct point_state * next = &state[final_xy.y][final_xy.x];
    int final_gscore = next->gscore;
    if (!commit) {
        return final_gscore;
    }

    size_t count = 0;
    ap_targets[count++] = (struct ap_target) { .tl = XY(
            MIN(next->xy.x, destination_br.x - 15),
            MIN(next->xy.y, destination_br.y - 15)),
        .joypad = 0, .joypad_mask = 0,
    };

    struct xy last_dir = XY(1, 2);
    struct xy last_xy = next->xy;
    while (next != NULL && next->from != NULL) {
        struct xy dir = XYOP2(next->xy, -, last_xy);
        assert_bp(next->from == NULL || !XYEQ(next->from->xy, XY(0,0)));
        assert_bp(next->raw_tile != 0x10);

        if (next->hook_dir != DIR_NONE) {
            // Landing point of a hookshot hop; the launch point is the next one added (next->from)
            ap_targets[count++] = (struct ap_target) { .tl = next->xy, .hook_dir = next->hook_dir };
            LOG("Path uses hookshot hop %s to " PRIXY, dir_names[next->hook_dir], PRIXYF(next->xy));
        } else if (!next->ledge) {
            if (true || !XYEQ(dir, last_dir)) {
                //XXX This is normally bad, but for now assume recoil
                //assert_bp(!((next->xy.x <= screen->tl.x + 15) || (next->xy.y <= screen->tl.y + 15)));
                //assert_bp(!((next->xy.x >= screen->br.x - 15) || (next->xy.y >= screen->br.y - 15)));
                ap_targets[count++] = (struct ap_target) { .tl = next->xy };
                //printf("%zu: "PRIXY "\n", count, PRIXYF(ap_targets[count-1]));
            }
        }
        last_dir = dir;
        last_xy = next->xy;
        next = next->from;
    }

    int timeout = ap_set_targets(count);
    ap_target_dst_tl = destination_tl;
    ap_target_dst_br = destination_br;
    ap_target_screen = screen;
    ap_target_scripted = false;
    ap_print_map_screen(screen);
    return final_gscore;
}

int
ap_pathfind_node_distance(const struct ap_node * src, const struct ap_node * dst) 
{
    assert(src->screen == dst->screen);
    if (src->type == NODE_NONE) {
        // Fake node; have to use ap_pathfind_local
        return ap_pathfind_local(src->screen, src->tl, dst->tl, dst->br, false);
    }
    assert(dst->type != NODE_NONE);
    //assert_bp(src->screen->distances_length > 0);
    if (src->screen->distances_stale)
        ap_map_screen_update_distances(src->screen);
    const struct ap_node_distance *dists = src->screen->distances;
    for (size_t i = 0; i < src->screen->distances_length; i++) {
        if (dists[i].src == src && dists[i].dst == dst) {
            return dists[i].distance;
        }
    }
    return -1;
}

int
ap_pathfind_global(struct xy start_xy, struct ap_node * destination, bool commit, int _max_distance)
{
    uint64_t max_distance = UINT64_MAX;
    if (_max_distance > 0) {
        max_distance = (uint64_t) _max_distance;
    }

    struct ap_screen * start_screen = map_screens[XYMAPSCREEN(start_xy)];
    if (start_screen == NULL) {
        LOG("start screen == NULL");
        return -1;
    }
    if (destination->_debug_blocked) {
        return -1;
    }

    static uint64_t iter = 0;
    iter += 2;
    static struct ap_node _start_node;
    struct ap_node * start_node = &_start_node;
    *start_node = (struct ap_node) {
        .screen = start_screen,
        .tl = start_xy,
        .type = NODE_NONE,
        .pgsearch = {
            .iter = iter,
            //.xy = start_xy,
            .from = NULL,
            .distance = 0,
        }
    };

    if (start_screen == destination->screen) {
        int local_dist = ap_pathfind_local(start_screen, start_xy, destination->tl, destination->br, commit);
        if (local_dist >= 0) {
            destination->pgsearch.iter = iter;
            destination->pgsearch.from = start_node;
            return local_dist;
        }
    }

    static struct pq * pq = NULL;
    if (pq == NULL) {
        pq = pq_create(sizeof(struct ap_node *));
        if (pq == NULL) exit(1);
    }
    pq_clear(pq);
    pq_push(pq, 0, &start_node);

    size_t r = 0;
    while (true) {
        r++;
        struct ap_node * node;
        uint64_t distance;
        if (pq_pop(pq, &distance, &node) < 0) 
            goto search_failed;
        if (distance > max_distance)
            goto search_too_far;
        if (node->pgsearch.iter == iter + 1)
            continue;
        bool unlockable = false;
        const struct ap_room_tag * unlock_tag = NULL;
        if (ap_node_islocked(node, &unlockable, &unlock_tag) && !unlockable)
            continue;
        assert(node->pgsearch.iter == iter);
        node->pgsearch.iter++;
        if (node == destination)
            goto search_done;
        assert(node->type == NODE_TRANSITION || node->type == NODE_KEYBLOCK || node == start_node);

        // Try going to an adjacent screen
        if (node->adjacent_node != NULL && node->adjacent_direction != 0) {
            uint64_t d = node->pgsearch.distance + 1000;
            if ((node->adjacent_node->pgsearch.iter == iter &&
                 node->adjacent_node->pgsearch.distance < d) ||
                 node->adjacent_node->pgsearch.iter < iter) {
                node->adjacent_node->pgsearch = (struct ap_node_pgsearch) {
                    .iter = iter,
                    //.xy = XYMID(node->adjacent_node->tl, node->adjacent_node->br),
                    .from = node,
                    .distance = d,
                };
                pq_push(pq, d, &node->adjacent_node);
            }
        }
        
        // Try going to nodes on the same screen
        for (struct ap_node * adj_node = node->screen->node_list->next; adj_node != node->screen->node_list; adj_node = adj_node->next) {
            if (adj_node == node)
                continue;
            if (adj_node->_debug_blocked)
                continue;
            if (!(adj_node == destination || adj_node->type == NODE_TRANSITION || adj_node->type == NODE_KEYBLOCK))
                continue;
            if (adj_node->pgsearch.iter == iter + 1)
                continue;
            // A ledge's landing strip is only arrived at by jumping off the ledge. It is never a
            // waypoint to walk to: the strip is long and partly inside the wall under the ledge,
            // so it looks close to everything along it and Link can't stand on its middle.
            if (adj_node != destination && adj_node->type == NODE_TRANSITION && adj_node->tile_attr == 0x1C &&
                adj_node->adjacent_direction == 0 && adj_node->adjacent_node == NULL)
                continue;
            // Don't 'hop through' transition nodes on the same screen
            if (adj_node->type == NODE_TRANSITION && node->type == NODE_TRANSITION &&
                node->pgsearch.from != NULL && node->pgsearch.from->screen == node->screen && node->pgsearch.from->type == NODE_TRANSITION)
                continue;
            //int delta_distance = ap_pathfind_local(node->screen, node->pgsearch.xy, adj_node->tl, adj_node->br, false);
            int delta_distance = ap_pathfind_node_distance(node, adj_node);
            if (delta_distance < 0)
                continue;

            uint64_t d = node->pgsearch.distance + delta_distance;
            if ((adj_node->pgsearch.iter == iter &&
                 adj_node->pgsearch.distance > d) ||
                 adj_node->pgsearch.iter < iter) {
                 adj_node->pgsearch = (struct ap_node_pgsearch) {
                    .iter = iter,
                    //.xy = XYMID(adj_node->tl, adj_node->br),
                    .from = node,
                    .distance = d,
                };
                pq_push(pq, d, &adj_node);
            }
        }
    }
search_too_far:
    if (commit) LOG("Search exceeded limit after %zu steps (max_distance=%d)", r, _max_distance);
    return _max_distance + 1;
search_failed:
    if (commit) LOG("Search failed after %zu steps (max_distance=%d)", r, _max_distance);
    return -1;
search_done:
    if (commit) LOG("Search done in %zu steps, pq size = %zu", r, pq_size(pq));
    else return destination->pgsearch.distance;

    struct ap_node * next = destination;
    size_t count = 0;
    while (next != NULL) {
        assert(next->pgsearch.iter == iter + 1);
        LOG("    %zu: %s %" PRIu64, count, next->name, (uint64_t) next->pgsearch.distance);
        next = next->pgsearch.from;
        count++;
    }

    return destination->pgsearch.distance;
}

void
ap_print_map_graph()
{
    FILE *graphf = NONNULL(fopen("full_map.dot", "w"));
    fprintf(graphf, "digraph map {\nconcatenate=true\n");
    struct xy link = ap_link_xy();
    int32_t link_min_dist = INT32_MAX;
    struct ap_node * link_nearest_node = NULL;

    FILE *screenf = NONNULL(fopen("screen_map.dot", "w"));
    fprintf(screenf, "strict digraph map {\ngraph [concentrate=true];\n");

    for (struct xy xy = XY(0, 0); xy.y < 0x8000; xy.y += 0x100) {
        if (!map_screen_mask_y[xy.y / 0x100]) continue;
        for (xy.x = 0; xy.x < 0xC000; xy.x += 0x100) {
            if (!map_screen_mask_x[xy.x / 0x100]) continue;
            struct ap_screen * screen = map_screens[XYMAPSCREEN(xy)];
            if (screen == NULL || !XYEQ(screen->tl, xy)) continue;

            fprintf(graphf, "subgraph cluster_%p { color=black; label=\"%s\"\n", screen, screen->name);
            fprintf(screenf, "s%#x [label=\"%s\" shape=\"rect\"];\n", screen->id, screen->name);
            if (XYIN(link, screen->tl, screen->br)) {
                fprintf(screenf, "s%#x [color=\"green\"];\n", screen->id);
            }

            for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                const char *shape = "oval";
                switch (node->type) {
                case NODE_TRANSITION: shape = "box"; break;
                case NODE_CHEST: shape = "house"; break;
                case NODE_ITEM: shape = "house"; break;
                case NODE_SWITCH: shape = "parallelogram"; break;
                default: break;
                }
                const char *special = "";
                if (node->_debug_blocked) {
                    special = "fillcolor=grey";
                }
                fprintf(graphf, " n%p [label=\"%s\" shape=%s %s]\n", node, node->name, shape, special);
            }
            fprintf(graphf, "}\n");

            for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                struct xy node_mid = XYMID(node->tl, node->br);
                if (XYL1DIST(link, node_mid) < link_min_dist) {
                    link_min_dist = XYL1DIST(link, node_mid);
                    link_nearest_node = node;
                }

                if (node->adjacent_node != NULL) {
                    fprintf(graphf, " n%p -> n%p [label=%s color=purple]\n", node, node->adjacent_node, dir_names[node->adjacent_direction]);
                    fprintf(screenf, "s%#x -> s%#x;\n", screen->id, node->adjacent_node->screen->id);
                }
                if (node->type == NODE_CHEST) {
                    if (ap_pathfind_node(node, false, -1) < 0) {
                        fprintf(screenf, "s%#x [color=red];\n", screen->id);
                    } else {
                        fprintf(screenf, "s%#x [color=blue];\n", screen->id);
                    }
                }

                for (struct ap_node * node2 = node->next; node2 != screen->node_list; node2 = node2->next) {
                    if (node->type != NODE_TRANSITION && node2->type != NODE_TRANSITION) continue;
                    int dist1 = ap_pathfind_local(screen, XYMID(node->tl, node->br), node2->tl, node2->br, false);
                    int dist2 = ap_pathfind_node_distance(node, node2);
                    if (dist2 >= 0) {
                        fprintf(graphf, " n%p -> n%p [color=blue dir=both]\n", node, node2);
                        //assert(node->type != NODE_TRANSITION || dist1 >= 0);
                    } else {
                        //assert(node->type != NODE_TRANSITION || dist1 < 0);
                    }
                }
            }
        }
    }

    for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
        if (goal->node == NULL) continue;
        fprintf(graphf, " n%p [color=red];\n", goal->node);
    }

    fprintf(graphf, " n%p [color=green];\n", link_nearest_node);
    fprintf(graphf, "}\n");
    fclose(graphf);

    fprintf(screenf, "}\n");
    fclose(screenf);
    LOG("Exported map graph to full_map.dot and screens to screen_map.dot");
}

void
ap_print_pathfind_local_state(struct point_state *buf, struct xy grid) {
    struct point_state (*state)[grid.x + 2] = (void *) &buf[0x83];
    struct xy link = ap_link_xy();
    link = XYOP1(link, & 0xFFF8);

    FILE * mapf = fopen("local_cost.pgm.tmp", "w");
    fprintf(mapf, "P6 %u %u %u\n", grid.x, grid.y, 255);
    for (uint16_t y = 0; y < grid.y; y++) {
        for (uint16_t x = 0; x < grid.x; x++) {
            uint32_t cost = state[y][x].cost;
            uint8_t c = 0;
            if (cost >= (1 << 20)) {
                c = 0;
            } else if (cost >= 10000) {
                c = 25;
            } else if (cost >= 1000) {
                c = 40;
            } else if (cost > 200) {
                c = 50;
            } else {
                c = 255 - cost;
            }
            if (XYEQ(state[y][x].xy, link)) {
                fputc(0, mapf);
                fputc(255, mapf);
                fputc(c, mapf);
            } else {
                fputc(c, mapf);
                fputc(c, mapf);
                fputc(c, mapf);
            }
        }
    }
    fclose(mapf);
    rename("local_cost.pgm.tmp", "local_cost.pgm");
}

void
ap_print_map_full()
{
    ap_print_state();
    ap_print_map_graph();
    FILE * mapf = fopen("full_map.pgm.tmp", "w");
    uint16_t size_x = 0, size_y = 0;
    for (size_t i = 0; i < 0xC0; i++) {
        if (map_screen_mask_x[i]) size_x += 0x100 / 8;
        if (map_screen_mask_y[i]) size_y += 0x100 / 8;
    }
    fprintf(mapf, "P6 %u %u %u\n", size_x, size_y, 255);
    //fprintf(mapf, "P6 %u %u %u\n", 0x800, 0x800, 255);

    struct xy link = ap_link_xy();
    struct xy link_tl = link;
    struct xy link_br = XYOP1(link, + 15);

    // Overworld: (0, 0)
    // Dark World: (0, 1)?
    // Underworld: (4, 0) x (7, 2)?
    // Zora's Domain: ?
    // Pedistal: ?
    //for (struct xy xy = XY(0, 0); xy.y < 0x8000; xy.y += 8) {
    for (struct xy xy = XY(0, 0); xy.y < 0x8000; xy.y += 8) {
        if (!map_screen_mask_y[xy.y / 0x100]) continue;
        //for (xy.x = 0; xy.x < 0x8000; xy.x += 8) {
        for (xy.x = 0; xy.x < 0xC000; xy.x += 8) {
            if (!map_screen_mask_x[xy.x / 0x100]) continue;
            //if (xy.x >= 0x1000 && xy.x < 0x4000) continue;
            //if ((xy.y & 0x2000) || (xy.x & 0x2000)) continue;
            if ((xy.y % 0x1000) == 0 || (xy.x % 0x1000) == 0) {
                fputc(200, mapf);
                fputc(0, mapf);
                fputc(200, mapf);
                goto next_point;
            }
            uint8_t tile_attr = 0x80; // default: grey
            struct ap_screen * screen = map_screens[XYMAPSCREEN(xy)];
            if (screen != NULL) {
                tile_attr = ap_map_attr(xy);
            }
            if (screen != NULL && (xy.y % 0x100) == 8 && (xy.x % 0x100) == 8) {
                if (screen->dungeon_room != (uint16_t) -1) {
                    uint16_t state = ap_ram.sram_room_state[screen->dungeon_room];
                    //LOG("Room: %#6x State: %#6x", screen->dungeon_room, state);
                    if ((xy.y % 0x200) == 8 && (xy.x % 0x200) == 8) {
                        fputc(100, mapf); fputc(50, mapf); fputc((state & 0x8) ? 255 : 20, mapf);
                    } else if ((xy.y % 0x200) == 8) {
                        fputc(100, mapf); fputc(50, mapf); fputc((state & 0x4) ? 255 : 20, mapf);
                    } else if ((xy.x % 0x200) == 8) {
                        fputc(100, mapf); fputc(50, mapf); fputc((state & 0x2) ? 255 : 20, mapf);
                    } else {
                        fputc(100, mapf); fputc(50, mapf); fputc((state & 0x1) ? 255 : 20, mapf);
                    }
                    goto next_point;
                }
            }
            if (screen != NULL && (xy.y % 0x200) == 16 && (xy.x % 0x200) < (8 * 13)) {
                uint16_t state = ap_ram.sram_room_state[screen->dungeon_room];
                uint8_t bit = (xy.x % 0x200) / 8;
                if (bit > 0 && screen->dungeon_room != (uint16_t) -1) {
                    fputc(100, mapf);
                    fputc((state & (1 << (15 - bit))) ? 255 : 20, mapf);
                    fputc(20, mapf);
                    goto next_point;
                }
            }
            if (XYIN(xy, link_tl, link_br)) {
                fputc(0, mapf);
                fputc(128, mapf);
                fputc(0, mapf);
                goto next_point;
            }
            for (size_t i = 0; i < ap_target_count; i++) {
                if (XYIN(xy, ap_targets[i].tl, XYOP1(ap_targets[i].tl, +8))) {
                    fputc(0, mapf);
                    fputc(255 - tile_attr, mapf);
                    fputc(255, mapf);
                    goto next_point;
                }
            }
            for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
                if (goal->node == NULL) {
                    continue;
                }
                if (XYIN(xy, goal->node->tl, goal->node->br)) {
                    //if (ap_graph_is_blocked(&goal->graph)) {
                    if (!ap_req_is_satisfied(&goal->req)) {
                        fprintf(mapf, "%c%c%c", 200, 0, 100);
                    } else {
                        fprintf(mapf, "%c%c%c", 255, 255 - goal->attempts * 64, 0);
                    }
                    goto next_point;
                }
            }
            if (screen != NULL) {
                for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                    if (node->adjacent_node == NULL)
                        continue;
                    if (!XYIN(xy, node->tl, node->br))
                        continue;
                    fprintf(mapf, "%c%c%c", 128, 255, 0);
                    goto next_point;
                }
            }
            fputc(255 - tile_attr, mapf);
            fputc(255 - tile_attr, mapf);
            fputc(255 - tile_attr, mapf);
next_point:;
        }
    }
    fclose(mapf);
    rename("full_map.pgm.tmp", "full_map.pgm");
    LOG("Exported full map");
}

void
ap_print_state()
{
    FILE * mapf = fopen("map_attrs.pgm", "w");
    fprintf(mapf, "P5 %u %u %u\n", 0x1000, 0x1000, 255);
    for (struct xy xy = XY(0, 0); xy.y < 0x8000; xy.y += 8) {
        for (xy.x = 0; xy.x < 0x8000; xy.x += 8) {
            uint8_t tile_attr = 0xFF; // default
            struct ap_screen * screen = map_screens[XYMAPSCREEN(xy)];
            if (screen != NULL) {
                tile_attr = ap_map_attr(xy);
            }
            fputc(tile_attr, mapf);
        }
    }
    fclose(mapf);
    LOG("Exported map_attrs.pgm");

    FILE * screenf = fopen("screens.txt", "w");
    for (size_t i = 0; i < sizeof(map_screens) / sizeof(*map_screens); i++) {
        struct ap_screen * screen = map_screens[i];
        if (screen == NULL)
            continue;
        if (XYMAPSCREEN(screen->tl) != i)
            continue;
        fprintf(screenf, "[screen %s]\n", screen->name);
        for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
            struct ap_node n;
            n.tl = XYOP2(node->tl, -, screen->tl);
            n.br = XYOP2(node->br, -, screen->tl);
            fprintf(screenf, "    node: %s " PRIBBWH " ", node->name, PRIBBWHF(n));
            if (node->type == NODE_TRANSITION) {
                if (node->adjacent_node) {
                    fprintf(screenf, "to screen %s node %s", node->adjacent_node->screen->name, node->adjacent_node->name);
                } else {
                    fprintf(screenf, "unmapped");
                }
            }
            fprintf(screenf, "\n");
        }
    }
    fclose(screenf);
    LOG("Exported screens.txt");
}

int
ap_pathfind_node(struct ap_node * node, bool commit, int max_distance)
{
    /*
    if (node->adjacent_direction) {
        struct xy offset = XYOP1(dir_dxy[node->adjacent_direction], * -7);
        tl = XYOP2(tl, +, offset);
        br = XYOP2(br, +, offset);
    }
    */
    bool unlockable = false;
    const struct ap_room_tag * unlock_tag = NULL;
    if (ap_node_islocked(node, &unlockable, &unlock_tag) && !unlockable) {
        return -1;
    }
    struct xy link = ap_link_xy();
    ap_target_sprite_index = 0;
    return ap_pathfind_global(link, node, commit, max_distance);
}

int
ap_pathfind_sprite(size_t sprite_idx)
{
    struct xy link = ap_link_xy();
    struct ap_screen * screen = map_screens[XYMAPSCREEN(link)];
    assert(screen != NULL);
    assert_bp(XYIN(ap_sprites[sprite_idx].tl, screen->tl, screen->br));
    ap_target_sprite_index = sprite_idx;
    return ap_pathfind_local(screen, link, ap_sprites[sprite_idx].tl, ap_sprites[sprite_idx].br, true);
}
