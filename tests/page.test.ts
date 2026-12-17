// SPDX-License-Identifier: MIT
// The program together with the real page code of linux-domio in Chromium.
import assert from "node:assert/strict";
import { join } from "node:path";
import { test } from "node:test";
import { Browser, missing } from "./browser.ts";
import { Program, root, wait } from "./program.ts";

const env = { DOM_STATUS_PROC: join(root, "tests/data/guest") };
const skip = missing && `${missing} is missing`;

test("the page accepts every line and its controls work", { skip }, async () => {
	const browser = await Browser.start(1000, 800);
	const program = new Program({ env });
	try {
		await browser.connect(program);
		await browser.until('shadow().getElementById("tasks")?.textContent === "3"');
		assert.equal(await browser.run('shadow().getElementById("interval").value'), "1");
		assert.equal(await browser.run('shadow().querySelector("svg").namespaceURI'), "http://www.w3.org/2000/svg");
		await browser.until('shadow().getElementById("memory-line").getTotalLength() > 3');

		await browser.click("pause");
		await browser.until('shadow().getElementById("pause").textContent === "Resume"');
		await browser.click("pause");
		await browser.until('shadow().getElementById("pause").textContent === "Pause"');

		// Choose another interval as a user does: focus and arrow key
		await browser.run('shadow().getElementById("interval").focus()');
		for (const type of ["keyDown", "keyUp"]) {
			await browser.call("Input.dispatchKeyEvent", { type, key: "ArrowDown", code: "ArrowDown", windowsVirtualKeyCode: 40 });
		}
		await browser.until('shadow().getElementById("cpu-from").textContent === "2 min ago"');

		// A fast double click on either button must not confirm, nor later clicks there
		for (const button of ["reboot", "poweroff"]) {
			const spot = await browser.run(`(() => { const r = shadow().getElementById("${button}").getBoundingClientRect(); return { x: r.x + r.width / 2, y: r.y + r.height / 2 }; })()`);
			await browser.click(button, 2);
			await browser.until('!!shadow().getElementById("ask-yes")');
			await wait(600);
			assert.equal(await browser.run(`(() => { let e = document.elementFromPoint(${spot.x}, ${spot.y}); while (e?.shadowRoot) { const n = e.shadowRoot.elementFromPoint(${spot.x}, ${spot.y}); if (n === e || !n) break; e = n; } return e?.closest("button")?.id ?? ""; })()`), "");
			assert.deepEqual(program.called, []);
			await browser.click("ask-no");
			await browser.until('!shadow().getElementById("ask")');
		}

		await browser.click("reboot");
		await browser.until('!!shadow().getElementById("ask-yes")');
		await wait(600);
		await browser.click("ask-yes");
		await browser.until('/rebooting/.test(shadow().getElementById("ask-text").textContent)');
		for (let i = 0; i < 50 && !program.called.length; i++) await wait(20);
		assert.deepEqual(program.called, ["reboot"]);

		assert.deepEqual(browser.sent.filter((line) => line.startsWith("error")), []);
		assert.deepEqual(browser.problems, []);

		await browser.run('document.querySelector(".domio-window").shadowRoot.querySelector("button").click()');
		assert.equal(await program.exited, 0);
		assert.equal(program.stderr, "");
	} finally {
		await program.stop();
		await browser.stop();
	}
});

test("usable on a phone", { skip }, async () => {
	const browser = await Browser.start(390, 800);
	const program = new Program({ env });
	try {
		await browser.connect(program);
		await browser.until('shadow().getElementById("tasks")?.textContent === "3"');
		const layout = await browser.run(`(() => {
			const all = [...shadow().querySelectorAll("#app *")];
			const app = shadow().getElementById("app").getBoundingClientRect();
			return {
				outside: all.filter((e) => !e.closest("svg") && !e.closest("select") && e.getBoundingClientRect().right > app.right + 1).map((e) => e.id),
				cut: all.filter((e) => /^(TD|TH)$/.test(e.tagName) && e.scrollWidth > e.clientWidth).map((e) => e.id),
				small: all.filter((e) => /^(BUTTON|SELECT)$/.test(e.tagName) && e.getBoundingClientRect().height < 44).map((e) => e.id),
				wide: app.right <= innerWidth,
			};
		})()`);
		assert.deepEqual(layout, { outside: [], cut: [], small: [], wide: true });
	} finally {
		await program.stop();
		await browser.stop();
	}
});
