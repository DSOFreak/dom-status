/* SPDX-License-Identifier: MIT */
/*
 * Parsers for files in /proc and for os-release, and the arithmetic on them.
 *
 * Everything here works on text in memory, so the tests can feed recorded and
 * broken files. A value that is missing stays UNKNOWN; nothing is guessed.
 */
#ifndef PROC_H
#define PROC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define UNKNOWN (-1.0) /* for values that are never negative */

/* The first lines of /proc/stat, in clock ticks since boot */
struct cpu_times {
	uint64_t user, nice, system, idle, iowait, irq, softirq, steal;
	uint64_t interrupts, switches;
	bool have_interrupts, have_switches;
	int cpus; /* number of "cpuN" lines */
};

/* Share of the CPU time between two samples, in percent or UNKNOWN */
struct cpu_usage {
	double total, user, system;
};

struct memory {
	double total, used; /* bytes */
};

struct load {
	double avg[3];
	long running, threads; /* -1 if unknown */
};

struct process {
	int pid;
	char name[64]; /* raw bytes chosen by the process: never trust them */
	uint64_t ticks; /* user + system time */
	uint64_t started;
	double memory; /* resident bytes */
	double cpu; /* percent of one CPU since the last sample */
};

bool parse_stat(const char *text, struct cpu_times *out);
bool parse_meminfo(const char *text, struct memory *out);
bool parse_loadavg(const char *text, struct load *out);
double parse_uptime(const char *text);
bool parse_pid_stat(const char *text, long page_size, struct process *out);
bool parse_os_release(const char *text, char *out, size_t size);
bool parse_issue(const char *text, char *out, size_t size);

/*
 * Compare two samples taken `seconds` apart. All fields are UNKNOWN if the
 * counters stood still, ran backwards, or cover clearly less time than has
 * passed: then the kernel did not account the idle time, and a percentage
 * would be wrong.
 */
struct cpu_usage cpu_usage(const struct cpu_times *before, const struct cpu_times *after,
			   double seconds, long ticks_per_second);

/* Events per second, or UNKNOWN */
double rate(bool valid, uint64_t before, uint64_t after, double seconds);

/*
 * Set `cpu` of each process in `now` from its entry in `before`, then move the
 * `top` busiest to the front (by CPU, then by total time, then by PID). Both
 * arrays must be sorted by PID; `now` is not any more afterwards.
 */
void rank_processes(const struct process *before, size_t before_count, struct process *now,
		    size_t count, double seconds, long ticks_per_second, size_t top);
int compare_pid(const void *a, const void *b);

void format_bytes(char *out, size_t size, double bytes);
void format_duration(char *out, size_t size, double seconds);
void format_percent(char *out, size_t size, double percent, int decimals);

#endif
