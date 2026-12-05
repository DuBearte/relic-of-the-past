#include "ap_map_internal.h"
#include "ap_blocks.h"

#define AP_PUSH_FRAMES 64
#define AP_EXACT_SETTLE_FRAMES 2
#define AP_EXACT_TAP_PX 4
#define AP_EXACT_TAP_EVERY 4

int
ap_set_targets(size_t count)
{
    assert(count < sizeof(ap_targets) / sizeof(*ap_targets));
    ap_target_count = count;
    ap_target_timeout = 0;
    ap_hook_request.pending = false;
    if (count == 0) 
        return 0;

    ap_targets[count] = (struct ap_target) { .tl = ap_link_xy()};
    //fprintf(stderr, "(dest) ");
    for (size_t i = 0; i < count; i++) {
        if (XYEQ(ap_targets[i].tl, XY(0,0))) {
            LOG("target 0");
            assert_bp(false);
        }
        ap_target_timeout += XYL1DIST(ap_targets[i].tl, ap_targets[i+1].tl) * 2;
        if (ap_targets[i].joypad != ap_targets[i+1].joypad) {
            ap_target_timeout += 1;
        }
        //fprintf(stderr, PRIXYV ", ", PRIXYVF(ap_targets[i]));
    }
    //fprintf(stderr, PRIXYV " (link)\n", PRIXYVF(ap_targets[count]));

    for (size_t i = count; i < sizeof(ap_targets) / sizeof(*ap_targets); i++) {
        ap_targets[count] = (struct ap_target) {.tl = XY(0, 0), .joypad = 0, .joypad_mask = 0};
    }

    ap_target_subtimeout = 32;
    ap_target_timeout += 64;
    fflush(NULL);
    LOG("Following %zu targets with timeout: %d", ap_target_count, ap_target_timeout);
    ap_print_map_screen(NULL);
    return ap_target_timeout;
}

#define AP_ENEMY_REPLAN_FRAMES 8 // replan this often while an enemy is near
#define AP_ENEMY_NEAR_PX 48       // "near": this close to Link's box, in pixels

static bool
ap_enemy_near(struct xy link, int px)
{
    for (size_t i = 0; i < N_SPRITES; i++) {
        if (ap_sprites[i].type == 0 || !ap_sprites[i].active) continue;
        if (!(ap_sprites[i].attrs & SPRITE_ATTR_ENMY)) continue;
        if (ap_sprite_is_destination(i, ap_target_dst_tl, ap_target_dst_br)) continue;
        if (XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br) <= px) return true;
    }
    return false;
}

int
ap_follow_targets(uint16_t * joypad, enum ap_inventory * equip_out)
{
    static struct xy last_link = XY(0, 0);
    static int stationary_link_count = 0;
    struct xy link = ap_link_xy();

    if (XYEQ(last_link, link)) {
        stationary_link_count++;
    } else {
        stationary_link_count = 0;
    }
    last_link = link;

    if (stationary_link_count >= 128) {
        LOGB("Stuck Link Detected! " PRIXY " en route to " PRIXY,
            PRIXYF(link), PRIXYF(ap_targets[0].tl));
        ap_target_timeout = 0;
        stationary_link_count = 0;
    }

    if (ap_target_timeout <= 0) {
        //INFO("L:" PRIXY "; " PRIXY " timeout", PRIXYF(link), PRIXYF(ap_targets[0].tl));
        LOG("L:" PRIXY "; " PRIXY " timeout", PRIXYF(link), PRIXYF(ap_targets[0].tl));
        ap_stuck_note_walk(link, ap_targets[0].tl);
        ap_target_count = 0;
        return RC_FAIL;
    }

    bool on_stairs = *ap_ram.submodule_index == 0x10 || *ap_ram.submodule_index == 0x08;
    // With an enemy close by, replan often so the route bends around it as it moves (#19).
    bool enemy_near = (ap_frame % AP_ENEMY_REPLAN_FRAMES) == 0 && ap_enemy_near(link, AP_ENEMY_NEAR_PX);
    if (!ap_target_scripted && !on_stairs && (ap_target_subtimeout-- <= 0 || ap_sprites_changed || enemy_near)) {
        int prev_timeout = ap_target_timeout;
        int rc = ap_pathfind_local(NULL, link, ap_target_dst_tl, ap_target_dst_br, true);
        if (rc < 0) {
            LOGB("Path is now blocked");
            ap_target_count = 0;
            ap_target_timeout = -1;
            return RC_FAIL;
        }
        ap_target_timeout = MIN(prev_timeout, ap_target_timeout);
    }

    struct ap_target target;
    uint16_t joypad_mask = 0;
    while (true) {
        if (ap_target_count < 1) {
            //INFO("L:" PRIXY "; done", PRIXYF(link));
            //LOG("L:" PRIXY "; done", PRIXYF(link));
            return RC_DONE;
        }

        target = ap_targets[ap_target_count-1];
        if (target.joypad_mask & joypad_mask) {
            break;
        }

        *joypad &= (uint16_t) ~target.joypad_mask;
        *joypad |= target.joypad;
        joypad_mask |= target.joypad_mask;

        // An exact target also wants Link at rest there: still sliding, he would overshoot a pixel
        // and a block pushed from one pixel off its line does not move.
        bool reached = target.exact ? XYEQ(link, target.tl) && stationary_link_count >= AP_EXACT_SETTLE_FRAMES
                                    : XYL1DIST(link, target.tl) <= 1;
        if (reached) {
            ap_target_count--;
            ap_target_subtimeout = 32;
            continue;
        }
        if (!ap_target_scripted && ap_target_count > 1) {
            struct ap_target next_target = ap_targets[ap_target_count-2];
            if (XYIN(link, XYFN2(MIN, target.tl, next_target.tl), XYFN2(MAX, target.tl, next_target.tl))) {
                ap_target_count--;
                ap_target_subtimeout = 32;
                continue;
            }
        }

        break;
    }


    if (!ap_target_scripted && XYLINKIN(link, ap_target_dst_tl, ap_target_dst_br)) {
        ap_target_count = 0;
        return RC_DONE;
    }

    if (!XYIN(link, ap_target_screen->tl, ap_target_screen->br)) {
        if (ap_target_scripted) {
            LOG("Marking script done because link left screen");
            ap_target_count = 0;
            return RC_DONE;
        }

        LOGB("Link left the screen!");
        static int leave_count = 0;
        leave_count++;
        assert_bp(leave_count % 32 != 0);
        return RC_FAIL;
    }

    if (target.hook_dir != DIR_NONE) {
        // Next step is a hookshot hop. The target before it (just passed) is the launch point.
        struct xy launch = ap_targets[ap_target_count].tl;
        if (XYL1DIST(link, launch) <= 2) {
            // Stop here; the task fires the hookshot (ap_task_follow_targets)
            ap_hook_request = (struct ap_hook_request) {
                .pending = true, .dir = target.hook_dir, .from = link, .to = target.tl,
            };
            ap_target_count--;
            return RC_INPR;
        }
        // Not lined up yet: walk to the launch point first
        target = (struct ap_target) { .tl = launch };
    }

    //INFO("L:" PRIXY "; %zu:" PRIXY "; %d %#x", PRIXYF(link), ap_target_count, PRIXYF(ap_targets[ap_target_count-1]), ap_target_timeout, *ap_ram.push_dir_bitmask);
    //LOG("L:" PRIXY "; %zu:" PRIXY "; %d", PRIXYF(link), ap_target_count, PRIXYF(ap_targets[ap_target_count-1]), ap_target_timeout);

    const uint16_t dir_mask = SNES_MASK(UP) | SNES_MASK(DOWN) | SNES_MASK(LEFT) | SNES_MASK(RIGHT);
    struct xy next_xy = target.tl;
    if ((joypad_mask & dir_mask) == 0) {
        if (link.x > target.tl.x) {
            JOYPAD_SET(LEFT);
        } else if (link.x < target.tl.x) {
            JOYPAD_SET(RIGHT);
            next_xy.x += 8;
        }
        if (link.y > target.tl.y) {
            JOYPAD_SET(UP);
        } else if (link.y < target.tl.y) {
            JOYPAD_SET(DOWN);
            next_xy.y += 8;
        }
        // Lining up on an exact pixel: close by, tap instead of holding, or Link's walking speed
        // carries him past it and back again forever.
        if (target.exact && XYL1DIST(link, target.tl) <= AP_EXACT_TAP_PX && (ap_frame % AP_EXACT_TAP_EVERY) != 0)
            *joypad &= (uint16_t) ~dir_mask;
    }

    uint16_t lift_mask = TILE_ATTR_LFT0;
    if (*ap_ram.inventory_gloves >= 1) lift_mask |= TILE_ATTR_LFT1;
    if (*ap_ram.inventory_gloves >= 2) lift_mask |= TILE_ATTR_LFT2;

    uint8_t tile = ap_map_attr(next_xy);
    if (tile == 0x50 && *ap_ram.inventory_sword > 0) {
        JOYPAD_MASH(B, 0x04); // Sword
    } else if ((ap_tile_attrs[tile] & lift_mask) && *ap_ram.push_timer != 0x20) {
        JOYPAD_MASH(A, 0x01); // Lift
    } else if (*ap_ram.carrying_bit7) {
        JOYPAD_MASH(A, 0x01);
    } else if ((ap_tile_attrs[tile] & TILE_ATTR_HMMR) && *ap_ram.inventory_hammer != 0
               && !(tile == 0x27 && XYINDOORS(next_xy))) {
        if (*equip_out == INVENTORY_HAMMER) {
            JOYPAD_MASH(Y, 0x1);
        }
        *equip_out = INVENTORY_HAMMER;
    } else {
        JOYPAD_CLEAR(A);
        JOYPAD_CLEAR(B);
        JOYPAD_CLEAR(Y);
    }


    /*
    uint8_t dir = 0;
    if (link.x > target.x) {
        if (link.y > target.y)
            dir = DIR_LU;
        else if (link.y < target.y)
            dir = DIR_LD;
        else
            dir = DIR_L;
    } else if (link.x < target.x) {
        if (link.y > target.y)
            dir = DIR_RU;
        else if (link.y < target.y)
            dir = DIR_RD;
        else
            dir = DIR_R;
    } else {
        if (link.y > target.y)
            dir = DIR_U;
        else if (link.y < target.y)
            dir = DIR_D;
        else
            dir = 0;
    }
    if (dir != 0) {
        *joypad |= dir_joypad[dir];
    }
    */
    
    /*
    uint16_t tile_mask = TILE_ATTR_WALK | TILE_ATTR_DOOR | TILE_ATTR_LDGE | TILE_ATTR_LFT0;
    if (link.x > target.x && (ap_link_tile_attr(XYOP2(link, -, XY(8, 0))) & tile_mask))
        JOYPAD_SET(LEFT);
    else if (link.x < target.x && (ap_link_tile_attr(XYOP2(link, +, XY(8, 0))) & tile_mask))
        JOYPAD_SET(RIGHT);
    if (link.y > target.y && (ap_link_tile_attr(XYOP2(link, -, XY(0, 8))) & tile_mask))
        JOYPAD_SET(UP);
    else if (link.y < target.y && (ap_link_tile_attr(XYOP2(link, +, XY(0, 8))) & tile_mask))
        JOYPAD_SET(DOWN);
    */

    uint8_t d = (*ap_ram.link_direction / 2) + 1;
    struct xy sword_up = XYOP1(dir_dxy[d], * 16 + 8);
    //struct xy sword_rt = XYOP1(dir_dxy[dir_cw[d]], * 16 + 8);
    struct xy link_sword_up = XYOP2(link, +, sword_up);
    //struct xy link_sword_rt = XYOP2(link, +, sword_rt);
    //
    if (ap_sprites[ap_target_sprite_index].attrs & SPRITE_ATTR_VBOW) {
        uint8_t i = ap_target_sprite_index;
        if (ap_sprites[i].type == 0x84 && ap_sprites[i].interaction == 0x07 &&
                XYL1BOXDIST(link_sword_up, ap_sprites[i].tl, ap_sprites[i].br) <= 8) {
            JOYPAD_MASH(Y, 0x08);
            JOYPAD_CLEAR(B);
        }
    } else {
        if ((joypad_mask & SNES_MASK(B)) == 0) {
            for (uint8_t i = 0; i < 16; i++) {
                if (!*ap_ram.inventory_sword) {
                    break;
                }
                if (!ap_sprites[i].active) {
                    continue;
                }
                if ((ap_sprites[i].attrs & SPRITE_ATTR_ENMY) && !(ap_sprites[i].attrs & SPRITE_ATTR_NVUL)) {
                    if (XYL1BOXDIST(link_sword_up, ap_sprites[i].tl, ap_sprites[i].br) <= 8) {
                        JOYPAD_MASH(B, 0x08); // Sword
                        break;
                    }
                }
            }
        }
    }

    ap_target_timeout--;

    return RC_INPR;
}

void
ap_joypad_setdir(uint16_t * joypad, uint8_t dir)
{
    // 0 U D L R LU LD RU RD 0
    JOYPAD_CLEAR(UP);
    JOYPAD_CLEAR(DOWN);
    JOYPAD_CLEAR(LEFT);
    JOYPAD_CLEAR(RIGHT);
    switch (dir) {
    case 1: JOYPAD_SET(UP); break;
    case 2: JOYPAD_SET(DOWN); break;
    case 3: JOYPAD_SET(LEFT); break;
    case 4: JOYPAD_SET(RIGHT); break;
    case 5: JOYPAD_SET(UP); JOYPAD_SET(LEFT); break;
    case 6: JOYPAD_SET(UP); JOYPAD_SET(LEFT); break;
    case 7: JOYPAD_SET(DOWN); JOYPAD_SET(RIGHT); break;
    case 8: JOYPAD_SET(DOWN); JOYPAD_SET(RIGHT); break;
    }
}

uint32_t
ap_path_heuristic(struct xy src, struct xy dst_tl, struct xy dst_br)
{
    uint32_t distance = 0;
    if (XYINDOORS(src) && XYINDOORS(dst_tl) && XYINDOORS(dst_br)) {
        // collapse BG1 & BG2
        if ((src.x & ~0x200) != (dst_tl.x & ~0x200)) {
            distance += 1;
        }
        distance += 1;
        src.x &= ~0x200;
        dst_tl.x &= ~0x200;
        dst_br.x &= ~0x200;
    }
    if (src.x < dst_tl.x)
        distance += dst_tl.x - src.x;
    else if (src.x > dst_br.x)
        distance += src.x - dst_br.x;
    if (src.y < dst_tl.y)
        distance += dst_tl.y - src.y;
    else if (src.y > dst_br.y)
        distance += src.y - dst_br.y;
    return distance;
}

void
array_reverse(void *array_base, size_t item_size, size_t array_len) {
    uint8_t buf[item_size];
    uint8_t (*array)[item_size] = array_base;
    for (size_t i = 0; i < array_len / 2; i++) {
        size_t j = array_len - 1 - i;
        assert(j > i);
        memcpy(buf, array[i], item_size);
        memcpy(array[i], array[j], item_size);
        memcpy(array[j], buf, item_size);
    }
}
void
array_reverse_test() {
    char buf[32] = "123 456 789 abc def ";
    array_reverse(buf, 4, 5);
    assert_bp(strcmp(buf, "def abc 789 456 123 ") == 0);
    array_reverse(buf, 4, 4);
    assert_bp(strcmp(buf, "456 789 abc def 123 ") == 0);
    array_reverse(buf, 1, 3);
    assert_bp(strcmp(buf, "654 789 abc def 123 ") == 0);
}

int
ap_set_script(const struct ap_script * script) {
    LOG("Setting script: %s", script->name);
    if (ap_blocks_is_script(script) && !ap_blocks_replan((struct ap_script *) script)) return -1;
    assert(script->type == SCRIPT_SEQUENCE);
    assert(script->sequence != NULL);
    struct xy xy = script->start_tl;
    size_t i = 0;
    uint16_t dir_mask = SNES_MASK(UP) | SNES_MASK(DOWN) | SNES_MASK(LEFT) | SNES_MASK(RIGHT);
    ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad = 0, .joypad_mask = 0 };
    for (const char *s = script->sequence; *s != '\0'; s++) {
        switch (*s) {
        case '<':
            xy.x -= 16;
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad = 0, .joypad_mask = 0 };
            break;
        case '>':
            xy.x += 16;
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad = 0, .joypad_mask = 0 };
            break;
        case '^':
            xy.y -= 16;
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad = 0, .joypad_mask = 0 };
            break;
        case 'v':
            xy.y += 16;
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad = 0, .joypad_mask = 0 };
            break;
        case 'A':
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(A), .joypad = 0, };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(A), .joypad = SNES_MASK(A), };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(A), .joypad = 0, };
            break;
        case 'B':
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(B), .joypad = 0, };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(B), .joypad = SNES_MASK(B), };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(B), .joypad = 0, };
            break;
        case 'Y':
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(Y), .joypad = 0, };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(Y), .joypad = SNES_MASK(Y), };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(Y), .joypad = 0, };
            break;
        case 'U':
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = 0, };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = SNES_MASK(UP), };
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = 0, };
            break;
        case 'D':
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = SNES_MASK(DOWN), };
            break;
        case 'n': case 's': case 'w': case 'e': {
            // Push a block one step: line up on this exact pixel, then hold only that direction
            // until Link has followed the block 16 px.
            uint8_t dir = *s == 'n' ? DIR_U : *s == 's' ? DIR_D : *s == 'w' ? DIR_L : DIR_R;
            ap_targets[i++] = (struct ap_target) { .tl = xy, .exact = true };
            xy = XYOP2(xy, +, XYOP1(dir_dxy[dir], * 16));
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = dir_joypad[dir], };
            break;
        }
        default:
            LOG("Unhandled character in sequence: '%c'", *s);
            assert_bp(false);
            break;
        }
    }
    if (ap_targets[i].joypad != 0) {
        ap_targets[i+1] = ap_targets[i];
        ap_targets[i+1].joypad = 0;
        ap_targets[i+1].joypad_mask = 0;
        i++;
    }
    array_reverse(ap_targets, sizeof(*ap_targets), i);
    int timeout = ap_set_targets(i);
    // A block only moves after Link has leaned on it for 32 frames (push_timer counts 0x20 down).
    for (const char *s = script->sequence; *s != '\0'; s++)
        if (*s == 'n' || *s == 's' || *s == 'w' || *s == 'e') timeout += AP_PUSH_FRAMES;
    ap_target_timeout = timeout;
    ap_target_dst_tl = xy;
    ap_target_dst_br = XYOP1(xy, + 15);
    ap_target_screen = map_screens[XYMAPSCREEN(xy)];
    ap_target_scripted = true;

    LOG("Script timeout: %d", timeout);
    return timeout;
}
