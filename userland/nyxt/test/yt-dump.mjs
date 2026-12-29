// Usage: node yt-dump.mjs URL OUT.html
// Render URL in headless Chromium with the YouTube consent cookie set,
// scroll down a few times and write the rendered DOM to OUT.html.
import { spawn } from "node:child_process";
import { mkdtempSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

const [url, out] = process.argv.slice(2);
const port = 9333;
const chr = spawn("chromium", ["--headless=new", "--no-sandbox", "--disable-gpu",
  `--remote-debugging-port=${port}`, "--user-data-dir=" + mkdtempSync(join(tmpdir(), "ytdump-")),
  "--window-size=1600,1200", "about:blank"], { stdio: "ignore" });
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

let targets;
for (let i = 0; i < 50; i++) {
  try { targets = await (await fetch(`http://127.0.0.1:${port}/json`)).json(); break; }
  catch { await sleep(200); }
}
const page = targets.find((t) => t.type === "page");
const ws = new WebSocket(page.webSocketDebuggerUrl);
await new Promise((r) => ws.addEventListener("open", r));
let id = 0;
const pending = new Map();
ws.addEventListener("message", (m) => {
  const d = JSON.parse(m.data);
  if (d.id && pending.has(d.id)) { pending.get(d.id)(d.result); pending.delete(d.id); }
});
const call = (method, params = {}) => new Promise((r) => {
  const n = ++id; pending.set(n, r); ws.send(JSON.stringify({ id: n, method, params }));
});

await call("Network.enable");
await call("Network.setCookie", { name: "SOCS", value: "CAI", domain: ".youtube.com", path: "/", secure: true });
await call("Page.navigate", { url });
await sleep(10000);
for (let i = 0; i < 4; i++) {
  await call("Runtime.evaluate", { expression: "window.scrollBy(0, 3000)" });
  await sleep(2500);
}
const r = await call("Runtime.evaluate", { expression: "document.documentElement.outerHTML", returnByValue: true });
writeFileSync(out, "<!DOCTYPE html>" + r.result.value);
ws.close();
chr.kill();
process.exit(0);
