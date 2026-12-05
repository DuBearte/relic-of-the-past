#pragma once
#include <stdbool.h>
struct ap_screen;

// Push-block puzzles (roadmap item 15): when a chest or door on Link's screen can't be walked to
// but can be after pushing the room's blocks (each moves one 16 px step, once), add a script node
// that walks and pushes the way there. Replaces hand-written block scripts.
// False when it could not look yet (Link not on a cell of the block grid), so it is asked again.
bool ap_blocks_plan(struct ap_screen * screen);

struct ap_script;
// A script ap_blocks_plan added.
bool ap_blocks_is_script(const struct ap_script * script);
// Plan its pushes again from where Link and the blocks are now (walking past them can push one);
// false when no pushes reach anything any more.
bool ap_blocks_replan(struct ap_script * script);
// A block puzzle script on this screen has not run yet: its targets wait for it.
bool ap_blocks_pending(const struct ap_screen * screen);
