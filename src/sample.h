/* SPDX-License-Identifier: MIT */
/* Reads the state of the system. Opens files, starts no programs. */
#ifndef SAMPLE_H
#define SAMPLE_H

#include "proc.h"

#define TOP 5 /* processes in the list */

struct sampler {
	const char *proc; /* normally "/proc" */
	int proc_fd, stat_fd, meminfo_fd, loadavg_fd, uptime_fd;
	long ticks_per_second, page_size;
	double last_time; /* 0: there is no earlier sample to compare with */
	bool last_stat_valid;
	struct cpu_times last_stat;
	struct process *last, *now;
	size_t last_count, last_room, now_room;
};

struct sample {
	struct cpu_usage cpu;
	double interrupts, switches; /* per second */
	bool memory_valid, load_valid, disk_valid, processes_valid;
	struct memory memory;
	struct load load;
	double uptime;
	double disk_used, disk_free, disk_total; /* bytes */
	size_t process_count, top_count;
	struct process top[TOP];
};

/* Text that does not change while the system runs */
struct identity {
	char host[128], distribution[128], kernel[136], architecture[72];
};

bool sampler_open(struct sampler *sampler, const char *proc);
void sampler_close(struct sampler *sampler);

/* Forget the last sample: the next one sets a new base for all rates */
void sampler_restart(struct sampler *sampler);

/* `time` is in seconds of a monotonic clock */
void sampler_read(struct sampler *sampler, double time, struct sample *out);

/* `os_release` NULL: the usual files, then /etc/issue */
void identity_read(struct identity *out, const char *os_release);

#endif
