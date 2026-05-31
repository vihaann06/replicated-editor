import { test, expect, type Page } from "@playwright/test";
import { performance } from "node:perf_hooks";

async function delay(ms: number) {
  await new Promise((r) => setTimeout(r, ms));
}

async function waitConnected(page: Page) {
  await expect(page.locator("#status")).toHaveClass(/connected/, {
    timeout: 45_000,
  });
}

async function editorValue(page: Page) {
  return page.locator("#editor").inputValue();
}

/** Match app behavior: Yjs sync is driven by `input` events, not only `.value`. */
async function setEditorText(page: Page, text: string) {
  await page.locator("#editor").evaluate((el, t) => {
    const ta = el as HTMLTextAreaElement;
    ta.value = t;
    ta.dispatchEvent(new Event("input", { bubbles: true }));
  }, text);
}

async function appendEditorText(page: Page, suffix: string) {
  await page.locator("#editor").evaluate((el, s) => {
    const ta = el as HTMLTextAreaElement;
    ta.value += s;
    ta.dispatchEvent(new Event("input", { bubbles: true }));
  }, suffix);
}

async function waitEqualEditors(
  a: Page,
  b: Page,
  opts: { timeoutMs?: number; stableMs?: number } = {}
) {
  const timeoutMs = opts.timeoutMs ?? 30_000;
  const stableMs = opts.stableMs ?? 600;
  const deadline = Date.now() + timeoutMs;
  let stableSince: number | null = null;
  let last: string | null = null;

  while (Date.now() < deadline) {
    const va = await editorValue(a);
    const vb = await editorValue(b);
    if (va === vb) {
      if (stableSince === null || va !== last) {
        stableSince = Date.now();
        last = va;
      } else if (Date.now() - stableSince >= stableMs) {
        return va;
      }
    } else {
      stableSince = null;
    }
    await delay(50);
  }
  throw new Error(
    `Editors did not converge: "${await editorValue(a)}" vs "${await editorValue(b)}"`
  );
}

const EVAL_WAVES = 8;
const EVAL_WAVE_PAUSE_MS = 350;
const EVAL_TOKEN_SIZE = 96;

function waveToken(client: "A" | "B", wave: number): string {
  const body = `${client}:${wave}:`.padEnd(EVAL_TOKEN_SIZE, "x");
  return `\n<<<E2E_${body}>>>\n`;
}

test.describe("E2E full app — real Chromium, frontend/index.html, Yjs, WebSocket→Paxos", () => {
  test("Collaboration: concurrent edits from two tabs eventually match (eventual consistency)", async ({
    browser,
  }) => {
    const runStarted = performance.now();
    const phaseMs: Record<string, number> = {};
    const mark = () => performance.now();
    const phaseDone = (name: string, started: number) => {
      phaseMs[name] = performance.now() - started;
    };

    test.info().annotations.push({
      type: "success",
      description:
        "PASS when: heavier concurrent waves converge and ordered tail appends still match.",
    });

    const ctx1 = await browser.newContext();
    const ctx2 = await browser.newContext();
    const p1 = await ctx1.newPage();
    const p2 = await ctx2.newPage();

    await test.step("Open two isolated browser contexts (simulates two users)", async () => {
      const t = mark();
      await p1.goto("/frontend/index.html");
      await p2.goto("/frontend/index.html");
      phaseDone("open_contexts", t);
    });

    await test.step("Wait for WebSocket Connected — success: #status has class .connected", async () => {
      const t = mark();
      await waitConnected(p1);
      await waitConnected(p2);
      phaseDone("wait_connected", t);
    });

    await test.step("Reset doc to empty on tab A — success: tab B textarea matches (Paxos+Yjs replicated)", async () => {
      const t = mark();
      await setEditorText(p1, "");
      await waitEqualEditors(p1, p2, { timeoutMs: 25_000 });
      phaseDone("reset_empty", t);
    });

    await test.step("Ordered baseline base| from tab A — success: tab B shows base|", async () => {
      const t = mark();
      await setEditorText(p1, "base|");
      await expect(p2.locator("#editor")).toHaveValue("base|");
      phaseDone("baseline_ordered", t);
    });

    await test.step("Heavier concurrent waves — success: all wave tokens from both clients appear and converge", async () => {
      const t = mark();
      for (let w = 0; w < EVAL_WAVES; w++) {
        await Promise.all([
          appendEditorText(p1, waveToken("A", w)),
          appendEditorText(p2, waveToken("B", w)),
        ]);
        await delay(EVAL_WAVE_PAUSE_MS);
      }
      const convergeStart = mark();
      const merged = await waitEqualEditors(p1, p2, { timeoutMs: 90_000, stableMs: 1200 });
      phaseDone("post_waves_converge", convergeStart);
      for (let w = 0; w < EVAL_WAVES; w++) {
        expect(merged).toContain(`E2E_A:${w}:`);
        expect(merged).toContain(`E2E_B:${w}:`);
      }
      phaseDone("concurrent_waves_total", t);
    });

    await test.step("Ordered follow-up tail appends — success: both converge and include all tail markers", async () => {
      const t = mark();
      for (let i = 0; i < 10; i++) {
        await appendEditorText(p1, `tailA${i}|`);
      }
      for (let i = 0; i < 10; i++) {
        await appendEditorText(p2, `tailB${i}|`);
      }
      await appendEditorText(p1, "after|");
      const final = await waitEqualEditors(p1, p2);
      expect(final).toContain("after|");
      for (let i = 0; i < 10; i++) {
        expect(final).toContain(`tailA${i}|`);
        expect(final).toContain(`tailB${i}|`);
      }
      expect(await editorValue(p1)).toBe(await editorValue(p2));
      phaseDone("ordered_tail", t);

      const totalMs = performance.now() - runStarted;
      console.log(
        `[e2e-runtime] total_ms=${totalMs.toFixed(1)} final_length=${final.length} ` +
          `phases=${JSON.stringify(
            Object.fromEntries(
              Object.entries(phaseMs).map(([k, v]) => [k, Number(v.toFixed(1))])
            )
          )}`
      );
    });

    console.log(
      "PASS: Collaboration — heavier waves converged and ordered tail matched."
    );

    await ctx1.close();
    await ctx2.close();
  });

  test("Presence: server-driven collaborator count in header (2 WebSocket clients)", async ({
    browser,
  }) => {
    test.info().annotations.push({
      type: "success",
      description:
        "PASS when: each tab’s #presenceLabel shows “2 active” after both connect (presence JSON from server).",
    });

    const ctx1 = await browser.newContext();
    const ctx2 = await browser.newContext();
    const p1 = await ctx1.newPage();
    const p2 = await ctx2.newPage();

    await test.step("Open app in two contexts and wait for WS connected", async () => {
      await p1.goto("/frontend/index.html");
      await p2.goto("/frontend/index.html");
      await waitConnected(p1);
      await waitConnected(p2);
    });

    await test.step("Success: both pages show “2 active” in #presenceLabel", async () => {
      await expect(p1.locator("#presenceLabel")).toContainText("2 active", {
        timeout: 15_000,
      });
      await expect(p2.locator("#presenceLabel")).toContainText("2 active", {
        timeout: 15_000,
      });
    });

    console.log(
      "PASS: Presence — both tabs report 2 active collaborators (WebSocket hub + presence broadcast)."
    );

    await ctx1.close();
    await ctx2.close();
  });
});
