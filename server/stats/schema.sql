-- One row per (UTC day, version). Each box pings once a day, so n ~ active boxes.
-- Nothing else is stored: no IP, no box id.
CREATE TABLE IF NOT EXISTS pings (
  day     TEXT    NOT NULL,
  version TEXT    NOT NULL,
  n       INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (day, version)
);

-- Problem reports sent from a box: only what the user saw and agreed to on the TV.
-- The log is scrubbed on the box (addresses, logins, keys). No IP or box id is stored.
CREATE TABLE IF NOT EXISTS reports (
  id      INTEGER PRIMARY KEY AUTOINCREMENT,
  ts      TEXT    NOT NULL,             -- UTC, ISO 8601
  version TEXT    NOT NULL,
  model   TEXT    NOT NULL DEFAULT '',
  uptime  INTEGER NOT NULL DEFAULT 0,   -- seconds
  descr   TEXT    NOT NULL DEFAULT '',
  log     TEXT    NOT NULL DEFAULT '',
  status  TEXT    NOT NULL DEFAULT 'new' -- new | done
);
CREATE INDEX IF NOT EXISTS reports_ts ON reports (ts);
