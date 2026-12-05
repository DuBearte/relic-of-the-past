#pragma once
#include <stdbool.h>
#include <stdint.h>

// The run report: what one run of the bot did (items received, rooms and areas seen, damage,
// deaths, frames, failed goals). And the coverage report: how much of the game the bot's map
// holds, against the game's own totals. Both print with ap_report_print (alttp_public.h).

// Once per bot tick, before the cheats change anything.
void ap_report_tick(void);
// After the cheats: the health they leave is the baseline for the next tick's damage.
void ap_report_after_cheats(void);
// A goal failed (ap_stuck_record); |first_this_run| when this goal had not failed yet this run.
void ap_report_goal_failed(bool first_this_run);
