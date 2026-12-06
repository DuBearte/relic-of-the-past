#include "ap_map_internal.h"
struct ap_screen * map_screens[0x100 * 0x100];
bool map_screen_mask_x[0x100];
bool map_screen_mask_y[0x100];
volatile const struct ap_screen * last_screen = NULL;

struct ap_target ap_targets[2048];
size_t ap_target_count = 0;
int ap_target_timeout = 0;
int ap_target_subtimeout = 0;
bool ap_target_scripted = false;
struct xy ap_target_dst_tl;
struct xy ap_target_dst_br;
uint8_t ap_target_sprite_index = 0;
struct ap_screen * ap_target_screen;

struct ap_hook_request ap_hook_request;


const char * const ap_node_type_names[] = {
#define X(type) [CONCAT(NODE_, type)] = #type,
NODE_TYPE_LIST
#undef X
};

bool add_explore_goals_global = true;
const struct ap_screen_info ap_screen_infos[] = {
    // Light Overworld
    { .id = 0x0402, .name = "North of Kak", },
    { .id = 0x0406, .name = "Sanctuary Yard", },
    { .id = 0x0408, .name = "Graveyard", },
    { .id = 0x040c, .name = "Witches' Yard", },
    { .id = 0x0606, .name = "Castle Yard", },
    { .id = 0x060c, .name = "Ruins", },
    { .id = 0x0600, .name = "Kak Village", .add_explore_goals = true, },
    { .id = 0x0804, .name = "Smith's Yard", .add_explore_goals = true, },
    { .id = 0x0a00, .name = "Maze Race" },
    { .id = 0x0a02, .name = "Library Yard", .add_explore_goals = true, },
    { .id = 0x0a04, .name = "Flute Grove", },
    { .id = 0x0a08, .name = "Link's Yard", },
    { .id = 0x0a68, .name = "Well Uncle", },
    { .id = 0x0b68, .name = "Well Chest", },
    { .id = 0x0c0a, .name = "Fortune Shore", },
    // Overworld Interiors
    { .id = 0x2161, .name = "Link's House", },
    { .id = 0x2178, .name = "Library", },
    { .id = 0x2188, .name = "Witches' Hut", },
    { .id = 0x2198, .name = "Dam Chest", },
    { .id = 0x2550, .name = "Fortune Teller", },
    { .id = 0x1d58, .name = "Bat Cave Exit", },
    { .id = 0x2548, .name = "Smiths' House", },
    { .id = 0x1f68, .name = "Maze Race Entrance", },
    { .id = 0x2388, .name = "Blind's House", .add_explore_goals = true, },
    { .id = 0x23a8, .name = "Blind's Basement", .add_explore_goals = true, },
    { .id = 0x22a8, .name = "Blind's Storage",},
    { .id = 0x1e40, .name = "DM Dark Cave 1",},
    { .id = 0x2369, .name = "Fairy Fountain; Stateful!!!",},
    { .id = 0x2140, .name = "Master Sword Pedestal", },
    // Hyrule Castle
    { .id = 0x0c48, .name = "HC Entrance", },
    { .id = 0x0e50, .name = "HC First Key", .add_explore_goals = true},
    { .id = 0x0f50, .name = "HC Walkway", .include_borders = true, },
    { .id = 0x0f48, .name = "HC Green Guard"},
    { .id = 0x1040, .name = "HC Zelda Jail"},
    { .id = 0x0650, .name = "Sewer Key Door" },
    // Eastern Palace
    { .id = 0x1988, .name = "EP Entrance", },
    { .id = 0x1888, .name = "EP Hall 1", },
    { .id = 0x1688, .name = "EP Dodgeball", },
    { .id = 0x1488, .name = "EP Bigchest", },
    { .id = 0x1490, .name = "EP Catwalk", },
    { .id = 0x1491, .name = "EP 5 pots", },
    { .id = 0x1591, .name = "EP Chest&Ledge", },
    { .id = 0x1481, .name = "EP Crossover", },
    { .id = 0x1580, .name = "EP Stalfos", },
    { .id = -1 },
};





struct xy
ap_box_edge(struct xy tl, struct xy br, int dir) {
    // Return a point that is on the `dir` edge of the bounding box `tl, br`
    struct xy dxy = dir_dxy[dir];
    return XY(
        ((dir_dx[dir] <= 0) ? tl.x : br.x),
        ((dir_dy[dir] <= 0) ? tl.y : br.y));
}

struct xy
ap_link_xy()
{
    // Returns the effective tl coordinate that link interacts with
    // Which is 8 pixels below his head
    struct xy link = XY(*ap_ram.link_x, *ap_ram.link_y + 8);
    if (*ap_ram.in_building) {
        link.x = ((link.x & ~0x1FF) << 2) | (link.x & 0x1FF);
        link.x += 0x4000;
        if (!*ap_ram.link_lower_level) {
            link.x += 0x200;
        }
    } else if (*ap_ram.overworld_dark) {
        link.y += 0x1000;
    }
    return link;
}

void
ap_map_room_bounds(struct xy base, struct xy * tl, struct xy * br) {
    // Only works in current "room"
    uint8_t layout = *ap_ram.room_layout;
    struct xy size = XY(0x200, 0x200);
    bool in_right = (base.x & 0x100) != 0;
    bool in_bottom = (base.y & 0x100) != 0;
    switch (layout >> 2) {
    case ROOM_LAYOUT_A_B_C_D: size = XY(0x100, 0x100); break;
    case ROOM_LAYOUT_AC_BD: size = XY(0x100, 0x200); break;
    case ROOM_LAYOUT_AB_CD: size = XY(0x200, 0x100); break;
    case ROOM_LAYOUT_ABCD: size = XY(0x200, 0x200); break;
    case ROOM_LAYOUT_A_BD_C: size = XY(0x100, (in_right) ? 0x200 : 0x100); break;
    case ROOM_LAYOUT_AC_B_D: size = XY(0x100, (in_right) ? 0x100 : 0x200); break;
    case ROOM_LAYOUT_A_B_CD: size = XY((in_bottom) ? 0x200 : 0x100, 0x100); break;
    case ROOM_LAYOUT_AB_C_D: size = XY((in_bottom) ? 0x100 : 0x200, 0x100); break;
    default: assert_bp(false);
    }
    size = XYOP1(size, - 1);
    struct xy mask = XY(~size.x, ~size.y);
    *tl = XYOP2(base, &, mask);
    *br = XYOP2(*tl, +, size);
}

void
ap_map_bounds(struct xy * topleft, struct xy * bottomright)
{
    if (*ap_ram.in_building) {
        struct xy link = ap_link_xy();
        link.y = CAST16(link.y - 8);
        // Dropping into a room of the top row, Link starts above it: his y wraps below 0 and named
        // a phantom room at row 0xFF (#153). Keep him in his room's rows.
        uint16_t row_top = (uint16_t) (((*ap_ram.dungeon_room >> 4) & 0x1F) * 0x200);
        if (link.y < row_top || link.y > row_top + 0x1FF)
            link.y = (link.y >= 0x8000 || link.y < row_top) ? row_top : (uint16_t) (row_top + 0x1FF);
        ap_map_room_bounds(link, topleft, bottomright);
    } else {
        topleft->x = (uint16_t) (*ap_ram.map_x_offset * 8);
        topleft->y = (uint16_t) (*ap_ram.map_y_offset);
        bottomright->x = (uint16_t) (topleft->x + ((*ap_ram.map_x_mask * 8) | 0xF));
        bottomright->y = (uint16_t) (topleft->y + (*ap_ram.map_y_mask | 0xF));
        if (*ap_ram.overworld_dark) {
            topleft->y += 0x1000;
            bottomright->y += 0x1000;
        }
    }
}

uint16_t
ap_map_attr(struct xy xy)
{
    struct ap_screen * screen = map_screens[XYMAPSCREEN(xy)];
    if (screen == NULL) {
        //LOG("null screen on xy:" PRIXYV, PRIXYVF(xy));
        return 0;
    }

    // Read from cache
    assert(XYIN(xy, screen->tl, screen->br));
    uint16_t y = (xy.y - screen->tl.y) / 8;
    uint16_t x = (xy.x - screen->tl.x) / 8;
    return screen->attr_cache[y][x];
}

bool
ap_map_walkable(struct xy xy)
{
    // Only on screens the bot has mapped: ap_map_attr reads 0 (walkable) anywhere else.
    struct ap_screen * screen = map_screens[XYMAPSCREEN(xy)];
    if (screen == NULL || !XYIN(xy, screen->tl, screen->br))
        return false;
    return (ap_tile_attrs[ap_map_attr(xy)] & TILE_ATTR_WALK) != 0;
}

uint16_t
ap_link_tile_attr(struct xy link)
{
    uint16_t tile = 0;
    tile |= ap_tile_attrs[ap_map_attr(XYOP2(link, +, XY(0, 0)))];
    tile |= ap_tile_attrs[ap_map_attr(XYOP2(link, +, XY(0, 8)))];
    tile |= ap_tile_attrs[ap_map_attr(XYOP2(link, +, XY(8, 0)))];
    tile |= ap_tile_attrs[ap_map_attr(XYOP2(link, +, XY(8, 8)))];
    return tile;
}

uint16_t
ap_map_attr_from_ram(struct xy point)
{
    if (*ap_ram.in_building) {
        assert(XYINDOORS(point));
        if (point.x & 0x200) {
            return ap_ram.dngn_bg2_tattr[XYMAP8(point)];
        } else  {
            // lower level
            return ap_ram.dngn_bg1_tattr[XYMAP8(point)];
        }
    } else {
#define LOAD(x) (*(uint16_t *)ap_emu->base((x) | 0x7E0000))
#define LOAD2(x) (*(uint16_t *)ap_emu->base((x) ))
        //uint16_t six = ((point.y - LOAD(0x708)) & LOAD(0x70A)) << 3;
        //uint16_t x = (((point.x/8) - LOAD(0x70C)) & LOAD(0x70E)) | six;
        uint16_t a, x, m06, tile;

//CODE_008830:        A5 00         LDA $00                   ;
        a = point.y;
//CODE_008832:        38            SEC                       ;
//CODE_008833:        ED 08 07      SBC $0708                 ;
        a -= LOAD(0x708);
//CODE_008836:        2D 0A 07      AND $070A                 ;
        a &= LOAD(0x70A);
//CODE_008839:        0A            ASL A                     ;
//CODE_00883A:        0A            ASL A                     ;
//CODE_00883B:        0A            ASL A                     ;
        a <<= 3;
//CODE_00883C:        85 06         STA $06                   ;
        m06 = a;
//CODE_00883E:        A5 02         LDA $02                   ;
        a = point.x / 8;
//CODE_008840:        38            SEC                       ;
//CODE_008841:        ED 0C 07      SBC $070C                 ;
        a -= LOAD(0x70C);
//CODE_008844:        2D 0E 07      AND $070E                 ;
        a &= LOAD(0x70E);
//CODE_008847:        05 06         ORA $06                   ;
        a |= m06;
//CODE_008849:        AA            TAX                       ;
        x = a;
//CODE_00884A:        BF 00 20 7E   LDA $7E2000,x             ;
        a = tile = LOAD2(0x7E2000 + x);
//CODE_00884E:        0A            ASL A                     ;
//CODE_00884F:        0A            ASL A                     ;
        a <<= 2;
//CODE_008850:        85 06         STA $06                   ;
        m06 = a;
//CODE_008852:        A5 00         LDA $00                   ;
        a = point.y;
//CODE_008854:        29 08 00      AND #$0008                ;
        a &= 0x8;
//CODE_008857:        4A            LSR A                     ;
//CODE_008858:        4A            LSR A                     ;
        a >>= 2;
//CODE_008859:        04 06         TSB $06                   ;
        m06 |= a;
//CODE_00885B:        A5 02         LDA $02                   ;
        a = point.x / 8;
//CODE_00885D:        29 01 00      AND #$0001                ;
        a &= 0x1;
//CODE_008860:        05 06         ORA $06                   ;
        a |= m06;
//CODE_008862:        0A            ASL A                     ;
        a <<= 1;
//CODE_008863:        AA            TAX                       ;
        x = a;
//CODE_008864:        BF 00 80 0F   LDA.l DATA_0F8000,x       ;
        a = LOAD2(0xF8000 + x);
//CODE_008868:        85 06         STA $06                   ;
        m06 = a;
//CODE_00886A:        29 FF 01      AND #$01FF                ;
        a &= 0x1ff;
//CODE_00886D:        AA            TAX                       ;
        x = a;
//CODE_00886E:        BF 59 94 0E   LDA.l DATA_0E9459,x       ;
        a = LOAD2(0xFFD94 + x);
//CODE_008872:        E2 30         SEP #$30                  ;
        a &= 0xFF;
//CODE_008874:        C9 10         CMP #$10                  ;
//CODE_008876:        90 0F         BCC CODE_008887           ;
//CODE_008878:        C9 1C         CMP #$1C                  ;
//CODE_00887A:        B0 0B         BCS CODE_008887           ;
        //if (a < 0x10 || a >= 0x1C) return a;
        if (a >= 0x10 && a < 0x1C) {
//CODE_00887C:        85 06         STA $06                   ;
            m06 = (m06 & 0xFF00) | (a & 0xFF);
//CODE_00887E:        A5 07         LDA $07                   ;
            a = (m06 & 0xFF) >> 8;
//CODE_008880:        29 40         AND #$40                  ;
            a &= 0x40;
//CODE_008882:        0A            ASL A                     ;
//CODE_008883:        2A            ROL A                     ;
//CODE_008884:        2A            ROL A                     ;
            a <<= 3;
            a = (a & 0xF8) | ((a >> 8) & 0x7); // XXX is this right w/ carry?
//CODE_008885:        05 06         ORA $06                   ;
            a |= m06 & 0xFF;
//CODE_008887:        6B            RTL                       ;
        }
        //return a;

        // Patch: make 0x27 always mean a hammerable peg; fences etc turned into a wall. They are
        // still hookshot targets, so they get their own wall value (AP_ATTR_OW_HOOK_POST).
        if (a == 0x27 && tile != 0x021B) {
            return AP_ATTR_OW_HOOK_POST;
        }

        return a;

/*
        uint16_t cy = (uint16_t) (point.y - *ap_ram.map_y_offset) & *ap_ram.map_y_mask;
        uint16_t cx = (uint16_t) ((point.x / 8) - *ap_ram.map_x_offset) & *ap_ram.map_x_mask;
        uint16_t offset = (uint16_t) (cy << 3) | cx;
        uint16_t map16 = (uint16_t) (ap_ram.over_map16[offset/2] << 2);
        uint16_t q = (uint16_t) (((point.y & 0x8) >> 2) | ((point.x & 0x8) >> 3));
        uint16_t x = (uint16_t) (map16 | q);
        uint16_t af = ((uint16_t *) ap_emu->base(0x0F8000))[x];
        uint8_t a = ap_ram.over_tattr[af & 0x1ff];
        if (a < 0x10 || a > 0x1C) return a;
        return 0xff;
        */
    }
}

// An opened chest turns into tile attribute 0x27, the same one the bot reads as a hammer peg. With
// a hammer the bot then plans paths straight through the chest and walks into it forever. Inside a
// chest's own tiles, 0x27 is the opened chest: a wall.
bool
ap_is_opened_chest_tile(struct ap_screen * screen, struct xy xy)
{
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (node->type != NODE_CHEST) continue;
        // The node is the spot in front of the chest; the chest is just above it.
        int height = node->chest_type == 1 ? 24 : 16;
        struct xy tl = XY(node->tl.x, node->tl.y - height);
        struct xy br = XY(node->br.x, node->tl.y - 1);
        if (XYIN(xy, tl, br)) return true;
    }
    return false;
}

bool
ap_screen_refresh_cache(struct ap_screen * screen)
{
    bool change = false;
    for (uint16_t y = 0; y < 0x80; y++) {
        struct xy xy;
        xy.y = screen->tl.y + 8 * y;
        if (xy.y > screen->br.y) break;
        for (uint16_t x = 0; x < 0x80; x++) {
            xy.x = screen->tl.x + 8 * x;
            if (xy.x > screen->br.x) break;
            uint16_t attr = ap_map_attr_from_ram(xy);
            if (attr == 0x27 && *ap_ram.in_building && ap_is_opened_chest_tile(screen, xy))
                attr = 0x01;
            if (attr != screen->attr_cache[y][x]) {
                screen->attr_cache[y][x] = attr;
                change = true;
            }
        }
    }
    return change;
}

struct xy
ap_map16_to_xy(struct xy tl, uint16_t map16)
{
    struct xy xy;
    //xy.x = tl.x + ((map16 & 0x03F) << 4);
    //xy.y = tl.y + ((map16 & 0xFC0) >> 2);
    xy.x = tl.x + ((map16 & 0x07E) << 3) + 8;
    xy.y = tl.y + ((map16 & 0x1F80) >> 3) + 16;
    if (XYEQ(tl, XY(0x0c00, 0x0600))) {
        // XXX: Not sure why this correction is nessassary?
        //xy = XYOP2(xy, -, XY(8, 16));
        xy.x = tl.x + ((map16 & 0x07F) << 3);
        xy.y = tl.y + ((map16 & 0xFC0) >> 3);
    }
    return xy;
}

struct xy
ap_tilemap_to_xy(struct xy tl, uint16_t tilemap) 
{
    assert_bp(XYINDOORS(tl));
    assert_bp(tilemap < 0x4000);
    // TODO: What do bits 0x0040 and 0x0001 do?
    //assert_bp((tilemap & 0x0041) == 0);

    struct xy xy = XYOP1(tl, &~0x1FF);
    if (tilemap & 0x2000) {
        xy = XYTOLOWER(xy);
    } else {
        xy = XYTOUPPER(xy);
    }
    xy.x += ((tilemap & 0x007E) << 2) + 8;
    xy.y += ((tilemap & 0x1F80) >> 4) + 16;
    return xy;
}

void
ap_print_map_screen_pair() {
    struct xy link = ap_link_xy();
    ap_print_map_screen(map_screens[XYMAPSCREEN(link)]);
    if (XYINDOORS(link)) {
        ap_print_map_screen(map_screens[XYMAPSCREEN(XYFLIPBG(link))]);
    }
}

void
ap_print_map_screen(struct ap_screen * screen)
{
    if (!ap_debug) return; // debug output only (ap_debug); it is heavy and slows the game
    FILE * mapf = NONNULL(fopen("map", "w"));
    FILE * mapimg = NONNULL(fopen("map.pbm.tmp", "w"));

    struct xy link = ap_link_xy();
    struct xy link_tl = link;
    struct xy link_br = XYOP1(link, + 15);
    if (screen == NULL) {
        screen = map_screens[XYMAPSCREEN(link_tl)];
    }

    struct xy screen_size = XYOP1(XYOP2(screen->br, -, screen->tl), / 8 + 1);
    fprintf(mapimg, "P6 %u %u %u\n", screen_size.x, screen_size.y, 255);

    uint16_t lift_mask = TILE_ATTR_LFT0;
    if (*ap_ram.inventory_gloves >= 1) lift_mask |= TILE_ATTR_LFT1;
    if (*ap_ram.inventory_gloves >= 2) lift_mask |= TILE_ATTR_LFT2;
    if (*ap_ram.inventory_hammer >= 1) lift_mask |= TILE_ATTR_HMMR;

    uint16_t semi_tile_attrs = lift_mask | TILE_ATTR_DOOR;
    bool inside = XYINDOORS(screen->tl);

    for (struct xy xy = screen->tl; xy.y < screen->br.y; xy.y += 8) {
        for (xy.x = screen->tl.x; xy.x < screen->br.x; xy.x += 8) {
            uint8_t tile_attr = ap_map_attr(xy);
            bool tile_walk = ap_tile_attrs[tile_attr] & TILE_ATTR_WALK;
            bool tile_semi = ap_tile_attrs[tile_attr] & semi_tile_attrs;
            uint8_t px_shade = tile_walk ? 255 : (tile_semi ? 127 : 0);
            if (XYIN(xy, link_tl, link_br)) {
                fprintf(mapf, TERM_GREEN(TERM_BOLD("%02x ")), tile_attr);
                fprintf(mapimg, "%c%c%c", 0, 128, 0);
                goto next_point;
            } 
            for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                if (XYIN(xy, node->tl, node->br)) {
                    if (node->type == NODE_OVERLAY) {
                        fprintf(mapf, TERM_CYAN(TERM_BOLD("%02x ")), tile_attr);
                        goto next_point;
                    }
                }
            }
            for (uint8_t i = 0; i < 16; i++) {
                if (ap_sprites[i].type == 0) {
                    continue;
                }
                if (XYIN(xy, ap_sprites[i].tl, ap_sprites[i].br) ||
                    (inside && XYIN(XY(xy.x ^ 0x200, xy.y), ap_sprites[i].tl, ap_sprites[i].br))) {
                    if ((xy.x ^ xy.y) & 0x8) {
                        fprintf(mapf, TERM_MAGENTA("%02x "), tile_attr);
                    } else {
                        fprintf(mapf, TERM_MAGENTA(TERM_BOLD("%02x ")), ap_sprites[i].type);
                    }
                    fprintf(mapimg, "%c%c%c", 255, px_shade / 4, 255);
                    goto next_point;
                }
            }
            for (struct ap_goal * goal = ap_goal_list->next; goal != ap_goal_list; goal = goal->next) {
                if (goal->node == NULL) {
                    continue;
                }
                if (XYIN(xy, goal->node->locked_xy, XYOP1(goal->node->locked_xy, +7))) {
                    fprintf(mapf, TERM_CYAN(TERM_BOLD("%02x ")), tile_attr);
                    fprintf(mapimg, "%c%c%c", 64, 64, 0);
                    goto next_point;
                }
                if (XYIN(xy, goal->node->tl, goal->node->br)) {
                    fprintf(mapf, TERM_YELLOW("%02x "), tile_attr);
                    fprintf(mapimg, "%c%c%c", 255, 255 - goal->attempts * 64, 0);
                    goto next_point;
                }
            }
            for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                if (XYIN(xy, node->locked_xy, XYOP1(node->locked_xy, +7))) {
                    fprintf(mapf, TERM_CYAN(TERM_BOLD("%02x ")), tile_attr);
                    fprintf(mapimg, "%c%c%c", 64, 64, 0);
                    goto next_point;
                }
                if (XYIN(xy, node->tl, node->br)) {
                    fprintf(mapf, TERM_RED(TERM_BOLD("%02x ")), tile_attr);
                    if (node->adjacent_node == NULL) {
                        fprintf(mapimg, "%c%c%c", 255, 0, px_shade / 4);
                    } else {
                        fprintf(mapimg, "%c%c%c", 128, 255, 0);
                    }
                    goto next_point;
                }
            }
            for (size_t i = 0; i < ap_target_count; i++) {
                if (XYIN(xy, ap_targets[i].tl, XYOP1(ap_targets[i].tl, +8))) {
                    fprintf(mapf, TERM_BLUE(TERM_BOLD("%02x ")), tile_attr);
                    fprintf(mapimg, "%c%c%c", 0, px_shade / 4, 255);
                    goto next_point;
                }
            }
            fprintf(mapimg, "%c%c%c", px_shade, px_shade, px_shade);
            if (!(ap_tile_attrs[tile_attr] & TILE_ATTR_WALK)) {
                fprintf(mapf, TERM_BOLD("%02x "), ap_map_attr(xy));
                goto next_point;
            }
            fprintf(mapf, "%02x ", ap_map_attr(xy));
next_point:;
        }
        fprintf(mapf, "\n");
    }
    fprintf(mapf, "--\n");
    fprintf(mapf, "Screen '%s': " PRIBBV "\n", screen->name, PRIBBVF(*screen));
    fclose(mapf);
    fclose(mapimg);
    rename("map.pbm.tmp", "map.pbm");
}

// Node-to-node distances are cached per screen and only redone while Link is on that screen; redo
// them for every screen in the map.
void
ap_map_update_all_distances(void) {
    for (struct xy xy = XY(0, 0); xy.y < 0x8000; xy.y += 0x100) {
        for (xy.x = 0; xy.x < 0xC000; xy.x += 0x100) {
            struct ap_screen * s = map_screens[XYMAPSCREEN(xy)];
            if (s == NULL || !XYEQ(s->tl, xy)) continue;
            ap_map_screen_update_distances(s);
        }
    }
}

void
ap_map_tick() {
    // Hookshot hops change the cached distances. Redo them all once when the hookshot comes (or
    // goes), so the planner sees the routes it opens.
    static bool had_hookshot = false;
    if (ap_has_hookshot() != had_hookshot) {
        had_hookshot = ap_has_hookshot();
        LOGB("Hookshot %s: recomputing screen distances", had_hookshot ? "gained" : "lost");
        ap_map_update_all_distances();
    }

    struct ap_screen * screen = ap_update_map_screen(false);
    assert_bp(screen->dungeon_room == (uint16_t) -1 || screen->dungeon_room == *ap_ram.dungeon_room);
    ap_map_prebuild_neighbors();
    if (ap_sprites_changed) {
        ap_map_add_sprite_nodes_to_screen(screen);
        //ap_map_screen_update_distances(screen);
    }
    ap_map_add_kill_nodes_to_screen(screen);
}

void
ap_map_for_each_screen(void (*fn)(const struct ap_screen * screen, void * ctx), void * ctx) {
    for (size_t i = 0; i < sizeof(map_screens) / sizeof(*map_screens); i++) {
        struct ap_screen * screen = map_screens[i];
        if (screen != NULL && XYMAPSCREEN(screen->tl) == i) fn(screen, ctx);
    }
}
