#include "ap_map_internal.h"
#include "ap_blocks.h"

static const struct ap_script ap_scripts[] = {
    {
        .start_tl = XY(0xaaf0, 0x2340),
        .start_item = INVENTORY_BOMBS,
        .sequence = "Yvvv>v<vv^^>>>vv<UA>^^<<<^<<vvv>vv>>>>>",
        .type = SCRIPT_SEQUENCE,
        .name = "Blind's House Block Puzzle",
    },
    // Kill rooms, key carriers and bosses are no longer listed here: ap_map_add_kill_nodes_to_screen
    // makes their goals from what is in the room (roadmap 15, #24).
    {
        .start_tl = XY(0x0058, 0x0681),
        .start_item = -1,
        .sequence = "DDDDDD",
        .type = SCRIPT_SEQUENCE,
        .name = "Jump into Kak well",
    },
    {
        .start_tl = XY(0x4190, 0x0958),
        .start_item = -1,
        .sequence = "<<>",
        .type = SCRIPT_SEQUENCE,
        .name = "AgTower push statues",
    },
    {
        .start_tl = XY(0x4278, 0x0638),
        .start_item = -1,
        .sequence = "UB><",
        .type = SCRIPT_SEQUENCE,
        .name = "AgTower open curtain",
    },
    /* Need to bring old man to "door 0x30"
    {
        .start_tl = XY(0x4278, 0x1fc6),
        .start_item = -1,
        .sequence = "^^^^^^",
        .type = SCRIPT_SEQUENCE,
        .name = "Dark cave ledge jump",
    },
    */
};

void
ap_screen_add_raw_node(struct ap_screen * screen, struct ap_node * new_node)
{
    // Pair overlays
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (XYEQ(node->tl, new_node->tl) && XYEQ(node->br, new_node->br)) {
            if (node->type == NODE_TRANSITION && new_node->type == NODE_OVERLAY) {
                node->lock_node = new_node;
            } else if (node->type == NODE_OVERLAY && new_node->type == NODE_TRANSITION) {
                new_node->lock_node = node;
            }
        }
    }

    // Attach to screen
    new_node->screen = screen;
    LL_INIT(new_node);
    LL_PUSH(screen->node_list, new_node);
    LOG("attached node %s", new_node->name);

    // XXX This needs to be refactored to pair switches w/ doors
    // XXX Moved to ap_node_islocked
    /*
    if (new_node->type == NODE_SWITCH) {
        // Assign all doors to this switch
        for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
            if (node->lock_node == NULL && !XYEQ(node->locked_xy, XY(0, 0))) {
                LOGB("Assigning switch %s to unlock door %s", new_node->name, node->name);
                node->lock_node = new_node;
                break;
            }
        }
    }
    if (!XYEQ(new_node->locked_xy, XY(0, 0))) {
        // Assign the first switch we find to this door
        for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
            if (node->type == NODE_SWITCH) {
                LOGB("Assigning switch %s to unlock door %s", node->name, new_node->name);
                new_node->lock_node = node;
                break;
            }
        }
        LOGB("Unlock door %s = %p", new_node->name, new_node->lock_node);
    }
    */

    // Add goals & locations
    switch (new_node->type) {
    case NODE_TRANSITION:
        if (add_explore_goals_global || (screen->info != NULL && screen->info->add_explore_goals)) {
            // A hole is one way down; the bot only drops in when the host asks (ap_plan_goto).
            if (new_node->adjacent_node == NULL && new_node->adjacent_direction != 0 && new_node->game_hole == 0)
                new_node->goal = ap_goal_add(GOAL_EXPLORE, new_node);
        }
        break;
    case NODE_ITEM:
        //ap_item_loc_add(new_node);
        new_node->goal = ap_goal_add(GOAL_PICKUP, new_node);
        break;
    case NODE_CHEST:
        new_node->locked_xy = XYOP2(new_node->tl, -, XY(0, 16));
        ap_item_loc_add(new_node);
        new_node->goal = ap_goal_add(GOAL_CHEST, new_node);
        break;
    case NODE_KEYBLOCK:
        //new_node->goal = ap_goal_add(GOAL_XXX new_node);
        break;
    case NODE_SWITCH:
        //ap_goal_add(GOAL_EXPLORE, new_node);
        break;
    case NODE_SPRITE:;
        uint16_t attrs = ap_sprite_attrs_for_type(new_node->sprite_type, new_node->sprite_subtype, screen->dungeon_room);
        ap_item_loc_add(new_node);
        if (attrs & SPRITE_ATTR_TALK) {
            new_node->goal = ap_goal_add(GOAL_NPC, new_node);
        } else if (attrs & SPRITE_ATTR_ITEM)  {
            ap_goal_add(GOAL_PICKUP, new_node);
        }
        break;
    case NODE_SCRIPT:
        new_node->goal = ap_goal_add(GOAL_SCRIPT, new_node);
        break;
    case NODE_OVERLAY:
        break;
    case NODE_NONE:
    default:
        assert_bp(false);
        ;
    }

    // Update Graph
    /*
    if (new_node->goal != NULL) {
        ap_graph_add_prereq(&new_node->goal->graph, &screen->graph);

        for (struct ap_node * node2 = screen->node_list->next; node2 != screen->node_list; node2 = node2->next) {
            if (node2 == new_node) continue;
            if (new_node->goal == NULL || node2->goal == NULL) continue;
            if (new_node->type != NODE_TRANSITION && node2->type != NODE_TRANSITION) continue;
            int dist1 = ap_pathfind_local(screen, XYMID(new_node->tl, new_node->br), node2->tl, node2->br, false);
            int dist2 = ap_pathfind_local(screen, XYMID(node2->tl, node2->br), new_node->tl, new_node->br, false);
            if (dist1 >= 0 && dist2 >= 0) {
                if (new_node->type == NODE_TRANSITION && node2->type == NODE_TRANSITION) {
                    // XXX only the first new equiv is actually added; transitivity is assumed
                    ap_graph_add_equiv(&node2->goal->graph, &new_node->goal->graph);
                } else if (new_node->type == NODE_TRANSITION) {
                    ap_graph_add_prereq(&node2->goal->graph, &new_node->goal->graph);
                } else {
                    ap_graph_add_prereq(&new_node->goal->graph, &node2->goal->graph);
                }
            }
        }
    }
    */
    if (new_node->screen->id == 0x1481 && new_node->adjacent_direction == DIR_L) {
        // Door into EP stalfos room
        //new_node->_debug_blocked = true;
    }
    if (strcmp(new_node->name, "door 0x5e") == 0 || strcmp(new_node->name, "door 0x65") == 0) {
        // Stateful Fairy Fountain room
        new_node->_debug_blocked = true;
    }
    if (strcmp(new_node->name, "door 0x11") == 0 || strcmp(new_node->name, "door 0x38") == 0) {
        // One-way overworld doors
        new_node->_debug_blocked = true;
    }

    /*
    if (strcmp(new_node->name, "0x198A D 4") == 0) {
        new_node->_debug_blocked = false;
    } else if (strcmp(new_node->name, "0x1483 L 3") == 0) {
        new_node->_debug_blocked = true;
    } else if (strcmp(new_node->name, "0x148A L 4 l") == 0) {
        new_node->_debug_blocked = true;
    //} else if (new_node->screen->id == 0x0e50 && strcmp(new_node->name, "stairs U 0x5e") == 0) {
    //    new_node->_debug_blocked = true;
    } else if (new_node->screen->id == 0x0c0a && strncmp(new_node->name, "door", 4) == 0) {
        new_node->_debug_blocked = true;
    } else if (new_node->screen->id == 0x0402 && strncmp(new_node->name, "door", 4) == 0) {
        new_node->_debug_blocked = true;
    }
    */

}

// The room a spiral staircase leads to, + 1 (0 = not found). The game reads it the same way
// (Dungeon_HandleStaircase... in dungeon.c): the tile under the stair tile Link stands on is
// 0x30-0x37, and its low two bits pick one of the room header's four staircase destinations.
// The room header in game memory must be the staircase's own room (true while the room is mapped).
static uint16_t
stairs_to_room(struct xy tl, struct xy br) {
    for (int dy = 8; dy <= 40; dy += 8) {
        for (int x = tl.x; x <= br.x; x += 8) {
            struct xy below = XY(x, br.y - 7 + dy), above = XY(x, tl.y - dy);
            uint8_t attr = ap_map_attr_from_ram(below);
            if ((attr & 0xF8) != 0x30) attr = ap_map_attr_from_ram(above);
            if ((attr & 0xF8) != 0x30) continue;
            uint16_t room = (*ap_ram.dungeon_room & 0xFF00) | ap_ram.dngn_travel_dests[(attr & 3) + 1];
            return room + 1;
        }
    }
    return 0;
}

// The game's ids for a node: indoors its room and (for chests and key blocks) its slot or (for
// transitions) its direction; outdoors its overworld area (0x200 px squares, dark world 0x1000 lower).
void
ap_map_set_game_id(const struct ap_screen * screen, struct ap_node * node) {
    if (XYINDOORS(screen->tl)) {
        node->game_room = screen->dungeon_room;
    } else {
        uint16_t area = ((screen->tl.y & 0xFFF) >> 9) * 8 + (screen->tl.x >> 9) + (screen->tl.y >= 0x1000 ? 0x40 : 0);
        node->game_room = AP_GAME_ROOM_OW | area;
    }
    unsigned entrance;
    node->game_entrance = 0;
    if (!XYINDOORS(screen->tl) && node->type == NODE_TRANSITION && sscanf(node->name, "door 0x%x", &entrance) == 1 && entrance < 0xFF)
        node->game_entrance = (uint8_t) (entrance + 1);
    unsigned hole;
    node->game_hole = 0;
    if (!XYINDOORS(screen->tl) && node->type == NODE_TRANSITION && sscanf(node->name, "hole 0x%x", &hole) == 1 && hole < AP_OW_HOLE_COUNT)
        node->game_hole = (uint8_t) (hole + 1);
    if ((node->type == NODE_CHEST || node->type == NODE_KEYBLOCK) && node->tile_attr >= 0x58) {
        node->game_index = node->tile_attr - 0x58;
    } else if (node->type == NODE_TRANSITION) {
        node->game_index = node->adjacent_direction;
    } else if (node->type == NODE_SPRITE) {
        node->game_index = node->sprite_type;
    } else {
        node->game_index = AP_GAME_INDEX_NONE;
    }
}

struct ap_node *
ap_screen_commit_node(struct ap_screen * screen, struct ap_node ** new_node_p)
{
    struct ap_node * new_node = *new_node_p;
    NONNULL(new_node);

    if (new_node->tl.x == 0 && new_node->tl.y == 0)
        return NULL;
    assert(new_node->type != NODE_NONE);
    assert(XYUNDER(new_node->tl, new_node->br));

    // Check if the node already exists
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (node->type != new_node->type)
            continue;
        if (node->adjacent_direction != new_node->adjacent_direction)
            continue;
        // A screen keeps one node for all its sprites and drops: each new one takes over the last
        // one's node, and boss rooms rely on that (the heart container's node follows the falling
        // pendant). Zelda in her cell is the exception: she is not the big key on the floor outside.
        if (node->type == NODE_SPRITE && (node->sprite_type == 0x76) != (new_node->sprite_type == 0x76))
            continue;
        if (node->type != NODE_SPRITE) {
            if (XYEQ(node->tl, new_node->tl) && XYEQ(node->br, new_node->br)) {
                //assert_bp(node->tile_attr == new_node->tile_attr);
            } else if (XYIN(new_node->tl, node->tl, node->br) && XYIN(new_node->br, node->tl, node->br)) {
                //assert(node->adjacent_screen == new_node->adjacent_screen);
                // XXX This has a lot of false positives
                //assert_bp(node->tile_attr == new_node->tile_attr);

                //LOG("duplicate node %s == %s", node->name, new_node->name);

                // Merge in new information???
                LOGB("node tl/br would shrink: before: " PRIBBV " after: " PRIBBV, PRIBBVF(*node), PRIBBVF(*new_node));
                new_node->tl = node->tl;
                new_node->br = node->br;
            } else if (node->type == NODE_TRANSITION && XYIN(node->tl, new_node->tl, new_node->br) && XYIN(node->br, new_node->tl, new_node->br)) {
                //assert_bp(node->tile_attr == new_node->tile_attr);
                LOGB("node tl/br grew: before: " PRIBBV " after: " PRIBBV, PRIBBVF(*node), PRIBBVF(*new_node));
            } else {
                continue;
            }
        }

        node->tl = new_node->tl;
        node->br = new_node->br;
        node->overlay_index = new_node->overlay_index;
        if (new_node->game_to_room != 0) node->game_to_room = new_node->game_to_room;
        if (!XYEQ(new_node->locked_xy, XY(0, 0))) {
            node->locked_xy = new_node->locked_xy; 
        }

        memset(new_node, 0, sizeof *new_node);
        return node;
    }

    // Merge paired stairs from upper to lower levels
    if (new_node->type == NODE_TRANSITION && (ap_tile_attrs[new_node->tile_attr] & TILE_ATTR_STRS) && new_node->adjacent_node == NULL && XYINDOORS(new_node->tl)) {
        struct xy alt_xy = XYOP2(XYFLIPBG(new_node->tl), + 48 *, dir_dxy[new_node->adjacent_direction]);
        struct ap_screen * alt_screen = map_screens[XYMAPSCREEN(alt_xy)];
        if (alt_screen != NULL) {
            for (struct ap_node * node = alt_screen->node_list->next; node != alt_screen->node_list; node = node->next) {
                if (node->type != NODE_TRANSITION)
                    continue;
                if (node->adjacent_node != NULL)
                    continue;
                if (node->adjacent_direction != dir_opp[new_node->adjacent_direction])
                    continue;
                if (node->tile_attr != new_node->tile_attr)
                    continue;
                if (!XYIN(alt_xy, node->tl, node->br))
                    continue;
                //LOG("Paring nodes: %s <-> %s", node->name, new_node->name);
                node->adjacent_node = new_node;
                new_node->adjacent_node = node;
                break;
            }
        }
    }

    ap_map_set_game_id(screen, new_node);
    ap_screen_add_raw_node(screen, new_node);

    *new_node_p = NONNULL(calloc(1, sizeof **new_node_p));
    return new_node;
}

void
ap_update_map_screen_nodes()
{
    // Update the nodes that already exist on the screen
    struct xy tl, br;
    ap_map_bounds(&tl, &br);
    size_t index = XYMAPSCREEN(tl);
    struct ap_screen * screen = NONNULL(map_screens[index]);

    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        switch (node->type) {
        case NODE_SWITCH:;
            uint16_t mask = 0x0;
            switch(node->tile_attr) {
                case 0x23: mask = 0x8000; break;
                case 0x24: mask = 0x4000; break;
                case 0x25: mask = 0x2000; break; // XXX Wild guess
                case 0x26: mask = 0x1000; break; // XXX Wild guess
                default: assert(false);
            }
            if (*ap_ram.room_state & mask) {
                // what to update?
            }
            break;
        case NODE_SPRITE:
            break;
        case NODE_CHEST:
        case NODE_KEYBLOCK:
        case NODE_ITEM:
        case NODE_TRANSITION:
        case NODE_NONE:
        default:;
        }
    }
}


int ap_node_distance_cmp(const void *a, const void *b) {
    return memcmp(a, b, sizeof(struct ap_node_distance));
}

// While set, ap_update_map_screen marks the screen's distances stale instead of recomputing them.
bool ap_map_defer_distances = false;

void ap_map_screen_update_distances(struct ap_screen * screen) {
    screen->distances_stale = false;
    size_t n_transition_nodes = 0;
    size_t n_other_nodes = 0;
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (node->type == NODE_TRANSITION || node->type == NODE_KEYBLOCK) {
            n_transition_nodes++;
        } else {
            n_other_nodes++;
        }
    }

    size_t req_capcacity = n_transition_nodes * (n_transition_nodes + n_other_nodes);
    if (req_capcacity > screen->distances_capacity) {
        screen->distances = NONNULL(realloc(screen->distances, req_capcacity * sizeof(*screen->distances)));
        screen->distances_capacity = req_capcacity;
    }
    memset(screen->distances, 0, req_capcacity * sizeof(*screen->distances));

    size_t d = 0;
    for (struct ap_node * src = screen->node_list->next; src != screen->node_list; src = src->next) {
        if (src->type != NODE_TRANSITION && src->type != NODE_KEYBLOCK) {
            continue;
        }
        for (struct ap_node * dst = screen->node_list->next; dst != screen->node_list; dst = dst->next) {
            int distance = ap_pathfind_local(screen, XYMID(src->tl, src->br), dst->tl, dst->br, false);
            if (distance < 0) {
                continue;
            }
            screen->distances[d++] = (struct ap_node_distance) {
                .src = src,
                .dst = dst,
                .distance = (uint64_t) distance,
            };
        }
    }
    assert(d <= req_capcacity);
    screen->distances_length = d;
    qsort(screen->distances, d, sizeof(*screen->distances), &ap_node_distance_cmp);
}

// Create the map screens for the area or room around |tl| from game memory (all eight cells of a
// room: four quadrants on two layers), with their nodes. Sprites only when Link is really there.
static void
create_screens(struct xy tl, struct xy br, bool with_sprites) {
    struct ap_screen * screen;
    struct xy cells[8] = {
        XY(0x000, 0x000), XY(0x100, 0x000),
        XY(0x000, 0x100), XY(0x100, 0x100),
        XY(0x200, 0x000), XY(0x300, 0x000),
        XY(0x200, 0x100), XY(0x300, 0x100),
    };
    bool indoors = XYINDOORS(tl);
    for (size_t i = 0; i < (indoors ? 8 : 1); i++) {
        struct xy cell_tl, cell_br;
        if (indoors) {
            cell_tl = XYOP2(XYOP2(tl, &~, cells[7]), |, cells[i]);
            ap_map_room_bounds(cell_tl, &cell_tl, &cell_br);
        } else {
            cell_tl = tl;
            cell_br = br;
        }
        if (map_screens[XYMAPSCREEN(cell_tl)] != NULL) continue;

        screen = calloc(1, sizeof *screen);
        screen->tl = cell_tl;
        screen->br = cell_br;
        screen->id = (screen->tl.x >> 8) | (screen->tl.y & 0xFF00);
        if (indoors) {
            screen->dungeon_id = *ap_ram.dungeon_id / 2;
            screen->dungeon_room = *ap_ram.dungeon_room;
            screen->dungeon_tags = *ap_ram.dungeon_tags;
        } else {
            screen->dungeon_id = -1;
            screen->dungeon_room = -1;
            screen->dungeon_tags = 0;
        }
        const char * suffix = "";
        if (XYINDOORS(screen->tl)) {
            if (XYONUPPER(screen->tl)) {
                screen->id &= ~0x2;
                suffix = " ^";
            } else {
                suffix = " v";
            }
        }
        for (const struct ap_screen_info * info = ap_screen_infos; info->id != (uint16_t) -1; info++) {
            if (info->id == screen->id) {
                screen->info = info;
                break;
            }
        }
        //ap_graph_init(&screen->graph, screen->name);
        LL_INIT(screen->node_list);
        if (screen->info) {
            snprintf(screen->name, sizeof screen->name, "%s%s %#x " PRIXY " x " PRIXY, screen->info->name, suffix, screen->dungeon_tags, PRIXYF(cell_tl), PRIXYF(cell_br));
        } else {
            snprintf(screen->name, sizeof screen->name, "%#06x%s %#x " PRIXYV " x " PRIXYV, screen->id, suffix, screen->dungeon_tags, PRIXYVF(cell_tl), PRIXYVF(cell_br));

        }

        // 32-bit steps: a cell ending at 0xFFFF would wrap a 16-bit counter and loop forever (#153).
        struct xy xy;
        for (uint32_t y = cell_tl.y; y < cell_br.y; y += 0x100) {
            xy.y = (uint16_t) y;
            for (uint32_t x = cell_tl.x; x < cell_br.x; x += 0x100) {
                xy.x = (uint16_t) x;
                map_screens[XYMAPSCREEN(xy)] = screen;
                map_screen_mask_x[xy.x / 0x100] = true;
                map_screen_mask_y[xy.y / 0x100] = true;
            }
        }

        ap_screen_refresh_cache(screen);
        ap_map_add_nodes_to_screen(screen);
        ap_map_add_scripts_to_screen(screen);
        ap_map_add_constants_to_screen(screen);
        ap_map_add_sprite_nodes_to_screen(screen);
        ap_map_screen_update_distances(screen);
    }
}

struct ap_screen *
ap_update_map_screen(bool force)
{
    struct xy tl, br;
    ap_map_bounds(&tl, &br);
    size_t index = XYMAPSCREEN(tl);
    static size_t last_map_index = -1;
    //static uint8_t last_trap_doors = 0;
    //last_trap_doors = *ap_ram.room_trap_doors;
    last_screen = map_screens[index];

    struct ap_screen * screen = map_screens[index];
    if (screen == NULL) {
        create_screens(tl, br, true);
        screen = map_screens[index];
    } else {
        bool needs_refresh = !(index == last_map_index && !force);
        if (!needs_refresh && !XYINDOORS(screen->tl)) {
            ap_update_map_screen_nodes();
            return NONNULL(map_screens[index]);
        }

        bool cache_changed = ap_screen_refresh_cache(screen);
        if (!cache_changed && index == last_map_index && !force) {
            ap_update_map_screen_nodes();
            return NONNULL(map_screens[index]);
        }
        ap_map_add_nodes_to_screen(screen);
        ap_map_add_sprite_nodes_to_screen(screen);
    }
    last_map_index = index;

    // Once per visit to a screen: a block puzzle between Link and something he can't reach yet.
    static const struct ap_screen * blocks_planned_for = NULL;
    if (blocks_planned_for != screen && ap_blocks_plan(screen))
        blocks_planned_for = screen;

    if (ap_map_defer_distances)
        screen->distances_stale = true;
    else
        ap_map_screen_update_distances(screen);

    //ap_graph_mark_done(&screen->graph);
    ap_sprites_print();
    ap_ancillia_print();
    ap_print_map_screen(screen);
    // TODO: Skip this if link is not yet on the screen
    if (!ap_debug) return screen;
    printf("Nodes: [(un)Reachable? (un)Adjacent?] (tl x br) type \"name\"\n");

    int i = 0; 
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        bool reachable = ap_pathfind_local(screen, ap_link_xy(), node->tl, node->br, false) >= 0;
        node->_reachable = reachable;
        printf("   %d. %p [%c%c] (" PRIXY " x " PRIXY ") %s \"%s\"\n",
                i++, node, "uR"[reachable], "uA"[node->adjacent_node != NULL], PRIXYF(node->tl), PRIXYF(node->br), ap_node_type_names[node->type], node->name);

    }

    return screen;
}

void ap_map_add_scripts_to_screen(struct ap_screen * screen) {
    for (size_t i = 0; i < ARRAYLEN(ap_scripts); i++) {
        const struct ap_script * script = &ap_scripts[i];
        if (!XYIN(script->start_tl, screen->tl, screen->br)) {
            continue;
        }

        struct ap_node * new_node = NONNULL(calloc(1, sizeof *new_node));
        new_node->type = NODE_SCRIPT;
        new_node->tl = script->start_tl;
        new_node->br = XYOP1(script->start_tl, +15);
        new_node->script = script;
        snprintf(new_node->name, sizeof new_node->name, "Script: %s", script->name);

        ap_screen_add_raw_node(screen, new_node);
    }
}

// Roadmap 15 (#24): kill goals made from what is in a room, in place of hand-placed scripts.
static const struct ap_script ap_script_kill_key = {
    .start_item = -1, .type = SCRIPT_KILLDROPS, .name = "kill key carrier",
};
static const struct ap_script ap_script_kill_boss = {
    .start_item = -1, .type = SCRIPT_KILLALL, .name = "kill boss",
};
// The throne room's mantle (sprite 0xEE) covers the door to the sewers. The game slides it aside
// while Link pushes it to the right with Zelda following and the lamp in the bag
// (Sprite_EE_MovableMantle); it stops once its counter reaches AP_MANTLE_PUSHED.
static const struct ap_script ap_script_push_mantle = {
    .start_item = -1, .type = SCRIPT_PUSH, .name = "push mantle",
};
// A lever that opens the room's shutters (sprite 0x04, the "good" one; 0x06 drops bombs or
// snakes instead). The game starts the pull while Link touches it from below with A and down held
// (PullSwitch_HandleDownPulling) and then plays it out by itself.
static const struct ap_script ap_script_pull_lever = {
    .start_item = -1, .type = SCRIPT_PULL, .name = "pull lever",
};
static const struct ap_script * const ap_kill_scripts[] = { &ap_script_kill_key, &ap_script_kill_boss, &ap_script_push_mantle, &ap_script_pull_lever };

static bool
ap_sprite_is_boss(uint8_t type) {
    switch (type) {
    case 0x09: // Moldorm
    case 0x53: // Armos Knights
    case 0x54: // Lanmolas
    case 0x7A: // Agahnim
    case 0x88: // Mothula
    case 0x8C: // Arrghus
    case 0x92: // Helmasaur King
    case 0xA2: // Kholdstare
    case 0xBD: // Vitreous
    case 0xCB: // Trinexx
    case 0xCE: // Blind
        return true;
    default:
        return false;
    }
}

// The room's "boss beaten" flag: 0x8000 of its save word, set when the boss dies (zelda3
// RoomTag_GetHeartForPrize and RoomTag_Agahnim wait on it).
bool
ap_room_boss_beaten(const struct ap_screen * screen) {
    uint16_t state = ap_ram.sram_room_state[screen->dungeon_room];
    if (screen->dungeon_room == *ap_ram.dungeon_room)
        state = *ap_ram.room_state;
    return state & 0x8000;
}

bool
ap_room_is_boss_room(const struct ap_screen * screen) {
    for (size_t t = 0; t < 2; t++) {
        const struct ap_room_tag * tag = screen->room_tags[t];
        if (tag != NULL && (tag->action == ROOM_ACTION_CLEAR_LEVEL || tag->result == ROOM_RESULT_CLEAR_LEVEL))
            return true;
    }
    return false;
}

static struct ap_node *
ap_screen_add_kill_node(struct ap_screen * screen, const struct ap_script * script, struct xy at) {
    for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
        if (node->type == NODE_SCRIPT && node->script == script)
            return node;
    }
    struct ap_node * new_node = NONNULL(calloc(1, sizeof *new_node));
    new_node->type = NODE_SCRIPT;
    new_node->tl = at;
    new_node->br = XYOP1(at, +15);
    new_node->script = script;
    snprintf(new_node->name, sizeof new_node->name, "Script: %s", script->name);
    LOGB("Room %s gets a goal: %s at " PRIXY, screen->name, script->name, PRIXYF(at));
    ap_screen_add_raw_node(screen, new_node);
    return new_node;
}

// The slot of a mantle still to be pushed in the room Link is in, or -1.
int
ap_mantle_to_push(void) {
    for (size_t i = 0; i < 16; i++) {
        if (ap_sprites[i].active && ap_sprites[i].type == AP_SPRITE_MANTLE && ap_ram.sprite_g[i] != AP_MANTLE_PUSHED)
            return (int) i;
    }
    return -1;
}

// Whether the game would move the mantle for Link now.
bool
ap_mantle_can_be_pushed(void) {
    return *ap_ram.sram_tagalong == 1 && ap_ram.inventory_base[INVENTORY_LAMP] != 0;
}

// The planner keeps Link's path a cell clear of a blocking sprite, so the push starts two cells
// further left than his body's width.
#define AP_MANTLE_STAND_OFF 32

// A mantle Link can push gets a goal, whichever layer of the room he is on. Its node is where he
// starts pushing: on the floor below its left end.
static void
ap_screen_add_push_node(void) {
    int i = ap_mantle_to_push();
    if (i < 0 || !ap_mantle_can_be_pushed())
        return;
    // The mantle may stand on the room's other layer, which is a screen of its own.
    struct ap_screen * screen = map_screens[XYMAPSCREEN(ap_sprites[i].tl)];
    if (screen == NULL)
        return;
    struct xy at = XY(ap_sprites[i].tl.x - AP_MANTLE_STAND_OFF, ap_sprites[i].br.y - 8);
    // Down to the first row Link can stand in.
    for (int step = 0; step < 6; step++, at.y += 8) {
        if (ap_map_attr(at) == 0 && ap_map_attr(XYOP2(at, +, XY(15, 15))) == 0)
            break;
    }
    at = XYOP1(at, & ~7);
    // The mantle is back in place each time the room loads (after a death Link starts again in
    // this room), so a goal that was done once is made again.
    ap_goal_renew(GOAL_SCRIPT, ap_screen_add_kill_node(screen, &ap_script_push_mantle, at));
}

// The slot of a lever not pulled yet in the room Link is in, or -1.
int
ap_lever_to_pull(void) {
    for (size_t i = 0; i < 16; i++) {
        if (ap_sprites[i].active && ap_sprites[i].type == AP_SPRITE_LEVER && ap_ram.sprite_graphics[i] == 0)
            return (int) i;
    }
    return -1;
}

// A lever gets a goal. Its node is the floor right below it, where Link walks up into it.
static void
ap_screen_add_pull_node(void) {
    int i = ap_lever_to_pull();
    if (i < 0)
        return;
    struct ap_screen * screen = map_screens[XYMAPSCREEN(ap_sprites[i].tl)];
    if (screen == NULL)
        return;
    struct xy at = XY((ap_sprites[i].tl.x + ap_sprites[i].br.x - 15) / 2, ap_sprites[i].br.y + 1);
    at = XYOP1(at, & ~7);
    for (int step = 0; step < 6; step++, at.y += 8) {
        if (ap_map_attr(at) == 0 && ap_map_attr(XYOP2(at, +, XY(15, 15))) == 0)
            break;
    }
    // The lever is up again every time the room loads, and the shutters with it.
    ap_goal_renew(GOAL_SCRIPT, ap_screen_add_kill_node(screen, &ap_script_pull_lever, at));
}

// Floor Link can stand on and walk back to: bare floor, or the shallow water that covers the whole
// floor of a sewer room (the key rat's room has no bare floor at all).
static bool
ap_plain_floor(struct xy xy) {
    uint16_t attr = ap_map_attr(xy);
    return attr == 0x00 || attr == 0x09;
}

static bool
ap_plain_floor_under(struct xy xy) {
    return ap_plain_floor(xy) && ap_plain_floor(XYOP2(xy, +, XY(15, 0)))
        && ap_plain_floor(XYOP2(xy, +, XY(0, 15))) && ap_plain_floor(XYOP2(xy, +, XY(15, 15)));
}

// Where a kill goal's node goes: the spot Link stands on, or the nearest floor straight up, down,
// left or right of it when he stands in a doorway (he stops there after walking in, and with
// nothing else to do in the room he would never step out of it).
#define AP_FLOOR_NEAR_PIXELS 64
static bool
ap_floor_near(const struct ap_screen * screen, struct xy * at) {
    if (ap_plain_floor_under(*at))
        return true;
    static const struct xy steps[4] = { { 0, -8 }, { 0, 8 }, { -8, 0 }, { 8, 0 } };
    for (int n = 1; n <= AP_FLOOR_NEAR_PIXELS / 8; n++) {
        for (size_t d = 0; d < ARRAYLEN(steps); d++) {
            struct xy xy = XY(at->x + steps[d].x * n, at->y + steps[d].y * n);
            if (!XYIN(xy, screen->tl, screen->br) || !XYIN(XYOP1(xy, +15), screen->tl, screen->br))
                continue;
            if (ap_plain_floor_under(xy)) {
                *at = xy;
                return true;
            }
        }
    }
    return false;
}

// Run each frame for the room Link is in: an enemy carrying a key, or a boss not yet beaten, gets a
// kill goal. The goal's node is where Link stands (on plain floor, so not in a doorway: see
// ap_floor_near), which is a spot the planner can walk back to.
void
ap_map_add_kill_nodes_to_screen(struct ap_screen * screen) {
    if (screen == NULL || !XYINDOORS(screen->tl))
        return;
    struct xy link = ap_link_xy();
    if (!XYIN(link, screen->tl, screen->br))
        return;
    ap_screen_add_push_node();
    ap_screen_add_pull_node();
    if (!ap_floor_near(screen, &link))
        return;

    bool key_carrier = false;
    bool boss = ap_room_is_boss_room(screen);
    for (size_t i = 0; i < 16; i++) {
        if (!ap_sprites[i].active || !XYIN(ap_sprites[i].tl, screen->tl, screen->br))
            continue;
        if (ap_sprites[i].drop != 0 && (ap_sprites[i].attrs & SPRITE_ATTR_ENMY))
            key_carrier = true;
        if (ap_sprite_is_boss(ap_sprites[i].type))
            boss = true;
    }
    if (key_carrier)
        ap_screen_add_kill_node(screen, &ap_script_kill_key, link);
    if (boss && !ap_room_boss_beaten(screen))
        ap_screen_add_kill_node(screen, &ap_script_kill_boss, link);
}

// A map file keeps generated kill nodes by name; bring them back on import (a beaten boss's stays
// gone). Returns false for a name that is not one of them.
bool
ap_map_restore_kill_node(struct ap_screen * screen, const char * name, struct xy at) {
    for (size_t i = 0; i < ARRAYLEN(ap_kill_scripts); i++) {
        const struct ap_script * script = ap_kill_scripts[i];
        char want[sizeof ((struct ap_node *) 0)->name];
        snprintf(want, sizeof want, "Script: %s", script->name);
        if (strcmp(name, want) != 0)
            continue;
        if (script == &ap_script_kill_boss && ap_room_boss_beaten(screen))
            return true;
        ap_screen_add_kill_node(screen, script, at);
        return true;
    }
    return false;
}

void ap_map_add_constants_to_screen(struct ap_screen * screen) {
    if (!XYINDOORS(screen->tl)) {
        screen->quadmask = QUAD_ALL;
        screen->room_tags[0] = NULL;
        screen->room_tags[1] = NULL;
    } else {
        // Quadrants are 0x100 x 0x100 big
        screen->quadmask = 0;
        struct xy tl = XYOP1(screen->tl, & 0x1FF);
        struct xy br = XYOP1(screen->br, & 0x1FF);
        struct {
            uint8_t q;
            struct xy xy;
        } points[4] = {
            { .q = QUAD_A, .xy = XY(0x080, 0x080), },
            { .q = QUAD_B, .xy = XY(0x180, 0x080), },
            { .q = QUAD_C, .xy = XY(0x080, 0x180), },
            { .q = QUAD_D, .xy = XY(0x180, 0x180), },
        };
        for (size_t i = 0; i < 4; i++) {
            if (XYIN(points[i].xy, tl, br)) {
                screen->quadmask |= points[i].q;
            }
        }

        // Room Tags
        uint8_t index_1 = screen->dungeon_tags & 0xFF;
        uint8_t index_2 = (screen->dungeon_tags >> 8) & 0xFF;
        assert(index_1 < 0x40 && index_2 < 0x40);
        const struct ap_room_tag * tag_1 = &ap_room_tags[index_1];
        const struct ap_room_tag * tag_2 = &ap_room_tags[index_2];

        size_t t = 0;
        screen->room_tags[0] = NULL;
        screen->room_tags[0] = NULL;
        if (tag_1->quadmask & screen->quadmask) {
            screen->room_tags[t++] = tag_1;
            assert_bp(!tag_1->unsure);
        }
        if (tag_2->quadmask & screen->quadmask) {
            screen->room_tags[t++] = tag_2;
            assert_bp(!tag_2->unsure);
        }

        LOGB("Screen tags: %s %s; %s",
            ap_room_tag_print(screen->room_tags[0]),
            ap_room_tag_print(screen->room_tags[1]),
            screen->name);
    }
}

void
ap_map_add_sprite_nodes_to_screen(struct ap_screen * screen) {
    static struct ap_node * new_node = NULL;
    if (new_node == NULL)
        new_node = NONNULL(calloc(1, sizeof *new_node));

    for (size_t i = 0; i < N_SPRITES; i++) {
        if (ap_sprites[i].type == 0)
            continue;
        if (ap_sprites[i].attrs & SPRITE_ATTR_NODE) {
            new_node->tl = ap_sprites[i].tl;
            if (!XYIN(new_node->tl, screen->tl, screen->br)) {
                LOG("Sprite %zu out of screen", i);
            } else {
                new_node->type = NODE_SPRITE;
                new_node->br = ap_sprites[i].br;
                new_node->sprite_type = ap_sprites[i].type;
                new_node->sprite_subtype = ap_sprites[i].subtype;
                /*
                if (ap_sprites[i].attrs & SPRITE_ATTR_TALK) {
                    new_node->tl = XYOP2(ap_sprites[i].hitbox_tl, +, XY(0, 16));
                    new_node->br = XYOP2(ap_sprites[i].hitbox_tl, +, XY(15, 31));
                }
                */
                snprintf(new_node->name, sizeof new_node->name, "sprite %#x.%#x %s", new_node->sprite_type, new_node->sprite_subtype, ap_sprite_attr_name(ap_sprites[i].attrs));
                ap_screen_commit_node(screen, &new_node);
            }
        }
    }

    for (size_t i = 0; i < N_ANCILLIA; i++) {
        if (ap_ancillia[i].type == 0)
            continue;
        if (ap_ancillia[i].attrs & SPRITE_ATTR_NODE) {
            new_node->tl = ap_ancillia[i].tl;
            if (!XYIN(new_node->tl, screen->tl, screen->br)) {
                LOG("Ancillia %zu out of screen", i);
            } else {
                new_node->type = NODE_SPRITE;
                new_node->br = ap_ancillia[i].br;
                new_node->sprite_type = ap_ancillia[i].type;
                new_node->sprite_subtype = 0;
                /*
                if (ap_ancillia[i].attrs & SPRITE_ATTR_TALK) {
                    new_node->tl = XYOP2(ap_ancillia[i].hitbox_tl, +, XY(0, 16));
                    new_node->br = XYOP2(ap_ancillia[i].hitbox_tl, +, XY(15, 31));
                }
                */
                snprintf(new_node->name, sizeof new_node->name, "ancillia %#x %s", new_node->sprite_type, ap_sprite_attr_name(ap_ancillia[i].attrs));
                ap_screen_commit_node(screen, &new_node);
            }
        }
    }
}

void
ap_map_add_nodes_to_screen(struct ap_screen * screen) {
    struct xy tl = screen->tl;
    struct xy br = screen->br;
    size_t index = XYMAPSCREEN(tl);
    struct xy link = ap_link_xy();

    int new_node_count = 0;
    static struct ap_node * new_node = NULL;
    if (new_node == NULL)
        new_node = NONNULL(calloc(1, sizeof *new_node));

    uint16_t lift_mask = TILE_ATTR_LFT0;
    if (*ap_ram.inventory_gloves >= 1) lift_mask |= TILE_ATTR_LFT1;
    if (*ap_ram.inventory_gloves >= 2) lift_mask |= TILE_ATTR_LFT2;

    //uint16_t walk_mask = TILE_ATTR_WALK | TILE_ATTR_SWIM;
    uint16_t walk_mask = TILE_ATTR_WALK;
    const uint8_t dirs[4] = {
        // Top, Botton, Left, Right edges
        DIR_U, DIR_D, DIR_L, DIR_R,
    };
    const struct xy xy_init[4] = {
        tl, XY(tl.x, br.y & ~7), tl, XY(br.x & ~7, tl.y),
    };
    const struct xy xy_step[4] = {
        dir_dxy[DIR_R], dir_dxy[DIR_R], dir_dxy[DIR_D], dir_dxy[DIR_D],
    };
    uint16_t masks[4] = {
        walk_mask, walk_mask, walk_mask, walk_mask,
    };
    uint8_t f = 2;

    for (uint8_t k = 0; k < 4; k++) {
        uint8_t i = dirs[k];
        struct xy new_start = XY(0, 0);
        struct xy new_end = XY(0, 0);
        size_t size = 0;

        for (struct xy xy = xy_init[k]; XYIN(xy, tl, br); xy = XYOP2(xy, +, XYOP1(xy_step[k], * 8))) {
            for (; XYIN(xy, tl, br); xy = XYOP2(xy, +, XYOP1(xy_step[k], * 8))) {
                bool can_walk = true;
                //if (XYINDOORS(xy) && (ap_map_attr(xy) == 0x00 || ap_map_attr(xy) == 0x1c)) {
                if (XYINDOORS(xy) && (ap_map_attr_from_ram(xy) == 0x1c)) {
                    // NOTE: sometimes 0's are actually walkable
                    // inside, border 0 or 1c is just empty
                    // you could walk there, but you definitely can't get there
                    can_walk = false;
                }
                for (int8_t j = 0; j < f + 2; j++) {
                    struct xy lxy = XYOP2(xy, -, XYOP1(dir_dxy[i], * 8 * j));
                    if (!(ap_tile_attrs[ap_map_attr_from_ram(lxy)] & masks[k])) {
                        can_walk = false;
                        break;
                    }
                }
                if (can_walk) {
                    new_end = XYOP2(xy, -, XYOP1(dir_dxy[i], * 8 * (f + 1)));
                    for (int8_t j = f + 1; j < f + 8; j++) {
                        struct xy lxy = XYOP2(new_end, -, XYOP1(dir_dxy[i], * 8));
                        uint8_t attr = ap_map_attr_from_ram(lxy);
                        // 0x80 through 0x9F are walkways between rooms
                        // 0xF0 through 0xF8 are locked doors?
                        if (attr < 0x80)
                            break;
                        else if (attr > 0x9F && attr < 0xF0)
                            break;
                        else if (attr > 0xF8)
                            break;
                        new_end = lxy;
                    }
                    if (size == 0) {
                        //new_start = XYOP2(xy, -, XYOP1(dir_dxy[i], * 8 * f));
                        new_start = xy;
                    }
                    size++;
                } else if (size < 2) {
                    new_start = new_end = XY(0, 0);
                    size = 0;
                } else {
                    break;
                }
            }
            if (XYEQ(new_start, XY(0, 0)) && XYEQ(new_end, XY(0, 0))) {
                size = 0;
                continue;
            }
            new_node->tl = XYFN2(MIN, new_start, new_end);
            new_node->br = XYFN2(MAX, new_start, new_end);
            new_node->br = XYOP1(new_node->br, + 7);
            new_node->type = NODE_TRANSITION;
            new_node->adjacent_direction = i;
            new_node->tile_attr = ap_map_attr_from_ram(ap_box_edge(new_node->tl, new_node->br, i));
            new_node->locked_xy = XY(0, 0);
            if ((new_node->tile_attr & 0xF8) == 0x80) { // locked door
                new_node->locked_xy = ap_box_edge(new_node->tl, new_node->br, dir_opp[i]);
                new_node->locked_xy = XYOP1(new_node->locked_xy, &~7);
                uint8_t attr = ap_map_attr_from_ram(new_node->locked_xy);
            }
            // Skip unreachable border nodes
            if (new_node->tile_attr == 0x00 || (!XYINDOORS(link) && new_node->tile_attr == 0x48)) {
                bool is_reachable = false;
                if (screen->info != NULL && screen->info->include_borders) {
                    is_reachable = true;
                } else if (XYIN(link, tl, br)) {
                    is_reachable = ap_pathfind_local(screen, link, new_node->tl, new_node->br, false) > 0;
                } else {
                    // XXX This is such a hack
                    struct xy test_xy = XYMID(tl, br);
                    is_reachable = ap_pathfind_local(screen, test_xy, new_node->tl, new_node->br, false) > 0;
                    /*
                    for (const struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
                        if (ap_pathfind_local(screen, XYMID(node->tl, node->br), new_node->tl, new_node->br, false) > 0) {
                            is_reachable = true;
                            break;
                        }
                    }
                    */
                }
                if (!is_reachable) {
                //if (!XYIN(link, tl, br) || ap_pathfind_local(screen, link, new_node->tl, new_node->br, false) < 0) {
                    //if(!XYINDOORS(link)) assert_bp(false); // unreachable
                    new_start = new_end = XY(0, 0);
                    size = 0;
                    continue;
                }
            }

            //new_node->adjacent_screen = &map_screens[XYMAPSCREEN(XYOP2(new_node->tl, +, XYOP1(dir_dxy[i], * 0x100)))];
            snprintf(new_node->name, sizeof new_node->name, "0x%02zX %s %d%s", index, dir_names[i], ++new_node_count, XYEQ(new_node->locked_xy, XY(0, 0)) ? "" : " l");
            ap_screen_commit_node(screen, &new_node);
            new_start = new_end = XY(0, 0);
            size = 0;
        }
    }
    if (!*ap_ram.in_building) {
        //LOG("xo: %04x, xm: %04x, yo: %04x, ym: %04x", *ap_ram.map_x_offset, *ap_ram.map_x_mask, *ap_ram.map_y_offset, *ap_ram.map_y_mask);
        for (size_t i = 0; i < 0x81; i++) {
            if (ap_ram.over_ent_areas[i] != *ap_ram.map_area)
                continue;

            uint16_t id = ap_ram.over_ent_ids[i];
            if (id > 0x85) {
                LOG("weird id: %u %zu", id, i);
                continue;
            }
            if (id == 0x5e || id == 0x65) {
                // Skip fairy fountain/Fortune teller; all doors lead to the same location and have state
                continue;
            }

            struct xy original_xy = ap_map16_to_xy(tl, ap_ram.over_ent_map16s[i]);
            new_node->tl = ap_map16_to_xy(tl, ap_ram.over_ent_map16s[i]);
            if (id == 0x3c || id == 0x26 || id == 0x68) {
                // Door in a log is oddly placed
                new_node->tl.x -= 0x08;
            }
            new_node->tl.y += 16;
            new_node->br = XYOP1(new_node->tl, + 15);
            new_node->type = NODE_TRANSITION;
            //new_node->tile_attr = 0x80; // not quite true
            new_node->tile_attr = ap_map_attr_from_ram(original_xy);
            struct xy entrance = XY(ap_ram.entrance_xs[id], ap_ram.entrance_ys[id]);
            //new_node->adjacent_screen = &map_screens[XYMAPSCREEN(entrance)];
            new_node->adjacent_direction = DIR_U;
            snprintf(new_node->name, sizeof new_node->name, "door 0x%02x", ap_ram.over_ent_ids[i]);
            //LOG("tl: " PRIXYV ", out: " PRIXYV ", map16: %04x", PRIXYVF(tl), PRIXYVF(new_node->tl), ap_ram.over_ent_map16s[i]);
            ap_screen_commit_node(screen, &new_node);
            new_node_count++;
        }

        // Overlays (Bombable Walls)
        uint16_t overlay_map16 = ap_ram.over_overlay_map16s[*ap_ram.overworld_index];
        if (overlay_map16 != 0) {
            new_node->overlay_index = *ap_ram.overworld_index;
            new_node->tl = ap_map16_to_xy(tl, overlay_map16);
            new_node->br = XYOP1(new_node->tl, + 15);
            new_node->type = NODE_OVERLAY;
            new_node->tile_attr = 0;
            snprintf(new_node->name, sizeof new_node->name, "overlay %#x", *ap_ram.overworld_index);
            ap_screen_commit_node(screen, &new_node);
            new_node_count++;
        }

        // Holes to drop through (the Secret Passage, the pyramid, ...). The table's position is in
        // 8-pixel columns and 16-pixel rows, counted from 8 rows below the area's top-left (the app's
        // overworld-entrances flood reads it the same way). Like a door, the node is the tile below
        // the hole and the crossing is a step up into it.
        for (size_t i = 0; i < AP_OW_HOLE_COUNT; i++) {
            if (ap_ram.over_hle_areas[i] != *ap_ram.map_area)
                continue;
            uint16_t pos = ap_ram.over_hle_map16s[i];
            new_node->tl = XY(tl.x + (pos & 0x7E) * 8, tl.y + (((pos >> 7) & 0x3F) + AP_OW_HOLE_ROW_OFFSET) * 16 + 16);
            new_node->br = XYOP1(new_node->tl, + 15);
            new_node->type = NODE_TRANSITION;
            new_node->tile_attr = ap_map_attr_from_ram(XY(new_node->tl.x, new_node->tl.y - 16));
            new_node->adjacent_direction = DIR_U;
            snprintf(new_node->name, sizeof new_node->name, "hole 0x%02zx", i);
            if (ap_screen_commit_node(screen, &new_node) == NULL)
                continue;
            new_node_count++;
        }
    }
    if (XYONUPPER(tl)) {
        // Inside on upper level, look for non-diagonal ledges
        // and add them as nodes
        for (struct xy xy = tl; xy.y < br.y; xy.y += 0x8) {
            for (xy.x = tl.x; xy.x < br.x; xy.x += 0x8) {
                uint8_t attr = ap_map_attr_from_ram(xy);
                int d = attr - 0x27;
                if (d <= 0 || d >= 5)
                    continue;
                // In dungeons 0x28 is used for both up & down; 0x2A for both left & right
                // Look for the 0x1C "hole" to fall into
                if (ap_map_attr_from_ram(XYOP2(xy, + 8*, dir_dxy[d])) != 0x1C)
                    d++;
                if (ap_map_attr_from_ram(XYOP2(xy, + 8*, dir_dxy[d])) != 0x1C)
                    continue;
                static const int perp_dirs[5] = {0, DIR_R, DIR_R, DIR_D, DIR_D};
                uint8_t adj_attr = ap_map_attr_from_ram(XYOP2(xy, - 8*, dir_dxy[perp_dirs[d]]));
                if (adj_attr == attr)
                    continue; // already made a node for this
                struct xy l_tl = xy;
                struct xy l_br = xy;
                bool valid_ledge = true;
                int ledge_size = 0;
                bool found_start = false;
                for (struct xy t = xy; XYUNDER(t, br); t = XYOP2(t, + 8*, dir_dxy[perp_dirs[d]])) {
                    uint8_t t_attr = ap_map_attr_from_ram(t);
                    if (ap_tile_attrs[t_attr] & TILE_ATTR_STRS) {
                        // If there are stairs, omit the ledge (because you can just take the stairs)
                        valid_ledge = false;
                    } else if (t_attr != attr) {
                        break;
                    } else if (ap_tile_attrs[ap_map_attr_from_ram(XYOP2(t, - 8*, dir_dxy[d]))] & TILE_ATTR_WALK) {
                        if (!found_start) {
                            found_start = true;
                            l_tl = t;
                        }
                        ledge_size++;
                    } else if (found_start) {
                        break;
                    }
                    l_br = t;
                }
                if (found_start && valid_ledge && ledge_size >= 2) {
                    struct xy ledge_tl = l_tl;
                    struct xy ledge_br = XYOP1(l_br, + 7);
                    struct xy offset = XYOP1(dir_dxy[d], * 8);
                    if (d == DIR_D || d == DIR_R) {
                        ledge_tl = XYOP2(ledge_tl, -, XYOP1(offset, * 2));
                    } else {
                        ledge_br = XYOP2(ledge_br, -, XYOP1(offset, * 2));
                    }
                    // landing target
                    new_node->type = NODE_TRANSITION;
                    new_node->adjacent_direction = 0;
                    new_node->tl = XYOP2(ledge_tl, +, XYOP1(offset, * 3));
                    new_node->br = XYOP2(ledge_br, +, XYOP1(offset, * 3));
                    new_node->tl.x ^= 0x200;
                    new_node->br.x ^= 0x200;
                    new_node->tile_attr = 0x1C; // a lie
                    snprintf(new_node->name, sizeof new_node->name, "ledge %s landing", dir_names[d]);
                    struct ap_screen * bottom_screen = NONNULL(map_screens[XYMAPSCREEN(new_node->tl)]);
                    struct ap_node * landing = ap_screen_commit_node(bottom_screen, &new_node);
                    new_node_count++;

                    new_node->tile_attr = attr;
                    new_node->type = NODE_TRANSITION;
                    new_node->adjacent_direction = d;
                    new_node->tl = XYOP2(ledge_tl, -, XYOP1(offset, * 1));
                    new_node->br = XYOP2(ledge_br, -, XYOP1(offset, * 1));
                    new_node->adjacent_node = landing;
                    snprintf(new_node->name, sizeof new_node->name, "ledge %sx%d", dir_names[d], ledge_size);
                    ap_screen_commit_node(screen, &new_node);
                    new_node_count++;
                }

                xy.x = l_br.x;
            }
        }
    }
    size_t n_doors = 0;
    for (struct xy xy = tl; xy.y < br.y; xy.y += 0x10) {
        for (xy.x = tl.x; xy.x < br.x; xy.x += 0x10) {
            uint8_t attr = ap_map_attr_from_ram(xy);
            if (!(ap_tile_attrs[attr] & (TILE_ATTR_NODE | TILE_ATTR_DOOR)))
                continue;
            struct xy ds[4] = {XY(8, 8), XY(-8, -8), XY(-8, 8), XY(8, -8)};
            new_node->tl = new_node->br = XY(0, 0);
            for (int i = 0; i < 4; i++) {
                struct xy xy2 = XYOP2(xy, +, ds[i]);
                uint8_t attr2 = ap_map_attr_from_ram(xy2);
                if ((ap_tile_attrs[attr] & TILE_ATTR_MERG) && (ap_tile_attrs[attr2] & TILE_ATTR_MERG)) {
                    attr2 = attr;
                }
                if (XYIN(xy2, tl, br) && attr2 == attr) {
                    // || ((ap_tile_attrs[attr2] & TILE_ATTR_MERG) && (ap_tile_attrs[attr] & TILE_ATTR_MERG))) {
                    new_node->tl = XYFN2(MIN, xy, xy2);
                    new_node->br = XYFN2(MAX, xy, xy2);
                    new_node->br = XYOP1(new_node->br, + 7);
                    break;
                }
            }
            if (XYEQ(new_node->tl, new_node->br)) {
                continue;
            }
            if (ap_tile_attrs[attr] & TILE_ATTR_DOOR) {
                uint8_t attr_mask = 0xFF;
                if (attr >= 0x80 && attr <= 0x87) {
                    attr_mask = 0xEF;
                } else if (attr >= 0x90 && attr <= 0x97) {
                    continue;
                }
                struct xy next_tl = new_node->tl;
                while (XYIN(next_tl, tl, br) && (ap_map_attr_from_ram(next_tl) & attr_mask) == attr) {
                    new_node->tl = next_tl;
                    next_tl.x -= 8;
                }
                next_tl = new_node->tl;
                while (XYIN(next_tl, tl, br) && (ap_map_attr_from_ram(next_tl) & attr_mask) == attr) {
                    new_node->tl = next_tl;
                    next_tl.y -= 8;
                }
                if (xy.x - new_node->tl.x >= 0x10) {
                    continue;
                }
                if (xy.y - new_node->tl.y >= 0x10) {
                    continue;
                }
                struct xy next_br = new_node->br;
                while (XYIN(next_br, tl, br) && (ap_map_attr_from_ram(next_br) & attr_mask) == attr) {
                    new_node->br = next_br;
                    next_br.x += 8;
                }
                next_br = new_node->br;
                while (XYIN(next_br, tl, br) && (ap_map_attr_from_ram(next_br) & attr_mask) == attr) {
                    new_node->br = next_br;
                    next_br.y += 8;
                }
            }
            new_node->tile_attr = attr;
            new_node->game_to_room = 0;
            const char * attr_name = ap_tile_attr_name(attr);
            if (ap_tile_attrs[attr] & TILE_ATTR_STRS) {
                if (attr == 0x5e || attr == 0x5f) {
                    //new_node->tl.y += 24;
                    //new_node->br.y += 24;
                }
                new_node->type = NODE_TRANSITION;
                if ((attr & 0xF0) == 0x10 || attr == 0x5E) {
                    new_node->adjacent_direction = DIR_U;
                } else {
                    new_node->adjacent_direction = DIR_D;
                }
                if (attr == 0x3E || attr == 0x1E) { // TODO: Stairs 0x1F, 0x3F, 0x5F
                    if (xy.x & 0x200) { // on upper level
                        new_node->adjacent_direction = dir_opp[new_node->adjacent_direction];
                    }
                    struct xy offset = XYOP1(dir_dxy[new_node->adjacent_direction], * -24);
                    new_node->tl = XYOP2(new_node->tl, +, offset);
                    new_node->br = XYOP2(new_node->br, +, offset);
                } else if ((ap_map_attr_from_ram(XYOP2(new_node->tl, -, XY(0, 8))) & 0xF0) == 0x30) {
                    // Check for 0x30 family which does a screen transition
                    new_node->adjacent_direction = DIR_U;
                } else if ((ap_map_attr_from_ram(XYOP2(new_node->tl, +, XY(0, 16))) & 0xF0) == 0x30) {
                    new_node->adjacent_direction = DIR_D;
                } else {
                    if (xy.x & 0x200) { // on upper level
                        new_node->adjacent_direction = dir_opp[new_node->adjacent_direction];
                    }
                    struct xy offset = XYOP1(dir_dxy[new_node->adjacent_direction], * -24);
                    new_node->tl = XYOP2(new_node->tl, +, offset);
                    new_node->br = XYOP2(new_node->br, +, offset);
                }
                snprintf(new_node->name, sizeof new_node->name, "stairs %c 0x%02x", new_node->adjacent_direction == DIR_U ? 'U' : 'D', attr);
            } else if (ap_tile_attrs[attr] & TILE_ATTR_DOOR) {
                new_node->type = NODE_TRANSITION;
                assert_bp(XYIN(new_node->tl, screen->tl, screen->br));
                assert_bp(XYIN(new_node->br, screen->tl, screen->br));
                if (attr == 0x5e || attr == 0x5f) {
                    new_node->adjacent_direction = DIR_U;
                    new_node->door_type = 0x80 | (attr & 0x1);
                    new_node->game_to_room = stairs_to_room(new_node->tl, new_node->br);
                } else {
                    // Look for adjacent seals
                    struct xy adjs[4] = {
                        XYOP2(new_node->tl, -, XY(0, 8)), // U
                        XYOP2(new_node->br, +, XY(0, 8)), // D
                        XYOP2(new_node->tl, -, XY(8, 0)), // L
                        XYOP2(new_node->br, +, XY(8, 0)), // R
                    };
                    uint8_t found_dir = 0;
                    for (uint8_t i = 0; i < 4; i++) {
                        if (!XYIN(adjs[i], tl, br)) {
                            continue;
                        }
                        uint16_t a = ap_map_attr_from_ram(adjs[i]);
                        if (attr >= 0xF0 && attr <= 0xFA) {
                            // If we're an 0xF# node; discard ourselves if there is a neighboring 0x8#
                            if (ap_tile_attrs[a] & TILE_ATTR_DOOR) {
                                if (a == 0x30) {
                                    // Stairs; don't expand into it, but still count this node
                                    assert_bp(found_dir == 0);
                                } else {
                                    assert_bp((a & 0xF8) == 0x80);
                                    found_dir = 0xFF;
                                    break;
                                }
                            }
                        } else {
                            // If we're an 0x8# node; expand into the 0xF# node
                            if (a >= 0xF0 && a <= 0xFA) {
                                assert_bp((attr & 0xF8) == 0x80);
                                assert_bp(found_dir == 0);
                                found_dir = i + 1;
                            }
                        }
                    }
                    if (found_dir == 0xFF) {
                        continue;
                    }
                    if (found_dir != 0 || (attr >= 0xF0 && attr <= 0xFA)) {
                        switch(found_dir) {
                            case 0: break;
                            case 1: new_node->tl.y -= 16; break;
                            case 2: new_node->br.y += 16; break;
                            case 3: new_node->tl.x -= 16; break;
                            case 4: new_node->br.x += 16; break;
                        }
                        new_node->locked_xy = XYOP1(ap_box_edge(new_node->tl, new_node->br, found_dir), &~0x7);
                    }

                    uint16_t d_t = new_node->tl.y - screen->tl.y;
                    uint16_t d_l = new_node->tl.x - screen->tl.x;
                    uint16_t d_b = screen->br.y - new_node->br.y;
                    uint16_t d_r = screen->br.x - new_node->br.x;
                    assert(d_t < 0x1000 && d_l < 0x1000 && d_b < 0x1000 && d_r < 0x1000);
                    uint16_t dx = 0;
                    if (d_l < d_r) {
                        new_node->adjacent_direction = DIR_L;
                        dx = d_l;
                    } else {
                        new_node->adjacent_direction = DIR_R;
                        dx = d_r;
                    }
                    if (d_t < d_b) {
                        if (d_t < dx) {
                            new_node->adjacent_direction = DIR_U;
                        }
                    } else {
                        if (d_b < dx) {
                            new_node->adjacent_direction = DIR_D;
                        }
                    }
                    assert_bp(found_dir == 0 || dir_opp[found_dir] == new_node->adjacent_direction);
                    // A warp door: walking off the west or east edge on these tiles leads to the room
                    // header's warp destination (slot 3 west, 4 east), not to the room beside it
                    // (dungeon.c). Hyrule Castle's side rooms 0x50/0x52 to room 0x01, for one (#57).
                    if ((attr & 0xCF) == 0x89 && (new_node->adjacent_direction == DIR_L || new_node->adjacent_direction == DIR_R)) {
                        uint8_t slot = new_node->adjacent_direction == DIR_L ? 3 : 4;
                        new_node->game_to_room = ((*ap_ram.dungeon_room & 0xFF00) | ap_ram.dngn_travel_dests[slot]) + 1;
                    }

                    size_t door_idx;
                    for (door_idx = 0; door_idx < 16; door_idx++) {
                        uint16_t door_tilemap = ap_ram.dungeon_door_tilemaps[door_idx];
                        if (door_tilemap == 0) {
                            continue;
                        }
                        struct xy door_xy = ap_tilemap_to_xy(tl, door_tilemap);
                        if (XYIN(door_xy , new_node->tl, new_node->br)) {
                            break;
                        }
                    }
                    //assert_bp(door_idx < 16);
                    if (door_idx < 16) {
                        uint16_t raw_door_type = ap_ram.dungeon_door_types[door_idx];
                        uint8_t door_type = (raw_door_type & 0xFE) >> 1;
                        //uint8_t door_direction = ((raw_door_type & 0x0600) >> 9) + 1;
                        uint8_t door_direction = (ap_ram.dungeon_door_dirs[door_idx] & 0x3) + 1;
                        assert_bp(new_node->adjacent_direction == door_direction);
                        new_node->door_type = door_type;
                        n_doors++;
                        // A staircase behind a small key door (door types 0x20 up, 0x22 down): it
                        // leads to another room like an open staircase, and the host asks for it
                        // by that room (the Eastern Palace's room 0x99, up to the boss's floor).
                        if (door_type == 0x10 || door_type == 0x11) {
                            new_node->game_to_room = stairs_to_room(new_node->tl, new_node->br);
                            LOGB("Key staircase at " PRIXY ": leads to room %#x (0 = not known)", PRIXYF(new_node->tl),
                                 new_node->game_to_room ? new_node->game_to_room - 1 : 0);
                        }
                    } else {
                        new_node->door_type = 0xFF;
                    }
                }

                struct xy dxy = XYOP1(dir_dxy[new_node->adjacent_direction], * -24);
                new_node->tl = XYOP2(new_node->tl, +, dxy);
                new_node->br = XYOP2(new_node->br, +, dxy);

                snprintf(new_node->name, sizeof new_node->name, "door %s 0x%02x %s %s", dir_names[new_node->adjacent_direction], attr, attr_name, ap_door_attr_name(new_node->door_type));
                /*
            } else if (ap_tile_attrs[attr] & TILE_ATTR_CHST) {
                assert_bp(attr < (0x58 + (*ap_ram.room_keyblock_index / 2)));
                if (attr < (0x58 + (*ap_ram.room_chest_index / 2))) {
                    new_node->type = NODE_CHEST;
                    // Chests are opened from the bottom
                    new_node->tl.y += 16;
                    new_node->br.y += 16;
                    snprintf(new_node->name, sizeof new_node->name, "chest 0x%02x %s", attr, attr_name);
                } else {
                    new_node->type = NODE_KEYBLOCK;
                    // Extend keyblocks node up 16px because key blocks always (?) face upwards
                    // This makes it possible for pathfind to reach everything in the "locked" area
                    // before the node is unlocked
                    new_node->tl.y -= 16;
                    snprintf(new_node->name, sizeof new_node->name, "keyblock 0x%02x %s", attr, attr_name);
                }
                n_chests++;
                */
            } else if (ap_tile_attrs[attr] & TILE_ATTR_SWCH) {
                new_node->type = NODE_SWITCH;
                new_node->adjacent_direction = 0;
                snprintf(new_node->name, sizeof new_node->name, "switch 0x%02x %s", attr, attr_name);
            } else if (ap_tile_attrs[attr] & lift_mask) {
                size_t i;
                for (i = 0; i < ARRAYLEN(ap_pushblocks); i++) {
                    if (XYEQ(ap_pushblocks[i].tl, new_node->tl)) {
                        break;
                    }
                }
                if (i != ARRAYLEN(ap_pushblocks)) {
                    continue;
                }
                new_node->type = NODE_ITEM;
                snprintf(new_node->name, sizeof new_node->name, "pot 0x%02x %s", attr, attr_name);
            } else {
                new_node->type = NODE_ITEM;
                snprintf(new_node->name, sizeof new_node->name, "unknown item!? 0x%02x %s", attr, attr_name);
            }
            ap_screen_commit_node(screen, &new_node);
            new_node_count++;
        }
    }
    if (XYINDOORS(tl)) {
        size_t n_doors2 = 0;
        size_t n_stairs = (
                *ap_ram.dngn_stairs_0 + \
                *ap_ram.dngn_stairs_1 + \
                *ap_ram.dngn_stairs_2 + \
                *ap_ram.dngn_stairs_3 + \
                *ap_ram.dngn_stairs_4 + \
                *ap_ram.dngn_stairs_5 + \
                *ap_ram.dngn_stairs_6 + \
                *ap_ram.dngn_stairs_7 + \
                *ap_ram.dngn_stairs_8 + \
                *ap_ram.dngn_stairs_9) / 2;
        //ap_ram_print();
        /*
        assert_bp(n_stairs <= 4);
        for (size_t i = 0; i < n_stairs; i++) {
            uint16_t stairs_tilemap = ap_ram.special_tilemaps[i];
            assert_bp(stairs_tilemap != 0);
            struct xy stairs_xy = ap_tilemap_to_xy(tl, stairs_tilemap);
            if (XYIN(stairs_xy, tl, br)) {
                n_doors2++;
            }
        }
        */
        for (size_t i = 0; i < 16; i++) {
            uint16_t raw_door_type = ap_ram.dungeon_door_types[i];
            uint16_t door_tilemap = ap_ram.dungeon_door_tilemaps[i];
            if (raw_door_type == 0 && door_tilemap == 0) {
                continue;
            }

            uint8_t door_type = (raw_door_type & 0xFE) >> 1;
            uint8_t door_direction = (ap_ram.dungeon_door_dirs[i] & 3) + 1;//((raw_door_type & 0x0600) >> 9) + 1;
            struct xy door_xy = ap_tilemap_to_xy(tl, door_tilemap);
            if (XYIN(door_xy, tl, br)) {
                n_doors2++;
            }
            /*
            char layer = 'n';
            if (ap_tile_attrs[ap_map_attr_from_ram(XYTOLOWER(door_xy))] & TILE_ATTR_DOOR) {
                if (ap_tile_attrs[ap_map_attr_from_ram(XYTOUPPER(door_xy))] & TILE_ATTR_DOOR) {
                    layer = 'B';
                } else {
                    layer = 'v';
                }
            } else if (ap_tile_attrs[ap_map_attr_from_ram(XYTOUPPER(door_xy))] & TILE_ATTR_DOOR) {
                layer = '^';
            }
            assert_bp(layer != 'n');
            assert_bp(layer != 'B');
            */
            char layer = XYONLOWER(door_xy) ? 'v' : '^';
            LOG("Door %2zu: %#06x %#x %s " PRIXY " (%#06x) %c %s",
                i, raw_door_type, door_type, dir_names[door_direction],
                PRIXYF(door_xy), door_tilemap, layer, ap_door_attr_name(door_type));
        }
        if (n_doors != n_doors2) LOGB("%zu %zu", n_doors, n_doors2);
        assert_bp(n_doors <= n_doors2);

        size_t n_chests_and_keyblocks = *ap_ram.room_keyblock_index / 2;
        size_t n_chests = *ap_ram.room_chest_index / 2;
        assert(n_chests <= n_chests_and_keyblocks);

        size_t chest_index;
        for (chest_index = 0; chest_index < 168; chest_index++) {
            uint16_t chest_id = ap_ram.dungeon_chests[chest_index * 3 + 0];
            chest_id |= ap_ram.dungeon_chests[chest_index * 3 + 1] << 8;
            if ((chest_id & 0x7FFF) == *ap_ram.dungeon_room) {
                break;
            }
        }
        if (n_chests > 0 && chest_index == 168) {
            // The room shows chests but none is in the ROM's chest table under this room id
            // (Agahnim's Tower from its boss checkpoint, #155): keep the key blocks, skip the chests.
            LOGB("Room %#x has %zu chests but none in the chest table; skipping them", *ap_ram.dungeon_room, n_chests);
        }
        const bool chests_unknown = n_chests > 0 && chest_index == 168;

        for (size_t i = 0; i < n_chests_and_keyblocks; i++) {
            if (chests_unknown && i < n_chests)
                continue;
            uint16_t chest_tilemap = ap_ram.room_chest_tilemaps[i];
            if (chest_tilemap == 0) {
                LOG("Skipping chest with tilemap 0 (%zu)", i);
                continue;
            }
            struct xy chest_xy = ap_tilemap_to_xy(screen->tl, chest_tilemap & 0x7FFF);
            // Undo the tilemap offset?
            chest_xy = XYOP2(chest_xy, -, XY(8, 16));
            if (!XYIN(chest_xy, screen->tl, screen->br)) {
                continue;
            }

            new_node->tl = chest_xy;
            new_node->tile_attr = 0x58 + i;

            if (i >= n_chests) {
                // Keyblock
                new_node->type = NODE_KEYBLOCK;
                // Extend keyblocks node up 16px because key blocks always (?) face upwards
                // This makes it possible for pathfind to reach everything in the "locked" area
                // before the node is unlocked
                new_node->tl.y -= 16;
                new_node->br = XYOP2(new_node->tl, +, XY(15, 31));
                snprintf(new_node->name, sizeof new_node->name, "keyblock %zu", i);
            } else {
                assert_bp(chest_index != 168);
                uint16_t chest_id = ap_ram.dungeon_chests[(chest_index + i) * 3 + 0];
                chest_id |= ap_ram.dungeon_chests[(chest_index + i) * 3 + 1] << 8;
                assert_bp((chest_id & 0x7FFF) == *ap_ram.dungeon_room);
                if (chest_id & 0x8000) {
                    // Big Chest
                    assert_bp(i <= n_chests);
                    new_node->type = NODE_CHEST;
                    new_node->chest_type = 1;
                    new_node->tl.y += 24;
                    new_node->br = XYOP2(new_node->tl, +, XY(31, 15));
                    snprintf(new_node->name, sizeof new_node->name, "big chest %zu", i);
                } else {
                    // Small Chest
                    new_node->type = NODE_CHEST;
                    new_node->chest_type = 0;
                    new_node->tl.y += 16;
                    new_node->br = XYOP2(new_node->tl, +, XY(15, 15));
                    snprintf(new_node->name, sizeof new_node->name, "chest %zu", i);
                }
            }
            LOG("Chest %zu: " PRIXYV " (%#06x) %s",
                i, PRIXYVF(chest_xy), chest_tilemap, new_node->name);

            ap_screen_commit_node(screen, &new_node);
            new_node_count++;
        }
    }

}

int
ap_map_record_transition_from(struct ap_node * src_node)
{
    if (src_node->adjacent_node != NULL)
        return 0;

    struct ap_screen * src_screen = src_node->screen;

    struct xy dst_xy = ap_link_xy();
    struct xy dst_xy2 = XYOP1(dst_xy, +15);
    struct ap_screen * dst_screen = map_screens[XYMAPSCREEN(dst_xy)];
    if (dst_screen == NULL) {
        // Link's position names no screen yet (dropping into a top-row room he is above it, #153):
        // reading a missing screen's node list never ended. Record the link on a later crossing.
        LOGB("No screen at " PRIXYV " for the transition from %s", PRIXYVF(dst_xy), src_node->name);
        return 0;
    }
    assert(dst_screen != src_screen);

    // Find dst_node
    struct ap_node * dst_node = NULL;
    for (struct ap_node * node = dst_screen->node_list->next; node != dst_screen->node_list; node = node->next) {
        if (node->type != NODE_TRANSITION)
            continue;
        // TODO: Maybe use the type of the node (stairs) to see if it's valid to
        // link together nodes where the direction doesn't switch
        if (node->adjacent_direction != src_node->adjacent_direction &&
            dir_opp[node->adjacent_direction] != src_node->adjacent_direction)
            continue;
        // Check if any corner is in the ndoe
        if (XYL1BOXDIST(dst_xy, node->tl, node->br) && XYL1BOXDIST(dst_xy2, node->tl, node->br)
            && XYL1BOXDIST(XY(dst_xy.x, dst_xy2.y), node->tl, node->br) && XYL1BOXDIST(XY(dst_xy2.x, dst_xy.y), node->tl, node->br))
            continue;
        dst_node = node;
        break;
    }
    if (dst_node == NULL) {
        LOGB("Warning! dst_node is NULL so making own node");
        static struct ap_node * new_node = NULL;
        if (new_node == NULL)
            new_node = NONNULL(calloc(1, sizeof *new_node));

        // TODO: Should be based on the size of src_node?
        new_node->tl = XYOP1(dst_xy, & ~7);
        new_node->br = XYOP1(new_node->tl, + 15);
        new_node->type = NODE_TRANSITION;
        if ((ap_tile_attrs[src_node->tile_attr] & TILE_ATTR_LDGE) || src_node->game_hole != 0) {
            // A ledge or an overworld hole is one way: Link can't climb back up from where he lands
            new_node->adjacent_direction = 0;
        } else if (src_node->tile_attr == 0x5e || src_node->tile_attr == 0x5f) {
            new_node->adjacent_direction = DIR_U;
            new_node->tile_attr = src_node->tile_attr ^ 0x1; // XXX
        } else {
            new_node->adjacent_direction = dir_opp[src_node->adjacent_direction];
        }
        snprintf(new_node->name, sizeof new_node->name, "0x%02X %s cross", XYMAPSCREEN(dst_xy), dir_names[new_node->adjacent_direction]);
        assert_bp(false);

        dst_node = ap_screen_commit_node(dst_screen, &new_node);
    }
    assert(dst_node != NULL);

    LOGB("Attaching nodes from transition: %s <-> %s", dst_node->name, src_node->name);
    src_node->adjacent_node = dst_node;
    dst_node->adjacent_node = src_node;

    return 0;
}

// Rooms whose trap doors each have a toggle switch in front of them (any switch toggles all of
// them): PoD room 0x4a.
bool
ap_room_switch_per_door(uint16_t dungeon_room)
{
    return dungeon_room == 0x4a;
}

void
ap_node_islocked_print(struct ap_node * node) {
    bool unlockable;
    const struct ap_room_tag * unlock_tag;
    bool islocked = ap_node_islocked(node, &unlockable, &unlock_tag);
    LOG("Node: %s; locked: %u; unlockable: %u; room tag: %s",
            node->name, islocked, unlockable, ap_room_tag_print(unlock_tag));
}

bool
ap_node_islocked(struct ap_node * node, bool *unlockable_out, const struct ap_room_tag ** unlock_tag_out) {
    assert(unlockable_out != NULL);
    assert(unlock_tag_out != NULL);
    *unlockable_out = false;
    *unlock_tag_out = false;

    if (node->type == NODE_KEYBLOCK) {
        // Requires Big Key for dungeon
        assert_bp(node->screen->dungeon_id < 16);
        uint16_t bit = 1 << (15 - node->screen->dungeon_id);
        return !(*ap_ram.sram_dungeon_bigkeys & bit);
    }

    // Is locked or unlockable
    if (node->type != NODE_CHEST && node->type != NODE_TRANSITION) {
        return false;
    }

    const struct ap_room_tag * unlock_tag = node->screen->room_tags[0];
    if (unlock_tag == NULL || 
        (node->type == NODE_TRANSITION && unlock_tag->result != ROOM_RESULT_OPEN_DOORS) ||
        (node->type == NODE_CHEST && unlock_tag->result != ROOM_RESULT_CHEST)) {
        unlock_tag = node->screen->room_tags[1];
    }
    if (unlock_tag == NULL || 
        (node->type == NODE_TRANSITION && unlock_tag->result != ROOM_RESULT_OPEN_DOORS) ||
        (node->type == NODE_CHEST && unlock_tag->result != ROOM_RESULT_CHEST)) {
        unlock_tag = NULL;
    }
    *unlock_tag_out = unlock_tag;

    if (!XYEQ(node->locked_xy, XY(0, 0))) {
        uint8_t lock_attr = ap_map_attr(node->locked_xy);
        if (node->type == NODE_TRANSITION) {
            if (lock_attr < 0xF0) {
                return false;
            }

            if (ap_door_attrs[node->door_type] & (DOOR_ATTR_SKEY | DOOR_ATTR_BKEY | DOOR_ATTR_BOMB)) {
                *unlock_tag_out = NULL;
                if (ap_door_attrs[node->door_type] & DOOR_ATTR_SKEY) {
                    assert_bp(node->screen->dungeon_id < 16);
                    bool available_keys = ap_ram.sram_dungeon_keys[node->screen->dungeon_id] > 0;
                    if (*ap_ram.dungeon_id / 2 == node->screen->dungeon_id) {
                        available_keys = available_keys || (*ap_ram.dungeon_current_keys > 0);
                    }
                    *unlockable_out = available_keys;
                } else if (ap_door_attrs[node->door_type] & DOOR_ATTR_BKEY) {
                    assert_bp(node->screen->dungeon_id < 16);
                    uint16_t bit = 1 << (15 - node->screen->dungeon_id);
                    *unlockable_out =  *ap_ram.sram_dungeon_bigkeys & bit;
                } else if (ap_door_attrs[node->door_type] & DOOR_ATTR_BOMB) {
                    *unlockable_out = *ap_ram.inventory_bombs > 0; // no bombs, no way through (#22)
                }

                uint16_t bit = 0;
                switch (node->tile_attr) {
                case 0xF0: bit = 0x8000; break; // checked
                case 0xF1: bit = 0x2000; break; // guess
                case 0xF2: bit = 0x4000; break; // guess
                case 0xF3: bit = 0x8000; break; // guess
                case 0xF5: bit = 0x8000; break; // guess
                case 0xF6: bit = 0x4000; break; // guess
                case 0xF7: bit = 0x2000; break; // guess
                case 0xF8: bit = 0x8000; break; // contradictory; maybe 0x1000?
                case 0xF9: bit = 0x8000; break; // total guess
                case 0xFA: bit = 0x8000; break; // total guess
                }
                assert_bp(bit != 0);
                if (bit != 0) {
                    uint16_t state = ap_ram.sram_room_state[node->screen->dungeon_room];
                    if (node->screen->dungeon_room == *ap_ram.dungeon_room) {
                        // Read from RAM instead of SRAM
                        state = *ap_ram.room_state;
                    }
                    return !(state & bit);
                }
            }
        }

        if (node->lock_node == NULL) {
            // Just-in-time assign switch unlock nodes: the first-listed one, or in a room where
            // each trap door has its own toggle switch, the one nearest the door. In PoD room 0x4a
            // walking from the first-listed switch to the far door crosses the other switch and
            // shuts the doors again. (Limited to that room: elsewhere, e.g. in the Eastern Palace,
            // the other choice changes the walk and costs the ladder its pendant.)
            bool nearest = ap_room_switch_per_door(node->screen->dungeon_room);
            int best = -1;
            for (struct ap_node * sw_node = node->screen->node_list->next; sw_node != node->screen->node_list; sw_node = sw_node->next) {
                if (sw_node->type == NODE_SWITCH) {
                    if (!nearest) {
                        node->lock_node = sw_node;
                        break;
                    }
                    int d = ABS((int) sw_node->tl.x - (int) node->tl.x) + ABS((int) sw_node->tl.y - (int) node->tl.y);
                    if (best < 0 || d < best) {
                        best = d;
                        node->lock_node = sw_node;
                    }
                }
            }
            if (node->lock_node != NULL)
                LOGB("Assigning switch %s to unlock door %s", node->lock_node->name, node->name);
        }
        if (unlock_tag != NULL) {
            switch (unlock_tag->action) {
            case ROOM_ACTION_KILL_ENEMY:
                *unlockable_out = true;
                break;
            case ROOM_ACTION_SWITCH_TOGGLE:
            case ROOM_ACTION_SWITCH_HOLD:
                *unlockable_out = (node->lock_node != NULL);
                break;
            case ROOM_ACTION_OPEN_CHEST:
            case ROOM_ACTION_LIGHT_TORCHES:
            case ROOM_ACTION_MOVE_BLOCK:
            case ROOM_ACTION_PULL_LEVER:
            case ROOM_ACTION_CLEAR_QUADRANT:
            case ROOM_ACTION_CLEAR_ROOM:
            case ROOM_ACTION_CLEAR_LEVEL:
            case ROOM_ACTION_TURN_OFF_WATER:
            case ROOM_ACTION_TURN_ON_WATER:
            case ROOM_ACTION_NONE:
                *unlockable_out = false;
                break;
            }
        } else {
            *unlockable_out = false;
        }
        if (node->type == NODE_TRANSITION && *ap_ram.room_trap_doors && node->screen->dungeon_room == *ap_ram.dungeon_room) {
            return true;
        }
        if (node->type == NODE_CHEST) {
            // An opened chest is not locked. The game's room state says so directly; its tiles read
            // as a wall once the bot's map marks it solid (see ap_is_opened_chest_tile).
            if (node->screen->dungeon_room != (uint16_t) -1 && node->tile_attr >= 0x58 && node->tile_attr <= 0x5D &&
                    (ap_ram.sram_room_state[node->screen->dungeon_room] & (1 << (node->tile_attr - 0x58 + 4))))
                return false;
            return !(ap_tile_attrs[lock_attr] & TILE_ATTR_CHST || lock_attr == 0x27); // 0x27: opened chest
        }
        return false;
    }
    assert(node->type == NODE_TRANSITION);

    // Overworld overlays (bombable walls)
    if (node->lock_node != NULL && node->lock_node->type == NODE_OVERLAY) {
        *unlockable_out = true;
        return !(ap_ram.sram_overworld_state[node->lock_node->overlay_index] & 0x02);
    }


    if (ap_update_map_screen(false) != node->screen) {
        return false;
    }

    return false;
}

// Map the room game memory holds now (prebuild_room in alttp_public.h): its screens and nodes but no
// sprites, which only exist once the game spawns them on entry. Doors on its edges are linked to
// rooms already mapped.
// Indoor coordinates (ap_link_xy) put each room's two layers side by side, so a room is 0x800 px
// wide in map coordinates but 0x200 in the game's. These convert a map point to the game's
// coordinates and back on the same layer.
static struct xy
indoor_to_game(struct xy xy) {
    uint16_t x = (uint16_t) (xy.x - 0x4000);
    return XY(((x & ~0x7FF) >> 2) | (x & 0x1FF), xy.y);
}

static struct xy
game_to_indoor(struct xy xy, uint16_t layer) {
    return XY(0x4000 + (((xy.x & ~0x1FF) << 2) | (xy.x & 0x1FF)) + layer, xy.y);
}

// How far |node| is from the |dir| border of its screen (a room cell), in pixels.
static int
gap_to_cell_edge(const struct ap_node * node, uint8_t dir) {
    const struct ap_screen * s = node->screen;
    switch (dir) {
    case DIR_U: return node->tl.y - s->tl.y;
    case DIR_D: return s->br.y - node->br.y;
    case DIR_L: return node->tl.x - s->tl.x;
    case DIR_R: return s->br.x - node->br.x;
    default: return 0x7FFF;
    }
}

// How far |node| is from the |dir| border of its room (0x200 px square in game coordinates).
static int
gap_to_room_edge(const struct ap_node * node, uint8_t dir) {
    struct xy tl = indoor_to_game(node->tl), br = indoor_to_game(node->br);
    switch (dir) {
    case DIR_U: return tl.y & 0x1FF;
    case DIR_D: return 0x1FF - (br.y & 0x1FF);
    case DIR_L: return tl.x & 0x1FF;
    case DIR_R: return 0x1FF - (br.x & 0x1FF);
    default: return 0x7FFF;
    }
}

// Edge scans put transitions right on a cell border; doors sit a little inside the room's border.
#define AP_CELL_EDGE_GAP 32
#define AP_DOOR_EDGE_GAP 96

static bool
on_screen_edge(const struct ap_node * node, uint8_t dir) {
    return gap_to_cell_edge(node, dir) < AP_CELL_EDGE_GAP;
}

static bool
near_room_edge(const struct ap_node * node, uint8_t dir) {
    return gap_to_room_edge(node, dir) < AP_DOOR_EDGE_GAP;
}

static bool
ranges_overlap(int a0, int a1, int b0, int b1) {
    return a0 <= b1 && b0 <= a1;
}

// A point 16 px past the border |node| faces: its room's border for a door near it, else its cell's.
static struct xy
across_border(const struct ap_node * node, bool room_edge) {
    uint8_t dir = node->adjacent_direction;
    uint16_t layer = node->tl.x & 0x200;
    struct xy mid = indoor_to_game(XYMID(node->tl, node->br));
    int gap = room_edge ? gap_to_room_edge(node, dir) : gap_to_cell_edge(node, dir);
    int half = (dir == DIR_U || dir == DIR_D) ? (node->br.y - node->tl.y) / 2 : (node->br.x - node->tl.x) / 2;
    struct xy probe = XYOP2(mid, +, XYOP1(dir_dxy[dir], * (gap + half + 16)));
    return game_to_indoor(probe, layer);
}

// The transition facing |node| across its border, if the far side is mapped: opposite direction,
// overlapping along the border, and as close to it as |node| is to its own.
static struct ap_node *
facing_transition(const struct ap_node * node) {
    uint8_t dir = node->adjacent_direction;
    bool room_edge = near_room_edge(node, dir);
    if (!room_edge && !on_screen_edge(node, dir)) return NULL;
    struct xy probe = across_border(node, room_edge);
    struct ap_screen * other = map_screens[XYMAPSCREEN(probe)];
    if (other == NULL || other == node->screen || !XYIN(probe, other->tl, other->br)) return NULL;
    bool vertical = dir == DIR_U || dir == DIR_D;
    for (struct ap_node * m = other->node_list->next; m != other->node_list; m = m->next) {
        if (m->type != NODE_TRANSITION || m->adjacent_node != NULL || m->adjacent_direction != dir_opp[dir]) continue;
        if (room_edge ? !near_room_edge(m, m->adjacent_direction) : !on_screen_edge(m, m->adjacent_direction)) continue;
        int a0 = vertical ? node->tl.x : node->tl.y, a1 = vertical ? node->br.x : node->br.y;
        int b0 = vertical ? m->tl.x : m->tl.y, b1 = vertical ? m->br.x : m->br.y;
        if (ranges_overlap(a0, a1, b0, b1)) return m;
    }
    return NULL;
}

// The far side of the door being prebuilt through (prebuild_neighbors sets it): the room is only
// mapped if Link could walk in there, so an edge that is really an exit to the overworld (or a wall
// on the other side) does not map an unrelated room.
static struct xy prebuild_entry_xy;
static uint8_t prebuild_entry_dir;

// Doorway tiles: the walkways between rooms (0x80-0x9F) and locked doors (0xF0-0xF8), as the edge
// scan in ap_map_add_nodes_to_screen reads them.
static bool
is_doorway_attr(uint8_t attr) {
    return (attr >= 0x80 && attr <= 0x9F) || (attr >= 0xF0 && attr <= 0xF8);
}

// A doorway to the next room in the grid; 0x8E-0x8F are exits to the overworld.
static bool
leads_to_room(uint8_t attr) {
    return is_doorway_attr(attr) && attr != 0x8E && attr != 0x8F;
}

static bool
prebuild_entry_walkable(void) {
    for (int px = 8; px <= AP_DOOR_EDGE_GAP + 16; px += 8) {
        struct xy xy = game_to_indoor(XYOP2(indoor_to_game(prebuild_entry_xy), +, XYOP1(dir_dxy[prebuild_entry_dir], * px)), prebuild_entry_xy.x & 0x200);
        if (is_doorway_attr(ap_map_attr_from_ram(xy))) return true;
    }
    return false;
}

void
ap_map_prebuild_here(void) {
    struct xy tl, br;
    ap_map_bounds(&tl, &br);
    if (!XYINDOORS(tl) || map_screens[XYMAPSCREEN(tl)] != NULL) return;
    if (!prebuild_entry_walkable()) {
        LOG("Not prebuilding room %#x: no way in at " PRIXY, *ap_ram.dungeon_room, PRIXYF(prebuild_entry_xy));
        return;
    }
    create_screens(tl, br, false);
    LOGB("Prebuilt room %#x before entering it", *ap_ram.dungeon_room);
    ap_map_link_transitions();
}

// Link indoor screen-edge transitions to the mapped screen across the edge, both ways, as walking
// through them would (ap_map_record_transition_from), so routes can be planned through rooms the
// bot has mapped but not yet walked.
void
ap_map_link_transitions(void) {
    for (size_t i = 0; i < sizeof(map_screens) / sizeof(*map_screens); i++) {
        struct ap_screen * screen = map_screens[i];
        if (screen == NULL || XYMAPSCREEN(screen->tl) != i || !XYINDOORS(screen->tl)) continue;
        for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
            if (node->type != NODE_TRANSITION || node->adjacent_node != NULL) continue;
            uint8_t dir = node->adjacent_direction;
            if (dir < DIR_U || dir > DIR_R) continue;
            struct ap_node * far = facing_transition(node);
            if (far == NULL) continue;
            node->adjacent_node = far;
            far->adjacent_node = node;
            LOG("Linked transitions by position: %s <-> %s", node->name, far->name);
        }
    }
}

// Room ids next to |room| in the game's 16-wide room grid, by direction (0xFFFF = off the grid).
static uint16_t
room_toward(uint16_t room, uint8_t dir) {
    switch (dir) {
    case DIR_U: return room >= 0x10 ? room - 0x10 : 0xFFFF;
    case DIR_D: return room + 0x10 < 0x128 ? room + 0x10 : 0xFFFF;
    case DIR_L: return (room & 0xF) != 0 ? room - 1 : 0xFFFF;
    case DIR_R: return (room & 0xF) != 0xF ? room + 1 : 0xFFFF;
    default: return 0xFFFF;
    }
}

bool ap_map_prebuild_enabled = true;

// When Link enters a room, map the rooms its unlinked edge doors lead to before he walks in, and
// link those doors (roadmap item 6). The host builds each room (prebuild_room); nothing changes in
// the game.
void
ap_map_prebuild_neighbors(void) {
    static uint16_t last_room = 0xFFFF;
    if (!*ap_ram.in_building) {
        last_room = 0xFFFF;
        return;
    }
    uint16_t room = *ap_ram.dungeon_room;
    if (room == last_room || !ap_map_prebuild_enabled || ap_emu->prebuild_room == NULL) return;
    last_room = room;
    bool want[10] = {false};
    struct xy entry[10];
    for (size_t i = 0; i < sizeof(map_screens) / sizeof(*map_screens); i++) {
        struct ap_screen * screen = map_screens[i];
        if (screen == NULL || XYMAPSCREEN(screen->tl) != i || !XYINDOORS(screen->tl) || screen->dungeon_room != room) continue;
        for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
            uint8_t dir = node->adjacent_direction;
            if (node->type != NODE_TRANSITION || node->adjacent_node != NULL || dir < DIR_U || dir > DIR_R) continue;
            if (!near_room_edge(node, dir) || !leads_to_room(node->tile_attr)) continue;
            struct xy probe = across_border(node, true);
            if (map_screens[XYMAPSCREEN(probe)] != NULL || want[dir]) continue;
            want[dir] = true;
            entry[dir] = game_to_indoor(XYOP2(indoor_to_game(probe), -, XYOP1(dir_dxy[dir], * 16)), node->tl.x & 0x200);
        }
    }
    for (uint8_t dir = DIR_U; dir <= DIR_R; dir++) {
        uint16_t next = room_toward(room, dir);
        if (!want[dir] || next == 0xFFFF) continue;
        prebuild_entry_xy = entry[dir];
        prebuild_entry_dir = dir;
        if (ap_emu->prebuild_room(next) != 0) LOG("Could not prebuild room %#x", next);
    }
    ap_map_link_transitions();
}
