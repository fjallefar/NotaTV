#!/usr/bin/env python3
"""Fake Seerr (:15055) and Flimmertv (:17676) for testing the two request apps on the PC (never point tests at real servers).

    scripts/mocks/request-mock.py
    notatv.conf: seerr_url=http://127.0.0.1:15055, flimmer_url=http://127.0.0.1:17676; flimmer.token holds any text

Movies and series with every status, one series with ten seasons, requests that can be sent and withdrawn.
POST and DELETE are logged to stderr as "REQ <method> <path> <body>"."""
import json
import re
import sys
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

TITLES = ["Blue Harbor", "Night Train", "The Long Field", "Copper Sky", "Paper Moon City", "Quiet Signal", "Iron Garden",
          "Salt and Glass", "North of Here", "Harbor Lights"]
WORDS = [None, None, "pending", "processing", "partial", "available"]  # Flimmertv's words for Seerr's numbers


def seerr_item(i, tv):
    return {"id": 100 + i, "mediaType": "tv" if tv else "movie", "name" if tv else "title": TITLES[i], "overview": "About " + TITLES[i],
            "firstAirDate" if tv else "releaseDate": f"20{10 + i}-01-01", "mediaInfo": {"status": i % 6}}


def seerr(path):
    if path == "/api/v1/status": return {"version": "2.0"}
    if path == "/api/v1/settings/public": return {"applicationTitle": "Movie wishes"}
    if path == "/api/v1/auth/me": return {"id": 1, "displayName": "Test"}
    m = re.match(r"/api/v1/(tv|movie)/(\d+)(/\w+)?$", path)
    if m and not m[3]:
        i, tv = (int(m[2]) - 100) % len(TITLES), m[1] == "tv"
        d = dict(seerr_item(i, tv), genres=[{"name": "Drama"}, {"name": "Crime"}], originalLanguage="da", originCountry=["DK"], runtime=101)
        d["relatedVideos"] = [{"site": "YouTube", "key": "abc", "type": "Trailer"}]
        if tv:
            d.update(numberOfSeasons=10, seasons=[{"seasonNumber": n, "episodeCount": 8} for n in range(11)])
            d["mediaInfo"].update(seasons=[{"seasonNumber": 1, "status": 5}, {"seasonNumber": 2, "status": 4}],
                                  requests=[{"status": 1, "seasons": [{"seasonNumber": 3}]}, {"status": 3, "seasons": [{"seasonNumber": 4}]}])
        return d
    if m and m[3] in ("/ratings", "/ratingscombined"): return {"rt": {"criticsScore": 80, "audienceScore": 70}, "imdb": {"criticsScore": 7.1}}
    if m or "/discover" in path or "/search" in path: return {"results": [seerr_item(i, "tv" in path) for i in range(len(TITLES))]}
    if path in ("/api/v1/media", "/api/v1/request"): return {"results": []}


def fl_item(i, tv):
    return {"tmdbId": 100 + i, "mediaType": "tv" if tv else "movie", "title": TITLES[i], "year": 2010 + i, "overview": "About " + TITLES[i],
            "mediaStatus": WORDS[i % 6]}


def flimmer(path):
    if path == "/api/v1/app/server": return {"service": "flimmertv"}
    if path == "/api/v1/app/me": return {"name": "Test", "requestsLeft": 5}
    if path == "/api/v1/requests":
        return [dict(fl_item(i, i % 2), id=i + 1, status=s, requestedAt="2026-12-01T10:00:00Z", seasons=[1, 2] if i % 2 else [])
                for i, s in enumerate(["pending", "declined", "processing", "partial", "available"])]
    m = re.match(r"/api/v1/discover/(tv|movie)/(\d+)$", path)
    if m:
        i, tv = (int(m[2]) - 100) % len(TITLES), m[1] == "tv"
        st = {1: "available", 2: "partial", 3: "pending"}
        return dict(fl_item(i, tv), genres=["Drama", "Crime"], runtime=101, tagline="A tagline", requestId=7, trailerUrl="https://www.youtube.com/watch?v=abc",
                    seasons=[{"seasonNumber": n, "episodeCount": 8, "status": st.get(n)} for n in range(11)] if tv else [],
                    recommendations=[fl_item(k, tv) for k in range(len(TITLES))])
    if path.startswith("/api/v1/discover"): return {"items": [fl_item(i, "tv" in path) for i in range(len(TITLES))], "totalPages": 1}


def handler(answer):
    class H(BaseHTTPRequestHandler):
        def send(self, code, d):
            b = json.dumps(d).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_GET(self):
            path = self.path.split("?")[0]
            d = answer(self.path if path == "/api/v1/discover" else path)
            self.send(200 if d is not None else 404, d if d is not None else {"error": "Not found"})

        def do_POST(self):
            print("REQ", self.command, self.path, self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode(), file=sys.stderr, flush=True)
            self.send(201, {"id": 7, "status": "pending"})
        do_DELETE = do_POST

        def log_message(self, *a): pass
    return H


for port, answer in ((15055, seerr), (17676, flimmer)):
    s = ThreadingHTTPServer(("127.0.0.1", port), handler(answer))
    t = threading.Thread(target=s.serve_forever)
    t.start()
