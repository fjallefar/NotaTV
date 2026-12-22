// NotaTV anonymous usage stats (STATUS 121).
//
// POST /ping        body {"v":"1.0.26"}  -> counts one ping for (today, version)
// POST /report      body {"v","model","up","desc","log"} -> a problem report (STATUS 123), answers {"id":N}
// GET  /            dashboard (HTTP Basic auth, password = secret DASH_KEY)
// GET  /api/stats   JSON for the dashboard (same auth)
// GET  /api/reports, GET /api/reports/<id>, POST /api/reports/<id>/status {"status":"done"|"new"} (same auth;
//                   the POST also needs the header X-NotaTV: 1, so another site cannot send it with the saved login)
//
// Nothing about the box is stored: no IP, no id. The IP is only held in
// memory for a few pings per isolate as a light flood guard.

import DASHBOARD from "./dashboard.html";

const VERSION_RE = /^\d{1,3}\.\d{1,3}\.\d{1,4}(-[a-z0-9]{1,12})?$/;
const PER_IP_PER_DAY = 5;
const REPORTS_PER_IP_PER_DAY = 3;
const REPORTS_PER_DAY = 300; // all boxes together: protects the database
const REPORT_MAX = 72000;    // bytes in the request
const seen = new Map(); // "day|ip" -> count, lives only as long as the isolate
const seenReports = new Map();

const today = () => new Date().toISOString().slice(0, 10);

function floodGuard(ip) {
  const day = today();
  if (seen.size > 5000) seen.clear();
  const key = day + "|" + ip;
  const n = (seen.get(key) || 0) + 1;
  seen.set(key, n);
  return n <= PER_IP_PER_DAY;
}

// The body as text, or null when it is longer than max bytes. Counted while it is read: a chunked request has no
// Content-Length, so the header alone says nothing.
async function bodyText(req, max) {
  if (Number(req.headers.get("content-length") || 0) > max) return null;
  if (!req.body) return "";
  const reader = req.body.getReader(), parts = [];
  let n = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    n += value.byteLength;
    if (n > max) {
      await reader.cancel();
      return null;
    }
    parts.push(value);
  }
  return new Blob(parts).text();
}

async function ping(req, env) {
  const body = await bodyText(req, 200);
  if (body === null) return new Response("too large", { status: 413 });
  let v;
  try {
    v = JSON.parse(body).v;
  } catch {
    return new Response("bad json", { status: 400 });
  }
  if (typeof v !== "string" || !VERSION_RE.test(v))
    return new Response("bad version", { status: 400 });
  if (!floodGuard(req.headers.get("cf-connecting-ip") || "?"))
    return new Response(null, { status: 204 });
  await env.DB.prepare(
    "INSERT INTO pings (day, version, n) VALUES (?1, ?2, 1) " +
      "ON CONFLICT (day, version) DO UPDATE SET n = n + 1"
  )
    .bind(today(), v)
    .run();
  return new Response(null, { status: 204 });
}

async function report(req, env) {
  const body = await bodyText(req, REPORT_MAX);
  if (body === null) return new Response("too large", { status: 413 });
  let j;
  try {
    j = JSON.parse(body);
  } catch {
    return new Response("bad json", { status: 400 });
  }
  const str = (v, max) => (typeof v === "string" ? v.slice(0, max) : "");
  const v = j && j.v;
  if (typeof v !== "string" || !VERSION_RE.test(v)) return new Response("bad version", { status: 400 });
  const day = today(), ip = req.headers.get("cf-connecting-ip") || "?";
  if (seenReports.size > 5000) seenReports.clear();
  const k = day + "|" + ip, n = (seenReports.get(k) || 0) + 1;
  seenReports.set(k, n);
  if (n > REPORTS_PER_IP_PER_DAY) return new Response("too many", { status: 429 });
  const { c } = await env.DB.prepare("SELECT COUNT(*) AS c FROM reports WHERE ts >= ?1").bind(day).first();
  if (c >= REPORTS_PER_DAY) return new Response("too many", { status: 429 });
  const up = Number.isFinite(j.up) ? Math.max(0, Math.min(1e9, Math.floor(j.up))) : 0;
  const res = await env.DB.prepare(
    "INSERT INTO reports (ts, version, model, uptime, descr, log) VALUES (?1, ?2, ?3, ?4, ?5, ?6)"
  )
    .bind(new Date().toISOString(), v, str(j.model, 60), up, str(j.desc, 2000), str(j.log, 64000))
    .run();
  return Response.json({ id: res.meta.last_row_id });
}

async function sha(s) {
  return new Uint8Array(
    await crypto.subtle.digest("SHA-256", new TextEncoder().encode(s))
  );
}

async function authorized(req, env) {
  if (!env.DASH_KEY) return false;
  const h = req.headers.get("authorization") || "";
  if (!h.startsWith("Basic ")) return false;
  let pass = "";
  try {
    pass = atob(h.slice(6)).split(":").slice(1).join(":");
  } catch {
    return false;
  }
  const a = await sha(pass), b = await sha(env.DASH_KEY);
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a[i] ^ b[i];
  return diff === 0;
}

async function stats(env, days) {
  const since = new Date(Date.now() - (days - 1) * 86400000)
    .toISOString()
    .slice(0, 10);
  const { results } = await env.DB.prepare(
    "SELECT day, version, n FROM pings WHERE day >= ?1 ORDER BY day"
  )
    .bind(since)
    .all();
  return { since, today: today(), rows: results };
}

const security = {
  "x-content-type-options": "nosniff",
  "referrer-policy": "no-referrer",
  "cache-control": "no-store",
};

export default {
  async fetch(req, env) {
    const url = new URL(req.url);

    if (url.pathname === "/ping") {
      if (req.method !== "POST") return new Response(null, { status: 405 });
      return ping(req, env);
    }

    if (url.pathname === "/report") {
      if (req.method !== "POST") return new Response(null, { status: 405 });
      return report(req, env);
    }

    const rm = url.pathname.match(/^\/api\/reports(?:\/(\d{1,9})(\/status)?)?$/);
    if (rm) {
      if (!(await authorized(req, env)))
        return new Response("Login kræves", { status: 401, headers: { "www-authenticate": 'Basic realm="NotaTV stats"' } });
      if (!rm[1]) {
        const { results } = await env.DB.prepare(
          "SELECT id, ts, version, model, uptime, substr(descr, 1, 200) AS descr, status FROM reports ORDER BY id DESC LIMIT 200"
        ).all();
        return Response.json({ reports: results }, { headers: security });
      }
      const id = Number(rm[1]);
      if (rm[2]) {
        if (req.method !== "POST" || req.headers.get("x-notatv") !== "1") return new Response(null, { status: 403 });
        let st;
        try { st = (await req.json()).status; } catch { st = ""; }
        if (st !== "done" && st !== "new") return new Response("bad status", { status: 400 });
        await env.DB.prepare("UPDATE reports SET status = ?1 WHERE id = ?2").bind(st, id).run();
        return new Response(null, { status: 204 });
      }
      const row = await env.DB.prepare("SELECT * FROM reports WHERE id = ?1").bind(id).first();
      if (!row) return new Response("not found", { status: 404 });
      return Response.json(row, { headers: security });
    }

    if (url.pathname === "/" || url.pathname === "/api/stats") {
      if (!(await authorized(req, env)))
        return new Response("Login kræves", {
          status: 401,
          headers: { "www-authenticate": 'Basic realm="NotaTV stats"' },
        });
      if (url.pathname === "/")
        return new Response(DASHBOARD, {
          headers: {
            ...security,
            "content-type": "text/html; charset=utf-8",
            "content-security-policy":
              "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; connect-src 'self'",
          },
        });
      const days = Math.min(365, Math.max(7, Number(url.searchParams.get("days")) || 90));
      return Response.json(await stats(env, days), { headers: security });
    }

    return new Response("not found", { status: 404 });
  },
};
