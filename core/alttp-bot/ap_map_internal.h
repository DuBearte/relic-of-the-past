#pragma once
// Shared between the parts of the bot's map (ap_map.h is the public side):
//   ap_map.c        map state, screen geometry and tile attributes, the per-tick update
//   ap_map_walk.c   following a planned path with the joypad, scripts
//   ap_map_path.c   pathfinding (within a screen and across screens), hookshot hops, map printing
//   ap_map_nodes.c  discovering screens and their nodes (doors, chests, sprites, transitions)
//   ap_map_io.c     saving and loading the map file
#include <string.h>
#include "ap_map.h"
#include "ap_item.h"
#include "ap_math.h"
#include "ap_macro.h"
#include "ap_snes.h"
#include "ap_plan.h"
#include "pq.h"
#include "pm.h"
#include "ap_stuck.h"


struct ap_target {
    struct xy tl;
    uint16_t joypad;
    uint16_t joypad_mask;
    uint8_t hook_dir; // != DIR_NONE: reach this target by firing the hookshot that way (from the target before it)
    bool exact;       // reached only on this very pixel (lining up to push a block)
};

// A hookshot hop waiting to be fired (set by ap_follow_targets, taken by ap_hook_take_request)
struct ap_hook_request {
    bool pending;
    uint8_t dir;
    struct xy from;
    struct xy to;
};

struct ap_screen_info {
    uint16_t id;
    char name[40];
    bool add_explore_goals;
    bool include_borders;
};

struct point_state {
    // Parts that need to be cleared each time this ap_pathfind_local is called
    struct point_state * from;
    uint32_t gscore;
    uint32_t fscore;
    uint8_t hook_dir; // reached from `from` by a hookshot hop in this direction (DIR_NONE: walked)

    // Parts that can be cached for the same (screen, frame #)
    struct xy xy;
    uint16_t tile_attrs;
    uint8_t raw_tile;
    uint8_t ledge;
    uint8_t corner;
    uint32_t cost;
};

extern struct ap_screen * map_screens[0x100 * 0x100];
extern bool map_screen_mask_x[0x100];
extern bool map_screen_mask_y[0x100];
extern volatile const struct ap_screen * last_screen;
extern struct ap_target ap_targets[2048];
extern size_t ap_target_count;
extern int ap_target_timeout;
extern int ap_target_subtimeout;
extern bool ap_target_scripted;
extern struct xy ap_target_dst_tl;
extern struct xy ap_target_dst_br;
extern uint8_t ap_target_sprite_index;
extern struct ap_screen * ap_target_screen;
extern struct ap_hook_request ap_hook_request;
extern const char * const ap_node_type_names[];
extern bool add_explore_goals_global;
extern const struct ap_screen_info ap_screen_infos[];
extern volatile bool save_local_state;
extern size_t ap_hook_failure_count;

struct xy ap_box_edge(struct xy tl, struct xy br, int dir);
struct xy ap_link_xy(void);
void ap_map_room_bounds(struct xy base, struct xy * tl, struct xy * br);
void ap_map_bounds(struct xy * topleft, struct xy * bottomright);
uint16_t ap_map_attr(struct xy xy);
bool ap_map_walkable(struct xy xy);
uint16_t ap_link_tile_attr(struct xy link);
uint16_t ap_map_attr_from_ram(struct xy point);
bool ap_is_opened_chest_tile(struct ap_screen * screen, struct xy xy);
bool ap_screen_refresh_cache(struct ap_screen * screen);
struct xy ap_map16_to_xy(struct xy tl, uint16_t map16);
struct xy ap_tilemap_to_xy(struct xy tl, uint16_t tilemap);
void ap_print_map_screen_pair(void);
void ap_print_map_screen(struct ap_screen * screen);
void ap_map_tick(void);
void ap_map_for_each_screen(void (*fn)(const struct ap_screen * screen, void * ctx), void * ctx);
int ap_set_targets(size_t count);
int ap_follow_targets(uint16_t * joypad, enum ap_inventory * equip_out);
void ap_joypad_setdir(uint16_t * joypad, uint8_t dir);
uint32_t ap_path_heuristic(struct xy src, struct xy dst_tl, struct xy dst_br);
void array_reverse(void *array_base, size_t item_size, size_t array_len);
void array_reverse_test(void);
int ap_set_script(const struct ap_script * script);
bool ap_hook_take_request(uint8_t * dir_out, struct xy * from_out, struct xy * to_out);
void ap_hook_note_failed(struct xy from, uint8_t dir);
bool ap_hook_failed_before(struct xy from, uint8_t dir);
bool ap_has_hookshot(void);
bool ap_hook_latch_tile(uint8_t raw, bool indoors);
bool ap_hook_fly_tile(uint8_t raw, bool indoors);
bool ap_hook_find_hop(struct point_state * base, int stride, struct xy grid, struct xy node, uint8_t dir, bool indoors, struct xy * land_out, int * cells_out);
int ap_pathfind_local(struct ap_screen * screen, struct xy start_xy, struct xy destination_tl, struct xy destination_br, bool commit);
int ap_pathfind_node_distance(const struct ap_node * src, const struct ap_node * dst);
int ap_pathfind_global(struct xy start_xy, struct ap_node * destination, bool commit, int _max_distance);
void ap_print_map_graph(void);
void ap_print_pathfind_local_state(struct point_state *buf, struct xy grid);
void ap_print_map_full(void);
void ap_print_state(void);
int ap_pathfind_node(struct ap_node * node, bool commit, int max_distance);
int ap_pathfind_sprite(size_t sprite_idx);
void ap_screen_add_raw_node(struct ap_screen * screen, struct ap_node * new_node);
struct ap_node * ap_screen_commit_node(struct ap_screen * screen, struct ap_node ** new_node_p);
void ap_update_map_screen_nodes(void);
int ap_node_distance_cmp(const void *a, const void *b);
void ap_map_screen_update_distances(struct ap_screen * screen);
struct ap_screen * ap_update_map_screen(bool force);
void ap_map_add_scripts_to_screen(struct ap_screen * screen);
void ap_map_add_constants_to_screen(struct ap_screen * screen);
void ap_map_add_sprite_nodes_to_screen(struct ap_screen * screen);
void ap_map_add_kill_nodes_to_screen(struct ap_screen * screen);
bool ap_map_restore_kill_node(struct ap_screen * screen, const char * name, struct xy at);
void ap_map_add_nodes_to_screen(struct ap_screen * screen);
int ap_map_record_transition_from(struct ap_node * src_node);
void ap_node_islocked_print(struct ap_node * node);
bool ap_node_islocked(struct ap_node * node, bool *unlockable_out, const struct ap_room_tag ** unlock_tag_out);
void ap_map_export(const char * filename);
void ap_map_import(const char * filename);

// The walk is towards this enemy (a fight, a kill for a key): it must not push Link away from it
// (#19). A margin covers enemies that move a little while Link walks over.
static inline bool
ap_sprite_is_destination(size_t i, struct xy dst_tl, struct xy dst_br)
{
    const int m = 32;
    return ap_sprites[i].br.x + m >= dst_tl.x && ap_sprites[i].tl.x <= dst_br.x + m &&
           ap_sprites[i].br.y + m >= dst_tl.y && ap_sprites[i].tl.y <= dst_br.y + m;
}

void ap_map_link_transitions(void);
void ap_map_prebuild_neighbors(void);
void ap_map_set_game_id(const struct ap_screen * screen, struct ap_node * node);
