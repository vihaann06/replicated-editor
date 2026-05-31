import { test, expect, type Browser, type BrowserContext, type Page } from "@playwright/test";

/** Default 25 tabs; override with STRESS_CLIENTS (clamped 5–30). */

function clientCount(): number {
  const raw = process.env.STRESS_CLIENTS;
  if (raw === undefined || raw === "") {
    return 25;
  }
  const n = Number.parseInt(raw, 10);
  if (!Number.isFinite(n)) {
    return 25;
  }
  return Math.min(30, Math.max(5, n));
}

const CLIENTS = clientCount();

const STRESS_WAVES = 5;
const STRESS_WAVE_PAUSE_MS = 1200;

async function delay(ms: number) {
  await new Promise((r) => setTimeout(r, ms));
}

async function waitConnected(page: Page) {
  await expect(page.locator("#status")).toHaveClass(/connected/, {
    timeout: 120_000,
  });
}

async function editorValue(page: Page) {
  return page.locator("#editor").inputValue();
}

/** Mutate Y.Text directly so the textarea cannot lag ytext under load (DOM diff would mis-emit ops). */
async function setEditorText(page: Page, text: string) {
  await page.evaluate((t) => {
    const stub = (
      window as unknown as {
        __editorStub: {
          ydoc: { transact: (fn: () => void, origin: string) => void };
          ytext: { length: number; delete: (pos: number, n: number) => void; insert: (pos: number, s: string) => void };
        };
      }
    ).__editorStub;
    stub.ydoc.transact(() => {
      const n = stub.ytext.length;
      if (n > 0) stub.ytext.delete(0, n);
      if (t.length > 0) stub.ytext.insert(0, t);
    }, "textarea-input");
    const ta = document.getElementById("editor") as HTMLTextAreaElement;
    ta.value = stub.ytext.toString();
  }, text);
}

async function appendEditorText(page: Page, suffix: string) {
  await page.evaluate((s) => {
    const stub = (
      window as unknown as {
        __editorStub: {
          ydoc: { transact: (fn: () => void, origin: string) => void };
          ytext: { length: number; insert: (pos: number, t: string) => void; toString: () => string };
        };
      }
    ).__editorStub;
    stub.ydoc.transact(() => {
      stub.ytext.insert(stub.ytext.length, s);
    }, "textarea-input");
    const ta = document.getElementById("editor") as HTMLTextAreaElement;
    ta.value = stub.ytext.toString();
  }, suffix);
}

/** Unique token per client per wave (size drives Yjs / Paxos frame cost). */
function waveToken(clientIdx: number, wave: number): string {
  const body = `${clientIdx}:${wave}:`.padEnd(120, "x");
  return `\n<<<STRESS_${body}>>>\n`;
}

/** Lower bound on merged textarea length (plain-text); Yjs state is ~per-append tokens. */
function minExpectedMergedLength(): number {
  const perAppend = waveToken(0, 0).length;
  return Math.floor(CLIENTS * STRESS_WAVES * perAppend * 0.88);
}

async function waitAllEditorsEqual(
  pages: Page[],
  opts: { timeoutMs: number; stableMs: number; phase?: string }
): Promise<string> {
  const { timeoutMs, stableMs, phase = "converge" } = opts;
  const deadline = Date.now() + timeoutMs;
  const started = Date.now();
  let lastHash: string | null = null;
  let stableSince: number | null = null;
  let lastHeartbeat = started;

  while (Date.now() < deadline) {
    const values = await Promise.all(pages.map((p) => editorValue(p)));
    const first = values[0];
    const allSame = values.every((v) => v === first);
    const now = Date.now();
    if (now - lastHeartbeat >= 10_000) {
      const lens = values.map((s) => s.length);
      const minL = Math.min(...lens);
      const maxL = Math.max(...lens);
      const elapsedS = Math.floor((now - started) / 1000);
      console.log(
        `[stress] ${phase}: ${elapsedS}s / ${Math.floor(timeoutMs / 1000)}s — ` +
          `${allSame ? "all match" : "DIFFERENT"} len min=${minL} max=${maxL} ` +
          `(stable need ${stableMs}ms)`
      );
      lastHeartbeat = now;
    }
    if (allSame) {
      const h = `${first.length}:${first.slice(0, 40)}`;
      if (h !== lastHash) {
        lastHash = h;
        stableSince = Date.now();
      } else if (stableSince !== null && Date.now() - stableSince >= stableMs) {
        console.log(
          `[stress] ${phase}: ok after ${Math.floor((Date.now() - started) / 1000)}s, len=${first.length}`
        );
        return first;
      }
    } else {
      lastHash = null;
      stableSince = null;
    }
    await delay(200);
  }

  const finalVals = await Promise.all(pages.map((p) => editorValue(p)));
  const lens = finalVals.map((s) => s.length).join(",");
  throw new Error(
    `Editors did not converge within ${timeoutMs}ms. Lengths: [${lens}]`
  );
}

async function openManyClients(browser: Browser): Promise<{
  context: BrowserContext;
  pages: Page[];
}> {
  const context = await browser.newContext();
  const pages: Page[] = [];
  for (let i = 0; i < CLIENTS; i++) {
    pages.push(await context.newPage());
  }
  const batch = 8;
  for (let i = 0; i < pages.length; i += batch) {
    await Promise.all(
      pages
        .slice(i, i + batch)
        .map((p) => p.goto("/frontend/index.html", { waitUntil: "domcontentloaded" }))
    );
  }
  await Promise.all(pages.map((p) => waitConnected(p)));
  return { context, pages };
}

test.describe("Stress — many tabs, long concurrent writes (manual leader-fault window)", () => {
  test(`Collaboration: ${CLIENTS} clients, sustained concurrent appends, eventual global match`, async ({
    browser,
  }) => {
    test.setTimeout(22 * 60 * 1000);

    test.info().annotations.push({
      type: "note",
      description:
        `Default 25 tabs: ${CLIENTS} clients, ${STRESS_WAVES} waves, ${STRESS_WAVE_PAUSE_MS}ms pause. ` +
        "Tune STRESS_CLIENTS or constants in this file for lighter/heavier runs.",
    });

    let context: BrowserContext | null = null;
    try {
      const opened = await openManyClients(browser);
      context = opened.context;
      const pages = opened.pages;

      await test.step(`Reset doc from client 0 — all ${CLIENTS} editors match empty`, async () => {
        await setEditorText(pages[0], "");
        await waitAllEditorsEqual(pages, {
          timeoutMs: 300_000,
          stableMs: 2500,
          phase: "reset empty",
        });
      });

      await test.step(
        "Sustained concurrent waves — window for manual leader failure",
        async () => {
          for (let w = 0; w < STRESS_WAVES; w++) {
            await Promise.all(
              pages.map((p, i) => appendEditorText(p, waveToken(i, w)))
            );
            console.log(
              `[stress] wave ${w + 1}/${STRESS_WAVES} — ${CLIENTS} concurrent appends`
            );
            await delay(STRESS_WAVE_PAUSE_MS);
          }
        }
      );

      await test.step("All editors identical and stable after load", async () => {
        console.log(
          `[stress] waves done — waiting for all ${CLIENTS} editors to match ` +
            "(up to 360s, heartbeat every 10s)…"
        );
        const merged = await waitAllEditorsEqual(pages, {
          timeoutMs: 360_000,
          stableMs: 3000,
          phase: "post-waves",
        });
        expect(merged.length).toBeGreaterThan(minExpectedMergedLength());
        for (const token of [
          "STRESS_0:0:",
          "STRESS_1:1:",
          `STRESS_0:${STRESS_WAVES - 1}:`,
          `STRESS_${CLIENTS - 1}:`,
        ]) {
          expect(merged).toContain(token);
        }
      });

      console.log(
        `PASS: Stress — ${CLIENTS} clients converged; doc length ${(await editorValue(pages[0])).length}`
      );
    } finally {
      if (context) {
        await context.close();
      }
    }
  });
});
