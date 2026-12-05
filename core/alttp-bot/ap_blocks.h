#pragma once
struct ap_screen;

// Push-block puzzles (roadmap item 15): when a chest or door on Link's screen can't be walked to
// but can be after pushing the room's blocks (each moves one 16 px step, once), add a script node
// that walks and pushes the way there. Replaces hand-written block scripts.
void ap_blocks_plan(struct ap_screen * screen);
