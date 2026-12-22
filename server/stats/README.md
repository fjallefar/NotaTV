# notatv-stats

Anonymous daily usage ping for NotaTV boxes (STATUS 121), running as a Cloudflare Worker with a D1 database.

- `POST /ping` with `{"v":"1.0.26"}` adds one to the count for (UTC day, version). Nothing else is stored: no IP, no box id.
- `GET /` is a dashboard (HTTP Basic auth: any username, password = secret `DASH_KEY`).
- `GET /api/stats?days=90` is the JSON behind the dashboard (same auth).
- `POST /report` with `{"v","model","up","desc","log"}` stores a problem report from a box (STATUS 123, `src/shell/report.c`; the
  log is scrubbed on the box) and answers `{"id":N}`. At most 3 per IP per day and 300 per day in all, 72 KB each. No IP is stored.
- The dashboard lists the reports (`GET /api/reports`, `GET /api/reports/<id>`) and can mark one done
  (`POST /api/reports/<id>/status`, needs the header `X-NotaTV: 1`).

The size limits (200 bytes for a ping, 72 KB for a report) count the bytes that arrive, so a request without a
`Content-Length` cannot get past them.

A change to `src/index.js` is only live after `npx wrangler deploy`. The release workflows do not deploy it.

## Update (the reports table, once)

```
cd server/stats
npx wrangler d1 execute notatv-stats --remote --file schema.sql
npx wrangler deploy
```


## Deploy (first time)

```
cd server/stats
npx wrangler d1 execute notatv-stats --remote --file schema.sql
npx wrangler deploy
npx wrangler secret put DASH_KEY
```

## Local test

```
echo 'DASH_KEY=test123' > .dev.vars
npx wrangler d1 execute notatv-stats --local --file schema.sql
npx wrangler dev
curl -X POST localhost:8787/ping -d '{"v":"1.0.26"}'
```

## Raw numbers

```
npx wrangler d1 execute notatv-stats --remote --command "SELECT * FROM pings ORDER BY day DESC LIMIT 50"
```
