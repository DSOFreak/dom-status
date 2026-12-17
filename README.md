# dom-status

A live status window of a Linux system, drawn in the web page that the system
runs in. The program is written in C, needs only glibc, and talks to the page
through the device `/dev/dom` of [linux-domio](https://github.com/DSOFreak/linux-domio).

It shows CPU and memory use with their history, the disk, load, uptime, kernel,
distribution, interrupts and the five busiest processes. The interval can be
changed (1, 2, 5 or 10 s) or paused. **Reboot** and **Power off** each ask once
more before they act.

Everything is read and computed in Linux. The page only draws what it is told.

## Use

    dom-status &          # ends when its window is closed
    dom-status -i 5       # one sample every 5 s

`dom-status -h` lists all options.

## Build and test

    make                              # needs a C11 compiler
    make install DESTDIR=... prefix=/usr
    make test                         # Node.js 24 or newer for test-protocol

`make` honours `CC`, `CFLAGS` and `LDFLAGS`. Installed is one file:
`$(bindir)/dom-status`. At run time it calls `/sbin/reboot` and `/sbin/poweroff`
after the confirmation, and nothing else.

| Test | What it checks |
|---|---|
| `make test-unit` | Parsers with recorded and broken `/proc` files, arithmetic, escaping, graph, line reader |
| `tests/protocol.test.ts` | The whole program; the test plays the page over a socket pair |
| `tests/page.test.ts` | The program with the real page code of `../linux-domio` in headless Chromium, also at 390 px; skipped if one of them is missing |

All tests use AddressSanitizer and UndefinedBehaviorSanitizer. With any device
other than `/dev/dom` the program has no reboot command unless the environment
names one, so no test can reboot the machine it runs on.

`node tests/screenshot.ts FILE.png` shows the window with the data of your machine.

## How a C program uses /dev/dom

`/dev/dom` is a character device, like a UART that has a web page at the other
end. Opening it creates a window, closing it removes the window. In between,
both sides exchange lines of text. This is a complete program:

```c
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
	char line[256];
	int fd = open("/dev/dom", O_RDWR);      /* a window appears */
	FILE *page = fdopen(fd, "r");

	if (!page)
		return 1;
	dprintf(fd, "title Hello\n"
		    "add b button\n"             /* ID "b", an HTML <button> */
		    "text b Press me\n"
		    "on b click\n");             /* report its clicks */
	while (fgets(line, sizeof(line), page)) {
		if (!strncmp(line, "event click b", 13))
			dprintf(fd, "text b Thank you\n");
		if (!strncmp(line, "event close root", 16))
			break;                       /* the user closed the window */
	}
	return 0;                                /* the window disappears */
}
```

A program that also has something to do on its own needs four more things. They
are the parts of `dom-status`:

1. **Wait for two things at once.** `fgets()` would block until the user clicks.
   `poll()` waits for input *or* until a time, so one loop without threads serves
   both. The time is computed from the next deadline on `CLOCK_MONOTONIC`, not
   from a fixed `sleep()`, so the rhythm does not drift. (`run()` in `src/main.c`)
2. **Put lines together.** `read()` returns what has arrived: half a line or
   three. Collect the bytes and cut them at `\n`. (`dom_receive()` in `src/dom.c`)
3. **Expect the page to go away.** Then `read()` returns 0 and `write()` fails
   with `EPIPE`; the signal `SIGPIPE` would end the program first, so ignore it.
   (`main()`)
4. **Escape text from outside.** A process can call itself `x\ndel app`. A
   newline in a value must become `\n`, or it starts a new command.
   (`dom_escape()`)

To save time on a slow CPU, `dom_set()` remembers each value and sends it only
when it has changed, and all lines of an update go out in one `write()`.

## The source

| File | Contents |
|---|---|
| `src/main.c` | Options, main loop, events, reboot |
| `src/dom.c` | The line protocol |
| `src/proc.c` | Parsers for `/proc` and os-release, and the arithmetic; no I/O |
| `src/sample.c` | Reads the files |
| `src/ui.c` | Elements, CSS and graphs |

## License

MIT, see [LICENSE](LICENSE).
