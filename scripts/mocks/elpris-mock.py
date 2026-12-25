# Fake Energi Data Service + ElprisAPI for testing Electricity price on 127.0.0.1:8765.
# MODE=ok: EDS works and ElprisAPI differs at 17:00 (cross-check). MODE=edsdown: EDS fails (reserve).
# Build the app against it: make -C src/apps CFLAGS_electricity='-DELPRISAPI_KEY=\"testkey\" -DAPI_BASE=\"http://127.0.0.1:8765/api/v1\" -DEDS_BASE=\"http://127.0.0.1:8765\"'
import json, os, sys, datetime as dt
from http.server import BaseHTTPRequestHandler, HTTPServer
from zoneinfo import ZoneInfo
MODE = os.environ.get("MODE", "ok")
CPH = ZoneInfo("Europe/Copenhagen")
def grid(h): return 0.20 if h < 6 else (0.80 if 17 <= h < 21 else 0.50)
EN = {"40000": 0.05, "41000": 0.06, "EA-001": 0.008}
def spot(h): return 0.30 + 0.02 * h
class H(BaseHTTPRequestHandler):
    def log_message(self, *a): sys.stderr.write("MOCK " + self.path + " key=" + str(self.headers.get("X-Api-Key")) + "\n")
    def send(self, code, obj):
        b = json.dumps(obj).encode(); self.send_response(code)
        self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(b))); self.end_headers(); self.wfile.write(b)
    def do_GET(self):
        p = self.path
        if p.startswith("/dataset/"):
            if MODE == "edsdown": return self.send(503, {"error": "down"})
            if p.startswith("/dataset/DayAheadPrices"):
                start = dt.datetime.now(CPH).replace(hour=0, minute=0, second=0, microsecond=0)
                recs = []
                for i in range(48):
                    t = (start + dt.timedelta(hours=i)).astimezone(dt.timezone.utc)
                    lh = (start + dt.timedelta(hours=i)).hour
                    recs.append({"TimeUTC": t.strftime("%Y-%m-%dT%H:%M:%S"), "DayAheadPriceDKK": spot(lh) * 1000})
                return self.send(200, {"records": recs})
            if p.startswith("/dataset/DatahubPricelist"):
                def rec(gln, code, f):
                    r = {"GLN_Number": gln, "ChargeTypeCode": code, "ValidFrom": "2026-01-01T00:00:00", "ValidTo": None}
                    for h in range(24): r["Price%d" % (h + 1)] = f(h)
                    return r
                recs = [rec("5790000705689", "DT_C_01", grid)] + [rec("5790000432752", c, (lambda v: lambda h: v)(v)) for c, v in EN.items()]
                return self.send(200, {"records": recs})
        if p.startswith("/api/v1/"):
            if self.headers.get("X-Api-Key") != "testkey": return self.send(401, {"error": "Missing API key. Provide X-Api-Key header."})
            if p == "/api/v1/operators":
                return self.send(200, {"operators": [{"slug": "n1", "name": "N1", "company": "N1 A/S"}, {"slug": "radius", "name": "Radius", "company": "Radius Elnet A/S"}]})
            if p.startswith("/api/v1/prices/dk2"):
                start = dt.datetime.now(CPH).replace(hour=0, minute=0, second=0, microsecond=0)
                pr = []
                withgrid = p.startswith("/api/v1/prices/dk2/radius")
                for i in range(48):
                    t = start + dt.timedelta(hours=i); h = t.hour
                    tar = sum(EN.values()) + (grid(h) if withgrid else 0) + (0.05 if (h == 17 and withgrid) else 0)
                    pr.append({"hour": t.isoformat(), "spot_price": spot(h), "total_excl_vat": spot(h) + tar})
                return self.send(200, {"zone": "dk2", "unit": "dkk_per_kwh", "prices": pr})
        self.send(404, {"error": "Not found."})
HTTPServer(("127.0.0.1", 8765), H).serve_forever()
