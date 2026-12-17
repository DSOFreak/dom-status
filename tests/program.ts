// SPDX-License-Identifier: MIT
// Runs dom-status with one end of a socket pair as its device and plays the
// page. Both power commands are always replaced by harmless scripts; without
// them the program refuses to run any, because the device is not /dev/dom.
import { type ChildProcess, spawn } from "node:child_process";
import { chmodSync, existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import type { Duplex } from "node:stream";

export const root = join(import.meta.dirname, "..");
export const wait = (ms: number) => new Promise<void>((done) => setTimeout(done, ms));

export interface Options {
	args?: string[];
	env?: Record<string, string>;
	/** Exit status of the substitute for reboot and power-off. */
	powerStatus?: number;
	/** Do not set the two commands at all. */
	noCommands?: boolean;
	program?: string;
}

export class Program {
	private static running = new Set<Program>();
	/** After a failed test too: nothing is left running. */
	static stopAll = async () => {
		await Promise.all([...Program.running].map((program) => program.stop()));
	};
	readonly lines: string[] = [];
	readonly chunks: Buffer[] = [];
	readonly exited: Promise<number | null>;
	stderr = "";
	status: number | null | undefined;
	onData: (chunk: Buffer) => void = () => {};
	readonly device: Duplex;
	private child: ChildProcess;
	private folder = mkdtempSync(join(tmpdir(), "dom-status-"));
	private rest = "";

	constructor(options: Options = {}) {
		const env: Record<string, string> = {
			PATH: "/nonexistent",
			ASAN_OPTIONS: "detect_leaks=1",
			DOM_DEVICE: "fd:3",
			...options.env,
		};
		if (!options.noCommands) {
			for (const name of ["reboot", "poweroff"]) {
				const script = join(this.folder, name);
				writeFileSync(script, `#!/bin/sh\necho ${name} >> '${this.folder}/called'\nexit ${options.powerStatus ?? 0}\n`);
				chmodSync(script, 0o755);
				env[`DOM_STATUS_${name.toUpperCase()}`] = script;
			}
		}
		// Node makes a socket pair for each "pipe": fd 3 works in both directions
		this.child = spawn(options.program ?? join(root, "build/dom-status-asan"), options.args ?? ["-i", "1"], {
			env,
			stdio: ["ignore", "inherit", "pipe", "pipe"],
		});
		this.device = this.child.stdio[3] as Duplex;
		this.device.on("error", () => {});
		this.device.on("data", (chunk: Buffer) => {
			this.chunks.push(chunk);
			this.rest += chunk.toString("utf8");
			const lines = this.rest.split("\n");
			this.rest = lines.pop()!;
			this.lines.push(...lines);
			this.onData(chunk);
		});
		this.child.stderr!.on("data", (chunk) => (this.stderr += chunk));
		Program.running.add(this);
		this.exited = new Promise((done) => this.child.on("close", (status) => done((this.status = status))));
	}

	send(line: string) {
		this.device.write(`${line}\n`);
	}

	/** The commands that were run instead of reboot and power-off. */
	get called(): string[] {
		const file = join(this.folder, "called");
		return existsSync(file) ? readFileSync(file, "utf8").trim().split("\n") : [];
	}

	/** Wait for a line after position `from`; resolves to its position. */
	async until(pattern: RegExp, from = 0, timeout = 8000): Promise<number> {
		for (const end = Date.now() + timeout; Date.now() < end; await wait(10)) {
			const at = this.lines.findIndex((line, i) => i >= from && pattern.test(line));
			if (at >= 0) return at;
		}
		throw new Error(`no line ${pattern}; status ${this.status}; last lines:\n${this.lines.slice(-10).join("\n")}\n${this.stderr}`);
	}

	/** What an element shows now, from the last `text` line for it. */
	text(id: string): string | undefined {
		const line = this.lines.findLast((l) => l.startsWith(`text ${id} `));
		return line?.slice(`text ${id} `.length);
	}

	async stop() {
		Program.running.delete(this);
		this.device.destroy();
		const status = await this.exited;
		rmSync(this.folder, { recursive: true, force: true });
		return status;
	}
}
