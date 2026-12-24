# Open source and privacy

[Back to the README](README.md).

Everything that runs in Linux on the box is open source, so you can always check what data the box collects and sends. Closed software such as Spotify's SDK, Widevine or Google Cast is not used.

The one opt-in exception: apps that need a closed module to play (DRM, e.g. TV 2 Play with Google's Widevine) are hidden in the App Store until you tick *Show apps that need closed software* at the bottom of the store. The Widevine module is then downloaded from Raspberry Pi's official archive the first time you play, and deleted when you uninstall the app.

**Network monitor** (*Settings → Network → Network monitor*) shows live which programs on the box have connections and where they go: the internet (orange), the local network (blue), and ports the box listens on (gray).

**What stays on the box:** the logs are kept on the box's SD card and never sent anywhere by themselves - you download them from the phone page when you want to. The phone page (from 1.0.25) encrypts what it sends with a key from a QR code on the TV, which never travels over the network, so logins and YouTube cookies cannot be read by others on your network; its web server runs without root.

**Android screen mirroring** stays on the local network: the phone sends an encrypted MPEG-TS stream (XSalsa20-Poly1305 with the QR code's key) straight to the box on port 7400. It only starts when you press the mirror button or quick settings tile and grant screen capture; the notification shows it is on, with Stop. Sound capture uses the playback-capture permission (not the microphone) and only on Android 10+ when RECORD_AUDIO is allowed. Nothing is stored by the box or sent anywhere else.

The box only contacts outside services when you use a feature, with one exception: the anonymous usage count (one version number a day, can be turned off). Apps only do so when they are installed:

| Service | When |
|---|---|
| plex.tv and your Plex servers | Plex (including Plex cast: registers the box at plex.tv and polls your own server for commands) |
| Your Jellyfin server | Jellyfin, "Play On" |
| plex.tv and your Plex, Jellyfin and Emby servers | Peezy (sign-in, your libraries, playback progress; the logins are kept in the app's own folder, readable only by the system, and deleted when you sign out or uninstall) |
| YouTube (via yt-dlp) | YouTube, YouTube cast |
| api.twitch.tv, id.twitch.tv, irc.chat.twitch.tv | Twitch (login, lists, anonymous chat) |
| api.drtv-platform.dr.dk, production.dr-massive.com, login.dr.dk + DR's image and video servers | DRTV (login only if you sign in) |
| auth.tv2.dk, play.tv2api.dk, pages-graph.discovery.tv2api.dk + TV 2's video and license servers | TV 2 Play (login, pages, playback, Widevine license) |
| archive.raspberrypi.com, deb.debian.org, snapshot.debian.org | TV 2 Play: the Widevine module and NSPR, once, the first time you play |
| Your Seerr server, TMDB images | Seerr |
| netflix.com (public top 10 data file) | Seerr → Netflix top 10 |
| Your Flimmertv server (local network), TMDB images | Flimmer |
| Your IPTV provider | Live TV |
| Your Immich server | Immich, and the screensaver's photos when Immich is signed in |
| Your Home Assistant (REST API with your access token) | Home Assistant (every 4 s while the app is open; the notification helper every 5 s while it is installed), Cameras |
| Your cameras (RTSP, Reolink, Synology, Home Assistant) | Cameras (a still about every second while the app is open; the live picture starts when you press OK on a camera and stops when you close it) |
| Your Plex and Jellyfin servers | Channels (the whole library, at most every 6 hours, kept in memory only) |
| raw.githubusercontent.com (libretro-thumbnails) | Retro games: box art by the game's file name |
| radio-browser.info and the radio stations' own servers | Radio (station lists, logos, the stream) |
| api.open-meteo.com, geocoding-api.open-meteo.com | Weather (every 20 minutes; the town search) |
| api.energidataservice.dk | Electricity price (prices at startup, every 6 hours and at 13:15; grid tariffs every 6 hours) |
| data.elprisapi.dk | Electricity price, only with a grid company chosen or when Energi Data Service does not answer: at most every 6 hours, to cross-check the grid tariffs or stand in for Energi Data Service. Sends the price area and the grid company (no account, the key is the app's own) |
| Your TeslaMate's MQTT server (local network) | Tesla |
| tile.openstreetmap.org | Tesla → Map (off until you turn it on) |
| Your Plex/Jellyfin server | Subtitle search in the player in Plex and Jellyfin asks your own server first (it searches its own subtitle sources and saves the one you choose next to the file) |
| api.opensubtitles.com | Subtitle search in the player with your own OpenSubtitles key (the title or TMDB id and your languages; your login when you download) |
| itunes.apple.com, musicbrainz.org, coverartarchive.org | Cover art for Bluetooth music (artist and album or track; can be turned off) |
| api.github.com, github.com | Updates, the App Store and its tools (yt-dlp and Node.js for YouTube) |
| pool.ntp.org | Setting the clock at startup |
| notatv-stats.notaapp.workers.dev (our own Cloudflare Worker, `server/stats`) | Anonymous usage count: once a day only the version number (e.g. `1.0.27`). No box id, account or settings, and the Worker stores no IP address. Turn it off under *Settings → System → Send anonymous usage count*. **Problem reports:** only when you choose *Settings → System → Send a problem report* and press Send: your text, the version, the board (e.g. Raspberry Pi 5), the uptime and the last lines of the user interface's log. Before anything leaves the box, IP (IPv4 and IPv6) and MAC addresses, e-mail addresses, server names, the logins and query part of web, network drive and Live TV stream addresses, secret values (token, key, password ..., also in JSON) and long keys are removed. No settings or box id; the Worker stores no IP address |

**Viewing statistics (*Settings → System → Your viewing*)** are only kept on the box (`/data/notatv/stats.log`, two years): which app you used for how long, and the title and series/channel of what you played. They are never sent anywhere. Signing out of an app or uninstalling it deletes its lines; *Keep viewing statistics* off deletes everything and stops it.
