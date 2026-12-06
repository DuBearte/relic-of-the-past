#include "alttp_public.h"
#include "ap_cheat.h"
#include "ap_item.h"
#include "ap_macro.h"
#include "ap_map.h"
#include "ap_math.h"
#include "ap_plan.h"
#include "ap_report.h"
#include "ap_req.h"
#include "ap_snes.h"
#include "ap_stuck.h"


// The barrier over the door to Agahnim's Tower (sprite 0x40) hurts Link when he walks into it,
// and only the Master Sword cuts it. Standing just below it with the Master Sword, face up and
// swing (#155). Without it the walk keeps failing, which is right: the tower needs it (or the cape).
static bool
ap_slash_barrier(uint16_t * joypad)
{
    if (*ap_ram.inventory_sword < 2)
        return false;
    struct xy link = ap_link_xy();
    for (size_t i = 0; i < 16; i++) {
        const struct ap_sprite * b = &ap_sprites[i];
        // Once cut the barrier stays as a sprite drawing its torn curtain (graphics 4), harmless:
        // slashing at it then only pulls Link back to the door he just walked out of.
        if (b->type != 0x40 || !b->active || ap_ram.sprite_graphics[i] == 4)
            continue;
        if (link.x + 16 < b->tl.x || link.x > b->br.x + 16)
            continue;
        if (link.y < b->tl.y || link.y > b->br.y + 40)
            continue;
        JOYPAD_SET(UP);
        JOYPAD_MASH(B, 0x08);
        return true;
    }
    return false;
}

void
ap_tick(uint32_t frame, uint16_t * joypad) {
    assert_bp(frame == 0 || frame == ap_frame + 1);
    ap_frame = frame;

    *ap_emu->info_string_ptr = ap_info_string;
    ap_sprites_update();
    ap_ancillia_update();
    ap_item_update();

    ap_report_tick();
    // Cheating! Each write is behind its own switch and counted when it changes the byte (ap_cheat.c).
    //*(uint8_t *) (uintptr_t) ap_ram.ignore_sprites = 0xFF;
    ap_cheat_write8(AP_CHEAT_HEALTH, (uint8_t *) (uintptr_t) ap_ram.health_current, *ap_ram.health_capacity);
    ap_cheat_write8(AP_CHEAT_BOMBS, (uint8_t *) (uintptr_t) ap_ram.inventory_bombs, 10);
    ap_cheat_write8(AP_CHEAT_ARROWS, (uint8_t *) (uintptr_t) ap_ram.inventory_quiver, 10);
    ap_cheat_write8(AP_CHEAT_HAMMER, (uint8_t *) (uintptr_t) ap_ram.inventory_hammer, 1);
    // Power glove, unless the titan's mitt was found.
    if (*ap_ram.inventory_gloves == 0)
        ap_cheat_write8(AP_CHEAT_GLOVES, (uint8_t *) (uintptr_t) ap_ram.inventory_gloves, 1);
    // A sword too (fighter's), unless a better one was found: without it most of the map is closed
    // (bushes, enemy-locked rooms) and the bot soon runs out of goals.
    if (*ap_ram.inventory_sword == 0 || *ap_ram.inventory_sword == 0xFF)
        ap_cheat_write8(AP_CHEAT_SWORD, (uint8_t *) (uintptr_t) ap_ram.inventory_sword, 1);
    ap_cheat_write8(AP_CHEAT_LAMP, (uint8_t *) (uintptr_t) &ap_ram.inventory_base[INVENTORY_LAMP], 1);
    // Off by default: a test switch, so the hookshot hops over gaps (ap_map.c ap_hook_find_hop,
    // TASK_HOOKSHOT) can be tried without finding the item first.
    ap_cheat_write8(AP_CHEAT_HOOKSHOT, (uint8_t *) (uintptr_t) &ap_ram.inventory_base[INVENTORY_HOOKSHOT], 1);
    // Off by default: a test switch, so rooms behind big-key doors can be reached without the key.
    ap_cheat_write8(AP_CHEAT_BIGKEYS, (uint8_t *) (uintptr_t) ap_ram.sram_dungeon_bigkeys, 0xFF);
    ap_cheat_write8(AP_CHEAT_BIGKEYS, (uint8_t *) (uintptr_t) ap_ram.sram_dungeon_bigkeys + 1, 0xFF);

    ap_report_after_cheats();
    ap_req_update();

    static bool has_imported = false;
    if (!has_imported) {
        // The host may have written the map a previous run exported (see WasmBotExportMap).
        LOG("importing");
        ap_map_import(AP_MAP_FILE);
        ap_stuck_import(AP_STUCK_FILE);
        //ap_map_import("map_state.5.00019532.txt");
        //ap_map_import("map_state.7.00021016.txt");
        has_imported = true;
    } else if (frame == 100 && false) {
        ap_map_export("map_state_reflect.txt");
        ap_print_state();
        ap_print_map_full();
        //ap_graph_print();
        LOGB("Current requirements satisfied: %s", ap_req_print(NULL));
        ap_print_map_screen(NULL);
        //ap_print_goals();
        //exit(0);
    }

    if (ap_manual_mode) {
        return;
    }

    if (JOYPAD_EVENT(Y)) {
        LOG("dumping");
        ap_print_map_screen(NULL);
    }
    if (JOYPAD_TEST(X)) return;
    // The bot only plays once a save file is running. On the intro, file select, copy/erase and
    // name entry screens (modules 0x00-0x04) and the attract demo (0x14) the player's own input
    // goes through, so a new save file can be named and started instead of the game looking frozen.
    if (*ap_ram.module_index <= 0x04 || *ap_ram.module_index == 0x14) return;
    /*
    if (JOYPAD_EVENT(START)) {
        JOYPAD_CLEAR(START);
        if (frame > 60) ap_emu->save("home");
    }
    */
    *joypad = 0;
    //INFO("citem: %#x; %#x %#x %#x", *ap_ram.current_item, *ap_ram.module_index, *ap_ram.submodule_index, *ap_ram.link_state);

// 0x07 In house/dungeon
// 0x09 In OW
// 0x0B Overworld Mode (special overworld)
// 0x0E Dialog or Inventory
    uint8_t module_index = *ap_ram.module_index;
    uint8_t submodule_index = *ap_ram.submodule_index;
    uint8_t sub_submodule_index = *ap_ram.sub_submodule_index;
    //LOG("Module: %x; Submodule: %x", module_index, submodule_index);
    //INFO("Module: %#x; Submodule: %#x; %d", module_index, submodule_index, frame);
    switch (module_index) {
    case 0x07:
        if (submodule_index == 0x0E || sub_submodule_index != 0x00) {
            // Inter-room transition; load in progress if sub_submodule_index != 0
            INFO("main: %#x; sub: %#x; subsub: %#x %u", module_index, submodule_index, sub_submodule_index, frame);
            return;
        }
    case 0x09:
    case 0x0B:
        if (submodule_index == 0x08 || submodule_index == 0x10) {
            // Stairs; keep following targets (even though we can't change direction);
            enum ap_inventory equip = *ap_ram.current_item;
            ap_follow_targets(joypad, &equip);
        }
        if (submodule_index != 0x00) {
            return;
        }
        break;
        //if (frame % 2) JOYPAD_SET(START);
        // fallthrough
    case 0x0E:
        // A text box (anything but the inventory screen, submodule 1) only advances on a fresh A
        // press. Tap A and do nothing else this frame, so no task's joypad handling can replace
        // the press and leave the box waiting forever.
        if (submodule_index != 0x01) {
            if (frame & 1) JOYPAD_SET(A);
            return;
        }
        break;
    case 0x12:
        // Game over: tap A on a fresh press. Before the menu the presses do nothing; on the menu
        // the cursor starts on Save and Continue, so Link carries on from his respawn point.
        if (frame & 1) JOYPAD_SET(A);
        return;
    default:
        return;
    }
    static int extra_crystal_time = 0;
    if (*ap_ram.crystal_timer != 0 || extra_crystal_time != 0) {
        if (*ap_ram.crystal_timer != 0) {
            extra_crystal_time = 200;
        } else {
            extra_crystal_time--;
        }
        INFO("Waiting for crystal to drop (%d, %d)", *ap_ram.crystal_timer, extra_crystal_time);
        *joypad = 0;
        return;
    }

    struct xy topleft, bottomright;
    ap_map_bounds(&topleft, &bottomright);
    struct xy link = ap_link_xy();

    if (ap_sprites[0].type == 0xC1 && ap_sprites[0].active && XYIN(ap_sprites[0].tl, topleft, bottomright)) {
        INFO("Waiting for aghanim's cutscene");
        return;
    }

    ap_debug = JOYPAD_TEST(START);
    ap_map_tick();
    if (*ap_ram.link_state == LINK_STATE_HOLDING_BIG_ROCK) {
        JOYPAD_MASH(A, 0x01);
    } else if (*ap_ram.link_state == LINK_STATE_RECVING_ITEM || *ap_ram.link_state == LINK_STATE_RECVING_ITEM2) {
        JOYPAD_MASH(A, 0x01);
    } else if (*ap_ram.link_state == LINK_STATE_ASLEEP) {
        // New game: after Zelda's message Link only gets out of bed on a fresh button press.
        JOYPAD_MASH(A, 0x01);
    } else if (*ap_ram.link_state == LINK_STATE_FALLING_HOLE && *ap_ram.link_falling >= 2) {
        INFO("Falling into a hole...");
    } else if (*ap_ram.link_state != LINK_STATE_GROUND
            && *ap_ram.link_state != LINK_STATE_FALLING_HOLE) {
        INFO("Link state: %#x", *ap_ram.link_state);
    } else if (ap_slash_barrier(joypad)) {
        INFO("Slashing the barrier to Agahnim's Tower");
    } else {
        if (!JOYPAD_TEST(Y) && !ap_unstick_tick(joypad)) {
            ap_plan_evaluate(joypad);
        }
    }

    static uint16_t x = 0;
    if (x++ == 40000) { // && false) {
        //ap_print_map_full();
        //ap_graph_print();
        LOGB("Current requirements satisfied: %s", ap_req_print(NULL));
        char filename[128];
        snprintf(filename, sizeof filename, "map_state.8.%08u.txt", frame);
        //ap_map_export(filename);
        x = 0;
    }

    //INFO("citem: %#x; %#x %#x %#x", *ap_ram.current_item, *ap_ram.module_index, *ap_ram.submodule_index, *ap_ram.link_state);
    //LOG("Link %d %d %u %u", *ap_ram.link_dx, *ap_ram.link_dy, *ap_ram.link_x, *ap_ram.link_y);
    //INFO("item: %#x", *ap_ram.recving_item);

    //INFO_HEXDUMP(b);
    if (frame % 2) {
        //JOYPAD_SET(A);
    }
}
