/* SPDX-License-Identifier: MIT */
#include "ui.h"

#include <stdio.h>
#include <string.h>

#define GRAPH_WIDTH 240
#define GRAPH_HEIGHT 100

static const int intervals[] = { 1, 2, 5, 10 };

/*
 * The colours of the page come through its --io-... properties; the second
 * value applies if it sets none. --cpu and --memory only mark the graphs: text
 * always uses --ink or --soft, so it keeps its contrast.
 */
static const char *const css[] = {
	".app{--ink:var(--io-ink,#e8e6df);--soft:var(--io-soft,#98a6aa);"
	"--line:var(--io-line,#35434a);--strong:var(--io-line-strong,#52646d);"
	"--raised:var(--io-raised,#2a363c);--accent:var(--io-accent,#d9a441);"
	"--cpu:var(--accent);--memory:#4db3a2;"
	"width:600px;max-width:100%;color:var(--ink);font-size:14px;line-height:1.45;"
	"font-variant-numeric:tabular-nums}",
	".app *{min-width:0}",
	".app h2{margin:0;font-size:14px;font-weight:600;color:var(--soft)}",
	".graphs,.facts{display:grid;grid-template-columns:repeat(auto-fit,minmax(230px,1fr));"
	"gap:20px 28px}",
	".value{margin:0;font-size:32px;font-weight:600;line-height:1.2;letter-spacing:-.01em}",
	".note{margin:0;color:var(--soft);overflow-wrap:anywhere}",
	".plot{position:relative;margin:10px 0 4px;height:84px}",
	".plot svg{display:block;width:100%;height:100%;overflow:hidden}",
	".grid{stroke:var(--line);stroke-width:1}",
	".line{fill:none;stroke-width:2;stroke-linecap:round;stroke-linejoin:round}",
	".area{stroke:none;opacity:.14}",
	".cpu .line{stroke:var(--cpu)}.cpu .area{fill:var(--cpu)}",
	".memory .line{stroke:var(--memory)}.memory .area{fill:var(--memory)}",
	".grid,.line{vector-effect:non-scaling-stroke}",
	".axis{display:flex;justify-content:space-between;font-size:12px;color:var(--soft)}",
	".section{margin-top:18px;padding-top:16px;border-top:1px solid var(--line)}",
	".disk{display:flex;flex-wrap:wrap;align-items:baseline;justify-content:space-between;gap:2px 16px}",
	".track{height:8px;margin:8px 0 0;border-radius:4px;background:var(--line);overflow:hidden}",
	".fill{height:100%;width:0;border-radius:4px;background:var(--soft)}",
	".full .fill{background:var(--accent)}",
	".facts{gap:4px 28px}",
	".fact{display:flex;gap:12px}",
	".fact span{flex:0 0 94px;color:var(--soft)}",
	".fact b{flex:1;font-weight:500;overflow-wrap:anywhere}",
	"table{width:100%;margin:0;border-collapse:collapse;table-layout:fixed}",
	"th,td{padding:3px 0 3px 8px;text-align:right;font-weight:400;white-space:nowrap;"
	"overflow:hidden;text-overflow:ellipsis}",
	"th{color:var(--soft);width:19%}th:first-child{font-weight:600}th:last-child{width:22%}",
	"th:first-child,td:first-child{padding-left:0;text-align:left;width:auto}",
	".bar,.ask{display:flex;flex-wrap:wrap;align-items:center;gap:8px}.ask{gap:8px 12px}",
	".bar label{color:var(--soft)}",
	".space{flex:1}",
	"button,select{min-height:44px;padding:0 16px;border:1px solid var(--strong);"
	"border-radius:5px;background:var(--raised);color:var(--ink);font:inherit;font-weight:500;"
	"cursor:pointer}",
	"select{padding:0 10px;margin:0 4px 0 8px}",
	"button:hover,select:hover{background:var(--line)}",
	"button:focus-visible,select:focus-visible{outline:2px solid var(--accent);outline-offset:2px}",
	"button:disabled,select:disabled{opacity:.45;cursor:default}",
	".bar.away{display:none}",
	/* Where "Reboot" was there is only text: clicking on does no harm */
	".ask{min-height:44px}.ask p{order:1;flex:1 1 220px;margin:0}",
	".ask .yes{background:var(--accent);border-color:var(--accent);color:#14110f;"
	"font-weight:600}",
	".ask .yes:hover{background:var(--ink);border-color:var(--ink)}",
};

/* Create an element with a class, a fixed text, or both */
static void element(struct dom *dom, const char *id, const char *tag, const char *parent,
		    const char *class, const char *text)
{
	dom_send(dom, "add %s %s %s", id, tag, parent);
	if (class)
		dom_send(dom, "class %s %s", id, class);
	if (text)
		dom_send(dom, "text %s %s", id, text);
}

static void attribute(struct dom *dom, const char *id, const char *name, const char *value)
{
	dom_send(dom, "attr %s %s %s", id, name, value);
}

static void build_graph(struct dom *dom, const char *name, const char *title)
{
	static const char *const lines[] = { "0.5", "50", "99.5" };
	char id[32], plot[32], svg[32], axis[32], value[64];

	snprintf(plot, sizeof(plot), "%s-plot", name);
	snprintf(svg, sizeof(svg), "%s-svg", name);
	snprintf(axis, sizeof(axis), "%s-axis", name);

	element(dom, name, "section", "graphs", name, NULL);
	snprintf(id, sizeof(id), "%s-title", name);
	element(dom, id, "h2", name, NULL, title);
	snprintf(id, sizeof(id), "%s-value", name);
	element(dom, id, "p", name, "value", "\u2026");
	snprintf(id, sizeof(id), "%s-note", name);
	element(dom, id, "p", name, "note", "Measuring");

	element(dom, plot, "div", name, "plot", NULL);
	element(dom, svg, "svg", plot, NULL, NULL);
	snprintf(value, sizeof(value), "0 0 %d %d", GRAPH_WIDTH, GRAPH_HEIGHT);
	attribute(dom, svg, "viewBox", value);
	attribute(dom, svg, "preserveAspectRatio", "none");
	attribute(dom, svg, "role", "img");
	snprintf(value, sizeof(value), "%s over time, from 0 to 100 %%", title);
	attribute(dom, svg, "aria-label", value);
	for (int i = 0; i < 3; i++) {
		snprintf(id, sizeof(id), "%s-grid%d", name, i);
		element(dom, id, "line", svg, "grid", NULL);
		attribute(dom, id, "x1", "0");
		snprintf(value, sizeof(value), "%d", GRAPH_WIDTH);
		attribute(dom, id, "x2", value);
		attribute(dom, id, "y1", lines[i]);
		attribute(dom, id, "y2", lines[i]);
	}
	snprintf(id, sizeof(id), "%s-area", name);
	element(dom, id, "path", svg, "area", NULL);
	snprintf(id, sizeof(id), "%s-line", name);
	element(dom, id, "path", svg, "line", NULL);

	element(dom, axis, "div", name, "axis", NULL);
	snprintf(id, sizeof(id), "%s-from", name);
	element(dom, id, "span", axis, NULL, NULL);
	snprintf(id, sizeof(id), "%s-scale", name);
	element(dom, id, "span", axis, NULL, "Scale 0 to 100 %");
	snprintf(id, sizeof(id), "%s-to", name);
	element(dom, id, "span", axis, NULL, "now");
}

static void build_fact(struct dom *dom, const char *id, const char *label, const char *value)
{
	char row[32], name[32], command[48];

	snprintf(row, sizeof(row), "%s-row", id);
	snprintf(name, sizeof(name), "%s-label", id);
	element(dom, row, "div", "facts", "fact", NULL);
	element(dom, name, "span", row, NULL, label);
	element(dom, id, "b", row, NULL, NULL);
	snprintf(command, sizeof(command), "text %s", id);
	dom_set(dom, command, value ? value : "\u2026");
}

static void build_processes(struct dom *dom)
{
	element(dom, "top-section", "section", "app", "section", NULL);
	element(dom, "top", "table", "top-section", NULL, NULL);
	element(dom, "top-head", "thead", "top", NULL, NULL);
	element(dom, "top-labels", "tr", "top-head", NULL, NULL);
	element(dom, "top-name", "th", "top-labels", NULL, "Busiest processes");
	element(dom, "top-pid", "th", "top-labels", NULL, "PID");
	element(dom, "top-cpu", "th", "top-labels", NULL, "CPU");
	element(dom, "top-memory", "th", "top-labels", NULL, "Memory");
	element(dom, "top-body", "tbody", "top", NULL, NULL);
	for (int i = 0; i < TOP; i++) {
		static const char columns[] = { 'n', 'p', 'c', 'm' };
		char row[16], cell[16];

		snprintf(row, sizeof(row), "r%d", i);
		element(dom, row, "tr", "top-body", NULL, NULL);
		for (int c = 0; c < 4; c++) {
			snprintf(cell, sizeof(cell), "r%d%c", i, columns[c]);
			element(dom, cell, "td", row, NULL, c ? NULL : "\u00a0");
		}
	}
}

static void build_controls(struct dom *dom, int interval)
{
	char id[16], text[32];

	element(dom, "controls", "div", "app", "section", NULL);
	element(dom, "bar", "div", "controls", "bar", NULL);
	element(dom, "every", "label", "bar", NULL, "Update every");
	element(dom, "interval", "select", "every", NULL, NULL);
	for (size_t i = 0; i < sizeof(intervals) / sizeof(intervals[0]); i++) {
		snprintf(id, sizeof(id), "every%d", intervals[i]);
		snprintf(text, sizeof(text), "%d s", intervals[i]);
		element(dom, id, "option", "interval", NULL, text);
		snprintf(text, sizeof(text), "%d", intervals[i]);
		attribute(dom, id, "value", text);
	}
	snprintf(text, sizeof(text), "%d", interval);
	attribute(dom, "interval", "value", text);
	element(dom, "pause", "button", "bar", NULL, "Pause");
	element(dom, "bar-space", "span", "bar", "space", NULL);
	element(dom, "reboot", "button", "bar", NULL, "Reboot");
	element(dom, "poweroff", "button", "bar", NULL, "Power off");
	dom_send(dom, "on interval change");
	dom_send(dom, "on pause click");
	dom_send(dom, "on reboot click");
	dom_send(dom, "on poweroff click");
}

void ui_build(struct dom *dom, const struct identity *identity, int interval)
{
	dom_send(dom, "title Linux status");
	for (size_t i = 0; i < sizeof(css) / sizeof(css[0]); i++)
		dom_send(dom, "css %s", css[i]);

	element(dom, "app", "div", "root", "app", NULL);
	element(dom, "graphs", "div", "app", "graphs", NULL);
	build_graph(dom, "cpu", "CPU");
	build_graph(dom, "memory", "Memory");

	element(dom, "disk", "section", "app", "section", NULL);
	element(dom, "disk-line", "div", "disk", "disk", NULL);
	element(dom, "disk-title", "h2", "disk-line", NULL, "Disk /");
	element(dom, "disk-note", "p", "disk-line", "note", "\u2026");
	element(dom, "disk-track", "div", "disk", "track", NULL);
	element(dom, "disk-fill", "div", "disk-track", "fill", NULL);

	element(dom, "facts", "div", "app", "section facts", NULL);
	build_fact(dom, "host", "Host", identity->host);
	build_fact(dom, "uptime", "Uptime", NULL);
	build_fact(dom, "kernel", "Kernel", identity->kernel);
	build_fact(dom, "load", "Load", NULL);
	build_fact(dom, "arch", "Architecture", identity->architecture);
	build_fact(dom, "tasks", "Processes", NULL);
	build_fact(dom, "distribution", "Distribution", identity->distribution);
	build_fact(dom, "events", "Interrupts", NULL);

	build_processes(dom);
	build_controls(dom, interval);
}

static void show_processes(struct dom *dom, const struct sample *sample)
{
	for (size_t i = 0; i < TOP; i++) {
		const struct process *process = &sample->top[i];
		bool used = sample->processes_valid && i < sample->top_count;
		char command[16], text[32];

		snprintf(command, sizeof(command), "text r%zun", i);
		dom_set(dom, command, used ? process->name : "\u00a0");
		snprintf(command, sizeof(command), "text r%zup", i);
		snprintf(text, sizeof(text), "%d", process->pid);
		dom_set(dom, command, used ? text : "");
		snprintf(command, sizeof(command), "text r%zuc", i);
		format_percent(text, sizeof(text), process->cpu, 1);
		dom_set(dom, command, used ? text : "");
		snprintf(command, sizeof(command), "text r%zum", i);
		format_bytes(text, sizeof(text), process->memory);
		/* Kernel threads have no memory of their own */
		dom_set(dom, command, !used ? "" : process->memory > 0 ? text : "\u2013");
	}
}

void ui_show(struct dom *dom, const struct sample *sample)
{
	char text[160], a[32], b[32], c[32];

	format_percent(text, sizeof(text), sample->cpu.total, 0);
	dom_set(dom, "text cpu-value", text);
	format_percent(a, sizeof(a), sample->cpu.user, 0);
	format_percent(b, sizeof(b), sample->cpu.system, 0);
	snprintf(text, sizeof(text), "%s programs, %s kernel", a, b);
	dom_set(dom, "text cpu-note",
		sample->cpu.total < 0 ? "The kernel reports no CPU time" : text);

	if (sample->memory_valid) {
		const struct memory *memory = &sample->memory;

		format_percent(text, sizeof(text), 100 * memory->used / memory->total, 0);
		dom_set(dom, "text memory-value", text);
		format_bytes(a, sizeof(a), memory->used);
		format_bytes(b, sizeof(b), memory->total);
		snprintf(text, sizeof(text), "%s used of %s", a, b);
		dom_set(dom, "text memory-note", text);
	} else {
		dom_set(dom, "text memory-value", "n/a");
		dom_set(dom, "text memory-note", "The kernel reports no memory use");
	}

	if (sample->disk_valid) {
		/* Like df: blocks that only root may use count for neither side */
		double usable = sample->disk_used + sample->disk_free;
		double percent = usable > 0 ? 100 * sample->disk_used / usable : 0;

		format_bytes(a, sizeof(a), sample->disk_used);
		format_bytes(b, sizeof(b), sample->disk_free);
		format_percent(c, sizeof(c), percent, 0);
		snprintf(text, sizeof(text), "%s used, %s free (%s used%s)", a, b, c,
			 percent >= 90 ? ", almost full" : "");
		dom_set(dom, "text disk-note", text);
		snprintf(text, sizeof(text), "%.1f%%", percent);
		dom_set(dom, "style disk-fill width", text);
		dom_set(dom, "class disk", percent >= 90 ? "section full" : "section");
	} else {
		dom_set(dom, "text disk-note", "n/a");
	}

	format_duration(text, sizeof(text), sample->uptime);
	dom_set(dom, "text uptime", text);
	if (sample->load_valid)
		snprintf(text, sizeof(text), "%.2f, %.2f, %.2f", sample->load.avg[0],
			 sample->load.avg[1], sample->load.avg[2]);
	dom_set(dom, "text load", sample->load_valid ? text : "n/a");
	if (sample->processes_valid)
		snprintf(text, sizeof(text), "%zu", sample->process_count);
	dom_set(dom, "text tasks", sample->processes_valid ? text : "n/a");
	if (sample->interrupts >= 0)
		snprintf(text, sizeof(text), "%.0f per second", sample->interrupts);
	dom_set(dom, "text events", sample->interrupts >= 0 ? text : "n/a");
	show_processes(dom, sample);
}

void ui_history_add(struct history *history, double time, const struct sample *sample)
{
	size_t last;

	if (history->count == HISTORY) {
		size_t keep = (HISTORY - 1) * sizeof(double);

		memmove(history->time, history->time + 1, keep);
		memmove(history->cpu, history->cpu + 1, keep);
		memmove(history->memory, history->memory + 1, keep);
		history->count--;
	}
	last = history->count++;
	history->time[last] = time;
	history->cpu[last] = sample->cpu.total;
	history->memory[last] =
		sample->memory_valid ? 100 * sample->memory.used / sample->memory.total : UNKNOWN;
}

static void show_graph(struct dom *dom, const char *name, const double *times,
		       const double *values, size_t count, double now, int interval)
{
	char line[HISTORY * 20 + 1] = "", area[HISTORY * 40 + 1] = "", command[32];
	size_t line_length = 0, area_length = 0;
	double span = (double)SPAN * interval;
	int x = 0, start = 0;
	bool open = false;

	for (size_t i = 0; i < count; i++) {
		double age = now - times[i];
		/* A pause or a change of the interval must not look like data */
		bool gap = i && times[i] - times[i - 1] > 3.0 * interval + 10;
		int y;

		if (open && (gap || values[i] < 0)) {
			area_length += (size_t)sprintf(area + area_length, "L%d,%dL%d,%dZ", x,
						       GRAPH_HEIGHT, start, GRAPH_HEIGHT);
			open = false;
		}
		if (values[i] < 0 || age > span * 1.02)
			continue;
		x = GRAPH_WIDTH - (int)(age * GRAPH_WIDTH / span + 0.5);
		/* 2 % of margin, so that the line at 0 and 100 % is not cut in half */
		y = (int)(GRAPH_HEIGHT - 1.5 - values[i] * (GRAPH_HEIGHT - 3) / 100 + 0.5);
		if (!open)
			start = x;
		line_length += (size_t)sprintf(line + line_length, open ? "L%d,%d" : "M%d,%dh0", x,
					       y);
		area_length += (size_t)sprintf(area + area_length, "%c%d,%d", open ? 'L' : 'M', x,
					       y);
		open = true;
	}
	if (open)
		sprintf(area + area_length, "L%d,%dL%d,%dZ", x, GRAPH_HEIGHT, start, GRAPH_HEIGHT);

	snprintf(command, sizeof(command), "attr %s-line d", name);
	dom_set(dom, command, line);
	snprintf(command, sizeof(command), "attr %s-area d", name);
	dom_set(dom, command, area);

	snprintf(command, sizeof(command), "text %s-from", name);
	snprintf(line, sizeof(line), "%d min ago", SPAN * interval / 60);
	dom_set(dom, command, line);
}

void ui_show_graphs(struct dom *dom, const struct history *history, double now, int interval)
{
	show_graph(dom, "cpu", history->time, history->cpu, history->count, now, interval);
	show_graph(dom, "memory", history->time, history->memory, history->count, now, interval);
}

void ui_show_paused(struct dom *dom, bool paused)
{
	dom_set(dom, "text pause", paused ? "Resume" : "Pause");
	dom_set(dom, "text cpu-to", paused ? "paused" : "now");
	dom_set(dom, "text memory-to", paused ? "paused" : "now");
}

/* Show a text and up to two buttons in place of the controls; NULL: the controls */
static void replace_controls(struct dom *dom, const char *text, const char *yes, const char *no)
{
	static bool replaced;

	if (replaced)
		dom_send(dom, "del ask");
	replaced = text != NULL;
	dom_set(dom, "class bar", replaced ? "bar away" : "bar");
	if (!replaced)
		return;

	element(dom, "ask", "div", "controls", "ask", NULL);
	attribute(dom, "ask", "role", "alert");
	element(dom, "ask-text", "p", "ask", NULL, text);
	if (yes) {
		element(dom, "ask-yes", "button", "ask", "yes", yes);
		dom_send(dom, "on ask-yes click");
	}
	if (no) {
		element(dom, "ask-no", "button", "ask", NULL, no);
		dom_send(dom, "on ask-no click");
	}
}

void ui_ask(struct dom *dom, enum power power)
{
	if (power == POWER_REBOOT)
		replace_controls(dom, "Reboot Linux? All programs will end.", "Reboot now",
				 "Cancel");
	else if (power == POWER_OFF)
		replace_controls(dom, "Power off Linux? All programs will end.", "Power off now",
				 "Cancel");
	else
		replace_controls(dom, NULL, NULL, NULL);
}

void ui_power_started(struct dom *dom, enum power power)
{
	replace_controls(dom,
			 power == POWER_REBOOT ? "Linux is rebooting\u2026" :
						 "Linux is shutting down\u2026",
			 NULL, NULL);
}

void ui_power_failed(struct dom *dom, const char *reason)
{
	replace_controls(dom, reason, NULL, "Back");
}

bool ui_valid_interval(int seconds)
{
	for (size_t i = 0; i < sizeof(intervals) / sizeof(intervals[0]); i++)
		if (intervals[i] == seconds)
			return true;
	return false;
}
