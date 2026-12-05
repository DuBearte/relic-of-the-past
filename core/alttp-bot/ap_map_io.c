#include "ap_map_internal.h"

void
ap_map_export(const char * filename) {
    FILE * f = fopen(filename, "w");
    if (f == NULL) return;
    for (size_t s = 0; s < 0x100 * 0x100; s++) {
        struct ap_screen *screen = map_screens[s];
        if (screen == NULL) continue;
        if (XYMAPSCREEN(screen->tl) != s) continue;
        fprintf(f, ">0x%04x 0x%04x,0x%04x 0x%04x,0x%04x %u %u %u # %s\n",
                screen->id, screen->tl.x, screen->tl.y, screen->br.x, screen->br.y, 
                screen->dungeon_room, screen->dungeon_id, screen->dungeon_tags, screen->name);
        for (const struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next) {
            fprintf(f, "@%p 0x%04x,0x%04x 0x%04x,0x%04x",
                    node, node->tl.x, node->tl.y, node->br.x, node->br.y);
            fprintf(f, " %u %u %p %d %u %u %u %s\n",
                    node->type, node->adjacent_direction, node->adjacent_node, node->tile_attr, node->sprite_type, node->sprite_subtype, node->door_type, node->name);
        }
        for (size_t y = 0; y < 0x80; y++) {
            fprintf(f, "|");
            for (size_t x = 0; x < 0x80; x++) {
                fprintf(f, "%02x ", screen->attr_cache[y][x]);
            }
            fprintf(f, "\n");
        }
    }
    // End marker: a reader can tell a complete file from one cut short.
    fprintf(f, "# end\n");
    fclose(f);
}

void
ap_map_import(const char * filename) {
    array_reverse_test();
    FILE * f = fopen(filename, "r");
    if (f == NULL) return;
    struct pm * pm = pm_create();
    struct ap_screen *screen = NULL;
    size_t attr_row = 0;
    char *line = NULL;
    size_t line_len = 0;
    size_t line_number = 0;
    while (getline(&line, &line_len, f) != -1) {
        line_number++;
        if (line[0] == '#') {
            continue;
        } else if (line[0] == '>') {
            screen = NONNULL(calloc(1, sizeof *screen));
            int rc = sscanf(line, ">0x%hx 0x%hx,0x%hx 0x%hx,0x%hx %hu %hhu %hu",
                &screen->id, &screen->tl.x, &screen->tl.y, &screen->br.x, &screen->br.y,
                &screen->dungeon_room, &screen->dungeon_id, &screen->dungeon_tags);
            assert_bp(rc == 8);
            /*
            if (XYINDOORS(screen->tl)) {
                screen->dungeon_room = (screen->tl.x - 0x4000) / 0x800;
                screen->dungeon_room += ((screen->tl.y) / 0x200) * 16;
            } else {
                screen->dungeon_room = -1;
            }
            */
            for (const struct ap_screen_info * info = ap_screen_infos; info->id != (uint16_t) -1; info++) {
                if (info->id == screen->id) {
                    screen->info = info;
                    break;
                }
            }
            //ap_graph_init(&screen->graph, screen->name);
            LL_INIT(screen->node_list);
            const char * suffix = "";
            if (XYINDOORS(screen->tl)) {
                if (XYONUPPER(screen->tl)) {
                    screen->id &= ~0x2;
                    suffix = " ^";
                } else {
                    suffix = " v";
                }
            }
            if (screen->info) {
                snprintf(screen->name, sizeof screen->name, "%s%s " PRIXY " x " PRIXY, screen->info->name, suffix, PRIXYF(screen->tl), PRIXYF(screen->br));
            } else {
                snprintf(screen->name, sizeof screen->name, "%#06x%s " PRIXYV " x " PRIXYV, screen->id, suffix, PRIXYVF(screen->tl), PRIXYVF(screen->br));

            }

            struct xy xy;
            for (xy.y = screen->tl.y; xy.y < screen->br.y; xy.y += 0x100) {
                for (xy.x = screen->tl.x; xy.x < screen->br.x; xy.x += 0x100) {
                    map_screens[XYMAPSCREEN(xy)] = screen;
                    map_screen_mask_x[xy.x / 0x100] = true;
                    map_screen_mask_y[xy.y / 0x100] = true;
                }
            }

            ap_map_add_scripts_to_screen(screen);
            ap_map_add_constants_to_screen(screen);

            attr_row = 0;
        } else if (line[0] == '@') {
            assert(screen != NULL);
            struct ap_node * node = NONNULL(calloc(1, sizeof *node));
            void * node_ptr = 0;
            void * adj_node_ptr = 0;
            int node_type = NODE_NONE;
            int rc = sscanf(line, "@%p 0x%hx,0x%hx 0x%hx,0x%hx %d %hhu %p %hhd %hhu %hu %hhu %[^\n]",
                &node_ptr, &node->tl.x, &node->tl.y, &node->br.x, &node->br.y,
                &node_type, &node->adjacent_direction, &adj_node_ptr, &node->tile_attr, &node->sprite_type, &node->sprite_subtype, &node->door_type, node->name);
            assert_bp(rc == 13);
            node->type = node_type;
            if (node->type == NODE_SCRIPT) {
                // Hand-written scripts come back from ap_scripts; generated kill nodes by name.
                ap_map_restore_kill_node(screen, node->name, node->tl);
                free(node);
                continue;
            }
            assert(pm_set(pm, (uintptr_t) node_ptr, node) == 0);
            if (adj_node_ptr != 0) {
                assert(pm_get(pm, (uintptr_t) adj_node_ptr, (void **) &node->adjacent_node) == 0);
            }

            ap_screen_add_raw_node(screen, node);
        } else if (line[0] == '|') {
            assert(screen != NULL);
            assert(attr_row < 0x80);
            char * buf = &line[1];
            for (size_t i = 0; i < 0x80; i++) {
                char * attr = strsep(&buf, " \n");
                screen->attr_cache[attr_row][i] = strtoul(attr, NULL, 16);
            }
            attr_row++;
        } else {
            LOG("unexpected line #%zu: %s", line_number, line);
            assert(0);
        }
    }
    free(line);
    size_t unmatched_pm = pm_destroy(pm);
    LOG("unmapped: %zu", unmatched_pm);
    assert_bp(unmatched_pm == 0);

    for (struct xy xy = XY(0, 0); xy.y < 0x8000; xy.y += 0x100) {
        for (xy.x = 0; xy.x < 0xC000; xy.x += 0x100) {
            screen = map_screens[XYMAPSCREEN(xy)];
            if (screen == NULL || !XYEQ(screen->tl, xy)) continue;
            // Game ids are not in the file; they follow from each node's screen and kind.
            for (struct ap_node * node = screen->node_list->next; node != screen->node_list; node = node->next)
                ap_map_set_game_id(screen, node);
            ap_map_screen_update_distances(screen);
        }
    }
}
