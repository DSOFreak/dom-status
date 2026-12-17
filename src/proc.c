/* SPDX-License-Identifier: MIT */
#include "proc.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The text after `key` at the start of a line, or NULL */
static const char *find_line(const char *text, const char *key)
{
	size_t length = strlen(key);

	while (text && *text) {
		if (!strncmp(text, key, length))
			return text + length;
		text = strchr(text, '\n');
		if (text)
			text++;
	}
	return NULL;
}

/* Read an unsigned number on the current line and move behind it */
static bool take_number(const char **text, uint64_t *out)
{
	char *end;

	while (**text == ' ' || **text == '\t')
		(*text)++;
	if (!isdigit((unsigned char)**text))
		return false;
	errno = 0;
	*out = strtoull(*text, &end, 10);
	if (errno)
		return false;
	*text = end;
	return true;
}

static bool take_decimal(const char **text, double *out)
{
	char *end;

	while (**text == ' ')
		(*text)++;
	if (!isdigit((unsigned char)**text))
		return false;
	*out = strtod(*text, &end);
	*text = end;
	return true;
}

bool parse_stat(const char *text, struct cpu_times *out)
{
	uint64_t *const fields[] = { &out->user, &out->nice,	&out->system,  &out->idle,
				     &out->iowait, &out->irq, &out->softirq, &out->steal };
	const char *at = find_line(text, "cpu ");
	size_t count = 0;

	memset(out, 0, sizeof(*out));
	if (!at)
		return false;
	while (count < sizeof(fields) / sizeof(fields[0]) && take_number(&at, fields[count]))
		count++;
	if (count < 4) /* user, nice, system and idle exist since Linux 1.0 */
		return false;

	for (at = text; (at = find_line(at, "cpu")); )
		if (isdigit((unsigned char)*at))
			out->cpus++;
	at = find_line(text, "intr ");
	out->have_interrupts = at && take_number(&at, &out->interrupts);
	at = find_line(text, "ctxt ");
	out->have_switches = at && take_number(&at, &out->switches);
	return true;
}

static bool meminfo_value(const char *text, const char *key, double *bytes)
{
	const char *at = find_line(text, key);
	uint64_t kib;

	if (!at || !take_number(&at, &kib))
		return false;
	*bytes = (double)kib * 1024;
	return true;
}

bool parse_meminfo(const char *text, struct memory *out)
{
	double available, buffers, cached;

	if (!meminfo_value(text, "MemTotal:", &out->total) || out->total <= 0)
		return false;
	if (!meminfo_value(text, "MemAvailable:", &available)) {
		/* Before Linux 3.14: free memory and what the caches would return */
		if (!meminfo_value(text, "MemFree:", &available))
			return false;
		if (meminfo_value(text, "Buffers:", &buffers))
			available += buffers;
		if (meminfo_value(text, "Cached:", &cached))
			available += cached;
	}
	out->used = available < out->total ? out->total - available : 0;
	return true;
}

bool parse_loadavg(const char *text, struct load *out)
{
	uint64_t running, threads;

	out->running = out->threads = -1;
	for (int i = 0; i < 3; i++)
		if (!take_decimal(&text, &out->avg[i]))
			return false;
	if (take_number(&text, &running) && *text++ == '/' && take_number(&text, &threads)) {
		out->running = (long)running;
		out->threads = (long)threads;
	}
	return true;
}

double parse_uptime(const char *text)
{
	double seconds;

	return take_decimal(&text, &seconds) ? seconds : UNKNOWN;
}

bool parse_pid_stat(const char *text, long page_size, struct process *out)
{
	/* The name may hold spaces, newlines and ')': it ends at the last one */
	const char *open = strchr(text, '('), *close = strrchr(text, ')');
	uint64_t value, user = 0;
	size_t length;

	if (!open || !close || close < open || atoi(text) <= 0)
		return false;
	memset(out, 0, sizeof(*out));
	out->pid = atoi(text);
	length = (size_t)(close - open - 1);
	if (length >= sizeof(out->name))
		length = sizeof(out->name) - 1;
	memcpy(out->name, open + 1, length);

	text = close + 1;
	for (int field = 3; field <= 24; field++) {
		while (*text == ' ')
			text++;
		if (field == 14 || field == 15 || field == 22 || field == 24) {
			if (!take_number(&text, &value)) {
				/* Some kernels report a negative size for a dying process */
				if (field != 24 || *text != '-')
					return false;
				value = 0;
			}
			if (field == 14)
				user = value;
			else if (field == 15)
				out->ticks = user + value;
			else if (field == 22)
				out->started = value;
			else
				out->memory = (double)value * (double)page_size;
		} else {
			if (!*text || *text == '\n')
				return false;
			text += strcspn(text, " \n");
		}
	}
	return true;
}

/* Copy a shell-style value, quoted or not, up to the end of the line */
static void copy_value(const char *from, char *out, size_t size)
{
	char quote = (*from == '"' || *from == '\'') ? *from++ : 0;
	size_t length = 0;

	while (*from && *from != '\n' && (!quote || *from != quote) && length + 1 < size) {
		if (*from == '\\' && quote != '\'' && from[1] && from[1] != '\n')
			from++;
		out[length++] = *from++;
	}
	while (!quote && length && isspace((unsigned char)out[length - 1]))
		length--;
	out[length] = '\0';
}

bool parse_os_release(const char *text, char *out, size_t size)
{
	const char *name = find_line(text, "PRETTY_NAME="), *version;

	if (name) {
		copy_value(name, out, size);
		if (*out)
			return true;
	}
	name = find_line(text, "NAME=");
	if (!name)
		return false;
	copy_value(name, out, size);
	version = find_line(text, "VERSION=");
	if (*out && version && strlen(out) + 2 < size) {
		size_t length = strlen(out);

		out[length] = ' ';
		copy_value(version, out + length + 1, size - length - 1);
	}
	return *out != '\0';
}

/* The first line of /etc/issue, up to the escapes for getty ("\n \l") */
bool parse_issue(const char *text, char *out, size_t size)
{
	size_t length;

	text += strspn(text, " \t\r\n");
	length = strcspn(text, "\\\r\n");
	if (length >= size)
		length = size - 1;
	while (length && isspace((unsigned char)text[length - 1]))
		length--;
	memcpy(out, text, length);
	out[length] = '\0';
	return length > 0;
}

struct cpu_usage cpu_usage(const struct cpu_times *before, const struct cpu_times *after,
			   double seconds, long ticks_per_second)
{
	struct cpu_usage usage = { UNKNOWN, UNKNOWN, UNKNOWN };
	double idle, user, system, total, expected;

	if (after->user < before->user || after->nice < before->nice ||
	    after->system < before->system || after->idle < before->idle)
		return usage;

	/* iowait, irq and steal may run backwards a little; ignore that */
#define DELTA(field) \
	(after->field > before->field ? (double)(after->field - before->field) : 0.0)
	idle = DELTA(idle) + DELTA(iowait);
	user = DELTA(user) + DELTA(nice);
	system = DELTA(system) + DELTA(irq) + DELTA(softirq) + DELTA(steal);
#undef DELTA
	total = idle + user + system;
	expected = seconds * (double)ticks_per_second * (after->cpus > 0 ? after->cpus : 1);
	if (total <= 0 || total < expected / 2)
		return usage;

	usage.user = 100 * user / total;
	usage.system = 100 * system / total;
	usage.total = usage.user + usage.system;
	return usage;
}

double rate(bool valid, uint64_t before, uint64_t after, double seconds)
{
	if (!valid || after < before || seconds <= 0)
		return UNKNOWN;
	return (double)(after - before) / seconds;
}

int compare_pid(const void *a, const void *b)
{
	int x = ((const struct process *)a)->pid, y = ((const struct process *)b)->pid;

	return (x > y) - (x < y);
}

static bool busier(const struct process *a, const struct process *b)
{
	if (a->cpu != b->cpu)
		return a->cpu > b->cpu;
	if (a->ticks != b->ticks)
		return a->ticks > b->ticks;
	return a->pid < b->pid;
}

void rank_processes(const struct process *before, size_t before_count, struct process *now,
		    size_t count, double seconds, long ticks_per_second, size_t top)
{
	size_t old = 0;

	for (size_t i = 0; i < count; i++) {
		uint64_t base = 0;

		while (old < before_count && before[old].pid < now[i].pid)
			old++;
		/* The start time tells a process from one that reuses its PID */
		if (old < before_count && before[old].pid == now[i].pid &&
		    before[old].started == now[i].started)
			base = before[old].ticks;
		now[i].cpu = now[i].ticks > base && seconds > 0 ?
				     100.0 * (double)(now[i].ticks - base) /
					     (seconds * (double)ticks_per_second) :
				     0;
	}

	for (size_t i = 0; i < top && i < count; i++) {
		size_t best = i;
		struct process swap;

		for (size_t j = i + 1; j < count; j++)
			if (busier(&now[j], &now[best]))
				best = j;
		swap = now[i];
		now[i] = now[best];
		now[best] = swap;
	}
}

void format_bytes(char *out, size_t size, double bytes)
{
	static const char *const units[] = { "KiB", "MiB", "GiB", "TiB" };
	size_t unit = 0;

	if (bytes < 0) {
		snprintf(out, size, "n/a");
		return;
	}
	bytes /= 1024;
	while (bytes >= 999.5 && unit < 3) {
		bytes /= 1024;
		unit++;
	}
	snprintf(out, size, "%.*f\u00a0%s", bytes < 99.95 && unit ? 1 : 0, bytes, units[unit]);
}

void format_duration(char *out, size_t size, double seconds)
{
	unsigned long s = (unsigned long)seconds;

	if (seconds < 0)
		snprintf(out, size, "n/a");
	else if (s < 60)
		snprintf(out, size, "%lu s", s);
	else if (s < 3600)
		snprintf(out, size, "%lu min %lu s", s / 60, s % 60);
	else if (s < 86400)
		snprintf(out, size, "%lu h %lu min", s / 3600, s / 60 % 60);
	else
		snprintf(out, size, "%lu d %lu h", s / 86400, s / 3600 % 24);
}

void format_percent(char *out, size_t size, double percent, int decimals)
{
	if (percent < 0)
		snprintf(out, size, "n/a");
	else
		snprintf(out, size, "%.*f\u00a0%%", decimals, percent);
}
