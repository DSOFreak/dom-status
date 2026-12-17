/* SPDX-License-Identifier: MIT */
#include "sample.h"

#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

/* Read a whole file from its start; text that does not fit is cut off */
static bool read_text(int fd, char *out, size_t size)
{
	size_t length = 0;
	ssize_t n;

	while (length + 1 < size &&
	       (n = pread(fd, out + length, size - 1 - length, (off_t)length)) > 0)
		length += (size_t)n;
	out[length] = '\0';
	return length > 0;
}

static bool read_file(const char *path, char *out, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	bool ok;

	if (fd < 0)
		return false;
	ok = read_text(fd, out, size);
	close(fd);
	return ok;
}

bool sampler_open(struct sampler *sampler, const char *proc)
{
	memset(sampler, 0, sizeof(*sampler));
	sampler->proc = proc;
	sampler->ticks_per_second = sysconf(_SC_CLK_TCK);
	sampler->page_size = sysconf(_SC_PAGESIZE);
	sampler->proc_fd = open(proc, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (sampler->proc_fd < 0)
		return false;
	/* Kept open; a file that is missing gives -1 and later reads fail */
	sampler->stat_fd = openat(sampler->proc_fd, "stat", O_RDONLY | O_CLOEXEC);
	sampler->meminfo_fd = openat(sampler->proc_fd, "meminfo", O_RDONLY | O_CLOEXEC);
	sampler->loadavg_fd = openat(sampler->proc_fd, "loadavg", O_RDONLY | O_CLOEXEC);
	sampler->uptime_fd = openat(sampler->proc_fd, "uptime", O_RDONLY | O_CLOEXEC);
	return true;
}

void sampler_close(struct sampler *sampler)
{
	const int fds[] = { sampler->proc_fd, sampler->stat_fd, sampler->meminfo_fd,
			    sampler->loadavg_fd, sampler->uptime_fd };

	for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); i++)
		if (fds[i] >= 0)
			close(fds[i]);
	free(sampler->last);
	free(sampler->now);
}

void sampler_restart(struct sampler *sampler)
{
	sampler->last_time = 0;
}

/* Read /proc/PID/stat of every process into sampler->now, sorted by PID */
static bool read_processes(struct sampler *sampler, size_t *count)
{
	int fd = openat(sampler->proc_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	DIR *directory = fd < 0 ? NULL : fdopendir(fd);
	struct dirent *entry;
	bool sorted = true;

	*count = 0;
	if (!directory) {
		if (fd >= 0)
			close(fd);
		return false;
	}
	while ((entry = readdir(directory))) {
		char path[300], text[1024];
		struct process *process;
		int file;
		bool ok;

		if (!isdigit((unsigned char)entry->d_name[0]))
			continue;
		if (*count == sampler->now_room) {
			size_t room = sampler->now_room ? 2 * sampler->now_room : 64;

			process = realloc(sampler->now, room * sizeof(*process));
			if (!process)
				break;
			sampler->now = process;
			sampler->now_room = room;
		}
		snprintf(path, sizeof(path), "%s/stat", entry->d_name);
		file = openat(sampler->proc_fd, path, O_RDONLY | O_CLOEXEC);
		if (file < 0)
			continue; /* it has ended since */
		ok = read_text(file, text, sizeof(text));
		close(file);
		process = &sampler->now[*count];
		if (!ok || !parse_pid_stat(text, sampler->page_size, process))
			continue;
		if (*count && process[-1].pid > process->pid)
			sorted = false;
		(*count)++;
	}
	closedir(directory);
	if (!sorted)
		qsort(sampler->now, *count, sizeof(*sampler->now), compare_pid);
	return *count > 0;
}

void sampler_read(struct sampler *sampler, double time, struct sample *out)
{
	static char text[65536]; /* the "intr" line is long on large machines */
	double seconds = sampler->last_time > 0 ? time - sampler->last_time : 0;
	struct cpu_times stat;
	struct statvfs disk;
	size_t count;
	bool valid;

	memset(out, 0, sizeof(*out));
	out->cpu = (struct cpu_usage){ UNKNOWN, UNKNOWN, UNKNOWN };
	out->interrupts = out->switches = out->uptime = UNKNOWN;

	valid = read_text(sampler->stat_fd, text, sizeof(text)) && parse_stat(text, &stat);
	if (valid && sampler->last_stat_valid && seconds > 0) {
		const struct cpu_times *last = &sampler->last_stat;

		out->cpu = cpu_usage(last, &stat, seconds, sampler->ticks_per_second);
		out->interrupts = rate(last->have_interrupts && stat.have_interrupts,
				       last->interrupts, stat.interrupts, seconds);
		out->switches = rate(last->have_switches && stat.have_switches, last->switches,
				     stat.switches, seconds);
	}
	sampler->last_stat_valid = valid;
	if (valid)
		sampler->last_stat = stat;

	if (read_text(sampler->meminfo_fd, text, sizeof(text)))
		out->memory_valid = parse_meminfo(text, &out->memory);
	if (read_text(sampler->loadavg_fd, text, sizeof(text)))
		out->load_valid = parse_loadavg(text, &out->load);
	if (read_text(sampler->uptime_fd, text, sizeof(text)))
		out->uptime = parse_uptime(text);

	if (!statvfs("/", &disk) && disk.f_blocks) {
		double unit = (double)(disk.f_frsize ? disk.f_frsize : disk.f_bsize);

		out->disk_valid = true;
		out->disk_total = (double)disk.f_blocks * unit;
		out->disk_free = (double)disk.f_bavail * unit;
		out->disk_used = (double)(disk.f_blocks - disk.f_bfree) * unit;
	}

	out->processes_valid = read_processes(sampler, &count);
	if (out->processes_valid) {
		struct process *keep;
		size_t room;

		/*
		 * Ranking moves the busiest to the front, but the next comparison
		 * needs the order by PID: sort again, then keep this array as the
		 * last sample and reuse the old one for the next.
		 */
		if (sampler->last_time <= 0)
			sampler->last_count = 0;
		rank_processes(sampler->last, sampler->last_count, sampler->now, count,
			       seconds, sampler->ticks_per_second, TOP);
		out->process_count = count;
		out->top_count = count < TOP ? count : TOP;
		memcpy(out->top, sampler->now, out->top_count * sizeof(out->top[0]));
		qsort(sampler->now, count, sizeof(*sampler->now), compare_pid);

		keep = sampler->last;
		room = sampler->last_room;
		sampler->last = sampler->now;
		sampler->last_room = sampler->now_room;
		sampler->last_count = count;
		sampler->now = keep;
		sampler->now_room = room;
	}
	sampler->last_time = time;
}

void identity_read(struct identity *out, const char *os_release)
{
	const char *const usual[] = { "/etc/os-release", "/usr/lib/os-release" };
	struct utsname name;
	char text[4096];

	memset(out, 0, sizeof(*out));
	snprintf(out->distribution, sizeof(out->distribution), "n/a");
	if (uname(&name)) {
		snprintf(out->host, sizeof(out->host), "n/a");
		snprintf(out->kernel, sizeof(out->kernel), "n/a");
		snprintf(out->architecture, sizeof(out->architecture), "n/a");
	} else {
		snprintf(out->host, sizeof(out->host), "%s", name.nodename);
		snprintf(out->kernel, sizeof(out->kernel), "%s %s", name.sysname, name.release);
		snprintf(out->architecture, sizeof(out->architecture), "%s", name.machine);
	}

	if (os_release) {
		if (read_file(os_release, text, sizeof(text)))
			if (!parse_os_release(text, out->distribution, sizeof(out->distribution)))
				snprintf(out->distribution, sizeof(out->distribution), "n/a");
		return;
	}
	for (size_t i = 0; i < 2; i++)
		if (read_file(usual[i], text, sizeof(text)) &&
		    parse_os_release(text, out->distribution, sizeof(out->distribution)))
			return;
	if (!read_file("/etc/issue", text, sizeof(text)) ||
	    !parse_issue(text, out->distribution, sizeof(out->distribution)))
		snprintf(out->distribution, sizeof(out->distribution), "n/a");
}
