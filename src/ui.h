/* SPDX-License-Identifier: MIT */
/* The window: its elements, its styles and what is shown in them */
#ifndef UI_H
#define UI_H

#include "dom.h"
#include "sample.h"

#define SPAN 60 /* a graph covers this many intervals */
#define HISTORY (SPAN + 4)

/* Two graphs of 0 to 100 % share the times of their points */
struct history {
	double time[HISTORY], cpu[HISTORY], memory[HISTORY]; /* UNKNOWN: a gap */
	size_t count;
};

enum power { POWER_NONE, POWER_REBOOT, POWER_OFF };

void ui_build(struct dom *dom, const struct identity *identity, int interval);
void ui_history_add(struct history *history, double time, const struct sample *sample);
void ui_show(struct dom *dom, const struct sample *sample);
void ui_show_graphs(struct dom *dom, const struct history *history, double now, int interval);
void ui_show_paused(struct dom *dom, bool paused);

/* The question before a reboot, in place of the controls; POWER_NONE removes it */
void ui_ask(struct dom *dom, enum power power);
/* The user has confirmed */
void ui_power_started(struct dom *dom, enum power power);
/* The reason why nothing happened, with a button back to the controls */
void ui_power_failed(struct dom *dom, const char *reason);

bool ui_valid_interval(int seconds);

#endif
