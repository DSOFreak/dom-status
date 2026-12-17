// SPDX-License-Identifier: MIT
// Runs the real page code of linux-domio in a headless Chromium. Chromium is
// driven through two pipes (no port, no network).
import { type ChildProcess, spawn } from "node:child_process";
import { existsSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { stripTypeScriptTypes } from "node:module";
import { tmpdir } from "node:os";
import { join } from "node:path";
import type { Readable, Writable } from "node:stream";
import { pathToFileURL } from "node:url";
import { type Program, root } from "./program.ts";

const domio = process.env.DOMIO_TS ?? join(root, "../linux-domio/page/domio.ts");
const chromium = process.env.CHROMIUM ?? "/usr/bin/chromium";

/** Why the browser tests cannot run here, or false. */
export const missing = [domio, chromium].find((file) => !existsSync(file)) ?? false;

const page = () => `<!DOCTYPE html><html lang="en"><meta charset="utf-8"><style>
html,body{margin:0;height:100%;background:linear-gradient(#0d1a2b,#33506b);overflow:hidden}
#windows{position:relative;height:100%}</style><div id="windows"></div><script type="module">
${stripTypeScriptTypes(readFileSync(domio, "utf8"))}
let connect, push;
attachDomio({ listen(port, onConnection) { connect = onConnection; } }, document.getElementById("windows"));
window.open_ = () => connect({
	readable: new ReadableStream({ start(c) { push = c; } }),
	writable: new WritableStream({ write(data) {
		fromPage(JSON.stringify(typeof data === "string" ? data : new TextDecoder().decode(data)));
	} }),
	close() { fromPage("null"); },
});
window.toPage = (base64) => push.enqueue(Uint8Array.from(atob(base64), (c) => c.charCodeAt(0)));
window.shadow = () => document.querySelector(".domio-window").shadowRoot.querySelector(".content > div").shadowRoot;
window.ready_ = true;
</script></html>`;

type Message = { id?: number; method?: string; params?: any; result?: any; error?: { message: string } };

export class Browser {
	/** What the page sent to the program. */
	readonly sent: string[] = [];
	readonly problems: string[] = [];
	private folder = mkdtempSync(join(tmpdir(), "dom-status-browser-"));
	private child: ChildProcess;
	private session = "";
	private next = 0;
	private waiting = new Map<number, (message: Message) => void>();
	private program?: Program;

	private constructor() {
		this.child = spawn(chromium, [
			"--headless", "--remote-debugging-pipe", "--no-first-run", "--disable-gpu", "--hide-scrollbars",
			`--user-data-dir=${join(this.folder, "profile")}`, "about:blank",
		], { stdio: ["ignore", "ignore", "ignore", "pipe", "pipe"] });
		let rest = "";
		(this.child.stdio[4] as Readable).setEncoding("utf8").on("data", (chunk: string) => {
			const messages = (rest + chunk).split("\0");
			rest = messages.pop()!;
			for (const message of messages) this.receive(JSON.parse(message));
		});
	}

	static async start(width: number, height: number): Promise<Browser> {
		const browser = new Browser();
		const { targetId } = await browser.call("Target.createTarget", { url: "about:blank" });
		browser.session = (await browser.call("Target.attachToTarget", { targetId, flatten: true })).sessionId;
		await browser.call("Runtime.enable");
		await browser.call("Page.enable");
		await browser.call("Runtime.addBinding", { name: "fromPage" });
		await browser.resize(width, height);
		const file = join(browser.folder, "page.html");
		writeFileSync(file, page());
		await browser.call("Page.navigate", { url: pathToFileURL(file).href });
		await browser.until("window.ready_ === true");
		return browser;
	}

	call(method: string, params: object = {}): Promise<any> {
		const id = ++this.next;
		const message = { id, method, params, ...(this.session && { sessionId: this.session }) };
		(this.child.stdio[3] as Writable).write(`${JSON.stringify(message)}\0`);
		return new Promise((done, fail) =>
			this.waiting.set(id, (m) => (m.error ? fail(new Error(`${method}: ${m.error.message}`)) : done(m.result))));
	}

	private receive(message: Message) {
		if (message.id) {
			this.waiting.get(message.id)?.(message);
			this.waiting.delete(message.id);
		} else if (message.method === "Runtime.bindingCalled") {
			const text = JSON.parse(message.params.payload) as string | null;
			if (text === null) return void this.program?.device.end();
			this.sent.push(...text.trimEnd().split("\n"));
			this.program?.device.write(text);
		} else if (message.method === "Runtime.exceptionThrown") {
			this.problems.push(message.params.exceptionDetails.exception?.description ?? "exception");
		}
	}

	/** Connect a program as if it had opened /dev/dom. */
	async connect(program: Program) {
		this.program = program;
		await this.run("open_()");
		const send = (chunk: Buffer) => this.run(`toPage("${chunk.toString("base64")}")`);
		program.onData = (chunk) => void send(chunk);
		if (program.chunks.length) void send(Buffer.concat(program.chunks));
	}

	async run(expression: string): Promise<any> {
		const { result, exceptionDetails } = await this.call("Runtime.evaluate", { expression, returnByValue: true, awaitPromise: true });
		if (exceptionDetails) throw new Error(`${expression}: ${exceptionDetails.exception?.description}`);
		return result.value;
	}

	async until(expression: string, timeout = 8000) {
		for (const end = Date.now() + timeout; Date.now() < end; await new Promise((done) => setTimeout(done, 25))) {
			if (await this.run(expression)) return;
		}
		throw new Error(`not true in time: ${expression}`);
	}

	resize(width: number, height: number) {
		return this.call("Emulation.setDeviceMetricsOverride", { width, height, deviceScaleFactor: 2, mobile: false });
	}

	/** A real mouse click in the middle of an element of the window. */
	async click(id: string, count = 1) {
		const { x, y } = await this.run(`(() => { const e = shadow().getElementById("${id}");
			e.scrollIntoView({ block: "nearest" });
			const r = e.getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; })()`);
		for (let i = 1; i <= count; i++) {
			for (const type of ["mousePressed", "mouseReleased"]) {
				await this.call("Input.dispatchMouseEvent", { type, x, y, button: "left", clickCount: i });
			}
		}
	}

	async screenshot(file: string) {
		const { data } = await this.call("Page.captureScreenshot", { format: "png" });
		writeFileSync(file, Buffer.from(data, "base64"));
	}

	async stop() {
		const exited = new Promise((done) => this.child.on("exit", done));
		this.child.kill();
		await exited;
		rmSync(this.folder, { recursive: true, force: true, maxRetries: 5 });
	}
}
