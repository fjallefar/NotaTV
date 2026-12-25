# NotaTV guide

How to use the box. [Back to the README](README.md).

- [Using NotaTV](#using-notatv)
- [Apps](#apps)
- [Casting from your phone](#casting-from-your-phone)
- [Picture and sound](#picture-and-sound)
- [Languages](#languages)
- [Updating](#updating)
- [Troubleshooting](#troubleshooting)
- [Limitations](#limitations)

---

## Using NotaTV

### Remote control

The TV's own remote works over HDMI-CEC. Everything can be done with **the arrows, OK and Back**, so a remote without color keys, a controller or the phone page is enough.

- **OK on something you can watch or hear** (a channel, a video, a station, an episode) opens a sheet with its choices. The first choice plays it, so **OK, OK plays**.
- **OK on anything else** (a folder, a category, a menu item, a button) acts at once.
- **Movies and series** in Plex, Jellyfin, Seerr and Flimmer open their own page with the buttons on it.
- **← (Left)** from the content opens the app's menu: Search, the app's lists and its Settings. In Live TV it is ← from the groups.
- **Hold Back** goes to the home screen.
- **CH+ / CH-** pages up and down in lists (in Live TV it changes channel).

| Where | OK opens |
|---|---|
| Live TV, a channel | *Watch channel*, favorite, program schedule, move favorite. In the TV guide a coming program also offers *Remind me* |
| YouTube, a video | *Play*, *Info and comments*, *Go to channel* |
| Radio, a station | *Listen* (or *Stop*), *Favourite* |
| Plex and Jellyfin, an episode | *Play*, mark as watched or unwatched, remove from *Continue watching* |
| Plex and Jellyfin, a season | *Episodes*, mark the season as watched |
| Flimmer, a request | *Open*, and *Withdraw request* while it is waiting |

**The color keys are shortcuts** to things that are also on the screen: 🔴 Red opens the menu, 🟢 Green info, 🟡 Yellow acts on the selected item (e.g. favorite), 🔵 Blue search. On a PC keyboard, F2-F5 are the color keys, Esc is Back and Enter is OK.

**Typing:** the on-screen keyboard is one row of characters at the top. ←/→ move along it, and holding the arrow goes faster the longer you hold it; ↓ reaches *abc / ABC / 123#*, Space, Delete, Clear and Done. A USB or Bluetooth keyboard and the phone page work too. Prefer all the keys at once? *Settings → Language and subtitles → On-screen keyboard: Grid*.

**During playback:**
- OK pauses and resumes, and Back stops.
- ←/→ seek, and seeking speeds up while you hold the key, from 10 s up to 10 min per step.
- ↓ opens the player menu: the app's own choices at the top (YouTube: *Info and comments*, Live TV: favorite), then subtitles, audio, quality, speed, subtitle search and aspect ratio (Twitch: chat on/off).
- In Live TV, ↑/↓ or CH± changes channel, and → opens the menu.
- Game streaming is the exception: the arrows, OK and Back go to the game, so 🔴 Red opens the menu (a controller quits with Select + Start + LB + RB).

**Home screen** · Choose between two layouts under *Settings → Home screen → Layout*. Both show the same thing: the app in focus fills the screen with its picture and tells you something, like what you can continue, the electricity price for the next 24 hours, the car's battery or the weather for the next hours. When there is no data, you see what the app does. The pictures on Cameras and Immich are illustrations. Your camera feed is never on the home screen, and your photos only if you turn it on.

- **List:** the apps are down the left side. ↑ and ↓ move through them, and with more than seven apps the list goes round. → goes to the *Continue* button, and ← opens the control center.
- **Grid:** six apps in a row. The arrows move between them. ↑ from the top row goes to the *Continue* button, and ↑ again opens the control center.

Press OK to open the app. On the *Continue* button, OK starts the title, and ← and → go through the others. The car, the electricity price and the weather are also in the line by the clock.

**What the apps show** (from 1.0.46): *Settings → Apps → the app → Show on the home screen* turns it on or off for each app. Plex, Jellyfin, Peezy, TV 2 Play and others show what you can continue, Twitch the channels you follow that are live, and Seerr and Flimmer your requests. Immich shows photos from this day in earlier years, or the newest. It is off until you turn it on.

**Home during a film** (from 1.0.46, off until you turn it on): with *Settings → Home screen → Keep the film on the home screen* turned on, the film goes on behind the home screen for a moment and then stops as its background. OK on *Continue* goes on from the same spot. Opening another app lets go of it, and what you have watched is saved as usual. Live TV and the first and last 30 seconds stop at once.

Use *Edit home screen* in the control center to rearrange apps. Press OK to pick up the highlighted app, move it with the arrows and press OK to put it down. Back exits editing.

**Control center:** ← from the list of apps (↑ at the top of the grid), 🔴 Red on the home screen or the Power key. It shows the time, the box's name and address, a **sleep timer** (OK steps through off, 15, 30, 60, 90 and 120 minutes; a message one minute before, then the box goes to sleep, also during a film or a game), shortcuts to Bluetooth, Picture, Network, *Edit home screen* and All settings, and Sleep, Restart and Power off.

**Sleep** (from 1.0.26): the Raspberry Pi cannot suspend, so sleep stops what is playing and turns the TV off over HDMI-CEC; the box itself stays on. A key on the remote, *Turn on* on the phone page or switching the TV to the box's input wakes it again. Turning the TV off with its own remote puts the box to sleep (*Settings → Remotes and devices → Sleep when the TV turns off*), and *Automatic sleep* (*Settings → System*) does it after a few hours without a key press.

**Settings** has its sections on the left and the settings on the right. An orange bar shows where you are, and the section you are in keeps its orange name. Press → to enter the list and Back to return to the menu. The help below the list follows the selection. Settings has ten sections, the everyday ones first: Home screen, Network, Picture, Sound, Language and subtitles, Remotes and devices (HDMI-CEC and Bluetooth), Cast and sharing, Apps, System and Advanced (overclock, HDR metadata, beta updates, troubleshooting log, developer mode).

### Phone page

Scan the QR code under *Settings → Network → Connect a phone* with the phone's camera (or open `http://<box IP>`). The page has four tabs:
- **Remote:** swipe on the touch area to move (one step per swipe, keep the finger still at the end and it keeps going), tap to select - or *Buttons* for arrows and OK. Back, Home, Menu and Play/pause below. While something plays, a card shows what it is with the position, play/pause and ±10 s (live TV: channel up/down), and volume buttons appear. From 1.0.48 the card also has the poster, *Subtitles* and *Audio*, and you can drag on the timeline to jump. Turn the phone on its side to have the touch area and the buttons next to each other.
- **Apps** (from 1.0.48): the apps on the home screen, in the same order. Tap one to open it on the TV.
- **Set up:** Live TV (M3U or Xtream Codes), YouTube (subscriptions, account) and network drive. The fields are emptied once they are sent.
- **More:** turn on, sleep, restart, the sleep timer (from 1.0.48), download logs, and the connection. *This phone* has the swipe sensitivity, the speed when you hold, a place to try them, and the vibration.

**Typing:** when a text field opens on the TV, a text field opens on the phone by itself. What you type shows on the TV as you type; *Done* finishes it, and the field on the phone is emptied.

Keys and text work right away, but a password field on the TV only takes text from a phone that scanned the QR code. **Playlists, logins, network drives, names and YouTube accounts are only saved after you approve them on the TV.**

**Encrypted (from 1.0.25):** the QR code holds a key in the part of the address after `#`, which the browser never sends over the network. The page encrypts everything it sends with it (XSalsa20-Poly1305), so logins, passwords and YouTube cookies cannot be read by others on the network, and the key is also the login - no code to type. A message can only be used once and only within 10 minutes. *New QR code* on the same screen makes a new key; phones with the old one must scan again. In a browser the key is kept only in that tab.

Without the QR code the page asks for the code (set in the setup guide, *Settings → Network → Phone page code*, 6-8 digits; a shorter code from an old version is replaced, and the TV shows the new one). With the code you can use the remote and type text, but **logins, playlists, network drives and YouTube accounts are only accepted encrypted**. 10 wrong codes in 10 minutes lock the page, and it only accepts POST requests of at most 512 KB.

**Android app:** the same page as an app ([`android/`](android/README.md)). Choose *Scan the QR code* in it once; the key is then kept encrypted on the phone until you choose *Disconnect this phone* or make a new QR code on the TV. The phone page code works too: type it, and the app finds the box on the network by itself (with the same limits as on the page: keys and text only, not encrypted). The app finds the box again when it gets a new address, and the phone's volume keys are the TV's while something plays. It works on the home network only, like the page. Only in the app (*More*):
- **Keep the screen on** while the remote is open.
- **Control from the lock screen:** what plays on the TV is in the phone's media controls, with the volume keys. Off by default. It starts when something plays while the app is open, and stops by itself when nothing plays.
- **Mirror the screen and sound** to the TV (Android 10+ for sound): the button on the remote tab (shown when the box can receive it), or the **Mirror to the TV** quick settings tile. It needs the QR code's key, not the page code. A fixed 16:9 stream (1080p, 720p on smaller encoders) is encrypted with the same key as the phone page and sent to the box on port 7400. Stop it with **Stop** in the notification, the tile, or Back on the TV. Locking the phone stops it too. Some apps do not allow their sound to be captured, and protected video (Netflix etc.) is shown black.
- **Quick buttons** in the phone's quick settings: play/pause, TV on/off and Mirror to the TV.
- **Several TVs:** *Add a TV*, and change between them by tapping the name at the top.
- **Share to the TV** (from 1.0.48): choose *Share* in the YouTube app, then NotaTV. Needs YouTube 1.0.16 on the TV.

The web server runs as its own user without access to settings or logins; it only hands requests to a small service that checks them (from 1.0.25). What the page knows about the TV (that a text field is open and its name, what plays) comes back encrypted with the same key, never the text in the field; the box only writes it while a phone page is open and asking, and the page stops asking when it is closed or in the background.

---

## Apps

Everything on the home screen is an app, and NotaTV comes without any: you pick them in the setup guide, and they are downloaded from the **App Store** on the home screen. There you can install more apps, update them (*Update all* when several have updates, with a short card about what is new) and uninstall them. Uninstalling an app deletes everything it has saved on the box, including your sign-in. Each app's settings are in the app's own menu and under *Settings → Apps*.

### Live TV

M3U playlist or Xtream Codes login (live channels only). Channels are grouped by country, and favorites can be sorted. The **TV guide** shows your favorites on a timeline (left/right moves between programs). Channel numbers and now/next come from XMLTV or Xtream's short EPG, and the guide is fetched again every 6 hours. **Reminders:** a minute before a program starts, the TV offers to switch (after the video, if something is playing).

### Plex

Sign in via `plex.tv/link`. Several servers, hubs, libraries, "Continue watching" and direct play. Search covers all servers. Two home styles: *hero* or *focus*. When the server has to convert a film with 5.1 sound (720p/1080p, trailers, HDR conversion), the app asks the server for surround audio instead of stereo. **Plex cast:** the box appears in the cast list in the Plex app on your phone and in app.plex.tv while you are signed in to Plex here; the phone can start films, episodes, extras and music and control playback. It can be turned off under *Settings → Apps → Plex → Plex cast*.

### Jellyfin

Server address, username and password. Libraries, a series page with seasons and episodes, "Continue watching" and "Next episode". Always plays the original file (no server transcoding), with the audio and subtitles chosen for your Jellyfin user. Progress is reported to the server, which sees the box under its own name. *Play On* from the Jellyfin app also takes a whole season or playlist, with next, previous, *Play next* and *Add to queue*.

### YouTube

yt-dlp with Node.js and mpv. Videos are resolved while they are in focus, so playback starts almost at once. Up to 1080p on a Raspberry Pi (1440p and 4K are greyed out: YouTube only has them as VP9/AV1). Optional account via cookies from the phone page (the QR code in the app opens the right form); subscriptions can be imported from Google Takeout. Removing the last account also deletes the subscriptions and history on the box.

### Twitch

Sign in with a code or QR code at `twitch.tv/activate`. Following, Popular, Categories and Search. Chat is read anonymously and shown as a sidebar. Quality from 1080p to 360p.

### DRTV

DR's live channels (DR1, DR2, DR Ramasjang, DRTV Ekstra, TVA Live) with now and next, the front page, categories, A-Z, kids and search. Series with seasons, resume, skip the end credits and next episode. Without DRM. Live TV, the lists and search work without an account. DR only plays programmes for a DR account (free, created on dr.dk): choose *Sign in* in the menu. Some older programmes still play without one. The account also adds DR's own *Continue watching* and *My list*. Programmes marked *Denmark only* need a Danish internet connection.

### TV 2 Play

Opt-in (closed software, see [Open source and privacy](PRIVACY.md)). Sign in with a code on the TV. Front page, channel list, categories, search, series and episodes, continue watching and subtitles. Needs your own TV 2 Play subscription. Live playback is not supported yet.

### Seerr

Find and request movies and shows (Seerr, Overseerr, Jellyseerr) with your Plex login. Season picker, trailers, "More like this" and Netflix top 10 for your country.

### Flimmer

Find and request movies and series on a Flimmertv server (requests, movies and series in one server). Finds the server on the network (port 7676); sign in with your Flimmertv email and password. Discover, search, a season picker, trailers, "More like this", and *My requests*, where a request still waiting can be withdrawn.

### Music

Receives music from your phone over **AirPlay** (iPhone/iPad/Mac) or **Bluetooth** (any phone). "Now playing" shows cover art, title and progress.

### Radio

Stations from radio-browser.info (free, no login), from your own country or any other. Popular, genres, search, recently played and favourites (the first nine get a number you press on the remote). Keeps playing while you use the rest of the box, with *Now playing* in the top bar; it stops by itself when a video or game starts.

### Games

Game streaming from a PC running Sunshine with our own client `tvmoon`: HEVC decoded in hardware straight to the screen, at 1080p 120 Hz. To pair, type the PIN shown on the TV on `https://localhost:47990` on the PC (Sunshine rejects it on the PC's IP address); Back cancels.

### Weather

Now, the next 24 hours and 7 days from Open-Meteo (open data, no account). The temperature can appear next to the clock. Select Weather on the home screen to see the next hours. The town comes from the time zone until you choose one at the top of the app.

### Electricity price

The Danish spot price with VAT hour by hour, today and tomorrow (from about 13:00), from Energi Data Service. The price now in green, yellow or red, the cheapest hours and a chart. The buttons at the top choose West or East Denmark, your grid company (for the full price with tariffs and tax) and your supplier's surcharge. The price right now is also shown in the home screen's top bar (it can be turned off at the top of the app). The arrows step through the chart hour by hour. A line marks every krone. The prices are remembered, and fetched at startup, every 6 hours and at 13:15.

### Tesla

Reads your own TeslaMate over its MQTT server (port 1883), read only: nothing is sent to the car and nothing is saved on disk. With several cars, tabs at the top show them all (paint, name, battery, state), and ←/→ change car. One screen shows the battery (with the route and arrival time while driving), where the car is (with a dimmed map when *Map* is on), and four tiles: charging, climate, locks and doors (with the car seen from above) and tyres, plus a line with model and software. ← on the first car opens the menu: turn each part on or off, put up to 3 cars small at the top of the home screen, or change server.

### Experimental apps

The App Store lists apps that are not fully tested yet in their own section, *Experimental apps*: **Immich** (your photos, also in the screensaver), **Home Assistant** (lights, heat, scenes and notifications on the TV), **Cameras** (Home Assistant, Synology Surveillance Station, Reolink and other RTSP cameras: search the network, tick several at once; the pictures in the grid update every second; OK on a camera to watch it in a window over the other cameras, rename or remove it; a doorbell view; a login the Synology refuses is only tried again after 30 minutes, or when you sign in or choose its cameras again, so the NAS does not block the box), **Channels** (your own TV channels made from Plex or Jellyfin), **Retro games** (NES, Game Boy and PlayStation through RetroArch) and **Peezy** (Plex, Jellyfin and Emby in one app: several servers at once, continue watching and search across them, libraries with tabs and an A-Z bar, audio and subtitle choice, subtitles searched by your server, quality and surround under Settings - Apps - Peezy). They may have bugs - a problem report helps.

### Media

USB drives are mounted automatically. SMB network drives (with a login or as a guest) and NFS drives (`nfs://server/path`, NFSv4 or v3). In an address with a login, the password may have an `@` in it but not a `/`: then leave the login out of the address, and the box asks for it. Plays movies, music and pictures.

**Host it yourself:** [SELF-HOSTING.md](SELF-HOSTING.md) lists, per app, the server software it talks to (Jellyfin, Seerr, Sunshine, TeslaMate, Live TV playlists …) with links to each project.

**Finding servers** (Plex, Jellyfin, Seerr, Flimmer, TeslaMate) only searches your local network: Plex GDM, Jellyfin UDP 7359, and a scan of your own subnet for the other servers' ports.

**Search subtitles** (Plex and Jellyfin): choose *Search subtitles* in the player menu. Your own server is asked first - no key needed: Plex searches its own subtitle sources, Jellyfin needs a subtitle plugin on the server and a user allowed to manage subtitles; the one you pick is saved next to the file on the server and turned on. **OpenSubtitles** results come after them if you add a free API key: create an account on opensubtitles.com, make a key under *Consumers* and enter it in *Settings → Language and subtitles*, together with your OpenSubtitles username and password (OpenSubtitles may refuse downloads without a login). Movies are found by their TMDB id, episodes by show, season and episode; the subtitle you pick is turned on at once.

---

## Casting from your phone

Google Cast/Chromecast cannot be built as open source, because phones require a Google-signed certificate in the receiver. NotaTV offers these instead:

| Method | From |
|---|---|
| **AirPlay** audio (shairport-sync) | iPhone, iPad, Mac: any app, including Spotify |
| **Bluetooth** audio (BlueZ + bluez-alsa) | Any phone: any app, including Spotify |
| **DLNA** receiver (libupnp) | BubbleUPnP, "Cast to Device" in Windows, VLC … |
| **Plex cast** | The Plex app on your phone and app.plex.tv (signed in to Plex on the TV) |
| **Jellyfin "Play On"** | The Jellyfin app |
| **YouTube cast** (DIAL + YouTube lounge) | The YouTube app: Cast, or "Link with TV code" |
| **AirPlay screen mirroring** (UxPlay) | iPhone, iPad, Mac (shown as "NotaTV (screen)") |
| **Android screen mirroring** (NotaTV app) | Android phones with the app: screen, and sound on Android 10 or newer |

- **YouTube cast** goes through YouTube's servers because the protocol requires it. **Plex cast** goes through your Plex server, which relays the commands to the box; the box opens no port. **DLNA** stays on the local network and only plays addresses there (http, https, rtsp).
- **Plex cast** only takes commands from your own Plex account (through your server) and only plays from servers the box already knows. It never asks on the TV. **AirPlay screen mirroring** asks for the box's 4-digit code the first time (shown on the TV and under *Settings → Cast and sharing*).
- **Android screen mirroring** stays on the local network and is encrypted with the key from the TV's QR code, so the phone must have scanned it in the app; the TV asks nothing. A second phone replaces the first, and Back on the TV stops it. Turn it off under *Settings → Cast and sharing*.
- The first time a phone or PC wants to play through DLNA or YouTube cast, the TV asks whether it may. The first YouTube cast from a new phone fails while the TV asks: choose Allow, then cast again.
- A new cast takes over from what is playing.
- **Firewall:** the box's services (phone page, AirPlay, Android mirroring, cast, DLNA, SSH) only answer devices on the local network. If the box cannot work out its own network, it answers the usual private home networks (such as 192.168.x.x and 10.x.x.x) and nobody else.

**Bluetooth pairing:** *Settings → Remotes and devices → Pair a phone* makes the TV visible for 3 minutes. The phone and the TV show the same code, and you confirm it on the TV, so nobody can pair without that confirmation. Otherwise the TV is only visible while Music is open. *Pair a controller or keyboard* finds controllers, keyboards and mice in pairing mode; a keyboard that needs a code shows it on the TV.

---

## Picture and sound

- **HDR10** output, on the Pi with 12-bit YCbCr 4:2:2 and BT.2020.
- **Frame rate matching:** the TV switches to the video's frame rate (23.976/24/25/50/59.94/60 Hz).
- The box reads the display's EDID. On a display without HDR the HDR settings (also for game streaming) are locked and HDR is never sent. Surround passthrough only uses the audio formats the TV or receiver lists.
- **Always HDR** keeps the TV in HDR all the time: the menus are drawn in PQ and SDR video is converted on the GPU.
- **Audio** goes to HDMI by itself. Dolby/DTS and TrueHD/DTS-HD can be passed through, and lip sync can be adjusted. For surround over ARC (not eARC), turn on *Surround passthrough* and turn off *TrueHD / DTS-HD*: audio that cannot go over ARC is re-encoded to Dolby Digital 5.1.

---

## Languages

The user interface is in **English** (the default) and **Danish**. Change it under *Settings → Language and subtitles → Language* or in the first step of the setup guide. The default subtitle and audio languages, Seerr's metadata language and the country list follow it. The keyboard layout (on-screen and physical) is Danish when the language is Danish or the country is Denmark, Greenland or the Faroe Islands, otherwise US.

---

## Updating

*Settings → System → Update NotaTV* downloads the newest release from GitHub, checks its SHA256 and installs it. Your settings and sign-ins are kept.

- **Safe against power cuts:** nothing is changed until the whole package is downloaded and checked, and each file is written with a single rename, so the box has either the old or the new version. An interrupted update is finished at the next boot. The kernel is kept as two complete sets on the boot partition, and an update switches between them with one small write.
- **Undo last update** (same menu) puts the previous version back, never one that failed to start. This also happens by itself if the user interface keeps crashing right after an update.
- **An app that crashes** NotaTV twice in a row right after start is turned off, and the box says which one. It stays installed: a new version from the App Store is loaded again, and *Install* in the App Store tries it once more.
- **Update reminders:** the box looks for a new release twice a day and shows a reminder on the home screen at most every other day. Turn it off under *Settings → System → Update reminders*; then the box never contacts GitHub by itself.
- **Anonymous usage count** (from 1.0.27): once a day the box sends only its version number, so we can see how many boxes are in use. No box id, account, settings or address is sent or stored. Turn it off under *Settings → System → Send anonymous usage count*. Details in [Privacy](PRIVACY.md); the server's code is in [`server/stats`](server/stats).
- The update card shows a short summary of what is new (from [CHANGELOG.md](CHANGELOG.md)).
- **A new kernel is tried once** (from 1.0.25): if it does not start, the box goes back to the previous version by itself at the next start - no new flash.
- **Beta updates** (*Settings → Advanced*): get new versions and apps before everyone else, to test them. They can have errors.
- **yt-dlp and Node.js** (for YouTube) are not part of the system from 1.0.25: the box fetches them from the App Store into `/data`, so they can be updated without a system update. Right after updating to 1.0.25, YouTube says so while they are downloaded.

---

## Troubleshooting

**Send a problem report:** *Settings → System → Send a problem report*. Write what went wrong (or nothing), and the box shows what will be sent before you press *Send*: your text, the version, the board, how long it has been on and the last lines of the log, with IP (IPv4 and IPv6) and MAC addresses, e-mail addresses, server names, logins, passwords, codes and keys removed. No settings. You get a report number.

**Get the logs without SSH:** *Settings → System → Get the logs* shows the box's address and code. Open it on a phone or computer and press *Download logs*: one `.tar.gz` with all logs, system info and settings, with passwords, tokens and logins removed. Nothing is sent anywhere by itself. For more detail, turn on *Settings → Advanced → Troubleshooting log* first: every network request is logged, and the logs are kept across restarts until you turn it off.

**The box restarted by itself?** From 1.0.25 the log is kept on the SD card (only new lines, every 15 minutes - a few KB a day), and at every start the box notes whether the last run ended normally, when it was last alive, whether it had lost power, and any crash message from the kernel. Get the logs as above and look at `kept/notatv.log` and `kept/crash-*`. A start nobody asked for does not turn the TV on.

**A box stuck on an update** ("Restart the box to finish the (previous) update" again and again): the updater in 1.0.0-1.0.2 could not finish an update that changes the kernel. Turn on *Settings → Advanced → Developer mode (SSH)*, log in with `ssh root@<ip>` (password `notatv` on those versions) and run the fixed updater once. It finishes the update and restarts the box:
```
curl -fsSL https://raw.githubusercontent.com/fjallefar/NotaTV/main/external/board/rpi4/overlay/usr/libexec/notatv/update -o /tmp/update-fix && sh /tmp/update-fix resume
```
Then update under *Settings → System → Update NotaTV*. If it says "Restart the box to finish the update", restart once more.

**Menus or a camera's picture stutter after 20 seconds without a key?** From 1.0.50 the menus are drawn only about 4 times a second while nothing moves, and at most 30 when something does. Set `idle_30fps=0` in `/data/notatv/notatv.conf` and restart to turn it off (and tell us).

**Torn frames?** Set `kms_finish=1` in `/data/notatv/notatv.conf` and restart.

**Black screen on a 4K TV since 1.0.28?** From 1.0.28 the menus run in 4K at 60 Hz when the TV offers it. In RGB that is HDMI 2.0, and the TV must switch on "scrambling" when the box asks over HDMI (SCDC). Some TVs do not on some inputs and show nothing. From 1.0.30 the box reads that back: if the TV did not switch it on, it asks "Can you see this?" and switches back after 15 seconds without an answer (4K60 as YCbCr 4:2:0 if the TV offers it, otherwise 1080p60). Choose *Switch back*, or let it happen twice, and the box remembers it for that TV. To turn 4K60 RGB off for every TV: `hdmi20=0` in `/data/notatv/notatv.conf` and restart. Films in 4K at 24/25/30 Hz still play in 4K. No picture to turn on SSH with? The Pi 4's second HDMI port never uses 4K60 RGB: plug the TV in there, turn on *Developer mode (SSH)*, set it, and move the cable back.

**The TV keeps saying a device was connected, or the box only shows a picture sometimes?** Some TVs (e.g. a TCL) hold the HDMI hot-plug line low while they are on. Up to 1.0.29 the box then saw no TV, and every short blip on the line made it announce itself again over HDMI-CEC. From 1.0.30 a TV that answers on HDMI counts as connected. If it causes trouble on your TV, add `vc4.notatv_ddc_detect=0` to the active `cmdline.txt` on the boot partition (after an update it is the one in `nota-a/` or `nota-b/`, see `notatv-slot.txt`) and tell us. An old `vc4.force_hotplug=1` is no longer needed: remove it from the root `cmdline.txt`, which an update copies into the new kernel set.

**Playback, YouTube or AirPlay stopped working after 1.0.21?** Since 1.0.21 they run as the user `media` instead of root. Set `media_user=0` in `/data/notatv/notatv.conf` and restart to check whether that is the cause (and tell us). Nothing but TV 2 Play played after a fresh 1.0.21 install on Wi-Fi: update to 1.0.22, which fixes it.

**Logs on the box** (with *Developer mode (SSH)*; readable by root only, tokens and passwords masked):

| File | Contents |
|---|---|
| `/tmp/tvshell.log` | User interface (including Bluetooth, DLNA, Jellyfin, Plex and YouTube cast) |
| `/tmp/mpv.log` | Playback (the previous playback in `mpv.log.1`) |
| `/tmp/tvmoon.log` | Game streaming, with statistics every second |
| `/tmp/uxplay.log` | AirPlay screen mirroring |
| `/tmp/shairport-sync.log`, `/tmp/bluealsa.log` | AirPlay audio, Bluetooth audio |
| `/tmp/notatv.log` | Helper scripts |
| `/var/log/messages` | bluetoothd, dbus, avahi |
| `tvmon` (command) | Live temperature, clocks, voltage, throttling and CPU |

---

## Limitations

- **Netflix, Disney+, HBO Max etc. are not supported.** They require Google's Widevine DRM module, which is closed source. The software version (Widevine L3) can run on a Pi, but only up to about 720p, and including it would break the open source principle. Full HD/4K requires Widevine L1 on certified hardware.
- **Spotify has no app.** The open source client librespot is broken for many accounts and the official SDK is closed. Play Spotify via AirPlay or Bluetooth instead.
- **Raspberry Pi 4:** decodes HEVC (4K, 10-bit) and H.264 (up to 1080p) in hardware, but not VP9 or AV1 - that is why YouTube uses H.264 up to 1080p. 4K60 HEVC peaks at about 42 fps, and Dolby Vision plays as HDR10.
- **Raspberry Pi 5:** decodes only HEVC in hardware; H.264 and VP9 up to 1080p are decoded in software by the faster CPU. Game streaming always uses HEVC.
- **TV without HDR (or HDR turned off):** HDR video is tone-mapped to SDR on the GPU with the simplest curve, so the brightest highlights are clipped, and 4K is drawn at 900p and scaled up by the display hardware to keep a full 24 fps. Plex can let the server convert HDR instead (*Apps → Plex*; 1080p, stereo sound for now).
- **Always HDR:** SDR video at 50/60 fps reaches only about 30 fps in this mode.
- Keyboard, mouse and controller input during game streaming is not finished yet.
