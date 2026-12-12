// Tries the Worker without Cloudflare: `node cloud/test.mjs`. A Map stands in for KV, and the
// Discord webhook is caught instead of sent.
import worker from "./worker.js";

const kv = new Map();
const SAVES = {
  async get(k, type) {
    const e = kv.get(k);
    if (!e) return null;
    return type === "json" ? JSON.parse(e.v) : e.v;
  },
  async getWithMetadata(k) {
    const e = kv.get(k);
    return e ? { value: e.v, metadata: e.metadata || null } : { value: null, metadata: null };
  },
  async put(k, v, opt = {}) { kv.set(k, { v, metadata: opt.metadata }); },
  async delete(k) { kv.delete(k); },
  async list({ prefix }) { return { keys: [...kv.keys()].filter((k) => k.startsWith(prefix)).map((name) => ({ name })) }; },
};
const told = [];
const realFetch = globalThis.fetch;
globalThis.fetch = async (url, init) => {
  if (String(url).startsWith("https://discord.test/")) { told.push(JSON.parse(init.body).content); return new Response(null, { status: 204 }); }
  return realFetch(url, init);
};
let now = Date.UTC(2026, 11, 12, 15, 0, 0);
Date.now = () => now;
const env = { SAVES, DISCORD_WEBHOOK: "https://discord.test/hook" };
const call = async (method, path, body) => {
  const waits = [];
  const r = await worker.fetch(new Request("https://x.test" + path, { method, body, headers: { "CF-Connecting-IP": "203.0.113.7" } }), env, { waitUntil: (p) => waits.push(p) });
  await Promise.all(waits);
  return r;
};
let bad = 0;
const check = (ok, what) => { if (!ok) { bad++; console.log("  FAIL " + what); } };
const A = "/0123456789ABCDEF", B = "/ZZZZZZZZZZZZZZZZ", hour = 3600000, day = 24 * hour;

let s = await (await call("GET", "/v1/status" + A)).json();
check(s.seen === false, "an unknown code is not seen");
check((await call("PUT", "/v1/save" + A, new Uint8Array(64))).status === 200, "first backup saved");
check(told.length === 1 && /first time/.test(told[0]), "the first backup tells home base once");
s = await (await call("GET", "/v1/status" + A)).json();
check(s.seen && s.first === now && s.last === now && s.backup === now && /^[0-9A-F]{6}$/.test(s.tag), "status after the first backup");
check(told[0].includes(s.tag) && !told[0].includes("0123456789ABCDEF"), "the message has the tag, never the code");
const first = now;
for (let i = 0; i < 30; i++) { now += hour; await call("GET", "/v1/ping" + A); if (i % 2) await call("PUT", "/v1/save" + A, new Uint8Array(64)); }
check(told.length === 1, "hourly check-ins say nothing more");
s = await (await call("GET", "/v1/status" + A)).json();
check(s.first === first && now - s.last < hour + 1, "first stays, last follows");
now += 2 * day; await call("GET", "/v1/ping" + A);
check(told.length === 1, "two quiet days: nothing");
now += 6 * day; await call("GET", "/v1/ping" + A);
check(told.length === 2 && /back/.test(told[1]) && /6 days/.test(told[1]), "back after six quiet days: told");
now += hour; await call("GET", "/v1/ping" + B);
check(told.length === 3 && /first time/.test(told[2]) && !told[2].includes(s.tag), "another toy, its own tag");
// a board that backed up before any of this was kept track of
kv.clear(); told.length = 0;
kv.set("save:" + [...new Uint8Array(await crypto.subtle.digest("SHA-256", new TextEncoder().encode("pocket-squatch:0123456789ABCDEF")))].map((b) => b.toString(16).padStart(2, "0")).join(""), { v: new ArrayBuffer(64), metadata: { at: now - day, bytes: 64 } });
s = await (await call("GET", "/v1/status" + A)).json();
check(s.seen && s.first === null && s.last === now - day, "an older board: its backup time is known");
delete env.DISCORD_WEBHOOK;
await call("PUT", "/v1/save" + A, new Uint8Array(64));
check(told.length === 0, "no webhook set: nothing sent, nothing breaks");
check((await call("GET", "/ping")).status === 200 && (await call("POST", "/v1/status" + A)).status === 405, "page and methods");
console.log(bad ? `${bad} failed` : "all passed");
process.exit(bad ? 1 : 0);
