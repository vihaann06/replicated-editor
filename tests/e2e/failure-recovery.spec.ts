import path from "node:path";
import { fileURLToPath } from "node:url";
import net from "node:net";
import { spawn, type ChildProcess } from "node:child_process";
import { test, expect, type Page } from "@playwright/test";

type RunConfig = {
  name: string;
  args: string[];
  killWholeProcess: boolean;
};

type RunResult = {
  configuration: string;
  downtimeMs: number | null;
  blobsLost: number;
  recovered: boolean;
};

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const pset4Root = path.join(__dirname, "..", "..");
const buildDir = path.join(pset4Root, "build");
const serverBin = path.join(buildDir, "pt-paxos");

const CONFIGS: RunConfig[] = [
  { name: "Baseline", args: ["--no-consensus"], killWholeProcess: true },
  { name: "Paxos-3", args: ["--websocket", "-S", "1", "-n", "3", "-f", "1"], killWholeProcess: false },
  { name: "Paxos-5", args: ["--websocket", "-S", "1", "-n", "5", "-f", "1"], killWholeProcess: false },
  { name: "Paxos-7", args: ["--websocket", "-S", "1", "-n", "7", "-f", "1"], killWholeProcess: false },
];

async function delay(ms: number) {
  await new Promise((r) => setTimeout(r, ms));
}

async function waitConnected(page: Page) {
  await expect(page.locator("#status")).toHaveClass(/connected/, {
    timeout: 45_000,
  });
}

async function waitForPortToBeFree(port: number, timeoutMs: number): Promise<void> {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    const inUse = await new Promise<boolean>((resolve) => {
      const s = net.createServer();
      s.once("error", () => resolve(true));
      s.once("listening", () => s.close(() => resolve(false)));
      s.listen(port, "127.0.0.1");
    });
    if (!inUse) return;
    await delay(100);
  }
  throw new Error(`Port ${port} is still in use.`);
}

async function startServer(cfg: RunConfig): Promise<ChildProcess> {
  await waitForPortToBeFree(5050, 5_000);
  const child = spawn(serverBin, cfg.args, {
    cwd: buildDir,
    stdio: ["ignore", "pipe", "pipe"],
  });

  await new Promise<void>((resolve, reject) => {
    let done = false;
    let output = "";

    const timeout = setTimeout(() => {
      if (done) return;
      done = true;
      cleanup();
      reject(new Error(`Timed out waiting for startup (${cfg.name}).\n${output || "<none>"}`));
    }, 20_000);

    const probe = setInterval(() => {
      const sock = net.createConnection({ host: "127.0.0.1", port: 5050 });
      sock.setTimeout(200);
      sock.once("connect", () => {
        sock.destroy();
        if (done) return;
        done = true;
        cleanup();
        resolve();
      });
      sock.once("timeout", () => sock.destroy());
      sock.once("error", () => sock.destroy());
    }, 100);

    const onData = (buf: Buffer) => {
      output = (output + buf.toString("utf8")).slice(-4096);
      if (
        output.includes("WebSocket listening on") ||
        output.includes("WebSocket relay listening on")
      ) {
        if (done) return;
        done = true;
        cleanup();
        resolve();
      }
    };

    const onExit = (code: number | null, signal: NodeJS.Signals | null) => {
      if (done) return;
      done = true;
      cleanup();
      reject(
        new Error(
          `Server exited before startup (${cfg.name}): code=${String(code)} signal=${String(signal)}\n${output || "<none>"}`
        )
      );
    };

    const cleanup = () => {
      clearTimeout(timeout);
      clearInterval(probe);
      child.stdout?.off("data", onData);
      child.stderr?.off("data", onData);
      child.off("exit", onExit);
    };

    child.stdout?.on("data", onData);
    child.stderr?.on("data", onData);
    child.on("exit", onExit);
  });

  return child;
}

async function stopServer(child: ChildProcess): Promise<void> {
  if (child.exitCode !== null) return;
  child.kill("SIGKILL");
  await new Promise<void>((resolve) => {
    child.once("exit", () => resolve());
    setTimeout(() => resolve(), 2_000);
  });
  await waitForPortToBeFree(5050, 5_000);
}

test("Failure-recovery availability under leader/process failure", async ({ browser }) => {
  const rows: RunResult[] = [];

  for (const cfg of CONFIGS) {
    const server = await startServer(cfg);
    const context = await browser.newContext();
    const page = await context.newPage();

    try {
      await page.goto("/frontend/index.html");
      await waitConnected(page);

      await page.evaluate(() => {
        const WS_URL = "ws://127.0.0.1:5050";
        const BLOB_BYTES = 17;
        const state = {
          sendSeq: 0,
          sentTimes: {} as Record<number, number>,
          ackedTimes: {} as Record<number, number>,
          recvTimes: [] as number[],
          killAt: null as number | null,
          lastRecvBeforeKill: null as number | null,
          firstRecvAfterKill: null as number | null,
          socket: null as WebSocket | null,
          onRecv: null as ((ev: MessageEvent) => void) | null,
          timer: null as number | null,
        };

        (window as unknown as { __failEval: typeof state }).__failEval = state;

        const onRecv = (ev: MessageEvent) => {
          try {
            if (!(ev.data instanceof ArrayBuffer)) return;
            if (ev.data.byteLength < 4) return;
            const seq = new DataView(ev.data).getUint32(0, false); // big-endian
            const now = performance.now();
            state.ackedTimes[seq] = now;
            state.recvTimes.push(now);
            if (state.killAt === null) {
              state.lastRecvBeforeKill = now;
            } else if (state.firstRecvAfterKill === null && now > state.killAt) {
              state.firstRecvAfterKill = now;
            }
          } catch {
            // Ignore non-eval messages.
          }
        };

        const stub = (window as unknown as { __editorStub?: { getSocket?: () => WebSocket | null } })
          .__editorStub;
        const existingSocket = stub?.getSocket?.() ?? null;
        state.socket = existingSocket;
        if (existingSocket) {
          existingSocket.binaryType = "arraybuffer";
          state.onRecv = onRecv;
          existingSocket.addEventListener("message", onRecv);
        }
      });
      const wsDebug = await page.evaluate(() => {
        const st = (window as unknown as { __failEval: any }).__failEval;
        return {
          sharedReadyState: st.socket?.readyState,
          sharedUrl: st.socket?.url,
        };
      });
      console.log(`[debug ${cfg.name}] shared WebSocket state after hookup:`, wsDebug);
      await page.evaluate(() => {
        const BLOB_BYTES = 17;
        const st = (window as unknown as { __failEval: any }).__failEval;
        st.timer = window.setInterval(() => {
          if (!st.socket || st.socket.readyState !== WebSocket.OPEN) return;
          const seq = st.sendSeq++;
          st.sentTimes[seq] = performance.now();
          const blob = new Uint8Array(BLOB_BYTES);
          new DataView(blob.buffer).setUint32(0, seq, false); // big-endian seq prefix
          st.socket.send(blob);
        }, 100);
      });
      await page.waitForFunction(
        () =>
          Object.keys((window as unknown as { __failEval: { sentTimes: Record<number, number> } }).__failEval.sentTimes)
            .length > 0,
        undefined,
        { timeout: 5_000 }
      );

      // 500ms startup-noise warmup before measurement.
      await delay(500);
      // 2s of continuous edits before failure injection.
      await delay(2_000);
      await page.evaluate(() => {
        const st = (window as unknown as { __failEval: any }).__failEval;
        st.killAt = performance.now();
      });
      if (cfg.killWholeProcess) {
        await stopServer(server);
      }

      // Observe long enough for -f 1 failure schedule (5s..30s after start).
      await delay(35_000);
      const summary = await page.evaluate(() => {
        const st = (window as unknown as { __failEval: any }).__failEval;
        if (st.timer !== null) window.clearInterval(st.timer);
        if (st.socket && st.onRecv) {
          st.socket.removeEventListener("message", st.onRecv);
        }

        if (st.killAt === null) {
          return { recovered: false, downtimeMs: null, blobsLost: 0 };
        }

        const post = (st.recvTimes as number[]).filter((t) => t >= st.killAt);
        if (post.length === 0) {
          // Baseline after SIGKILL: no messages ever resume.
          let lostAll = 0;
          for (const [k, sentAt] of Object.entries(st.sentTimes) as [string, number][]) {
            const seq = Number(k);
            if (sentAt >= st.killAt && st.ackedTimes[seq] === undefined) {
              lostAll += 1;
            }
          }
          return { recovered: false, downtimeMs: null, blobsLost: lostAll };
        }

        // Downtime proxy: largest observed receive gap after failure injection.
        let maxGap = 0;
        let gapStart = st.killAt;
        let gapEnd = post[0];
        let prev = st.killAt;
        for (const t of post) {
          const gap = t - prev;
          if (gap > maxGap) {
            maxGap = gap;
            gapStart = prev;
            gapEnd = t;
          }
          prev = t;
        }

        let lost = 0;
        for (const [k, sentAt] of Object.entries(st.sentTimes) as [string, number][]) {
          const seq = Number(k);
          if (sentAt >= gapStart && sentAt <= gapEnd && st.ackedTimes[seq] === undefined) {
            lost += 1;
          }
        }
        return { recovered: true, downtimeMs: maxGap, blobsLost: lost };
      });

      rows.push({
        configuration: cfg.name,
        downtimeMs: summary.downtimeMs,
        blobsLost: summary.blobsLost,
        recovered: summary.recovered,
      });
    } finally {
      await context.close();
      await stopServer(server);
    }
  }

  const lines = [
    "| Configuration | Downtime (ms) | Blobs Lost | Recovered |",
    "|---------------|---------------|------------|-----------|",
    ...rows.map((r) => {
      const d = r.downtimeMs === null ? "∞" : `${r.downtimeMs.toFixed(1)}ms`;
      return `| ${r.configuration} | ${d} | ${r.blobsLost} | ${r.recovered ? "Yes" : "No"} |`;
    }),
  ];
  console.log(lines.join("\n"));
});
