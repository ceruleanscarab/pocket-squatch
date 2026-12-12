// Cloud backups for Pocket Squatch / Pocket Pony boards: a Cloudflare Worker with one KV
// namespace (SAVES). A board's backup code is its only key: the Worker stores each save
// under a hash of the code, so nothing in KV says which board or pony it belongs to, and
// the code itself never lands anywhere but on the board and wherever its owner wrote it.
//
//   PUT /v1/save/<CODE>   body: the save (a few hundred bytes). Keeps it as the latest; with
//                         ?daily=1 (the nightly one), or if the day has none yet, also as that
//                         day's copy for a week. Boards send one about hourly and one at night.
//   GET /v1/save/<CODE>   the latest save;  ?day=YYYY-MM-DD  that day's, if still kept.
//
//   GET  /ping            a small page: type a lost board's code and press Ping.
//   POST /v1/ping/<CODE>  ask that board to call out (kept two hours); DELETE takes it back.
//   GET  /v1/ping/<CODE>  the board, about hourly: 200 "ring" (and the ping is used up) or 204.
//                         It also notes, for three hours, which home connection it called from
//                         (a hash of the address, IPv6 cut to its /64, so nothing names the house).
//   POST /v1/ping-here    no code: pings every board seen in the last three hours from the
//                         caller's own connection. A phone on IPv6 can't be matched to a board on
//                         IPv4, so the page may also send its IPv4 address ({"ip4": ...}), which is
//                         used only when the caller came over IPv6. The answer never says how many
//                         boards (if any) were found.
//
//   GET /v1/status/<CODE> whether that board has been heard from: {"seen":true,"first":ms,"last":ms,
//                         "backup":ms,"tag":"3FA9C2"} or {"seen":false}. The page's "Check on it".
//
// Home base: the first time a board is heard from at all (its first backup, right after its Wi-Fi
// is set up), and again whenever one comes back after QUIET_DAYS of silence (a gift that was set up
// at home, wrapped, and opened), the Worker posts one line to a Discord webhook, if the secret
// DISCORD_WEBHOOK is set (`npx wrangler secret put DISCORD_WEBHOOK`). The line carries the board's
// tag: six characters from the hash of its code, also shown by "Check on it", so a toy can be told
// from the others without its code going anywhere. Nothing about where it is or who has it.
// Per board, KV keeps {"first","last"} under seen:<hash>; "last" is only rewritten every few hours.
//
// <CODE> is 16 characters of Crockford base32 (0-9, A-Z without I, L, O, U): 80 random bits.

const CODE = /^\/v1\/save\/([0-9A-HJKMNP-TV-Z]{16})$/;
const PING = /^\/v1\/ping\/([0-9A-HJKMNP-TV-Z]{16})$/;
const STATUS = /^\/v1\/status\/([0-9A-HJKMNP-TV-Z]{16})$/;
const SEEN_EVERY = 3 * 60 * 60 * 1000;  // "last heard from" is rewritten at most this often
const QUIET_DAYS = 3;
const PING_TTL = 2 * 60 * 60;
const HERE_TTL = 3 * 60 * 60;

// One home connection: an IPv4 address, or an IPv6 address's /64.
function homeOf(ip) {
  if (!ip) return null;
  if (/^\d{1,3}(\.\d{1,3}){3}$/.test(ip)) return ip;
  if (!ip.includes(":")) return null;
  const [head, tail = ""] = ip.split("::");
  const a = head ? head.split(":") : [], b = tail ? tail.split(":") : [];
  const full = [...a, ...Array(Math.max(0, 8 - a.length - b.length)).fill("0"), ...b];
  return full.slice(0, 4).map((h) => parseInt(h || "0", 16).toString(16)).join(":") + "::/64";
}

async function hereKey(home) {
  const d = await crypto.subtle.digest("SHA-256", new TextEncoder().encode("pocket-squatch-home:" + home));
  return "here:" + [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, "0")).join("").slice(0, 32);
}
const MAX_BYTES = 8192;
const WEEK = 8 * 24 * 60 * 60;

async function keyFor(code) {
  const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode("pocket-squatch:" + code));
  return "save:" + [...new Uint8Array(digest)].map((b) => b.toString(16).padStart(2, "0")).join("");
}

const tagOf = (hash) => hash.slice(0, 6).toUpperCase();

async function tellHomeBase(env, text) {
  if (!env.DISCORD_WEBHOOK) return;
  try {
    await fetch(env.DISCORD_WEBHOOK, {
      method: "POST",
      headers: { "content-type": "application/json" },
      body: JSON.stringify({ content: text }),
    });
  } catch (e) {}
}

// A board was heard from (a backup or its hourly ping check). hash: its key without "save:".
async function noteSeen(env, ctx, hash) {
  const key = "seen:" + hash, now = Date.now();
  let seen = null;
  try {
    seen = await env.SAVES.get(key, "json");
  } catch (e) {}
  if (!seen || typeof seen.first !== "number") {
    await env.SAVES.put(key, JSON.stringify({ first: now, last: now }));
    ctx.waitUntil(tellHomeBase(env, `A toy just checked in for the first time. Its tag is ${tagOf(hash)}.`));
    return;
  }
  const quiet = now - seen.last;
  if (quiet < SEEN_EVERY) return;
  await env.SAVES.put(key, JSON.stringify({ first: seen.first, last: now }));
  if (quiet >= QUIET_DAYS * 86400000)
    ctx.waitUntil(tellHomeBase(env, `Toy ${tagOf(hash)} is back: it checked in after ${Math.round(quiet / 86400000)} days of quiet.`));
}

async function status(req, code, env) {
  if (req.method !== "GET") return new Response("method not allowed\n", { status: 405 });
  const key = await keyFor(code), hash = key.slice(5);
  const [seen, save] = await Promise.all([env.SAVES.get("seen:" + hash, "json"), env.SAVES.getWithMetadata(key, "arrayBuffer")]);
  const backup = save && save.metadata && typeof save.metadata.at === "number" ? save.metadata.at : null;
  const headers = { "content-type": "application/json", "cache-control": "no-store" };
  if (!seen && !backup) return new Response(JSON.stringify({ seen: false }), { headers });
  // A board that backed up before this was kept track of: its backup is all that's known.
  const first = seen ? seen.first : null, last = Math.max(seen ? seen.last : 0, backup || 0);
  return new Response(JSON.stringify({ seen: true, first, last, backup, tag: tagOf(hash) }), { headers });
}

async function ping(req, code, env, ctx) {
  const key = "ping:" + (await keyFor(code)).slice(5);
  if (req.method === "POST") {
    await env.SAVES.put(key, String(Date.now()), { expirationTtl: PING_TTL });
    return new Response("pinged\n", { headers: { "cache-control": "no-store" } });
  }
  if (req.method === "DELETE") {
    await env.SAVES.delete(key);
    return new Response("cancelled\n", { headers: { "cache-control": "no-store" } });
  }
  if (req.method === "GET") {
    const home = homeOf(req.headers.get("CF-Connecting-IP"));
    if (home) await env.SAVES.put(`${await hereKey(home)}:${key.slice(5)}`, "1", { expirationTtl: HERE_TTL });
    await noteSeen(env, ctx, key.slice(5));
    if (!(await env.SAVES.get(key))) return new Response(null, { status: 204, headers: { "cache-control": "no-store" } });
    await env.SAVES.delete(key);
    return new Response("ring\n", { headers: { "cache-control": "no-store" } });
  }
  return new Response("method not allowed\n", { status: 405 });
}

async function pingHere(req, env) {
  if (req.method !== "POST") return new Response("method not allowed\n", { status: 405 });
  const own = req.headers.get("CF-Connecting-IP") || "";
  const homes = new Set();
  const mine = homeOf(own);
  if (mine) homes.add(mine);
  if (own.includes(":")) {  // over IPv6: the board likely called over IPv4, so take the page's word for that one
    try {
      const { ip4 } = await req.json();
      if (typeof ip4 === "string" && /^\d{1,3}(\.\d{1,3}){3}$/.test(ip4)) homes.add(ip4);
    } catch (e) {}
  }
  for (const home of homes) {
    const prefix = (await hereKey(home)) + ":";
    const seen = await env.SAVES.list({ prefix, limit: 20 });
    for (const k of seen.keys)
      await env.SAVES.put("ping:" + k.name.slice(prefix.length), String(Date.now()), { expirationTtl: PING_TTL });
  }
  return new Response("sent\n", { headers: { "cache-control": "no-store" } });
}

const PAGE = `<!doctype html><html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1"><title>Find my pet</title>
<style>
body{font-family:system-ui,sans-serif;background:#f6efe2;color:#3b2a1e;margin:0;padding:24px;display:flex;justify-content:center}
main{max-width:420px;width:100%}h1{font-size:28px;margin:0 0 8px}p{line-height:1.45}
input{width:100%;box-sizing:border-box;font:600 22px ui-monospace,monospace;letter-spacing:2px;padding:14px;border:2px solid #8a6a4a;border-radius:12px;text-transform:uppercase}
button{width:100%;min-height:64px;margin-top:14px;font:700 22px system-ui,sans-serif;border:0;border-radius:14px;background:#c8902e;color:#fff;cursor:pointer}
button.quiet{background:#e8dcc6;color:#3b2a1e;font-size:18px}#msg{min-height:3em;font-weight:600}
</style></head><body><main>
<h1>Find my pet</h1>
<p>Lost your Pocket Pony or Pocket Squatch somewhere at home? Type its backup code (on the toy under
Settings &gt; Wi-Fi, and on the setup page) and press Ping.</p>
<p>The toy checks in about once an hour over your home Wi-Fi. When it hears the ping it lights up and calls
out every few seconds for five minutes, or until someone touches it.</p>
<button id="here">Ping toys on my Wi-Fi</button>
<p>No code? Join your home Wi-Fi on this phone (turn off mobile data) and press the button above: every toy
that checked in from your home in the last three hours will call out.</p>
<p>Or, with its backup code:</p>
<input id="code" placeholder="XXXX-XXXX-XXXX-XXXX" autocomplete="off" spellcheck="false" maxlength="24">
<button id="go">Ping</button><button id="stop" class="quiet">Cancel the ping</button>
<button id="check" class="quiet">Check on it</button>
<p>Check on it says when the toy was first set up and when it was last heard from.</p>
<p id="msg" role="status"></p>
<script>
const tidy=t=>{t=t.toUpperCase().replace(/[\\s-]/g,"").replace(/O/g,"0").replace(/[IL]/g,"1");return /^[0-9A-HJKMNP-TV-Z]{16}$/.test(t)?t:null};
const msg=document.getElementById("msg");
async function send(method){const c=tidy(document.getElementById("code").value);
 if(!c){msg.textContent="That doesn't look like a backup code: 16 letters and numbers.";return}
 try{const r=await fetch("/v1/ping/"+c,{method});if(!r.ok)throw 0;
  msg.textContent=method==="POST"?"Pinged! Within the hour it should start calling out. Listen for it.":"Ping cancelled."}
 catch(e){msg.textContent="Couldn't send that. Try again in a moment."}}
async function here(){msg.textContent="Sending...";let ip4=null;
 try{const r=await fetch("https://api.ipify.org?format=json");ip4=(await r.json()).ip}catch(e){}
 try{const r=await fetch("/v1/ping-here",{method:"POST",headers:{"content-type":"application/json"},body:JSON.stringify({ip4})});if(!r.ok)throw 0;
  msg.textContent="Sent! Any toy on this Wi-Fi should start calling out within the hour."}
 catch(e){msg.textContent="Couldn't send that. Try again in a moment."}}
const when=t=>{const d=new Date(t),m=Math.round((Date.now()-t)/60000);
 const ago=m<2?"just now":m<90?m+" minutes ago":m<36*60?Math.round(m/60)+" hours ago":Math.round(m/1440)+" days ago";
 return d.toLocaleString([], {dateStyle:"medium",timeStyle:"short"})+" ("+ago+")"};
async function check(){const c=tidy(document.getElementById("code").value);
 if(!c){msg.textContent="That doesn't look like a backup code: 16 letters and numbers.";return}
 try{const r=await fetch("/v1/status/"+c);if(!r.ok)throw 0;const s=await r.json();
  if(!s.seen){msg.textContent="Not heard from yet. A toy checks in once its Wi-Fi is set up.";return}
  msg.innerText=(s.first?"First set up: "+when(s.first)+"\\n":"")+"Last heard from: "+when(s.last)+"\\n"
   +(s.backup?"Last backup: "+when(s.backup)+"\\n":"")+"Tag: "+s.tag}
 catch(e){msg.textContent="Couldn't check. Try again in a moment."}}
document.getElementById("check").onclick=check;
document.getElementById("here").onclick=here;
document.getElementById("go").onclick=()=>send("POST");document.getElementById("stop").onclick=()=>send("DELETE");
</script></main></body></html>`;

export default {
  async fetch(req, env, ctx) {
    const url = new URL(req.url);
    if (url.pathname === "/ping" || url.pathname === "/ping/" || (url.pathname === "/" && url.hostname.startsWith("find.")))
      return new Response(PAGE, { headers: { "content-type": "text/html; charset=utf-8" } });
    if (url.pathname === "/v1/ping-here") return pingHere(req, env);
    const p = url.pathname.match(PING);
    if (p) return ping(req, p[1], env, ctx);
    const st = url.pathname.match(STATUS);
    if (st) return status(req, st[1], env);
    const m = url.pathname.match(CODE);
    if (!m) return new Response("not found\n", { status: 404 });
    const key = await keyFor(m[1]);

    if (req.method === "PUT") {
      const body = await req.arrayBuffer();
      if (body.byteLength < 16 || body.byteLength > MAX_BYTES) return new Response("bad size\n", { status: 413 });
      const day = new Date().toISOString().slice(0, 10);
      await env.SAVES.put(key, body, { metadata: { at: Date.now(), bytes: body.byteLength } });
      // The day's copy: the nightly one (?daily=1), or the first of the day if the night's didn't come.
      // The hourly backups only refresh the latest, which keeps the writes down.
      const dayKey = `${key}:${day}`;
      if (url.searchParams.get("daily") === "1" || !(await env.SAVES.get(dayKey, "arrayBuffer")))
        await env.SAVES.put(dayKey, body, { expirationTtl: WEEK });
      await noteSeen(env, ctx, key.slice(5));
      return new Response("saved\n");
    }

    if (req.method === "GET") {
      const day = url.searchParams.get("day");
      if (day && !/^\d{4}-\d{2}-\d{2}$/.test(day)) return new Response("bad day\n", { status: 400 });
      const save = await env.SAVES.get(day ? `${key}:${day}` : key, "arrayBuffer");
      if (!save) return new Response("no backup\n", { status: 404 });
      return new Response(save, { headers: { "content-type": "application/octet-stream", "cache-control": "no-store" } });
    }

    return new Response("method not allowed\n", { status: 405 });
  },
};
