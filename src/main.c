/* SPDX-License-Identifier: MIT */
/*
 * dom-status - the state of this Linux system as a window in the web page
 *
 * One loop: wait with poll() for a line from the page or for the time of the
 * next sample, whichever comes first.
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "dom.h"
#include "sample.h"
#include "ui.h"

#define DEVICE "/dev/dom"
#define FIRST_SAMPLE 0.5 /* seconds between the base and the first rates */
#define ASK_GUARD 0.5 /* ignore a confirmation that follows faster: a double click */
#define ASK_TIMEOUT 20.0 /* then the question goes away */

struct app {
	struct dom dom;
	struct sampler sampler;
	struct history history;
	struct identity identity;
	int interval;
	bool paused, quit;
	double next_sample;
	enum power question, running;
	double asked; /* time of the question */
	pid_t child;
	const char *command[3]; /* by enum power; NULL: not allowed */
	int errors;
};

static double now(void)
{
	struct timespec time;

	clock_gettime(CLOCK_MONOTONIC, &time);
	return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

static void ask(struct app *app, enum power power)
{
	app->question = power;
	app->asked = now();
	ui_ask(&app->dom, power);
}

static void start_power(struct app *app)
{
	enum power power = app->question;
	const char *command = app->command[power];

	app->question = POWER_NONE;
	if (!command) {
		ui_power_failed(&app->dom, "Not allowed: this is a test without a command.");
		return;
	}
	/* Show it first: afterwards the system may not leave any time for it */
	ui_power_started(&app->dom, power);
	dom_flush(&app->dom);

	/*
	 * A child runs the command, so that this window stays until init ends
	 * the program. The device is closed on exec (O_CLOEXEC).
	 */
	app->child = fork();
	if (app->child == 0) {
		signal(SIGPIPE, SIG_DFL);
		execl(command, command, (char *)NULL);
		_exit(127);
	}
	if (app->child < 0)
		ui_power_failed(&app->dom, "Could not start the command.");
	else
		app->running = power;
}

static void check_power(struct app *app)
{
	const char *what = app->running == POWER_REBOOT ? "Reboot" : "Power off";
	char text[96];
	int status;

	if (app->running == POWER_NONE || app->child <= 0 ||
	    waitpid(app->child, &status, WNOHANG) != app->child)
		return;
	app->child = 0;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		return; /* init has the order and will end this program */
	if (WIFEXITED(status) && WEXITSTATUS(status) == 127)
		snprintf(text, sizeof(text), "%s failed: cannot run the command.", what);
	else if (WIFEXITED(status))
		snprintf(text, sizeof(text), "%s failed with status %d.", what,
			 WEXITSTATUS(status));
	else
		snprintf(text, sizeof(text), "%s was ended by signal %d.", what, WTERMSIG(status));
	app->running = POWER_NONE;
	ui_power_failed(&app->dom, text);
}

static void set_paused(struct app *app, bool paused)
{
	static const struct sample nothing = { .cpu = { UNKNOWN, UNKNOWN, UNKNOWN } };

	app->paused = paused;
	if (paused) {
		ui_history_add(&app->history, now(), &nothing); /* a gap in the graphs */
	} else {
		/* Do not average over the pause */
		sampler_restart(&app->sampler);
		app->next_sample = now();
	}
	ui_show_paused(&app->dom, paused);
}

static void set_interval(struct app *app, const char *value)
{
	int seconds = atoi(value);

	if (!ui_valid_interval(seconds))
		return;
	app->interval = seconds;
	if (app->next_sample > now() + seconds)
		app->next_sample = now() + seconds;
	if (!app->paused)
		ui_show_graphs(&app->dom, &app->history, now(), app->interval);
}

static void on_click(struct app *app, const char *id)
{
	if (!strcmp(id, "pause")) {
		set_paused(app, !app->paused);
	} else if (app->running != POWER_NONE) {
		return;
	} else if (!strcmp(id, "reboot")) {
		ask(app, POWER_REBOOT);
	} else if (!strcmp(id, "poweroff")) {
		ask(app, POWER_OFF);
	} else if (!strcmp(id, "ask-no")) {
		ask(app, POWER_NONE);
	} else if (!strcmp(id, "ask-yes") && app->question != POWER_NONE &&
		   now() - app->asked >= ASK_GUARD) {
		start_power(app);
	}
}

/* Cut the next word off a line; the rest may be empty */
static char *next_word(char **line)
{
	char *word = *line, *space = strchr(word, ' ');

	*line = space ? space + 1 : word + strlen(word);
	if (space)
		*space = '\0';
	return word;
}

static void on_line(void *context, char *line)
{
	struct app *app = context;
	const char *command = next_word(&line);

	if (!strcmp(command, "event")) {
		const char *type = next_word(&line), *id = next_word(&line);

		if (!strcmp(type, "close") && !strcmp(id, "root"))
			app->quit = true;
		else if (!strcmp(type, "click"))
			on_click(app, id);
		else if (!strcmp(type, "change") && !strcmp(id, "interval"))
			set_interval(app, line);
	} else if (!strcmp(command, "error") && app->errors++ < 5) {
		fprintf(stderr, "dom-status: the page refused a line: %s\n", line);
	}
}

static void take_sample(struct app *app)
{
	bool first = app->sampler.last_time <= 0;
	struct sample sample;
	double time = now();

	sampler_read(&app->sampler, time, &sample);
	if (first) {
		/* Only a base for the rates: look again soon */
		app->next_sample = time + FIRST_SAMPLE;
		return;
	}
	ui_history_add(&app->history, time, &sample);
	ui_show(&app->dom, &sample);
	ui_show_graphs(&app->dom, &app->history, time, app->interval);

	/* Keep the rhythm, but do not catch up on samples that were missed */
	app->next_sample += app->interval;
	if (app->next_sample <= time)
		app->next_sample = time + app->interval;
}

/* Milliseconds until something is due, or -1 */
static int wait_time(const struct app *app)
{
	double due = app->paused ? -1 : app->next_sample;

	if (app->question != POWER_NONE && (due < 0 || app->asked + ASK_TIMEOUT < due))
		due = app->asked + ASK_TIMEOUT;
	if (app->child > 0 && (due < 0 || now() + 0.2 < due))
		due = now() + 0.2;
	if (due < 0)
		return -1;
	due = (due - now()) * 1000;
	return due > 0 ? (int)due + 1 : 0;
}

/* Returns the exit status */
static int run(struct app *app)
{
	struct pollfd page = { .fd = app->dom.fd, .events = POLLIN };

	ui_build(&app->dom, &app->identity, app->interval);
	ui_show_paused(&app->dom, false);
	app->next_sample = now();
	while (!app->quit && !app->dom.failed) {
		dom_flush(&app->dom);
		if (app->dom.failed)
			break;
		page.revents = 0;
		if (poll(&page, 1, wait_time(app)) < 0 && errno != EINTR) {
			perror("dom-status: poll");
			return 1;
		}
		if (page.revents && !dom_receive(&app->dom, on_line, app))
			break;
		if (app->quit)
			break;
		check_power(app);
		if (app->question != POWER_NONE && now() >= app->asked + ASK_TIMEOUT)
			ask(app, POWER_NONE);
		if (!app->paused && now() >= app->next_sample)
			take_sample(app);
	}
	return 0; /* the window was closed or the page has gone: a normal end */
}

static int open_device(const char *device)
{
	char *end;
	long fd;

	if (strncmp(device, "fd:", 3)) {
		fd = open(device, O_RDWR | O_CLOEXEC | O_NOCTTY);
		return (int)fd;
	}
	fd = strtol(device + 3, &end, 10);
	if (end == device + 3 || *end || fd < 0 || fcntl((int)fd, F_SETFD, FD_CLOEXEC)) {
		errno = EBADF;
		return -1;
	}
	return (int)fd;
}

static const char *setting(const char *variable, const char *fallback)
{
	const char *value = getenv(variable);

	return value && *value ? value : fallback;
}

static void usage(FILE *out)
{
	fputs("Usage: dom-status [-i SECONDS] [-d DEVICE]\n"
	      "Show the state of this system in a window of the web page.\n\n"
	      "  -i SECONDS  time between samples: 1, 2 (default), 5 or 10\n"
	      "  -d DEVICE   device to use instead of " DEVICE ", or fd:N\n"
	      "  -h          show this help\n\n"
	      "For tests, the environment can replace paths and commands: DOM_DEVICE,\n"
	      "DOM_STATUS_PROC, DOM_STATUS_OS_RELEASE, DOM_STATUS_REBOOT and\n"
	      "DOM_STATUS_POWEROFF. With another device than " DEVICE ", the last two\n"
	      "have no default: a test cannot reboot the machine it runs on.\n",
	      out);
}

int main(int argc, char **argv)
{
	static struct app app;
	const char *device = setting("DOM_DEVICE", DEVICE);
	const char *proc = setting("DOM_STATUS_PROC", "/proc");
	bool real;
	int option, fd, status;

	app.interval = 2;
	while ((option = getopt(argc, argv, "i:d:h")) != -1) {
		switch (option) {
		case 'i':
			app.interval = atoi(optarg);
			if (!ui_valid_interval(app.interval)) {
				fputs("dom-status: the interval must be 1, 2, 5 or 10\n", stderr);
				return 2;
			}
			break;
		case 'd':
			device = optarg;
			break;
		case 'h':
			usage(stdout);
			return 0;
		default:
			usage(stderr);
			return 2;
		}
	}
	if (optind < argc) {
		usage(stderr);
		return 2;
	}

	real = !strcmp(device, DEVICE);
	app.command[POWER_REBOOT] = setting("DOM_STATUS_REBOOT", real ? "/sbin/reboot" : NULL);
	app.command[POWER_OFF] = setting("DOM_STATUS_POWEROFF", real ? "/sbin/poweroff" : NULL);

	signal(SIGPIPE, SIG_IGN); /* a closed page is an error of write() instead */
	fd = open_device(device);
	if (fd < 0) {
		fprintf(stderr, "dom-status: %s: %s\n", device,
			errno == ENODEV ? "no web page is connected" : strerror(errno));
		return 1;
	}
	if (!sampler_open(&app.sampler, proc)) {
		fprintf(stderr, "dom-status: %s: %s\n", proc, strerror(errno));
		close(fd);
		return 1;
	}
	identity_read(&app.identity, getenv("DOM_STATUS_OS_RELEASE"));
	dom_init(&app.dom, fd);
	status = run(&app);
	dom_free(&app.dom);
	sampler_close(&app.sampler);
	close(fd);
	return status;
}
