# dom-status: plan

## Goal

One window in the IO-DOM that answers at a glance: how busy is this Linux, how
much memory and disk is left, what is it, and what is running. Written in C with
glibc only, cheap enough for an emulated CPU that shares its time with the page.

The protocol and the place of this program in the project are fixed by
`../PLAN.md`.

## Design

- **One process, one loop**, `poll()` with a computed deadline. No threads, and
  no processes except for the confirmed reboot or power-off.
- **Layers:** `proc` (pure functions on text) <- `sample` (files) <- `main` ->
  `ui` (what to show) -> `dom` (how to send it).
- **Right or "n/a".** CPU usage comes from `/proc/stat`. If the ticks between two
  samples cover less than half of the time that has passed, the kernel did not
  account the idle time, and no percentage is shown. Missing files, counters that
  run backwards and processes that end while they are read are normal cases.
- **Cheap.** Files of fixed names stay open and are read with `pread()`. Only
  changed values are sent, one `write()` per sample.
- **Graphs** are two SVG paths each, 0 to 100 %, over 60 intervals, placed by
  time. A pause or a missing value leaves a gap instead of a line.
- **Reboot:** the question replaces the row of buttons, and where "Reboot" and
  "Power off" were there is only text. A confirmation within 0.5 s is ignored as
  a double click; after 20 s the question goes away. The command runs in a child,
  so the window can report a failure and stays until init ends the program.
- **Safe tests:** with another device than `/dev/dom` there is no default command.
- **Distribution:** `PRETTY_NAME` of `/etc/os-release` or `/usr/lib/os-release`,
  else the first line of `/etc/issue`. The current image has only the latter.
- **Style:** colours and fonts of the page (`--io-...` properties) with the same
  values as fallback. Controls are 44 px high. Two columns, or one if the window is narrow.

Left out: a tooltip with past values. Each pointer movement would wake Linux.

## Steps

1. [x] Boot the image in Node.js and record its `/proc` files
2. [x] Parsers with unit tests
3. [x] Protocol, sampler, window, main loop
4. [x] Reboot and power-off with confirmation
5. [x] Protocol tests over a socket pair
6. [x] Tests with the real page code in Chromium; look at screenshots
7. [x] Run the aarch64 program on the real Wasm kernel
8. [ ] Run it with the real `/dev/dom` driver in the final image (integration)

## Tests

See `README.md`. In addition, by hand: the aarch64 program ran on the Wasm kernel
7.3.8 in Node.js, with a vsock connection in place of `/dev/dom` and the real page
code in Chromium. CPU load, idle state, reboot and power-off were right.
Measured there: about 4.4 ms of CPU time and 1.1 KB
to the page per sample, so 0.2 % of the CPU at the default interval of 2 s
(52 ticks in 120 s at an interval of 1 s).

## State

Complete. Runs on `/dev/dom` in the image `snowglobe26` of meta-mueller-embedded: the values agree with
`free` and `df`, a busy loop shows as 100 %, and Reboot starts the machine again.
