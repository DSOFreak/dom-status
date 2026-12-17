// SPDX-License-Identifier: MIT
// node tests/screenshot.ts FILE [WIDTH HEIGHT SECONDS [CLICK...]]: look at the window on this machine's data
import { Browser } from "./browser.ts";
import { Program, wait } from "./program.ts";

const [file = "build/status.png", width = "720", height = "860", seconds = "20", ...clicks] = process.argv.slice(2);
const browser = await Browser.start(Number(width), Number(height));
const program = new Program();
await browser.connect(program);
await wait(Number(seconds) * 1000);
for (const id of clicks) {
	await browser.click(id);
	await wait(700);
}
await browser.screenshot(file);
console.log(browser.sent.filter((line) => line.startsWith("error")), browser.problems);
await program.stop();
await browser.stop();
