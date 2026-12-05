#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ap_math.h"

// The stuck report: every goal the bot failed, where Link was and what he was walking to, counted
// across runs. Imported from AP_STUCK_FILE with the map, exported next to it.

struct ap_goal;
struct ap_task;

// Where the last walk gave up (Link, target) and on which frame; set by ap_follow_targets.
void ap_stuck_note_walk(struct xy link, struct xy target);

// One failure of the active goal, while running the given task.
void ap_stuck_record(const struct ap_goal * goal, const struct ap_task * task);

// When Link has failed several walks in a row without moving, take over the joypad to get him
// loose (and, failing that, move him to a walkable spot). True while it has the joypad.
bool ap_unstick_tick(uint16_t * joypad);

// How many earlier runs this goal failed in (this run not counted), from the stuck report.
unsigned ap_stuck_past_runs(const struct ap_goal * goal);

void ap_stuck_import(const char * filename);
void ap_stuck_export(const char * filename);
