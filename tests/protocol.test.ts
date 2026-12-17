// SPDX-License-Identifier: MIT
// Plays the page over a socket pair, with recorded and changing /proc files.
import assert from "node:assert/strict";
import { cpSync, existsSync, mkdirSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { after, afterEach, test } from "node:test";
import { type Options, Program, root, wait } from "./program.ts";

const folder = mkdtempSync(join(tmpdir(), "dom-status-proc-"));
after(() => rmSync(folder, { recursive: true, force: true }));

afterEach(Program.stopAll);

let copies = 0;
function guest() {
	const proc = join(folder, `${copies++}`);
	cpSync(join(root, "tests/data/guest"), proc, { recursive: true });
	return proc;
}
const start = (proc: string, options: Options = {}) =>
	new Program({ ...options, env: { DOM_STATUS_PROC: proc, DOM_STATUS_OS_RELEASE: join(root, "tests/data/os-release"), ...options.env } });

/** Check every line against the rules of the protocol. */
function checkLines(lines: string[]) {
	const tags = new Map([["root", "div"]]);
	const parents = new Map<string, string>();
	const remove = (id: string) => {
		for (const [child, parent] of parents) if (parent === id) remove(child);
		tags.delete(id);
		parents.delete(id);
	};
	for (const line of lines) {
		assert.ok(Buffer.byteLength(line) < 8192, "line too long");
		assert.doesNotMatch(line, /[\0-\x1f]/, line);
		const [command, id = "", third = "", fourth] = line.split(" ");
		if (command === "title" || command === "css") {
			assert.doesNotMatch(line, /url\(|@import/);
			continue;
		}
		if (command === "add") {
			assert.match(id, /^[A-Za-z][A-Za-z0-9_-]*$/);
			assert.ok(!tags.has(id), `${id} exists: ${line}`);
			assert.ok(tags.has(fourth ?? "root"), `no parent: ${line}`);
			tags.set(id, third);
			parents.set(id, fourth ?? "root");
			continue;
		}
		assert.match(command!, /^(del|text|attr|style|class|on)$/, line);
		assert.ok(tags.has(id), `no element: ${line}`);
		if (command === "text") {
			const children = [...parents].filter(([, parent]) => parent === id);
			assert.equal(children.length, 0, `would remove children: ${line}`);
		}
		if (command === "del") remove(id);
	}
}

const idle = (proc: string, user: number, idleTicks: number) =>
	writeFileSync(join(proc, "stat"), `cpu  ${user} 0 16 ${idleTicks} 0 0 0 0 0 0\ncpu0 ${user} 0 16 ${idleTicks} 0 0 0 0 0 0\nintr ${18 + user}\n`);

test("shows the recorded system, and n/a for a clock that stands still", async () => {
	const program = start(guest());
	await program.until(/^text r0m/);
	assert.equal(program.text("cpu-value"), "n/a");
	assert.equal(program.text("cpu-note"), "The kernel reports no CPU time");
	assert.equal(program.text("memory-value"), "6\u00a0%");
	assert.equal(program.text("memory-note"), "13.5\u00a0MiB used of 241\u00a0MiB");
	assert.equal(program.text("distribution"), "Poky (Yocto Project Reference Distro) 6.0.5 (wrynose)");
	assert.equal(program.text("load"), "0.00, 0.00, 0.00");
	assert.equal(program.text("uptime"), "0 s");
	assert.equal(program.text("tasks"), "3");
	assert.equal(program.text("r0n"), "init");
	assert.equal(program.text("r0c"), "0.0\u00a0%");
	assert.equal(program.text("r1m"), "\u2013");
	assert.match(program.text("disk-note")!, /used, .* free/);
	checkLines(program.lines);

	// Nothing has changed: only the graphs move
	const from = program.lines.length;
	await program.until(/^attr memory-line d/, from);
	const lines = program.lines.slice(from).filter((line) => !line.startsWith("text disk-note") && !line.startsWith("style disk"));
	assert.ok(lines.every((line) => /^attr memory-(line|area) d /.test(line)), lines.join("\n"));
	assert.equal(await program.stop(), 0);
	assert.equal(program.stderr, "");
});

test("computes the CPU usage from the ticks", async () => {
	const proc = guest();
	const program = start(proc);
	await program.until(/^text cpu-value/, await program.until(/^on poweroff/));
	// The next sample follows 1 s later: 100 ticks, 25 of them busy
	idle(proc, 65 + 25, 1 + 75);
	await program.until(/^text cpu-value 25\u00a0%$/);
	assert.equal(program.text("cpu-note"), "25\u00a0% programs, 0\u00a0% kernel");
	assert.match(program.text("events")!, /^2[45] per second$/);
	await program.stop();
});

test("survives missing and broken files", async () => {
	const proc = join(folder, "broken");
	mkdirSync(join(proc, "12"), { recursive: true });
	mkdirSync(join(proc, "13"));
	writeFileSync(join(proc, "stat"), "\0\xff nothing");
	writeFileSync(join(proc, "loadavg"), "");
	writeFileSync(join(proc, "12/stat"), "12 (");
	const program = start(proc, { env: { DOM_STATUS_OS_RELEASE: "/nonexistent" } });
	await program.until(/^text tasks n/);
	await program.until(/^text events n/);
	for (const id of ["cpu-value", "memory-value", "load", "uptime", "tasks", "events", "distribution"]) {
		assert.equal(program.text(id), "n/a", id);
	}
	checkLines(program.lines);
	assert.equal(await program.stop(), 0);
	assert.equal(program.stderr, "");
});

test("names of processes cannot add lines", async () => {
	const proc = guest();
	mkdirSync(join(proc, "300"));
	writeFileSync(join(proc, "300/stat"),
		Buffer.from("300 (x)\ndel app\\\x1b\xff<b>) S 1 1 1 0 -1 0 0 0 0 0 900 5 0 0 20 0 1 0 99 4096 3 1\n", "latin1"));
	const program = start(proc);
	await program.until(/^text r0m 12/);
	assert.equal(program.text("r0n"), "x)\\ndel app\\\\\ufffd\ufffd<b>");
	checkLines(program.lines);
	await program.stop();
});

test("pause and interval", async () => {
	const program = start(guest(), { args: ["-i", "10"] });
	await program.until(/^text tasks 3/);
	assert.equal(program.text("cpu-from"), "10 min ago");
	// In pieces, as a short read gives them
	for (const piece of ["event cha", "nge inter", "val 1\neve", "nt foo bar\n"]) {
		program.device.write(piece);
		await wait(30);
	}
	await program.until(/^text cpu-from 1 min ago/);
	let from = program.lines.length;
	await program.until(/^attr memory-line/, from, 2500); // not after 10 s any more

	program.send("event click pause ");
	await program.until(/^text pause Resume/);
	from = program.lines.length;
	await wait(1600);
	assert.equal(program.lines.length, from, "sent something while paused");
	program.send("event click pause"); // also without the empty DATA
	await program.until(/^text pause Pause/, from);
	await program.until(/^attr memory-line d M.*M/, from); // a gap for the pause
	for (const bad of ["0", "-1", "3", "", "x"]) program.send(`event change interval ${bad}`);
	program.send("event change interval 5");
	await program.until(/^text cpu-from 5 min ago/);
	checkLines(program.lines);
	await program.stop();
});

test("reboot needs two separate clicks", async () => {
	const program = start(guest());
	await program.until(/^on poweroff/);
	program.send("event click ask-yes "); // there is no question yet
	program.send("event click reboot ");
	program.send("event click ask-yes "); // a double click: too fast
	await program.until(/^add ask-yes/);
	await wait(700);
	assert.deepEqual(program.called, []);

	program.send("event click ask-no ");
	await program.until(/^del ask/);
	program.send("event click ask-yes ");
	await wait(300);
	assert.deepEqual(program.called, []);

	const from = program.lines.length;
	program.send("event click reboot ");
	await program.until(/^text ask-yes Reboot now/, from);
	await wait(600);
	program.send("event click ask-yes ");
	program.send("event click ask-yes ");
	await program.until(/^text ask-text Linux is rebooting/, from);
	await wait(500);
	program.send("event click poweroff ");
	await wait(700);
	assert.deepEqual(program.called, ["reboot"]);
	checkLines(program.lines);
	assert.equal(await program.stop(), 0);
});

test("power-off that fails says so and can be tried again", async () => {
	const program = start(guest(), { powerStatus: 3 });
	await program.until(/^on poweroff/);
	program.send("event click poweroff ");
	await wait(600);
	program.send("event click ask-yes ");
	await program.until(/^text ask-text Power off failed with status 3\./);
	assert.deepEqual(program.called, ["poweroff"]);
	program.send("event click ask-no ");
	await program.until(/^class bar bar$/, await program.until(/failed/));
	checkLines(program.lines);
	await program.stop();
});

test("a command that does not exist", async () => {
	const program = start(guest(), { env: { DOM_STATUS_REBOOT: "/nonexistent/reboot" }, noCommands: true });
	await program.until(/^on poweroff/);
	program.send("event click reboot ");
	await wait(600);
	program.send("event click ask-yes ");
	await program.until(/^text ask-text Reboot failed: cannot run the command/);
	await program.stop();
});

test("without /dev/dom there is no real reboot", async () => {
	const program = start(guest(), { noCommands: true });
	await program.until(/^on poweroff/);
	program.send("event click reboot ");
	await wait(600);
	program.send("event click ask-yes ");
	await program.until(/^text ask-text Not allowed/);
	await program.stop();
});

test("ends when the window is closed", async () => {
	const program = start(guest());
	await program.until(/^on poweroff/);
	program.send("event click pause \nevent close root \nevent click reboot ");
	assert.equal(await program.exited, 0);
	await program.stop();
});

test("ends when the page goes away while it writes", async () => {
	const program = start(guest());
	program.device.destroy();
	assert.equal(await program.exited, 0);
	assert.equal(program.stderr, "");
	await program.stop();
});

test("reports refused lines, and bad arguments", async () => {
	const program = start(guest());
	await program.until(/^on poweroff/);
	for (let i = 0; i < 20; i++) program.send(`error line ${i}`);
	await wait(200);
	assert.equal(program.stderr.split("\n").length, 6);
	await program.stop();

	for (const [args, status] of [[["-i", "3"], 2], [["-x"], 2], [["more"], 2], [["-d", "/nonexistent"], 1], [["-d", "fd:99"], 1], [["-d", "fd:x"], 1]] as const) {
		const bad = start(guest(), { args: [...args] });
		assert.equal(await bad.exited, status, args.join(" "));
		assert.notEqual(bad.stderr, "");
		await bad.stop();
	}
	const gone = start("/nonexistent");
	assert.equal(await gone.exited, 1);
	await gone.stop();
});

test("the programs under test are the sanitized ones", () => {
	assert.ok(existsSync(join(root, "build/dom-status-asan")));
});
