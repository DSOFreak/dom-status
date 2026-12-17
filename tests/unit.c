/* SPDX-License-Identifier: MIT */
/* Tests of the parsers, the arithmetic and the escaping, without a page */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "dom.h"
#include "proc.h"
#include "sample.h"
#include "ui.h"

static int checks, failures;
static const char *data;

#define CHECK(condition)                                                          \
	do {                                                                      \
		checks++;                                                         \
		if (!(condition)) {                                               \
			failures++;                                               \
			printf("%s:%d: not true: %s\n", __FILE__, __LINE__, #condition); \
		}                                                                 \
	} while (0)

#define SAME(is, should)                                                             \
	do {                                                                         \
		const char *is_ = (is), *should_ = (should);                         \
		checks++;                                                            \
		if (strcmp(is_, should_)) {                                          \
			failures++;                                                  \
			printf("%s:%d: \"%s\", not \"%s\"\n", __FILE__, __LINE__, is_, \
			       should_);                                             \
		}                                                                    \
	} while (0)

static bool near(double a, double b)
{
	return fabs(a - b) < 0.01;
}

static const char *load(const char *name)
{
	static char text[16384];
	char path[512];
	FILE *file;

	snprintf(path, sizeof(path), "%s/%s", data, name);
	file = fopen(path, "r");
	if (!file) {
		perror(path);
		exit(1);
	}
	text[fread(text, 1, sizeof(text) - 1, file)] = '\0';
	fclose(file);
	return text;
}

static void test_stat(void)
{
	struct cpu_times a;

	CHECK(parse_stat(load("guest/stat"), &a));
	CHECK(a.user == 65 && a.system == 16 && a.idle == 1 && a.cpus == 1);
	CHECK(a.have_interrupts && a.interrupts == 83);
	CHECK(a.have_switches && a.switches == 1356);

	/* Old kernels have fewer columns, and lines may be missing */
	CHECK(parse_stat("cpu  1 2 3 4\n", &a) && a.idle == 4 && a.steal == 0);
	CHECK(!a.have_interrupts && !a.have_switches && a.cpus == 0);
	CHECK(parse_stat("cpu0 1 1 1 1\ncpu1 1 1 1 1\ncpu  2 2 2 2\n", &a) && a.cpus == 2);
	CHECK(!parse_stat("", &a));
	CHECK(!parse_stat("cpu  1 2 3\n", &a));
	CHECK(!parse_stat("cpu  x y z w\n", &a));
	CHECK(!parse_stat("cpu0 1 2 3 4\n", &a));
	CHECK(!parse_stat("cpu  99999999999999999999999 2 3 4\n", &a));
}

static void test_usage(void)
{
	struct cpu_times a = { .user = 100, .system = 50, .idle = 1000, .cpus = 1 }, b = a;
	struct cpu_usage usage;

	b.user += 40, b.system += 10, b.idle += 150; /* 2 s at 100 Hz */
	usage = cpu_usage(&a, &b, 2, 100);
	CHECK(near(usage.total, 25) && near(usage.user, 20) && near(usage.system, 5));

	/* Counters that stand still give no number */
	CHECK(cpu_usage(&a, &a, 2, 100).total < 0);
	/* Busy ticks only: without the idle time, "100 %" would be wrong */
	b = a, b.user += 10;
	CHECK(cpu_usage(&a, &b, 2, 100).total < 0);
	/* Really busy */
	b = a, b.user += 199;
	CHECK(near(cpu_usage(&a, &b, 2, 100).total, 100));
	/* Idle */
	b = a, b.idle += 200;
	CHECK(near(cpu_usage(&a, &b, 2, 100).total, 0));
	/* iowait may run backwards; user time may not */
	a.iowait = 5, b = a, b.iowait = 3, b.idle += 200;
	CHECK(near(cpu_usage(&a, &b, 2, 100).total, 0));
	b.user = 1;
	CHECK(cpu_usage(&a, &b, 2, 100).total < 0);
	/* Four CPUs count four times the ticks */
	b = a, b.cpus = 4, b.user += 200, b.idle += 600;
	CHECK(near(cpu_usage(&a, &b, 2, 100).total, 25));

	CHECK(near(rate(true, 100, 300, 2), 100));
	CHECK(rate(false, 100, 300, 2) < 0);
	CHECK(rate(true, 300, 100, 2) < 0);
	CHECK(rate(true, 100, 300, 0) < 0);
}

static void test_memory(void)
{
	struct memory m;

	CHECK(parse_meminfo(load("guest/meminfo"), &m));
	CHECK(m.total == 246976.0 * 1024 && m.used == (246976.0 - 233184) * 1024);
	CHECK(parse_meminfo("MemTotal: 100 kB\nMemFree: 20 kB\nBuffers: 5 kB\nCached: 15 kB\n",
			    &m));
	CHECK(m.used == 60 * 1024);
	CHECK(parse_meminfo("MemTotal: 100 kB\nMemAvailable: 120 kB\n", &m) && m.used == 0);
	CHECK(!parse_meminfo("", &m));
	CHECK(!parse_meminfo("MemTotal: 0 kB\nMemFree: 0 kB\n", &m));
	CHECK(!parse_meminfo("MemTotal: 100 kB\n", &m));
	CHECK(!parse_meminfo("MemTotal: kB\nMemFree: 1 kB\n", &m));
}

static void test_load(void)
{
	struct load l;

	CHECK(parse_loadavg(load("guest/loadavg"), &l));
	CHECK(l.avg[0] == 0 && l.running == 2 && l.threads == 42);
	CHECK(parse_loadavg("1.50 0.75 0.10\n", &l) && near(l.avg[1], 0.75) && l.threads == -1);
	CHECK(!parse_loadavg("1.50 0.75\n", &l));
	CHECK(!parse_loadavg("", &l));
	CHECK(near(parse_uptime(load("guest/uptime")), 0.84));
	CHECK(parse_uptime("") < 0);
	CHECK(parse_uptime("nan 1\n") < 0);
}

static void test_process(void)
{
	struct process p;
	const char *odd = "77 (a) b (c\n) S 1 1 1 0 -1 0 0 0 0 0 7 5 0 0 20 0 1 0 99 4096 -3 1\n";

	CHECK(parse_pid_stat(load("guest/1/stat"), 4096, &p));
	SAME(p.name, "init");
	CHECK(p.pid == 1 && p.ticks == 4 && p.memory == 391 * 4096.0 && p.started == 0);
	CHECK(parse_pid_stat(load("guest/2/stat"), 4096, &p) && p.memory == 0);

	/* The name may look like the rest of the line */
	CHECK(parse_pid_stat(odd, 4096, &p));
	SAME(p.name, "a) b (c\n");
	CHECK(p.pid == 77 && p.ticks == 12 && p.started == 99 && p.memory == 0);

	CHECK(!parse_pid_stat("", 4096, &p));
	CHECK(!parse_pid_stat("77 (", 4096, &p));
	CHECK(!parse_pid_stat("77 )(", 4096, &p));
	CHECK(!parse_pid_stat("77 (cut) S 1 1 1 0 -1 0 0 0 0 0 7", 4096, &p));
	CHECK(!parse_pid_stat("(x) S 1 1 1 0 -1 0 0 0 0 0 7 5 0 0 20 0 1 0 99 4096 3\n", 4096, &p));
}

static void test_ranking(void)
{
	struct process before[] = { { .pid = 1, .ticks = 50 },
				    { .pid = 2, .ticks = 900, .started = 5 },
				    { .pid = 4, .ticks = 10 } };
	struct process now[] = { { .pid = 1, .ticks = 60 },
				 { .pid = 2, .ticks = 20, .started = 800 }, /* reused PID */
				 { .pid = 3, .ticks = 40 }, /* new */
				 { .pid = 4, .ticks = 10 } };

	rank_processes(before, 3, now, 4, 2, 100, 3);
	CHECK(now[0].pid == 3 && near(now[0].cpu, 20));
	CHECK(now[1].pid == 2 && near(now[1].cpu, 10));
	CHECK(now[2].pid == 1 && near(now[2].cpu, 5));
	CHECK(now[3].pid == 4 && now[3].cpu == 0);
	rank_processes(NULL, 0, now, 0, 2, 100, 5);
	rank_processes(NULL, 0, now, 2, 0, 100, 5); /* no time has passed */
	CHECK(now[0].cpu == 0 && now[1].cpu == 0);
}

static void test_names(void)
{
	char out[64], tiny[6];

	CHECK(parse_os_release(load("os-release"), out, sizeof(out)));
	SAME(out, "Poky (Yocto Project Reference Distro) 6.0.5 (wrynose)");
	CHECK(parse_os_release("NAME=Alpine\nVERSION='3 x'\n", out, sizeof(out)));
	SAME(out, "Alpine 3 x");
	CHECK(parse_os_release("PRETTY_NAME=\"A \\\"B\\\" \\$C\"\n", out, sizeof(out)));
	SAME(out, "A \"B\" $C");
	CHECK(parse_os_release("PRETTY_NAME=\"open", out, sizeof(out)));
	SAME(out, "open");
	CHECK(parse_os_release("PRETTY_NAME=abcdefgh\n", tiny, sizeof(tiny)));
	SAME(tiny, "abcde");
	CHECK(parse_os_release("NAME=abcd\nVERSION=1\n", tiny, sizeof(tiny)));
	CHECK(!parse_os_release("PRETTY_NAME=\nID=x\n", out, sizeof(out)));
	CHECK(!parse_os_release("", out, sizeof(out)));

	CHECK(parse_issue(load("issue"), out, sizeof(out)));
	SAME(out, "Poky (Yocto Project Reference Distro) 6.0.5");
	CHECK(!parse_issue("\\n \\l\n", out, sizeof(out)));
	CHECK(!parse_issue("", out, sizeof(out)));
}

static void test_formats(void)
{
	char out[64];

	format_bytes(out, sizeof(out), 0);
	SAME(out, "0\u00a0KiB");
	format_bytes(out, sizeof(out), 13.5 * 1024 * 1024);
	SAME(out, "13.5\u00a0MiB");
	format_bytes(out, sizeof(out), 1023.0 * 1024);
	SAME(out, "1.0\u00a0MiB");
	format_bytes(out, sizeof(out), 241.2 * 1024 * 1024);
	SAME(out, "241\u00a0MiB");
	format_bytes(out, sizeof(out), -1);
	SAME(out, "n/a");
	format_duration(out, sizeof(out), 59.9);
	SAME(out, "59 s");
	format_duration(out, sizeof(out), 3599);
	SAME(out, "59 min 59 s");
	format_duration(out, sizeof(out), 90061);
	SAME(out, "1 d 1 h");
	format_duration(out, sizeof(out), UNKNOWN);
	SAME(out, "n/a");
	format_percent(out, sizeof(out), 99.6, 0);
	SAME(out, "100\u00a0%");
	format_percent(out, sizeof(out), UNKNOWN, 0);
	SAME(out, "n/a");
}

static void test_escape(void)
{
	char out[64], small[8];

	dom_escape(out, sizeof(out), "a\\b\nc");
	SAME(out, "a\\\\b\\nc");
	dom_escape(out, sizeof(out), "Gr\u00fc\u00dfe <b> \u2744");
	SAME(out, "Gr\u00fc\u00dfe <b> \u2744"); /* the page sets text, not HTML */
	dom_escape(out, sizeof(out), "\x1b[1m\r\x7f");
	SAME(out, "\uFFFD[1m\uFFFD\uFFFD");
	dom_escape(out, sizeof(out), "\xff\xc3(\xe2\x82");
	SAME(out, "\uFFFD\uFFFD(\uFFFD\uFFFD");
	dom_escape(out, sizeof(out), "\xc0\xaf\xed\xa0\x80"); /* overlong, surrogate */
	SAME(out, "\uFFFD\uFFFD\uFFFD\uFFFD\uFFFD");
	dom_escape(out, sizeof(out), "a\u202eb"); /* right-to-left override */
	SAME(out, "a\uFFFDb");
	/* Never half of an escape or of a character at the end */
	CHECK(dom_escape(small, sizeof(small), "123456\\") == 6);
	CHECK(dom_escape(small, sizeof(small), "12345\u2744") == 5);
	CHECK(dom_escape(small, sizeof(small), "1234\u2744") == 7);
}

static char seen[4][64];
static int seen_count;

static void see(void *context, char *line)
{
	(void)context;
	if (seen_count < 4)
		snprintf(seen[seen_count], sizeof(seen[0]), "%s", line);
	seen_count++;
}

static void test_connection(void)
{
	static struct dom dom;
	char text[256], *flood = malloc(3 * DOM_LINE);
	int fds[2];
	ssize_t n;

	CHECK(!socketpair(AF_UNIX, SOCK_STREAM, 0, fds));
	dom_init(&dom, fds[0]);

	/* The same value is sent once */
	dom_set(&dom, "text a", "1");
	dom_set(&dom, "text a", "1");
	dom_set(&dom, "text b", "1");
	dom_set(&dom, "text a", "2\n");
	dom_flush(&dom);
	n = read(fds[1], text, sizeof(text) - 1);
	text[n > 0 ? n : 0] = '\0';
	SAME(text, "text a 1\ntext b 1\ntext a 2\\n\n");

	/* Lines arrive in pieces and several at once */
	CHECK(write(fds[1], "ack o", 5) == 5);
	CHECK(dom_receive(&dom, see, NULL) && seen_count == 0);
	CHECK(write(fds[1], "ne\n\nack two\nac", 14) == 14);
	CHECK(dom_receive(&dom, see, NULL) && seen_count == 3);
	SAME(seen[0], "ack one");
	SAME(seen[1], "");
	SAME(seen[2], "ack two");

	/* A line that is too long is dropped, the next one is read */
	memset(flood, 'x', 2 * DOM_LINE);
	memcpy(flood + 2 * DOM_LINE, "\nafter\n", 7);
	CHECK(write(fds[1], "\n", 1) == 1);
	CHECK(dom_receive(&dom, see, NULL));
	seen_count = 0;
	CHECK(write(fds[1], flood, 2 * DOM_LINE + 7) == 2 * DOM_LINE + 7);
	for (int i = 0; i < 4 && !seen_count; i++)
		CHECK(dom_receive(&dom, see, NULL));
	CHECK(seen_count == 1);
	SAME(seen[0], "after");

	/* A value longer than a line is cut, and the line stays within the limit */
	memset(flood, 'y', 2 * DOM_LINE);
	flood[2 * DOM_LINE] = '\0';
	dom_set(&dom, "text a", flood);
	CHECK(dom.out_length <= DOM_LINE && dom.out[dom.out_length - 1] == '\n');
	dom_flush(&dom);

	close(fds[1]);
	CHECK(!dom_receive(&dom, see, NULL));
	dom_free(&dom);
	close(fds[0]);
	free(flood);
}

/* The "d" that the CPU graph got last, or "" */
static const char *path_of(struct dom *dom, const char *command)
{
	static char value[DOM_LINE];
	size_t length = strlen(command);
	const char *found = "";

	dom->out[dom->out_length < sizeof(dom->out) ? dom->out_length : 0] = '\0';
	for (const char *at = dom->out; at && *at; at = strchr(at, '\n') ? strchr(at, '\n') + 1 : NULL)
		if (!strncmp(at, command, length)) {
			snprintf(value, sizeof(value), "%.*s", (int)strcspn(at + length, "\n"),
				 at + length);
			found = value;
		}
	return found;
}

static void test_graph(void)
{
	static struct dom dom;
	static struct history history;
	struct sample sample = { .cpu = { 0, 0, 0 } };

	dom_init(&dom, -1);
	ui_history_add(&history, 100, &sample);
	sample.cpu.total = 100;
	ui_history_add(&history, 101, &sample);
	sample.cpu.total = UNKNOWN;
	ui_history_add(&history, 102, &sample);
	sample.cpu.total = 50;
	ui_history_add(&history, 103, &sample);
	ui_show_graphs(&dom, &history, 103, 1);
	/* 240 units are 60 s; a missing value interrupts the line */
	SAME(path_of(&dom, "attr cpu-line d "), "M228,99h0L232,2M240,50h0");
	SAME(path_of(&dom, "attr cpu-area d "), "M228,99L232,2L232,100L228,100ZM240,50L240,100L240,100Z");
	SAME(path_of(&dom, "attr memory-line d "), "");

	/* A long run keeps the newest points only, within one line */
	sample.cpu.total = 33;
	for (int i = 0; i < 500; i++)
		ui_history_add(&history, 200 + i, &sample);
	dom.out_length = 0;
	ui_show_graphs(&dom, &history, 699, 1);
	CHECK(!strncmp(path_of(&dom, "attr cpu-line d "), "M-4,66h0L0,66L4,66", 18));
	CHECK(strlen(path_of(&dom, "attr cpu-area d ")) < DOM_LINE - 64);
	dom_free(&dom);
}

int main(int argc, char **argv)
{
	data = argc > 1 ? argv[1] : "tests/data";
	test_stat();
	test_usage();
	test_memory();
	test_load();
	test_process();
	test_ranking();
	test_names();
	test_formats();
	test_escape();
	test_connection();
	test_graph();
	printf("%d checks, %d failed\n", checks, failures);
	return failures != 0;
}
