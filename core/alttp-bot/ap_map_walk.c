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

#define AP_DEFEND 1 // 0 turns the fight reflex off (for comparisons)
#define AP_DEFEND_PX 36 // an enemy this close to Link's box gets faced and struck

#define AP_DEFEND_GIVE_UP_FRAMES 240  // no damage to it in this long: it can't be hurt (yet)
#define AP_TROOPER_RUSH_PX 72
#define AP_DEFEND_IGNORE_FRAMES 600   // then leave that slot alone this long

static uint32_t ap_defend_ignore_until[N_SPRITES];

// A green Eyegore (#139) takes no damage at all while its eye is shut and costs a heart to touch.
// A thrown pot hurts it from a distance once the eye is open (AI state 2, zelda3 Eyegore_Main:
// it then walks straight at Link). With a pot in hand and one in the room: line up with it, come
// near enough to wake it (48 px on both axes), face it, and throw when the eye opens.
#define AP_SPRITE_EYEGORE 0x83
static uint32_t ap_fight_eyegore_until; // the fight targets a green Eyegore with the sword

void
ap_fight_eyegore(void)
{
    ap_fight_eyegore_until = ap_frame + 60;
}
#define AP_EYEGORE_OPEN 2
#define AP_EYEGORE_WAKE_PX 40
#define AP_THROW_LINE_PX 6

#define AP_THROW_WITHIN_FRAMES 900 // no throw in this long: the pot is dropped and the sword takes over

// Set by the fight when it sends Link for a pot: only that pot is kept for the Eyegore. A pot
// lifted for what is under it is thrown away at once as before.
uint32_t ap_pot_for_eyegore_until;

int
ap_eyegore(void)
{
    if (ap_frame >= ap_pot_for_eyegore_until) return -1;
    for (size_t i = 0; i < N_SPRITES; i++)
        if (ap_sprites[i].active && ap_sprites[i].type == AP_SPRITE_EYEGORE) return (int) i;
    return -1;
}

void
ap_pot_for_eyegore(void)
{
    ap_pot_for_eyegore_until = ap_frame + AP_THROW_WITHIN_FRAMES;
}

// A green Eyegore with its eye shut is not struck (see ap_enemy_to_strike); touching it costs a
// heart, so with one this close Link takes a step straight away from it before walking on.
#define AP_EYEGORE_KEEP_PX 14
static bool
ap_step_off_eyegore(uint16_t * joypad, struct xy link)
{
    for (size_t i = 0; i < N_SPRITES; i++) {
        const struct ap_sprite * e = &ap_sprites[i];
        if (!e->active || e->type != AP_SPRITE_EYEGORE || e->ai_state == AP_EYEGORE_OPEN) continue;
        if (XYL1BOXDIST(link, e->tl, e->br) > AP_EYEGORE_KEEP_PX) continue;
        int dx = (e->tl.x + e->br.x) / 2 - (link.x + 8);
        int dy = (e->tl.y + e->br.y) / 2 - (link.y + 8);
        if (abs(dx) > abs(dy)) ap_joypad_setdir(joypad, dx < 0 ? 4 : 3);
        else ap_joypad_setdir(joypad, dy < 0 ? 2 : 1);
        JOYPAD_CLEAR(B);
        return true;
    }
    return false;
}

// A cannonball (Eastern Palace rooms 0xb9 and 0xd9) rolls in a straight line and costs half a
// heart. With one coming at Link he steps sideways out of its lane, to the nearer side he can
// stand on, and walks on once it has passed.
#define AP_SPRITE_CANNONBALL 0x50
#define AP_CANNONBALL_AHEAD_PX 56
#define AP_CANNONBALL_CLEAR_PX 1 // room 0xb9: its two lanes fill the corridor, 2 px between Link and a ball in the other one
static bool
ap_dodge_cannonball(uint16_t * joypad, struct xy link)
{
    for (size_t i = 0; i < N_SPRITES; i++) {
        const struct ap_sprite * e = &ap_sprites[i];
        if (!e->active || e->type != AP_SPRITE_CANNONBALL) continue;
        int vx = ap_ram.sprite_x_vel[i], vy = ap_ram.sprite_y_vel[i];
        if ((vx != 0) == (vy != 0)) continue;
        bool rolls_y = vy != 0;
        // along the ball's line: the gap from its front to Link; negative once it has passed him
        int l_along = rolls_y ? link.y : link.x;
        int gap = vx + vy > 0 ? l_along - (int) (rolls_y ? e->br.y : e->br.x) : (int) (rolls_y ? e->tl.y : e->tl.x) - (l_along + 15);
        if (gap > AP_CANNONBALL_AHEAD_PX || gap < -32) continue;
        // across it: how far Link has to go to either side to be out of its lane
        int l_across = rolls_y ? link.x : link.y;
        int less = l_across + 15 + AP_CANNONBALL_CLEAR_PX - (int) (rolls_y ? e->tl.x : e->tl.y);
        int more = (int) (rolls_y ? e->br.x : e->br.y) + AP_CANNONBALL_CLEAR_PX - l_across;
        if (less <= 0 || more <= 0) continue;
        bool to_less = less <= more;
        for (int tries = 0; tries < 2; tries++, to_less = !to_less) {
            int by = to_less ? -less : more;
            struct xy at = rolls_y ? XY(link.x + by, link.y) : XY(link.x, link.y + by);
            if (!ap_map_walkable(at) || !ap_map_walkable(XYOP2(at, +, XY(15, 15)))) continue;
            ap_joypad_setdir(joypad, 0);
            ap_joypad_setdir(joypad, rolls_y ? (to_less ? 3 : 4) : (to_less ? 1 : 2));
            JOYPAD_CLEAR(B);
            return true;
        }
    }
    return false;
}

// Line up with an Eyegore, come near enough to wake it, face it, and press `button` (a thrown
// pot, an arrow) once its eye is open. Takes over the joypad.
static void
ap_aim_at_eyegore(uint16_t * joypad, struct xy link, const struct ap_sprite * e, uint16_t button)
{
    int dx = (e->tl.x + e->br.x) / 2 - (link.x + 8);
    int dy = (e->tl.y + e->br.y) / 2 - (link.y + 8);
    bool along_x = abs(dx) > abs(dy);
    uint8_t toward = along_x ? (dx < 0 ? 3 : 4) : (dy < 0 ? 1 : 2);
    ap_joypad_setdir(joypad, 0);
    *joypad &= (uint16_t) ~(SNES_MASK(A) | SNES_MASK(B) | SNES_MASK(Y));
    if (abs(along_x ? dy : dx) > AP_THROW_LINE_PX) {
        ap_joypad_setdir(joypad, along_x ? (dy < 0 ? 1 : 2) : (dx < 0 ? 3 : 4));
    } else if (e->ai_state != AP_EYEGORE_OPEN) {
        if (abs(along_x ? dx : dy) > AP_EYEGORE_WAKE_PX) ap_joypad_setdir(joypad, toward);
    } else if (*ap_ram.link_direction / 2 + 1 != toward) {
        ap_joypad_setdir(joypad, toward);
    } else if (*ap_ram.frame_counter & 0x04) {
        *joypad |= button;
    }
}

static bool
ap_throw_at_eyegore(uint16_t * joypad, struct xy link)
{
    int i = ap_eyegore();
    if (i < 0 || !*ap_ram.carrying_bit7) return false;
    ap_aim_at_eyegore(joypad, link, &ap_sprites[i], SNES_MASK(A));
    if (*joypad & SNES_MASK(A)) {
        LOGB("Throwing the pot at the Eyegore (hp %d)", ap_sprites[i].hp);
        ap_pot_for_eyegore_until = 0;
    }
    return true;
}

// A red Eyegore (0x84) is hurt by arrows alone, and only while its eye is open. The fight
// (TASK_SCRIPT_KILLALL) says each time it targets one with the bow in hand; Link then shoots
// from where he stands instead of walking into it.
#define AP_SPRITE_RED_EYEGORE 0x84
static uint32_t ap_bow_for_eyegore_until;
static int ap_bow_target = -1;

void
ap_bow_for_eyegore(int sprite)
{
    ap_bow_target = sprite;
    ap_bow_for_eyegore_until = ap_frame + 60;
}

static bool
ap_shoot_eyegore(uint16_t * joypad, struct xy link)
{
    if (ap_frame >= ap_bow_for_eyegore_until || ap_bow_target < 0) return false;
    const struct ap_sprite * e = &ap_sprites[ap_bow_target];
    if (!e->active || e->type != AP_SPRITE_RED_EYEGORE) return false;
    ap_aim_at_eyegore(joypad, link, e, SNES_MASK(Y));
    return true;
}

// Dodging a ball-and-chain trooper only helps with room to back off. Cornered (Zelda's cell, with
// the trooper in its doorway), Link backs into the wall, walks out again and backs off again,
// for good. After this many frames of dodging without moving, fight it instead for a while.
#define AP_DODGE_CORNERED_FRAMES 24
#define AP_DODGE_OFF_FRAMES 600
static uint32_t ap_dodge_off_until;

// The closest sword-vulnerable enemy within AP_DEFEND_PX, or -1. Bow-only enemies and harmless
// sprites are left alone.
static int
ap_enemy_to_strike(struct xy link)
{
    int best = -1;
    uint32_t best_dist = UINT32_MAX;
    for (size_t i = 0; i < N_SPRITES; i++) {
        if (ap_sprites[i].type == 0 || !ap_sprites[i].active) continue;
        if (!(ap_sprites[i].attrs & SPRITE_ATTR_ENMY)) continue;
        if (ap_sprites[i].attrs & (SPRITE_ATTR_NVUL | SPRITE_ATTR_VBOW)) continue;
        // An Armos statue (0x51) that has not come alive takes no damage (zelda3
        // Sprite_51_ArmosStatue, AI state 0). Striking it used up the "can't be hurt" patience and
        // the slot was then left alone for 600 frames, the woken Armos at the palace door included.
        if (ap_sprites[i].type == 0x51 && ap_sprites[i].ai_state == 0) continue;
        // A green Eyegore with its eye shut takes no damage, and fencing with an open-eyed one
        // in passing costs a heart a touch (room 0xD9): it is struck only when the fight itself
        // is after it (ap_fight_eyegore) and its eye is open.
        if (ap_sprites[i].type == AP_SPRITE_EYEGORE
                && (ap_sprites[i].ai_state != AP_EYEGORE_OPEN || ap_frame >= ap_fight_eyegore_until)) continue;
        // Not skipped when near the walk's destination: a guard beside a heart drop still hits.
        if (ap_frame < ap_defend_ignore_until[i]) continue;
        uint32_t dist = XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br);
        // A ball-and-chain trooper is rushed while its ball is reeled in: it hits from beyond reach.
        bool rush = ap_sprites[i].ai_state < 2 || ap_frame < ap_dodge_off_until;
        uint32_t reach = ap_sprites[i].type == 0x6A && rush ? AP_TROOPER_RUSH_PX : AP_DEFEND_PX;
        if (dist <= reach && dist < best_dist) {
            best_dist = dist;
            best = (int) i;
        }
    }
    return best;
}

// Fight an enemy that came within reach instead of walking on and taking its hit (roadmap 11,
// #20): line up with it, close in, face it and swing. Stay on it while it lives and stays within
// AP_ENGAGE_PX (a sword hit knocks it back out of reach), then let the walk resume.
#define AP_ENGAGE_PX 48
#define AP_HOLD_PX 32    // along the facing axis: closer than this, hold and let it come
#define AP_AXIS_SLACK_PX 8 // see ap_defend
#define AP_SWING_PX 36   // along the facing axis: start the swing (the blade takes a few frames)
#define AP_SPRITE_BALL_N_CHAIN 0x6A
#define AP_BALL_N_CHAIN_SWINGING 2 // its AI state: 2 swings the ball, 3 throws it
#define AP_BALL_REACH_PX 84
#define AP_BALL_HUG_PX 16
#define AP_ALIGN_PX 6    // across it: off by more than this and the swing misses
#define AP_SPIN 0 // the spin attack: off, holding B to charge it cost far more hits than it saved (bot:check)
#define AP_DODGE 1
#define AP_SPIN_CHARGED 48 // the game's spin charge (0x79) that releases a spin attack
#define AP_SPIN_REACH_PX 12 // the spin's box reaches about 14 px past Link's own box

static bool
ap_enemy_engageable(int i, struct xy link)
{
    if (i < 0 || ap_sprites[i].type == 0 || !ap_sprites[i].active) return false;
    if (!(ap_sprites[i].attrs & SPRITE_ATTR_ENMY)) return false;
    if (ap_sprites[i].attrs & (SPRITE_ATTR_NVUL | SPRITE_ATTR_VBOW)) return false;
    uint32_t reach = ap_sprites[i].type == AP_SPRITE_BALL_N_CHAIN ? AP_BALL_REACH_PX + 8 : AP_ENGAGE_PX;
    return XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br) <= reach;
}

// A ball-and-chain trooper swinging or throwing its ball within reach: step straight away from it
// until the ball is reeled in. Its ball hits for a full heart well beyond sword range.
static bool
ap_dodge_ball(uint16_t * joypad, struct xy link)
{
    static struct xy dodged_at;
    static uint32_t dodged_frame;
    static int cornered;
    if (ap_frame < ap_dodge_off_until) return false;
    for (size_t i = 0; i < N_SPRITES; i++) {
        struct ap_sprite * e = &ap_sprites[i];
        if (!e->active || e->type != AP_SPRITE_BALL_N_CHAIN || e->ai_state < AP_BALL_N_CHAIN_SWINGING) continue;
        int dx = (int) ((e->tl.x + e->br.x) / 2) - (int) (link.x + 8);
        int dy = (int) ((e->tl.y + e->br.y) / 2) - (int) (link.y + 4);
        if (abs(dx) + abs(dy) > AP_BALL_REACH_PX) continue;
        if (XYL1BOXDIST(link, e->tl, e->br) <= AP_BALL_HUG_PX) continue; // inside the ball's circle: keep fighting
        cornered = dodged_frame + 1 == ap_frame && XYEQ(dodged_at, link) ? cornered + 1 : 0;
        dodged_at = link;
        dodged_frame = ap_frame;
        if (cornered >= AP_DODGE_CORNERED_FRAMES) {
            LOG("Cornered by sprite #%zu (ball and chain); fighting it instead of backing off", i);
            ap_dodge_off_until = ap_frame + AP_DODGE_OFF_FRAMES;
            cornered = 0;
            return false;
        }
        ap_joypad_setdir(joypad, 0);
        if (abs(dx) > abs(dy)) ap_joypad_setdir(joypad, dx < 0 ? 4 : 3);
        else ap_joypad_setdir(joypad, dy < 0 ? 2 : 1);
        JOYPAD_CLEAR(B);
        return true;
    }
    return false;
}

static bool
ap_defend(uint16_t * joypad, struct xy link)
{
    static int engaged = -1;
    if (*ap_ram.inventory_sword == 0 || *ap_ram.inventory_sword == 0xFF) return false;
    if (AP_DODGE && ap_dodge_ball(joypad, link)) return true;
    // Keep on the enemy being fought, unless another one is clearly closer (it would hit first).
    int nearest = ap_enemy_to_strike(link);
    bool keep = ap_enemy_engageable(engaged, link);
    if (keep && nearest >= 0 && nearest != engaged
            && XYL1BOXDIST(link, ap_sprites[nearest].tl, ap_sprites[nearest].br) + 8
               < XYL1BOXDIST(link, ap_sprites[engaged].tl, ap_sprites[engaged].br)) {
        keep = false;
    }
    static uint32_t hurt_at;
    static int8_t last_hp;
    if (keep && ap_sprites[engaged].hp != last_hp) {
        last_hp = ap_sprites[engaged].hp;
        hurt_at = ap_frame;
    }
    if (keep && ap_frame - hurt_at > AP_DEFEND_GIVE_UP_FRAMES && ap_sprites[engaged].type != AP_SPRITE_BALL_N_CHAIN) {
        LOG("Sprite #%d (type %#x) takes no damage; leaving it alone", engaged, ap_sprites[engaged].type);
        ap_defend_ignore_until[engaged] = ap_frame + AP_DEFEND_IGNORE_FRAMES;
        keep = false;
        nearest = ap_enemy_to_strike(link);
    }
    if (!keep) {
        engaged = nearest;
        if (engaged < 0) return false;
        last_hp = ap_sprites[engaged].hp;
        hurt_at = ap_frame;
        LOG("Fighting sprite #%d (type %#x)", engaged, ap_sprites[engaged].type);
    }
    struct ap_sprite * e = &ap_sprites[engaged];
    int dx = (int) ((e->tl.x + e->br.x) / 2) - (int) (link.x + 8);
    int dy = (int) ((e->tl.y + e->br.y) / 2) - (int) (link.y + 4);
    // Keep the axis Link already faces unless the other one is clearly longer: turning back and
    // forth on a diagonal approach leaves him facing neither way when it arrives.
    bool facing_horizontal = *ap_ram.link_direction >= 4;
    bool horizontal = facing_horizontal ? abs(dx) + AP_AXIS_SLACK_PX >= abs(dy) : abs(dx) > abs(dy) + AP_AXIS_SLACK_PX;
    int along = horizontal ? dx : dy;
    int across = horizontal ? dy : dx;
    uint8_t toward = horizontal ? (dx < 0 ? 3 : 4) : (dy < 0 ? 1 : 2);
    uint8_t facing_needed = (uint8_t[]) { 0, 0, 2, 4, 6 }[toward];

    ap_joypad_setdir(joypad, 0);
    if (*ap_ram.link_direction != facing_needed || abs(along) > AP_HOLD_PX) ap_joypad_setdir(joypad, toward);
    if (abs(across) > AP_ALIGN_PX) {
        if (horizontal) *joypad |= across < 0 ? SNES_MASK(UP) : SNES_MASK(DOWN);
        else *joypad |= across < 0 ? SNES_MASK(LEFT) : SNES_MASK(RIGHT);
    }
    // Guards parry a swing that meets their own sword, but not a spin attack: charge it on the
    // way in (hold B) and let go once the enemy is inside the spin's reach.
    if (AP_SPIN && *ap_ram.inventory_sword >= 1) {
        bool charged = *ap_ram.link_spin_charge >= AP_SPIN_CHARGED;
        bool in_reach = false;
        for (int i = 0; i < N_SPRITES && !in_reach; i++) {
            in_reach = ap_enemy_engageable(i, link) && XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br)
                <= AP_SPIN_REACH_PX + (ap_sprites[i].type == AP_SPRITE_BALL_N_CHAIN ? 4 : 0);
        }
        if (charged && in_reach) JOYPAD_CLEAR(B);
        else if (*ap_ram.link_swordstate != 0 || *ap_ram.link_direction == facing_needed) JOYPAD_SET(B);
        else JOYPAD_CLEAR(B);
        bool rush = e->type == AP_SPRITE_BALL_N_CHAIN && e->ai_state < AP_BALL_N_CHAIN_SWINGING;
        if ((charged || rush) && !in_reach && abs(along) <= AP_HOLD_PX) ap_joypad_setdir(joypad, toward);
        return true;
    }
    // Swing only when facing it: a swing locks Link's facing until it ends, so mashing B while
    // turned away keeps him swinging at nothing.
    if (*ap_ram.link_direction == facing_needed && abs(along) <= AP_SWING_PX) JOYPAD_MASH(B, 0x08);
    else JOYPAD_CLEAR(B);
    return true;
}

// Health care (roadmap 12, #21): while Link is hurt, walk straight to a heart or fairy dropped
// close by before going on. A pickup that can't be reached that way is left alone for a while.
#define AP_SPRITE_HEART 0xD8
#define AP_SPRITE_FAIRY 0xE3
#define AP_PICKUP_PX 80
#define AP_PICKUP_GIVE_UP_FRAMES 150
#define AP_PICKUP_IGNORE_FRAMES 900

static uint32_t ap_pickup_ignore_until[N_SPRITES];

static bool
ap_grab_pickup(uint16_t * joypad, struct xy link)
{
    static int chasing = -1;
    static uint32_t chase_from;
    if (*ap_ram.health_current >= *ap_ram.health_capacity) {
        chasing = -1;
        return false;
    }
    int best = -1;
    uint32_t best_dist = UINT32_MAX;
    for (int i = 0; i < N_SPRITES; i++) {
        struct ap_sprite * p = &ap_sprites[i];
        if (!p->active || (p->type != AP_SPRITE_HEART && p->type != AP_SPRITE_FAIRY)) continue;
        if (ap_frame < ap_pickup_ignore_until[i]) continue;
        uint32_t dist = XYL1BOXDIST(link, p->tl, p->br);
        if (dist <= AP_PICKUP_PX && dist < best_dist) {
            best_dist = dist;
            best = i;
        }
    }
    if (best < 0) {
        chasing = -1;
        return false;
    }
    if (best != chasing) {
        chasing = best;
        chase_from = ap_frame;
        LOG("Picking up sprite #%d (type %#x), %u px away", best, ap_sprites[best].type, best_dist);
    } else if (ap_frame - chase_from > AP_PICKUP_GIVE_UP_FRAMES) {
        LOG("Can't reach sprite #%d (type %#x); leaving it", best, ap_sprites[best].type);
        ap_pickup_ignore_until[best] = ap_frame + AP_PICKUP_IGNORE_FRAMES;
        chasing = -1;
        return false;
    }
    struct ap_sprite * p = &ap_sprites[best];
    int dx = (int) ((p->tl.x + p->br.x) / 2) - (int) (link.x + 8);
    int dy = (int) ((p->tl.y + p->br.y) / 2) - (int) (link.y + 12);
    ap_joypad_setdir(joypad, 0);
    if (abs(dx) > 2) *joypad |= dx < 0 ? SNES_MASK(LEFT) : SNES_MASK(RIGHT);
    if (abs(dy) > 2) *joypad |= dy < 0 ? SNES_MASK(UP) : SNES_MASK(DOWN);
    JOYPAD_CLEAR(B);
    return true;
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
        // Out of time one step short of someone to talk to (Sahasrahla stands on his own spot):
        // that is as near as Link gets, and near enough to talk.
        for (uint8_t i = 0; i < 16 && !ap_target_scripted; i++) {
            if (ap_sprites[i].active && (ap_sprites[i].attrs & SPRITE_ATTR_TALK) && XYIN(ap_target_dst_tl, ap_sprites[i].tl, ap_sprites[i].br)
                    && XYL1BOXDIST(link, ap_sprites[i].tl, ap_sprites[i].br) <= 16) {
                ap_target_count = 0;
                return RC_DONE;
            }
        }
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
        // One pixel off sideways at the top of a narrow outdoor stair (tile 0x22, 16 px wide,
        // below the Eastern Palace): leave it. There the game itself slides Link that pixel, and a press
        // on top of that carries him past the gap and back forever.
        if (ap_map_attr(XY(target.tl.x + 8, link.y + 16)) == 0x22 && link.y != target.tl.y && XYL1DIST(link, XY(target.tl.x, link.y)) == 1)
            *joypad &= (uint16_t) ~(SNES_MASK(LEFT) | SNES_MASK(RIGHT));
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
        // Leave the buttons the current script step presses (joypad_mask): clearing them here
        // dropped every scripted A, so a script could never open a chest (#5).
        *joypad &= (uint16_t) ~((SNES_MASK(A) | SNES_MASK(B) | SNES_MASK(Y)) & ~joypad_mask);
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

    if (!on_stairs && (ap_dodge_cannonball(joypad, link) || ap_throw_at_eyegore(joypad, link) || ap_shoot_eyegore(joypad, link) || ap_step_off_eyegore(joypad, link))) {
        stationary_link_count = 0;
        return RC_INPR;
    }
    // At half health or less a heart close by comes before the fight.
    if (!on_stairs && !*ap_ram.carrying_bit7 && joypad_mask == 0
            && *ap_ram.health_current * 2 <= *ap_ram.health_capacity && ap_grab_pickup(joypad, link)) {
        stationary_link_count = 0;
        return RC_INPR;
    }
    if (AP_DEFEND && !on_stairs && !*ap_ram.carrying_bit7 && (joypad_mask & SNES_MASK(B)) == 0 && ap_defend(joypad, link)) {
        // A fight is not being stuck, and does not use up the walk's time.
        stationary_link_count = 0;
        return RC_INPR;
    }
    if (!on_stairs && !*ap_ram.carrying_bit7 && joypad_mask == 0 && ap_grab_pickup(joypad, link)) {
        stationary_link_count = 0;
        return RC_INPR;
    }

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

#define AP_SCRIPT_PRESS_UP_FRAMES 12
#define AP_SCRIPT_A_TAPS 4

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
            // Press A on the frame Up is let go, as TASK_OPEN_CHEST does: a frame between the two and
            // the chest no longer counts as touched. Then a few more taps.
            for (int f = 0; f < AP_SCRIPT_A_TAPS; f++) {
                ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(A), .joypad = SNES_MASK(A), };
                ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = SNES_MASK(A), .joypad = 0, };
            }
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
            // Hold up long enough to turn and press against what is above (a chest opens only
            // once Link touches it, as in TASK_OPEN_CHEST); one frame only turns him. No release
            // frame after it: the next step lets go.
            ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = 0, };
            for (int f = 0; f < AP_SCRIPT_PRESS_UP_FRAMES; f++) {
                ap_targets[i++] = (struct ap_target) { .tl = xy, .joypad_mask = dir_mask, .joypad = SNES_MASK(UP), };
            }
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
