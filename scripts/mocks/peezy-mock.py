#!/usr/bin/env python3
"""Fake Plex, Jellyfin and Emby servers (MOCK_FAIL="<regex>,..." makes those paths answer 500) for testing Peezy on the PC (never point tests at real servers).

    scripts/mocks/peezy-mock.py <video.mp4>     # Plex :32499 (token PLEXTOKEN), Jellyfin :18097, Emby :18098 (/emby)

Every server has two movie libraries' worth of titles and one show with two seasons; posters, backdrops and
episode stills are drawn with PIL, or taken from MOCK_ART=<folder> (<title in lower case, dashes>.jpg, <title>-poster.jpg).
MOCK_STARTED="1:0.4,s:0.6" = titles already begun (the index in MOVIES, s = an episode of the show). Jellyfin/Emby: any username, password "pw". Streams are the given file
(HTTP ranges supported). Requests are logged to stderr as "REQ <server> <path>".
"""
import io
import json
import os
import re
import sys
import threading
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from PIL import Image, ImageDraw, ImageFont

VIDEO = sys.argv[1] if len(sys.argv) > 1 else None
# MOCK_FAIL="regex,regex": those paths answer 500 (error screens; Plex address failover)
FAIL = [re.compile(x) for x in os.environ.get("MOCK_FAIL", "").split(",") if x]
MOVIES = [("Blue Harbor", 2019, 6.9), ("Night Train", 2021, 7.8), ("The Long Field", 2015, 8.1),
          ("Copper Sky", 2023, 6.2), ("Paper Moon City", 2012, 7.1), ("Quiet Signal", 2020, 7.4),
          ("Iron Garden", 2018, 6.6), ("Salt and Glass", 2022, 7.9), ("North of Here", 2017, 7.0)]
SHOW = "Harbor Lights"
EPS = {1: 8, 2: 6}
ABOUT = ["A harbor master finds a boat nobody has reported missing, and a logbook with next week's date in it.",
         "The last sleeper train of the winter leaves with one passenger too many. By morning everyone has a reason to lie about it.",
         "Two sisters take over the family farm for one summer. The harvest is late, the bank is not, and the old tractor has its own opinion.",
         "A retired pilot promises to fly one last delivery across the desert, and finds out halfway what is in the crate.",
         "In a city folded from paper, a lamplighter is the only one who notices that the moon has stopped moving.",
         "A radio operator on a lonely island answers a call for help that was sent forty years ago.",
         "Behind the old foundry a gardener grows roses between the rails. Then the factory whistle blows again.",
         "A glassblower and a fisherman have shared a workshop wall for twenty years without a word. A storm takes the wall.",
         "Three friends drive north to return a borrowed tent. They have had it for eleven years."]
SHOW_ABOUT = "A small harbor town, a new constable, and neighbours who all saw something that night."
EP_NAMES = ["Low Tide", "The Yellow House", "Lanterns", "What the Ferry Brought", "Fog Bell", "An Open Door", "The Long Pier", "Homecoming"]
EP_ABOUT = ["The new constable arrives on the last ferry, and the first door to be knocked on stays closed.",
            "Someone has been living in the yellow house all winter. The owner says it has been empty for years.",
            "The whole town is out for the lantern festival. One light is missing on the way home.",
            "A crate without a name is left on the quay, and by noon three people have claimed it.",
            "Fog closes the harbor for two days. Nobody can leave, and that suits somebody well.",
            "An old case turns out to have a new witness, who only wants to talk about the weather.",
            "The storm takes half the pier and uncovers what was under it.",
            "The ferry is running again. Not everyone who bought a ticket comes on board."]
COLORS = [(40, 90, 160), (150, 60, 50), (60, 130, 80), (130, 100, 40), (90, 60, 140), (40, 120, 130)]
STATE = {"played": set(), "pos": {}, "sel": {}, "plexsubs": {}, "jfsubs": {}}
SRT = "1\n00:00:01,000 --> 00:00:04,000\nHej fra peezy-mock\n"
# a big library (A-Z, paging): 1200 titles, some starting with a digit or a Danish letter
_W1 = ["Amber", "Brave", "Cold", "Dark", "Easy", "Final", "Green", "Hidden", "Inner", "Jade", "Kind", "Last", "Mad",
       "New", "Old", "Pale", "Quick", "Red", "Silent", "True", "Upper", "Vast", "Wild", "Xeno", "Young", "Zero",
       "Ærlig", "Øde", "Åben", "1st", "99"]
_W2 = ["River", "Road", "Night", "Heart", "Storm", "Garden", "Signal", "Harbor", "Mountain", "Echo", "Winter", "Light",
       "Dream", "Voice", "Line", "Shadow", "Fire", "Stone", "Glass", "Wind"]
BIG = sorted({"%s %s %d" % (a, b, n) for a in _W1 for b in _W2 for n in (1, 2)})[:1200]


def sort_key(t):
    """Plex/Jellyfin order: digits and signs first, then A-Z, then other letters"""
    c = t[0].upper()
    return (0 if not c.isalpha() else 1 if "A" <= c <= "Z" else 2, t.lower())


BIG.sort(key=sort_key)


def first_char(t):
    c = t[0].upper()
    return "#" if not c.isalpha() else c


def font(size):
    for p in ("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"):
        try:
            return ImageFont.truetype(p, size)
        except OSError:
            pass
    return ImageFont.load_default()


ART = os.environ.get("MOCK_ART", "")


def art_file(key):
    """the picture for "art/101", "poster/900" ... in MOCK_ART, None = draw one"""
    if not ART:
        return None
    kind, _, k = key.rpartition("/")
    kind = kind.rsplit("/", 1)[-1]
    if k.isdigit() and 100 <= int(k) < 100 + len(MOVIES):
        t = MOVIES[int(k) - 100][0]
    elif k[:1] == "m" and k[1:].isdigit():
        t = MOVIES[int(k[1:])][0]
    else:
        t = SHOW
    base = os.path.join(ART, t.lower().replace(" ", "-"))
    for f in ([base + "-poster.jpg"] if kind == "poster" else []) + [base + ".jpg"]:
        if os.path.exists(f):
            return f
    return None


def picture(text, w, h, seed, key=""):
    f = art_file(key)
    if f:
        im = Image.open(f).convert("RGB")
        k = max(w / im.width, h / im.height)
        im = im.resize((round(im.width * k), round(im.height * k)), Image.LANCZOS)
        x, y = int((im.width - w) * .7), (im.height - h) // 2
        b = io.BytesIO()
        im.crop((x, y, x + w, y + h)).save(b, "JPEG", quality=88)
        return b.getvalue()
    c = COLORS[seed % len(COLORS)]
    im = Image.new("RGB", (w, h), c)
    d = ImageDraw.Draw(im)
    for i in range(0, h, 6):
        k = i / h
        d.line([(0, i), (w, i)], fill=tuple(int(v * (1 - 0.6 * k)) for v in c))
    f = font(max(14, w // 12))
    d.text((w // 14, h - h // 4), text, font=f, fill=(255, 255, 255))
    b = io.BytesIO()
    im.save(b, "JPEG", quality=80)
    return b.getvalue()


def movie_id(i):
    return str(100 + i)


def ep_id(s, e):
    return "%d%02d" % (s, e) + "0"


# titles already begun
STARTED = []
for x in filter(None, os.environ.get("MOCK_STARTED", "").split(",")):
    who, _, part = x.partition(":")
    if who != "s":
        STARTED.append(int(who))
    STATE["pos"][ep_id(1, 3) if who == "s" else movie_id(int(who))] = int(float(part) * 60000 * 61)


# ---------------- Plex ----------------
def plex_streams(part, hdr):
    """a video, two audio tracks and two subtitles (one embedded, one a file); the choice saved with PUT /library/parts"""
    a, sb = STATE["sel"].get(part, (11, 0))
    return [{"streamType": 1, "id": 1, "colorTrc": "smpte2084" if hdr else "bt709"},
            {"streamType": 2, "id": 11, "displayTitle": "English (AAC 5.1)", "language": "English", "selected": a == 11},
            {"streamType": 2, "id": 12, "displayTitle": "Dansk (AC3 Stereo)", "language": "Dansk", "selected": a == 12},
            {"streamType": 3, "id": 21, "displayTitle": "English (SRT)", "selected": sb == 21},
            {"streamType": 3, "id": 22, "displayTitle": "Dansk (SRT External)", "key": "/library/streams/22", "selected": sb == 22}] + \
        [{"streamType": 3, "id": x, "displayTitle": "Dansk (OpenSubtitles)", "key": "/library/streams/%d" % x, "selected": sb == x}
         for x in STATE["plexsubs"].get(part, [])]


def plex_clip(k, title, sub):
    return {"ratingKey": k, "type": "clip", "subtype": sub, "extraType": 1 if sub == "trailer" else 5, "title": title,
            "duration": 120000, "thumb": "/img/still/" + k,
            "Media": [{"Part": [{"id": int(k), "key": "/library/parts/%s/file.mp4" % k, "Stream": [{"streamType": 2, "id": 1, "selected": True}]}]}]}


PLEX_CLIPS = {"3100": ("Official Trailer", "trailer"), "3101": ("Behind the Scenes", "behindTheScenes")}


def plex_movie(i):
    t, y, r = MOVIES[i]
    k = movie_id(i)
    return {"ratingKey": k, "key": "/library/metadata/" + k, "type": "movie", "title": t, "year": y,
            "summary": ABOUT[i],
            "contentRating": "PG-13", "audienceRating": r, "duration": 60000 * 61, "addedAt": 1700000000 + i * 1000,
            "thumb": "/img/poster/" + k, "art": "/img/art/" + k, "viewOffset": STATE["pos"].get(k, 0),
            "viewCount": 1 if k in STATE["played"] else 0, "lastViewedAt": 1750000000 + i if k in STATE["pos"] else 0,
            "Guid": [{"id": "tmdb://%d" % (5000 + i)}],
            "Media": [{"width": 3840 if i == 1 else 1920, "videoResolution": "4k" if i == 1 else "1080", "audioChannels": 6,
                       "Part": [{"id": 5000 + i, "key": "/library/parts/%s/file.mp4" % k, "Stream": plex_streams(5000 + i, i == 1)}]}]}


def plex_show():
    leaves = sum(EPS.values())
    seen = len([1 for s in EPS for e in range(1, EPS[s] + 1) if ep_id(s, e) in STATE["played"]])
    return {"ratingKey": "900", "type": "show", "title": SHOW, "year": 2020, "summary": SHOW_ABOUT,
            "contentRating": "TV-14", "audienceRating": 8.4, "childCount": len(EPS), "leafCount": leaves,
            "viewedLeafCount": seen, "thumb": "/img/poster/900", "art": "/img/art/900", "addedAt": 1700500000,
            "Guid": [{"id": "tmdb://7000"}]}


def plex_season(s):
    return {"ratingKey": "90%d" % s, "type": "season", "title": "Season %d" % s, "index": s, "parentTitle": SHOW,
            "parentRatingKey": "900", "thumb": "/img/poster/90%d" % s, "leafCount": EPS[s], "viewedLeafCount": 0}


def plex_ep(s, e):
    k = ep_id(s, e)
    return {"ratingKey": k, "type": "episode", "title": EP_NAMES[e - 1], "index": e, "parentIndex": s,
            "grandparentTitle": SHOW, "grandparentRatingKey": "900", "parentRatingKey": "90%d" % s,
            "summary": EP_ABOUT[e - 1], "duration": 60000 * 61,
            "thumb": "/img/still/" + k, "grandparentThumb": "/img/poster/900", "grandparentArt": "/img/art/900",
            "viewOffset": STATE["pos"].get(k, 0), "viewCount": 1 if k in STATE["played"] else 0,
            "lastViewedAt": 1760000000 if k in STATE["pos"] else 0,
            "Media": [{"Part": [{"key": "/library/parts/%s/file.mp4" % k, "Stream": [{"streamType": 2, "selected": True}]}]}],
            "Marker": [{"type": "intro", "startTimeOffset": 5000, "endTimeOffset": 20000}]}


def plex_big(i):
    k = str(20000 + i)
    return {"ratingKey": k, "type": "movie", "title": BIG[i], "titleSort": BIG[i], "year": 1990 + i % 35,
            "summary": "Number %d in the big test library." % i, "audienceRating": 5 + (i % 50) / 10,
            "duration": 60000 * 90, "addedAt": 1600000000 + i, "thumb": "/img/poster/" + k, "art": "/img/art/" + k,
            "viewCount": 1 if k in STATE["played"] else 0, "viewOffset": STATE["pos"].get(k, 0),
            "Media": [{"width": 1920, "Part": [{"key": "/library/parts/%s/file.mp4" % k, "Stream": [{"streamType": 2, "selected": True}]}]}]}


PLEX_COLL = [{"ratingKey": "700", "type": "collection", "title": "Harbor Collection", "childCount": 3, "thumb": "/img/poster/700"},
             {"ratingKey": "701", "type": "collection", "title": "Train Films", "childCount": 2, "thumb": "/img/poster/701"}]
PLEX_PL = [{"ratingKey": "800", "type": "playlist", "title": "Weekend", "leafCount": 4, "playlistType": "video",
            "composite": "/img/poster/800", "duration": 4 * 3660000},
           {"ratingKey": "801", "type": "playlist", "title": "Rainy Day", "leafCount": 2, "playlistType": "video",
            "composite": "/img/poster/801", "duration": 2 * 3660000}]
PLEX_GENRES = [("Drama", "11"), ("Comedy", "12"), ("Action", "13"), ("Thriller", "14"), ("Family", "15")]


def plex_sorted(items, q):
    sort = q.get("sort", ["titleSort:asc"])[0]
    key, _, d = sort.partition(":")
    f = {"titleSort": lambda x: sort_key(x["title"]), "addedAt": lambda x: x.get("addedAt", 0),
         "year": lambda x: x.get("year", 0), "audienceRating": lambda x: x.get("audienceRating", 0)}.get(key, lambda x: sort_key(x["title"]))
    return sorted(items, key=f, reverse=d == "desc")


def plex_all():
    items = {movie_id(i): plex_movie(i) for i in range(len(MOVIES))}
    for k, (t, sub) in PLEX_CLIPS.items():
        items[k] = plex_clip(k, t, sub)
    items["900"] = plex_show()
    for s in EPS:
        items["90%d" % s] = plex_season(s)
        for e in range(1, EPS[s] + 1):
            items[ep_id(s, e)] = plex_ep(s, e)
    return items


def plex(h, path, q):
    mc = lambda d: {"MediaContainer": d}
    if path == "/identity":
        return mc({"machineIdentifier": "plexmock"})
    if path == "/hubs":
        cont = [plex_ep(1, 3), plex_movie(1)]
        return mc({"Hub": [
            {"hubIdentifier": "home.continue", "title": "Continue Watching", "type": "mixed", "Metadata": cont},
            {"hubIdentifier": "home.movies.recent", "title": "Recently Added in Movies", "type": "movie",
             "Metadata": [plex_movie(i) for i in range(len(MOVIES))]},
            {"hubIdentifier": "home.television.recent", "title": "Recently Added in TV Shows", "type": "show",
             "Metadata": [plex_show()]}]})
    if path == "/library/onDeck":
        return mc({"Metadata": [x for x in [plex_movie(i) for i in STARTED] + [plex_ep(1, 3)] if x["viewOffset"]]})
    if path == "/library/sections":
        return mc({"Directory": [{"key": "1", "title": "Movies", "type": "movie"}, {"key": "2", "title": "TV Shows", "type": "show"},
                                 {"key": "3", "title": "Big Library", "type": "movie"}]})
    st, sz = int(q.get("X-Plex-Container-Start", ["0"])[0]), int(q.get("X-Plex-Container-Size", ["50"])[0])
    m = re.match(r"/library/sections/(\d)/(all|firstCharacter)$", path)
    if m:
        sec = m.group(1)
        items = [plex_movie(i) for i in range(len(MOVIES))] if sec == "1" else [plex_show()] if sec == "2" else [plex_big(i) for i in range(len(BIG))]
        if q.get("unwatched") == ["1"]:
            items = [x for x in items if not x.get("viewCount")]
        if q.get("genre") and sec == "3":
            g = int(q["genre"][0]) - 11
            items = [x for i, x in enumerate(items) if i % 5 == g]
        if m.group(2) == "firstCharacter":
            counts = {}
            for x in plex_sorted(items, {}):
                counts.setdefault(first_char(x["title"]), 0)
                counts[first_char(x["title"])] += 1
            return mc({"Directory": [{"key": c, "title": c, "size": n} for c, n in counts.items()]})
        items = plex_sorted(items, q)
        return mc({"totalSize": len(items), "Metadata": items[st:st + sz]})
    if re.match(r"/library/sections/\d/genre$", path):
        return mc({"Directory": [{"title": t, "key": k} for t, k in PLEX_GENRES]})
    m = re.match(r"/library/sections/(\d)/categories$", path)
    if m:
        return mc({"Directory": [{"title": t, "key": "/library/sections/%s/all?genre=%s" % (m.group(1), k),
                                  "thumb": "/library/sections/1/composite?url=%%2Fimg%%2Fart%%2Fg%s" % k} for t, k in PLEX_GENRES]})
    m = re.match(r"/hubs/sections/(\d)$", path)
    if m:
        if m.group(1) == "1":
            return mc({"Hub": [
                {"hubIdentifier": "movie.inprogress.1", "title": "Continue Watching", "type": "movie", "Metadata": [plex_movie(1)]},
                {"hubIdentifier": "movie.recentlyadded.1", "title": "Recently Added Movies", "type": "movie",
                 "Metadata": [plex_movie(i) for i in range(len(MOVIES))]},
                {"hubIdentifier": "movie.toprated.1", "title": "Top Rated", "type": "movie",
                 "Metadata": [plex_movie(i) for i in (2, 7, 1)]}]})
        if m.group(1) == "2":
            return mc({"Hub": [{"hubIdentifier": "tv.ondeck.2", "title": "On Deck", "type": "episode", "Metadata": [plex_ep(1, 3)]},
                               {"hubIdentifier": "tv.recentlyadded.2", "title": "Recently Added TV", "type": "show", "Metadata": [plex_show()]}]})
        return mc({"Hub": [{"hubIdentifier": "movie.recentlyadded.3", "title": "Recently Added", "type": "movie",
                            "Metadata": [plex_big(i) for i in range(20)]}]})
    if re.match(r"/library/sections/\d/collections$", path):
        return mc({"totalSize": len(PLEX_COLL), "Metadata": PLEX_COLL[st:st + sz]})
    if path == "/playlists":
        return mc({"totalSize": len(PLEX_PL), "Metadata": PLEX_PL[st:st + sz]})
    m = re.match(r"/playlists/(\d+)/items$", path)
    if m:
        ids = [0, 1, 2, 3] if m.group(1) == "800" else [4, 5]
        return mc({"Metadata": [plex_movie(i) for i in ids]})
    m = re.match(r"/library/collections/(\d+)/children$", path)
    if m:
        ids = [0, 2, 5] if m.group(1) == "700" else [1, 6]
        return mc({"Metadata": [plex_movie(i) for i in ids]})
    if path == "/video/:/transcode/universal/decision":
        extra = q.get("X-Plex-Client-Profile-Extra", [""])[0]
        ch = 6 if "ac3" in extra else 2
        sys.stderr.write("DECISION plex %d %s\n" % (ch, extra[:40]))
        return mc({"Metadata": [{"Media": [{"Part": [{"Stream": [{"streamType": 2, "channels": ch}]}]}]}]})
    if path == "/video/:/transcode/universal/start.m3u8":
        return ("application/vnd.apple.mpegurl", "#EXTM3U\n")
    m = re.match(r"/hubs/metadata/(\d+)/related$", path)
    if m:
        k = m.group(1)
        return mc({"Hub": [{"hubIdentifier": "movie.similar", "title": "More Like This", "type": "movie",
                            "Metadata": [plex_movie(i) for i in (3, 4, 5, 6) if movie_id(i) != k]},
                           {"hubIdentifier": "collection.harbor", "title": "More in Harbor Collection", "type": "movie",
                            "Metadata": [plex_movie(i) for i in (0, 2)]}]})
    m = re.match(r"/library/metadata/(\d+)/extras$", path)
    if m:
        return mc({"Metadata": [plex_clip(k, t, sub) for k, (t, sub) in PLEX_CLIPS.items()] if m.group(1) in ("101", "102", "900") else []})
    m = re.match(r"/library/metadata/(\d+)/subtitles$", path)
    if m:
        k = m.group(1)
        if h.command == "PUT":  # the server downloads the chosen one and adds it to the file
            part = 5000 + int(k) - 100
            STATE["plexsubs"].setdefault(part, []).append(300 + len(STATE["plexsubs"].get(part, [])))
            sys.stderr.write("SUBFETCH plex %s %s\n" % (k, q.get("key")))
            return mc({})
        lang = q.get("language", ["en"])[0]
        sys.stderr.write("SUBSEARCH plex %s %s\n" % (k, lang))
        return mc({"Stream": [{"key": "/opensub/%s-%s-%d" % (k, lang, i), "displayTitle": {"da": "Dansk", "en": "English"}.get(lang, lang),
                               "title": "Release.%d.srt" % i, "language": lang} for i in (1, 2)]})
    if re.match(r"/library/streams/\d+$", path):
        return ("text/plain", SRT)
    m = re.match(r"/library/parts/(\d+)$", path)
    if m and h.command == "PUT":
        STATE["sel"][int(m.group(1))] = (int(q.get("audioStreamID", ["11"])[0]), int(q.get("subtitleStreamID", ["0"])[0]))
        sys.stderr.write("TRACKS plex part %s audio %s sub %s\n" % (m.group(1), q.get("audioStreamID"), q.get("subtitleStreamID")))
        return mc({})
    m = re.match(r"/library/metadata/(2\d{4})$", path)
    if m and int(m.group(1)) - 20000 < len(BIG):
        return mc({"Metadata": [plex_big(int(m.group(1)) - 20000)]})
    m = re.match(r"/library/metadata/(\d+)(/children)?$", path)
    if m:
        k, kids = m.group(1), m.group(2)
        if kids:
            if k == "900":
                return mc({"Metadata": [plex_season(s) for s in EPS]})
            if k.startswith("90"):
                s = int(k[2:])
                return mc({"Metadata": [plex_ep(s, e) for e in range(1, EPS[s] + 1)]})
            return mc({"Metadata": []})
        it = plex_all().get(k)
        if it and it["type"] in ("movie", "show"):
            it = dict(it, Role=[{"id": "r%d" % i, "tag": "Actor %d" % i, "role": "Role %d" % i} for i in range(1, 7)])
        return mc({"Metadata": [it] if it else []})
    if path == "/hubs/search":
        word = q.get("query", [""])[0].lower()
        hits = [x for x in plex_all().values() if word in x["title"].lower() or word in x.get("grandparentTitle", "").lower()]
        return mc({"Hub": [{"type": "mixed", "Metadata": hits}]})
    if path == "/:/timeline":
        k, t, st = q.get("ratingKey", [""])[0], int(q.get("time", ["0"])[0]), q.get("state", [""])[0]
        STATE["pos"][k] = t
        sys.stderr.write("TIMELINE plex %s %s %d\n" % (k, st, t))
        return mc({})
    if path in ("/:/scrobble", "/:/unscrobble"):
        k = q.get("key", [""])[0]
        (STATE["played"].add if path == "/:/scrobble" else STATE["played"].discard)(k)
        sys.stderr.write("MARK plex %s %s\n" % (path, k))
        return mc({})
    return None


# ---------------- Jellyfin / Emby ----------------
def jf_movie(i, srv):
    t, y, r = MOVIES[i]
    k = "m%d" % i
    return {"Id": k, "Type": "Movie", "Name": t, "ProductionYear": y, "Overview": "%s on %s (a fake server)." % (t, srv),
            "OfficialRating": "PG", "CommunityRating": r, "RunTimeTicks": 61 * 60 * 10 ** 7, "ImageTags": {"Primary": "x"},
            "BackdropImageTags": ["x"], "DateCreated": "2025-01-%02dT10:00:00.000Z" % (i + 1),
            "ProviderIds": {"Tmdb": str(5000 + i)},
            "UserData": {"PlaybackPositionTicks": STATE["pos"].get(k, 0), "Played": k in STATE["played"],
                         "LastPlayedDate": "2025-06-01T10:00:00Z" if k in STATE["pos"] else None}}


def jf_series():
    return {"Id": "s1", "Type": "Series", "Name": SHOW, "ProductionYear": 2020, "Overview": SHOW_ABOUT,
            "ImageTags": {"Primary": "x"}, "BackdropImageTags": ["x"], "ChildCount": len(EPS),
            "ProviderIds": {"Tmdb": "7000"}, "UserData": {"UnplayedItemCount": 14}}


def jf_season(s):
    return {"Id": "se%d" % s, "Type": "Season", "Name": "Season %d" % s, "IndexNumber": s, "SeriesId": "s1",
            "SeriesName": SHOW, "UserData": {"UnplayedItemCount": EPS[s]}}


def jf_ep(s, e):
    k = "e%d_%d" % (s, e)
    return {"Id": k, "Type": "Episode", "Name": EP_NAMES[e - 1], "IndexNumber": e, "ParentIndexNumber": s,
            "SeriesName": SHOW, "SeriesId": "s1", "SeasonId": "se%d" % s, "Overview": EP_ABOUT[e - 1],
            "RunTimeTicks": 61 * 60 * 10 ** 7, "ImageTags": {"Primary": "x"}, "ParentBackdropItemId": "s1",
            "UserData": {"PlaybackPositionTicks": STATE["pos"].get(k, 0), "Played": k in STATE["played"]}}


def jf_big(i):
    k = "b%d" % i
    return {"Id": k, "Type": "Movie", "Name": BIG[i], "ProductionYear": 1990 + i % 35, "Overview": "Number %d." % i,
            "CommunityRating": 5 + (i % 50) / 10, "RunTimeTicks": 90 * 60 * 10 ** 7, "ImageTags": {"Primary": "x"},
            "BackdropImageTags": ["x"], "DateCreated": "2024-01-01T10:00:00.000Z",
            "UserData": {"PlaybackPositionTicks": STATE["pos"].get(k, 0), "Played": k in STATE["played"]}}


JF_COLL = [{"Id": "c1", "Type": "BoxSet", "Name": "Harbor Collection", "ChildCount": 3, "ImageTags": {"Primary": "x"}},
           {"Id": "c2", "Type": "BoxSet", "Name": "Train Films", "ChildCount": 2, "ImageTags": {"Primary": "x"}}]
JF_PL = [{"Id": "pl1", "Type": "Playlist", "Name": "Weekend", "ChildCount": 4, "ImageTags": {"Primary": "x"}}]
JF_GENRES = ["Drama", "Comedy", "Action", "Thriller", "Family"]


def jf_all():
    d = {"m%d" % i: jf_movie(i, "jellyfin") for i in range(len(MOVIES))}
    d["s1"] = jf_series()
    for s in EPS:
        d["se%d" % s] = jf_season(s)
        for e in range(1, EPS[s] + 1):
            d["e%d_%d" % (s, e)] = jf_ep(s, e)
    return d


def jf(h, path, q, srv):
    if path == "/System/Info/Public":
        info = {"Id": "jfmock-" + srv, "ServerName": "Fake " + srv.capitalize(), "Version": "10.10.0"}
        if srv == "jellyfin":
            info["ProductName"] = "Jellyfin Server"
        return info
    par = q.get("ParentId", [None])[0]
    if path == "/UserItems/Resume" or re.match(r"/Users/\w+/Items/Resume$", path):
        return {"Items": [jf_movie(2, srv)] if par in (None, "lib1") else []}
    if path == "/Shows/NextUp":
        return {"Items": [jf_ep(1, 2)] if par in (None, "lib2") else []}
    if re.match(r"/Users/\w+/Views$", path):
        return {"Items": [{"Id": "lib1", "Name": "Film", "CollectionType": "movies"},
                          {"Id": "lib2", "Name": "Serier", "CollectionType": "tvshows"},
                          {"Id": "lib3", "Name": "Stort bibliotek", "CollectionType": "movies"}]}
    if re.match(r"/Users/\w+/Items/Latest$", path):
        return ([jf_movie(i, srv) for i in range(len(MOVIES))] if par == "lib1" else [jf_series()] if par == "lib2"
                else [jf_big(i) for i in range(20)])
    m = re.match(r"/Playlists/(\w+)/Items$", path)
    if m:
        return {"Items": [jf_movie(i, srv) for i in range(4)]}
    m = re.match(r"/Items/(\w+)/RemoteSearch/Subtitles/(.+)$", path)
    if m:
        k, x = m.group(1), m.group(2)
        if h.command == "POST":
            STATE["jfsubs"].setdefault(k, []).append(9 + len(STATE["jfsubs"].get(k, [])))
            sys.stderr.write("SUBFETCH %s %s %s\n" % (srv, k, x))
            return {}
        sys.stderr.write("SUBSEARCH %s %s %s\n" % (srv, k, x))
        return [{"Id": "os-%s-%d" % (x, i), "Name": "Release.%d.srt" % i, "ProviderName": "Open Subtitles",
                 "ThreeLetterISOLanguageName": x} for i in (1, 2)]
    if re.match(r"/Videos/\w+/\w+/Subtitles/\d+/0/Stream\.srt$", path):
        return ("text/plain", SRT)
    m = re.match(r"(?:/Users/\w+)?/Items/(\w+)/(Similar|LocalTrailers|SpecialFeatures)$", path)
    if m:
        if m.group(2) == "Similar":
            return {"Items": [jf_movie(i, srv) for i in (3, 4, 5)]}
        if m.group(1) not in ("m1", "m2", "s1"):
            return []
        if m.group(2) == "LocalTrailers":
            return [{"Id": "t1", "Type": "Trailer", "Name": "Trailer", "RunTimeTicks": 120 * 10 ** 7, "ImageTags": {"Primary": "x"}}]
        return [{"Id": "x1", "Type": "Video", "ExtraType": "BehindTheScenes", "Name": "Making of", "ImageTags": {"Primary": "x"}}]
    m = re.match(r"/Users/\w+/Items/(\w+)$", path)
    if m and m.group(1) in ("t1", "x1"):
        return {"Id": m.group(1), "Type": "Trailer", "Name": "Trailer", "MediaSources": [{"Id": m.group(1), "MediaStreams": [{"Type": "Audio", "Index": 1}]}]}
    if m and m.group(1).startswith("b") and m.group(1)[1:].isdigit():
        return jf_big(int(m.group(1)[1:]))
    if m:
        it = jf_all().get(m.group(1))
        if it and it["Type"] in ("Movie", "Episode", "Trailer"):
            hdr = it["Id"] == "m1"
            it = dict(it, MediaSources=[{"Id": it["Id"], "DefaultAudioStreamIndex": 1, "MediaStreams": [
                {"Type": "Video", "Width": 3840 if hdr else 1920, "Height": 2160 if hdr else 1080, "Index": 0,
                 "VideoRange": "HDR" if hdr else "SDR", "VideoRangeType": "HDR10" if hdr else "SDR"},
                {"Type": "Audio", "Index": 1, "DisplayTitle": "English - AAC - 5.1 - Default"},
                {"Type": "Audio", "Index": 2, "DisplayTitle": "Dansk - AC3 - Stereo"},
                {"Type": "Subtitle", "Index": 3, "DisplayTitle": "English - SUBRIP"},
                {"Type": "Subtitle", "Index": 4, "DisplayTitle": "Dansk - SUBRIP - External", "IsExternal": True}] +
                [{"Type": "Subtitle", "Index": x, "DisplayTitle": "Dansk - OpenSubtitles", "IsExternal": True}
                 for x in STATE["jfsubs"].get(it["Id"], [])]}])
        if it and it["Type"] in ("Movie", "Series"):
            it = dict(it, People=[{"Id": "p%d" % i, "Name": "Actor %d" % i, "Role": "Role %d" % i, "Type": "Actor"} for i in range(1, 6)])
        return it
    if re.match(r"/Users/\w+/Items$", path):
        if "SearchTerm" in q:
            w = q["SearchTerm"][0].lower()
            return {"Items": [x for x in jf_all().values() if w in x["Name"].lower() or w in x.get("SeriesName", "").lower()]}
        types = q.get("IncludeItemTypes", [""])[0]
        if types.startswith("BoxSet"):
            items = JF_COLL
        elif types.startswith("Playlist"):
            items = JF_PL
        elif par in ("c1", "c2"):
            items = [jf_movie(i, srv) for i in ((0, 2, 5) if par == "c1" else (1, 6))]
        else:
            items = ([jf_movie(i, srv) for i in range(len(MOVIES))] if par == "lib1" else [jf_series()] if par == "lib2"
                     else [jf_big(i) for i in range(len(BIG))])
        if "NameStartsWith" in q:
            w = q["NameStartsWith"][0].lower()
            items = [x for x in items if x["Name"].lower().startswith(w)]
        if q.get("NameLessThan") == ["A"]:
            items = [x for x in items if not x["Name"][0].isalpha()]
        if q.get("Genres") and par == "lib3":
            g = JF_GENRES.index(q["Genres"][0]) if q["Genres"][0] in JF_GENRES else 0
            items = [x for i, x in enumerate(items) if i % 5 == g]
        st, n = int(q.get("StartIndex", ["0"])[0]), int(q.get("Limit", ["50"])[0])
        return {"Items": items[st:st + n], "TotalRecordCount": len(items)}
    if path == "/Genres":
        return {"Items": [{"Name": g, "Id": "g%d" % i, "ImageTags": {"Primary": "x"} if i % 2 == 0 else {}}
                          for i, g in enumerate(JF_GENRES)]}
    m = re.match(r"/Shows/(\w+)/Seasons$", path)
    if m:
        return {"Items": [jf_season(s) for s in EPS]}
    m = re.match(r"/Shows/(\w+)/Episodes$", path)
    if m:
        s = int(q.get("SeasonId", ["se1"])[0][2:])
        return {"Items": [jf_ep(s, e) for e in range(1, EPS[s] + 1)]}
    if path.startswith("/Sessions/Playing"):
        b = json.loads(h.body or b"{}")
        STATE["pos"][b.get("ItemId", "")] = b.get("PositionTicks", 0)
        sys.stderr.write("REPORT %s %s %s\n" % (srv, path, b.get("ItemId")))
        return {}
    m = re.match(r"/Users/\w+/PlayedItems/(\w+)$", path)
    if m:
        (STATE["played"].add if h.command == "POST" else STATE["played"].discard)(m.group(1))
        sys.stderr.write("MARK %s %s %s\n" % (srv, h.command, m.group(1)))
        return {}
    if path == "/Users/AuthenticateByName":
        b = json.loads(h.body or b"{}")
        if b.get("Pw") != "pw":
            return 401
        return {"AccessToken": "JFTOKEN-" + srv, "User": {"Id": "u1", "Name": b.get("Username", "")}, "ServerId": "jfmock-" + srv}
    if path == "/Sessions/Logout":
        return {}
    if path.startswith("/MediaSegments/"):
        return {"Items": [{"Type": "Intro", "StartTicks": 5 * 10 ** 7, "EndTicks": 20 * 10 ** 7}]}
    return None


class H(BaseHTTPRequestHandler):
    server_kind = "plex"

    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="application/json"):
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def stream(self):
        if not VIDEO:
            return self.send(404, b"")
        data = open(VIDEO, "rb").read()
        n, a, b = len(data), 0, len(data) - 1
        r = self.headers.get("Range")
        if r:
            m = re.match(r"bytes=(\d*)-(\d*)", r)
            a, b = int(m.group(1) or 0), int(m.group(2) or n - 1)
            self.send_response(206)
            self.send_header("Content-Range", "bytes %d-%d/%d" % (a, b, n))
        else:
            self.send_response(200)
        self.send_header("Content-Type", "video/mp4")
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(b - a + 1))
        self.end_headers()
        try:
            self.wfile.write(data[a:b + 1])
        except BrokenPipeError:
            pass

    def handle_any(self):
        u = urllib.parse.urlparse(self.path)
        q = urllib.parse.parse_qs(u.query)
        path = u.path
        n = int(self.headers.get("Content-Length") or 0)
        self.body = self.rfile.read(n) if n else b""
        kind = self.server_kind
        sys.stderr.write("REQ %s %s %s\n" % (kind, self.command, path))
        if any(f.search(path) for f in FAIL):
            return self.send(500, b"{}")
        if kind == "emby":
            if not path.startswith("/emby/"):
                return self.send(404, b"")
            path = path[5:]
        if kind == "plex":
            if path.startswith("/photo/:/transcode"):
                inner = q.get("url", [""])[0]
                w, hgt = int(q.get("width", ["400"])[0]), int(q.get("height", ["600"])[0])
                return self.send(200, picture(inner.split("/")[-1], w, hgt, len(inner), inner), "image/jpeg")
            if path.startswith("/library/parts/") and self.command == "GET":
                return self.stream()
            if q.get("X-Plex-Token", [self.headers.get("X-Plex-Token", "")])[0] != "PLEXTOKEN":
                return self.send(401, b"{}")
            r = plex(self, path, q)
        else:
            m = re.match(r"/Items/(\w+)/Images/(\w+)", path)
            if m:
                w = int(q.get("maxWidth", ["0"])[0] or 0) or 400
                hgt = int(q.get("maxHeight", ["0"])[0] or 0) or (w * 9 // 16 if m.group(2) != "Primary" else w * 3 // 2)
                if m.group(2) == "Logo":
                    return self.send(404, b"")
                return self.send(200, picture(m.group(1), w, hgt, len(m.group(1)), ("poster/" if m.group(2) == "Primary" else "art/") + m.group(1)), "image/jpeg")
            if re.match(r"/Videos/\w+/stream", path) and "Subtitles" not in path:
                return self.stream()
            r = jf(self, path, q, kind)
        if r is None:
            return self.send(404, b"{}")
        if isinstance(r, int):
            return self.send(r, b"{}")
        if isinstance(r, tuple):
            return self.send(200, r[1].encode(), r[0])
        self.send(200, json.dumps(r).encode())

    do_GET = do_POST = do_PUT = do_DELETE = handle_any


def serve(kind, port):
    cls = type("H_" + kind, (H,), {"server_kind": kind})
    ThreadingHTTPServer(("127.0.0.1", port), cls).serve_forever()


if __name__ == "__main__":
    for kind, port in (("plex", 32499), ("jellyfin", 18097), ("emby", 18098)):
        threading.Thread(target=serve, args=(kind, port), daemon=True).start()
    sys.stderr.write("peezy-mock: plex :32499, jellyfin :18097, emby :18098\n")
    threading.Event().wait()
