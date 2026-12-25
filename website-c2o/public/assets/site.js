// getc2o.com: the site's only script. Every page reads fully without it; it
// adds the search dialog, copy buttons on code, the docs menu button on small
// screens, the "On this page" highlight and, on /panic, the report decoder. Loaded in <head> so the "js" class
// is set before the first paint; the rest waits for the DOM.
// The CSP allows scripts and fetches from this site only (src/http.ts).
document.documentElement.classList.add("js");

(() => {
	const make = (tag, className, text) => {
		const node = document.createElement(tag);
		if (className) node.className = className;
		if (text !== undefined) node.textContent = text;
		return node;
	};

	function search() {
		const dialog = document.getElementById("_search");
		const button = document.querySelector(".search-button");
		if (!dialog || !button || typeof dialog.showModal !== "function") return;
		const input = dialog.querySelector("#_search-input");
		const status = dialog.querySelector("#_search-status");
		const list = dialog.querySelector("#_search-results");
		const apple = /Mac|iPhone|iPad/.test(navigator.userAgent);
		button.querySelector("kbd").textContent = apple ? "⌘K" : "Ctrl K";
		button.setAttribute("aria-keyshortcuts", apple ? "Meta+K" : "Control+K");

		let loading = null;
		const load = () =>
			(loading ??= Promise.all([
				import("/assets/search.mjs"),
				fetch("/search.json").then((r) => {
					if (!r.ok) throw new Error(`search.json: ${r.status}`);
					return r.json();
				}),
			]).then(([api, entries]) => ({ api, items: api.prepare(entries) })));

		const show = ({ api, items }) => {
			const query = input.value;
			list.replaceChildren();
			if (query.trim() === "") {
				status.textContent = "";
				return;
			}
			const results = api.search(items, query, 12);
			status.textContent =
				results.length === 0 ? `Nothing found for “${query.trim()}”.` : `${results.length} result${results.length === 1 ? "" : "s"}`;
			for (const { entry, terms } of results) {
				const link = make("a");
				link.href = entry.u;
				link.append(make("span", "result-where", entry.h ? `${entry.t} › ${entry.h}` : entry.t));
				const { before, match, after } = api.snippet(entry.x, terms, 150);
				if (before || match) {
					const text = make("span", "result-text", before);
					if (match) text.append(make("mark", "", match), after);
					link.append(text);
				}
				const item = make("li");
				item.append(link);
				list.append(item);
			}
		};
		const failed = () => {
			loading = null;
			status.textContent = "Search could not load. Check the connection and try again.";
		};
		const refresh = () => load().then(show, failed);

		const open = () => {
			if (dialog.open) return;
			dialog.showModal();
			input.select();
			refresh();
		};
		button.addEventListener("click", open);
		input.addEventListener("input", refresh);
		dialog.querySelector(".search-close").addEventListener("click", () => dialog.close());
		// A click on the dark area around the box closes it; a text selection
		// dragged out of the box doesn't.
		let downOnBackdrop = false;
		dialog.addEventListener("pointerdown", (event) => {
			downOnBackdrop = event.target === dialog;
		});
		dialog.addEventListener("click", (event) => {
			if (event.target === dialog && downOnBackdrop) dialog.close();
		});
		// Same-page results only change the hash, so close the dialog ourselves.
		list.addEventListener("click", (event) => {
			if (event.target.closest("a")) dialog.close();
		});
		// Ctrl+K / Cmd+K opens it. No single-key shortcut (WCAG 2.1.4).
		document.addEventListener("keydown", (event) => {
			if ((event.metaKey || event.ctrlKey) && !event.altKey && !event.shiftKey && event.key.toLowerCase() === "k") {
				event.preventDefault();
				if (dialog.open) dialog.close();
				else open();
			}
		});
		// The button shows only once search is wired up (style.css).
		document.documentElement.classList.add("has-search");
		dialog.addEventListener("keydown", (event) => {
			const links = [...list.querySelectorAll("a")];
			const at = links.indexOf(document.activeElement);
			if (event.key === "ArrowDown" && links.length) {
				event.preventDefault();
				links[Math.min(at + 1, links.length - 1)].focus();
			} else if (event.key === "ArrowUp" && links.length) {
				event.preventDefault();
				if (at <= 0) input.focus();
				else links[at - 1].focus();
			} else if (event.key === "Enter" && document.activeElement === input && links[0]) {
				event.preventDefault();
				links[0].click();
			}
		});
	}

	function copyButtons() {
		if (!navigator.clipboard || !window.isSecureContext) return;
		// Not on the boot log: nobody needs to copy it, and the button would cover it.
		for (const pre of document.querySelectorAll("main pre:not(.no-copy)")) {
			const block = make("div", "code-block");
			pre.before(block);
			const button = make("button", "copy", "Copy");
			button.type = "button";
			button.setAttribute("aria-label", "Copy this code");
			const note = make("span", "visually-hidden");
			note.setAttribute("role", "status");
			let timer = 0;
			button.addEventListener("click", async () => {
				try {
					await navigator.clipboard.writeText((pre.querySelector("code") ?? pre).textContent);
					button.textContent = "Copied";
					note.textContent = "Copied to the clipboard";
				} catch {
					button.textContent = "Copy failed";
					note.textContent = "Could not copy. Select the text and copy it by hand.";
				}
				clearTimeout(timer);
				timer = setTimeout(() => {
					button.textContent = "Copy";
					note.textContent = "";
				}, 1800);
			});
			block.append(pre, button, note);
		}
	}

	function docsMenu() {
		const button = document.querySelector(".side-toggle");
		const side = button?.closest(".docs-side");
		if (!side) return;
		button.addEventListener("click", () => {
			const open = button.getAttribute("aria-expanded") !== "true";
			button.setAttribute("aria-expanded", String(open));
			side.classList.toggle("open", open);
		});
	}

	// Marks the section being read in the "On this page" list.
	function contentsHighlight() {
		const links = [...document.querySelectorAll('.toc a[href^="#"]')];
		const heads = links.map((a) => document.getElementById(decodeURIComponent(a.hash.slice(1))));
		if (links.length === 0 || heads.includes(null)) return;
		let queued = false;
		const update = () => {
			queued = false;
			const line = Math.min(window.innerHeight * 0.3, 240);
			let current = 0;
			heads.forEach((head, i) => {
				if (head.getBoundingClientRect().top <= line) current = i;
			});
			links.forEach((link, i) => {
				if (i === current) link.setAttribute("aria-current", "location");
				else link.removeAttribute("aria-current");
			});
		};
		const schedule = () => {
			if (!queued) {
				queued = true;
				requestAnimationFrame(update);
			}
		};
		addEventListener("scroll", schedule, { passive: true });
		addEventListener("resize", schedule, { passive: true });
		update();
	}

	// The roadmap schematic: pointing at a part (or tabbing to it) lights what it
	// is built on and what comes right after it; a button stops the motion.
	function schematic() {
		const figure = document.querySelector(".schematic");
		if (!figure) return;
		const pause = figure.querySelector(".s-pause");
		pause.addEventListener("click", () => {
			const still = figure.classList.toggle("still");
			pause.setAttribute("aria-pressed", String(still));
		});
		for (const map of figure.querySelectorAll(".s-map")) {
			const links = [...map.querySelectorAll("[data-from]")];
			const parts = [...map.querySelectorAll("[data-node]")];
			const light = (id) => {
				const lit = new Set([id]);
				for (const link of links) if (link.dataset.from === id) lit.add(link.dataset.to);
				// Walk back to the start; the kernel bus stands for the whole kernel.
				const queue = [id];
				while (queue.length) {
					const to = queue.pop();
					for (const link of links) {
						const from = link.dataset.from;
						if (link.dataset.to === to && !lit.has(from)) {
							lit.add(from);
							queue.push(from);
						}
					}
				}
				if (lit.has("bus")) for (const part of parts) if (/^k\d/.test(part.dataset.node)) lit.add(part.dataset.node);
				map.classList.add("picking");
				for (const part of parts) part.classList.toggle("lit", lit.has(part.dataset.node));
				for (const link of links) link.classList.toggle("lit", lit.has(link.dataset.from) && lit.has(link.dataset.to));
			};
			const clear = () => map.classList.remove("picking");
			for (const part of parts) {
				part.addEventListener("pointerenter", () => light(part.dataset.node));
				part.addEventListener("pointerleave", clear);
				part.addEventListener("focus", () => light(part.dataset.node));
				part.addEventListener("blur", clear);
			}
		}
	}

	// /panic: the decoder runs only on that page (panic.mjs never sends anything).
	function panicPage() {
		if (!document.getElementById("_panic")) return;
		import("/assets/panic.mjs").then(
			(panic) => panic.start(document, window),
			() => {
				const target = document.getElementById("_panic-report");
				if (target) target.textContent = "The decoder could not load. Reload the page to try again.";
			},
		);
	}

	const start = () => {
		search();
		copyButtons();
		docsMenu();
		contentsHighlight();
		panicPage();
		schematic();
	};
	if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", start);
	else start();
})();
