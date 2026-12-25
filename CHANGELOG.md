# Changelog

## 1.0.50

> **In short:** Tidied up inside, and the box works less while nobody uses it.
> - The menus rest when nothing on the screen moves
> - Settings and lists are saved more safely if the power goes
> - DRTV plays programmes again with a DR account
> - Open the App Store after updating and choose Update all

<!-- tldr:da
Kort: Ryddet op indeni, og boksen arbejder mindre, når ingen bruger den.
- Menuerne hviler, når intet på skærmen rører sig
- Indstillinger og lister gemmes mere sikkert, hvis strømmen går
- DRTV afspiller programmer igen med en DR-konto
- Åbn App Store bagefter og vælg Opdatér alle
-->

- **Less work while idle:** after 20 seconds without a key, and with nothing moving, the menus are drawn about 4 times a second instead of 30. A key press or
  anything that moves brings the speed back at once. `idle_30fps=0` in `notatv.conf` turns it off.
- **Safer files:** more of the files the system and the apps save are replaced in one step, so a power cut does not leave half a file.
- **DRTV 1.0.10 and 1.0.11:** DR has a new service and requires an account to play programmes. Sign in to DR in the app; live TV needs no account.
- **Seerr 1.0.13 and Flimmertv 1.0.7:** the list of seasons stops at the last one, and *Requested* has the same focus colour in both.
- **All apps:** a new version with the code they have in common written once. They look and work as before, and each app still stands alone.

Not tried on a Raspberry Pi before the release: only the menus and every app on a PC.

## 1.0.49

> **In short:** Casting and mirroring work again: YouTube, Plex, iPhone and Android.
> - YouTube cast works again (link your phone once more)
> - Plex cast is back in the Plex app and on app.plex.tv
> - Mirror an iPhone or an Android phone's screen to the TV
> - A new cast takes over what is playing
> - DRTV: no freeze at sign-out, Back lands on the same row, Play picks the episode you saw last

<!-- tldr:da
Kort: Casting og mirroring virker igen: YouTube, Plex, iPhone og Android.
- YouTube cast virker igen (tilknyt telefonen igen)
- Plex cast er tilbage i Plex-appen og på app.plex.tv
- Mirror en iPhone eller en Android-skærm til TV'et
- En ny cast overtager det, der spiller
- DRTV: ingen frysning ved logud, Tilbage lander på samme række, Afspil vælger det afsnit du så sidst
-->

- **YouTube 1.0.17:** casting from the YouTube app works again. In December YouTube began to require a secret together with the TV's number, and refused boxes
  without it. Phones linked with a TV code must be linked once more.
- **Plex 1.0.19:** Plex cast is back, in the Plex app and on app.plex.tv. The commands come through your own Plex server, so the box opens no port.
- **Android screen mirroring:** the NotaTV app shows the phone's screen on the TV, with sound on Android 10 or newer. It is encrypted with the key from the TV's QR code.
  Needs the new version of the app.
- **AirPlay screen mirroring:** a dropped connection no longer blocks the next mirroring, a busy sound output no longer ends it, about one in 256 codes was
  refused although it was right, and a device that skips the code is turned away.
- **Casting while something plays:** the new cast takes over (YouTube, DLNA, AirPlay, Android, Plex and Jellyfin 1.0.17). Before, it waited until you left what was playing.
- **DRTV 1.0.9:** signing out during a slow request no longer freezes, Back lands on the same row, and *Play* on a series picks the episode you saw last.

## 1.0.48

> **In short:** The phone remote does more, and there is now an Android app for it.
> - Drag on the timeline, choose subtitles and audio, and see the poster on the phone
> - New Apps tab: open an app on the TV from the phone
> - Set how sensitive swiping is, and the sleep timer from the phone
> - New Android app: scan the QR code once and stay connected
> - Open the App Store after updating and choose Update all

<!-- tldr:da
Kort: Fjernbetjeningen på telefonen kan mere, og der er nu en Android-app til den.
- Træk i tidslinjen, vælg undertekster og lyd, og se plakaten på telefonen
- Ny fane, Apps: åbn en app på TV'et fra telefonen
- Vælg, hvor følsomt swipe er, og sæt sluk-timeren fra telefonen
- Ny Android-app: scan QR-koden én gang, og bliv forbundet
- Åbn App Store bagefter og vælg Opdatér alle
-->

- **Phone page, while something plays:** the card has the poster, *Subtitles* and *Audio*, and the timeline can be dragged to jump.
- **Phone page, Apps:** the apps on the home screen, in the same order. If something plays, it is left the way Home leaves it.
- **Phone page, More:** the sleep timer, and under *This phone* the swipe sensitivity, the speed when you hold, the vibration and a place
  to try them. The middle of each slider is how it was before.
- **Phone page, layout:** the touch area fills the height of the phone, and a phone on its side has the touch area and the buttons next to
  each other. Three tips are shown the first time.
- **Android app** (`notatv-remote.apk` on the release when it has been built, or build it from `android/`): the same page, but the phone stays connected and finds
  the box again when its address changes. It has the phone's volume keys while something plays, quick buttons for play/pause and TV on/off,
  control from the lock screen (off until you turn it on), and several TVs. Android 8 or newer.
- **YouTube 1.0.16:** plays a video shared from the Android app. Choose *Share* in the YouTube app on the phone, then NotaTV.

Not tried on a Raspberry Pi or a phone before the release: only the phone page against the TV software on a PC.

## 1.0.47

> **In short:** Many fixes in the system and the apps: fewer lost sign-ins, and things that carry on after sleep and network trouble.
> - AirPlay and Bluetooth music come back after sleep
> - The sleep timer also counts during films and games
> - TV 2 Play stays signed in when the network drops
> - Subtitles work again in films and series on DRTV
> - Open the App Store after updating and choose Update all

<!-- tldr:da
Kort: Mange rettelser i systemet og apps: færre tabte logins, og ting kører videre efter dvale og netværksudfald.
- AirPlay og Bluetooth-musik kommer tilbage efter dvale
- Sluk-timeren tæller også under film og spil
- TV 2 Play forbliver logget ind, når netværket falder ud
- Undertekster virker igen i film og serier på DRTV
- Åbn App Store bagefter og vælg Opdatér alle
-->

- **Player:** a slow subtitle server shows a spinner instead of a black screen after the film. Volume works in the player menu.
  Long titles, track names and messages stay inside the screen.
- **Home screen and dialogs:** Home closes a question as *No* and then goes home. Long messages get a taller card. Signing out of an
  app removes its picture from the background and leaves the other apps' hidden titles hidden.
- **Sleep and the TV:** the sleep timer runs during films and games too. *Switch the TV to the box* turned off is now also respected when the box
  starts and wakes. AirPlay and Bluetooth are started again after sleep.
- **Phone page:** the QR code in the YouTube app opens its account form directly. A password field on the TV only takes text from a phone that
  scanned the QR code. Phone page codes from before they had 6 digits are replaced.
- **Security:** a sign-in is no longer sent along when a server redirects to another one. The Wi-Fi password is no longer visible in the
  list of processes. Network drive addresses are shown without their login. Problem reports hide more kinds of keys.
- **Network drives:** a changed address or login takes effect without a restart.
- **Updates:** *Undo last update* also finds the right version after an earlier undo, and overclocking and an update can no longer
  change the boot files at the same time.
- **Factory reset:** nothing can write old settings or pairings back while it runs.
- **Game streaming (tvmoon):** falls back to 1080p60 when the TV only takes 4K60 in a format games cannot use. Keys held on a keyboard that is
  unplugged are let go. Sound that has fallen behind catches up. The app shows why a stream failed.
- **TV 2 Play:** a network failure no longer signs you out, and Back returns to the same card.
- **DRTV:** subtitles in films and series could not be read by the player. The guide shows what is on just after midnight UTC, *Try again*
  loads the same page, and watching a channel no longer moves the focus on the front page.
- **Cameras:** one slow Synology no longer holds up the others, pictures from Home Assistant come back after it has been away, and
  *Disconnect Synology* is in the Add menu.
- **Live TV:** switching between accounts keeps each one's favorites, recent channels and reminders apart, and a change made on the phone page is followed.
- **Plex, Jellyfin, Seerr, Radio:** a server that does not answer gives a message and *Try again*, and no longer looks like an empty list.
- **Peezy:** positions reach the server in order, the lists are fetched again after playback, and removing a server clears its titles.
- **YouTube:** *Remove account* on the last account also deletes its subscriptions and history. Casting stops accepting phones after signing out.
- **Also fixed:** Channels, Electricity price, Flimmer, Home Assistant, Immich, Media, Music, Retro games, Tesla, Twitch and Weather.

Known and not fixed yet: DRTV can freeze briefly when signing out during a slow request, Back to its front page can land one
row off when signed in, and *Play* does not always choose the episode you saw last. Live channels in TV 2 Play are still not supported. An A/B update does not keep a copy of the firmware files both
systems share (`start4.elf`, `fixup4.dat`), so *Undo last update* does not bring those back.

## 1.0.46

> **In short:** More apps show their own content on the home screen, and it asks less of the box.
> - TV 2 Play, Peezy, Twitch, Seerr, Flimmer and Immich now show something on the home screen
> - Choose per app what the home screen shows: Settings → Apps
> - New choice: Home during a film keeps it ready to continue. Turn it on under Settings → Home screen
> - Open the App Store after updating and choose Update all

<!-- tldr:da
Kort: Flere apps viser deres eget indhold på forsiden, og den kræver mindre af boksen.
- TV 2 Play, Peezy, Twitch, Seerr, Flimmer og Immich viser nu noget på forsiden
- Vælg for hver app, hvad forsiden viser: Indstillinger → Apps
- Nyt valg: Hjem under en film holder den klar til at fortsætte. Slå det til under Indstillinger → Forside
- Åbn App Store bagefter og vælg Opdatér alle
-->

- **Home during a film** (off until you turn it on under Settings → Home screen → Keep the film on the home screen, because it has
  not been tried on a Raspberry Pi yet): it goes on behind the home screen for a moment and then stops as the background, with *Continue*
  on the same spot. Opening another app lets go of it. Works in Plex, Jellyfin, Peezy, DRTV, TV 2 Play, YouTube and Media.
- **On the home screen:** what you can continue from TV 2 Play and Peezy, the channels you follow that are live on Twitch,
  and your requests in Seerr and Flimmer. Immich can show photos from this day in earlier years. It is off until you turn it on.
- **Per app:** Settings → Apps → the app → *Show on the home screen*.
- **Speed:** the home screen and the pages with artwork ask about half as much of the graphics chip as before.
- New versions: Plex 1.0.17, Jellyfin 1.0.15, DRTV 1.0.7, YouTube 1.0.14, TV 2 Play 1.0.13, Twitch 1.0.12, Seerr 1.0.11,
  Flimmer 1.0.5, Immich 1.0.2, Media 1.0.6 and Peezy 2.0.5.

## 1.0.45

> **In short:** The grid is back, Settings has more air, and the whole system now has the same look.
> - Choose a list or a grid under Settings → Home screen → Layout
> - Settings has smaller text and shows more at a time
> - Every app has one fixed picture, and its photo is behind the app too
> - Open the App Store after updating and choose Update all

<!-- tldr:da
Kort: Gitteret er tilbage, Indstillinger har fået mere luft, og hele systemet har nu samme udseende.
- Vælg liste eller gitter under Indstillinger → Forside → Visning
- Indstillinger har mindre tekst og viser mere ad gangen
- Hver app har ét fast billede, og dens foto er også bag selve appen
- Åbn App Store bagefter og vælg Opdatér alle
-->

- **Home screen:** the grid has six apps in a row, with the app in focus told about above. ↑ from the top row goes to what
  you can continue, and ↑ again opens the control center. The list works as before and is still the default.
- **Pictures:** an app's small picture no longer changes with its content. Only the big picture on the home screen shows
  what you can continue. The title and the picture now change together.
- **One look:** the colours and type of the home screen are now used in Settings, the App Store, the setup guide, the
  control center, the player, the start-up picture and the apps. The phone page has the new colours.
- **Weather 1.0.5** and **Electricity price 1.0.8** have more space on the page.
- **Plex 1.0.16**, **Jellyfin 1.0.14** and **DRTV 1.0.6** show sharper artwork on the home screen.
- New versions with the new look: Live TV, Radio, Music, YouTube, Twitch, Seerr, Flimmer, Tesla, TV 2 Play and Peezy.
- **Fixed:** *Edit home screen* could ask to remove a title when the Continue button had focus. It now starts on the apps.

## 1.0.44

> **In short:** A new home screen: one list of apps, and the app in focus fills the screen.
> - Films and series show their artwork, how far you are and a Continue button
> - Electricity price, Tesla and Weather show their numbers right on the home screen
> - Press ← on the home screen for the control center
> - Open the App Store after updating and choose Update all

<!-- tldr:da
Kort: Ny forside: én liste med apps, og den valgte app fylder hele skærmen.
- Film og serier viser deres billede, hvor langt du er, og en Fortsæt-knap
- Elpris, Tesla og Vejr viser deres tal direkte på forsiden
- Tryk ← på forsiden for at åbne kontrolcenteret
- Åbn App Store bagefter og vælg Opdatér alle
-->

- **Home screen:** one list replaces the grid and the carousel, and the choice between them is gone from Settings and
  the setup guide. ↑ and ↓ move through the apps. → goes to what you can continue. ← opens the control center.
- The background is the app's own artwork when it has some, otherwise a photograph for that app.
- The car, the electricity price, the weather and the clock share one line at the top.
- **Electricity price 1.0.7:** the price now, the cheapest three hours and the next 24 hours.
- **Tesla 1.0.7:** battery, range, charge limit and the time until it is full.
- **Weather 1.0.4:** the weather now, when it starts to rain and the next hours.

## 1.0.43

> **In short:** A new home screen and redesigned Settings.
> - Choose a three-row grid or a carousel under Settings → Home screen
> - The background follows the selected app
> - Open the App Store after updating to get the new live tiles

<!-- tldr:da
Kort: Ny forside og nyt design i Indstillinger.
- Vælg gitter med tre rækker eller karrusel under Indstillinger → Forside
- Baggrunden følger den valgte app
- Opdatér dine apps i App Store bagefter for at få de nye levende felter
-->

The interface uses a dark petrol background, warm text and yellow focus. Settings has layout previews,
a fixed section menu and help for the selected row. The new look also covers setup, the control center,
the player controls and the phone remote.

Update your apps in the App Store for the new tile previews in Weather, Electricity price, Music,
Radio, Tesla and Home Assistant. Availability depends on sign-in and data from each service.

### App Store updates 2026-12-22

These updates shipped separately after 1.0.43. Choose **App Store → Update all** to install them.

- **Plex 1.0.15** keeps the selected title in view in long libraries and search results. After playback,
  the list returns directly to your selection.
- **Games 1.0.9** scrolls long lists of games and PCs to keep the selected row visible.
- **Tesla 1.0.6** scrolls the TeslaMate server list so you can reach the manual address option at the end.

## 1.0.42

> **In short:** Many fixes - AirPlay no longer freezes the box, pictures come back after a network failure, and safer undo of updates.
> - AirPlay mirroring no longer freezes the box when it starts
> - Pictures and covers that failed to load are fetched again by themselves
> - Updates: "Undo last update" never picks a version that did not start
> - App Store: several apps in a row are always all installed
> - 17 apps have fixes of their own - see the App Store

<!-- tldr:da
Kort: Mange rettelser - AirPlay fryser ikke længere boksen, billeder kommer igen efter et netværksudfald, og det er mere sikkert at fortryde en opdatering.
- AirPlay-spejling fryser ikke længere boksen, når den starter
- Billeder og covers, der ikke kunne hentes, hentes igen af sig selv
- Opdateringer: "Fortryd sidste opdatering" vælger aldrig en version, der ikke startede
- App Store: flere apps i træk bliver altid installeret alle sammen
- 17 apps har fået deres egne rettelser - se App Store
-->

- **Updates:** a box that came from the old update method could, after an update that failed its trial, switch to that
  failed kernel with "Undo last update" (or the rescue at start). The old slot is now forgotten when it is overwritten.
- **AirPlay:** the saved start of the video is handed to the player from its own thread. Before, the user interface
  waited forever when it was larger than the pipe.
- **Pictures:** a failed download is tried again after 5 s, 15 s, 45 s and then up to every 5 minutes, and a file in the
  cache is never half written.
- **App Store:** the install queue keeps its own copy of what to install, so a catalog that is fetched meanwhile cannot
  change it. A catalog that could not be fetched is asked for again. OK while the list is still loading no longer
  switches the closed-software check box by mistake.
- **DLNA:** new content during playback starts; the volume and mute are right from the start; "Allow this device?" counts
  for the device it was about; the box can be found again after it got a new network address.
- **Bluetooth:** the pairing question closes when the phone gives up.
- **USB and network drives:** a drive with a space in its name is removed again when it is unplugged, and a password with
  an @ in it works for a network drive.
- **Games:** X and Y are right on controllers other than Sony's and Nintendo's; the video cannot hang when the decoder stops.
- **Subtitles:** an expired OpenSubtitles login is renewed.
- **Privacy:** problem reports and the log also hide passwords in JSON and in addresses, the login in Live TV stream
  addresses, and IPv6 addresses.
- **Firewall:** if the box's own network cannot be read, only the usual home networks are let in, instead of everyone.
- **Factory reset** also removes the developer files.
- Fixed: a rare crash when the user interface closed, a possible crash with all apps hidden, the last Danish texts in the
  English player.
- **Apps:** Cameras 1.2.1, Channels 1.0.2, DRTV 1.0.5, Electricity price 1.0.5, Flimmer 1.0.3, Games 1.0.8,
  Home Assistant 1.0.1, Immich 1.0.1, Jellyfin 1.0.13, Live TV 1.0.13, Peezy 2.0.3, Plex 1.0.14, Radio 1.0.6,
  Seerr 1.0.9, TV 2 Play 1.0.11, Twitch 1.0.10, YouTube 1.0.12.

## 1.0.41

> **In short:** Wi-Fi connects much faster when the box starts.
> - Wi-Fi: on a WPA2 network the box is online in 8-9 seconds instead of about a minute

<!-- tldr:da
Kort: Wi-Fi forbinder meget hurtigere, når boksen starter.
- Wi-Fi: på et WPA2-netværk er boksen på nettet efter 8-9 sekunder i stedet for omkring et minut
-->

- **Wi-Fi:** the box only turns on protected management frames (PMF) when the network offers WPA3. On a plain WPA2
  network the Pi's Wi-Fi chip lost the key handshake several times with PMF on, so the box took about a minute to
  connect at start; it now connects in 8-9 seconds. Networks saved by older versions are fixed at start.

## 1.0.40

> **In short:** Safer updates that can never leave the box without a working system, and Cameras 1.2.0.
> - Updates: the new version is kept next to the old one and tried once - if it does not start, the box goes back to the old one by itself
> - Updates: "Undo last update" switches back to the version before in one step, and an update can be larger than before
> - Cameras: OK on a camera opens it in a window over the other cameras - no black screen, no flicker
> - Cameras: the pictures come at once and update every second, and the live picture is there almost at once

<!-- tldr:da
Kort: Sikrere opdateringer, der aldrig kan efterlade boksen uden et system, der virker, og Kameraer 1.2.0.
- Opdateringer: den nye version lægges ved siden af den gamle og prøves én gang - starter den ikke, går boksen selv tilbage til den gamle
- Opdateringer: "Fortryd sidste opdatering" skifter tilbage til versionen før i ét skridt, og en opdatering må være større end før
- Kameraer: OK på et kamera åbner det i et vindue over de andre kameraer - ingen sort skærm, intet flimmer
- Kameraer: billederne kommer med det samme og opdateres hvert sekund, og live-billedet er der næsten med det samme
-->

- **A/B system (no new flash needed):** the whole system is now one read-only file on the data partition, with room for
  two. An update writes the one not in use and starts it once (tryboot); after a minute with the user interface up it
  is kept. If it does not start, hangs (hardware watchdog) or the power goes during that first start, the box goes back
  to the version that worked by itself. A box on 1.0.36 or older gets the new updater with this version the old way and
  switches over at the next update. The old system stays on the system partition as the last way out.
- New release files: `notatv-rpi4-system.sqfs`, `notatv-rpi4-boot.tar.gz`, `notatv-rpi4-ab.sha256` (the old update
  package is still made for boxes from before).
- Kernel: squashfs and overlayfs built in; a kernel panic restarts the box after 10 s.
- **Cameras 1.2.0** (needs this system version for the window; older systems open the camera full screen as before).
- System: video can be drawn in the user interface (libmpv) - apps use `vview_open/state/draw/close` (tv.h).
- System: starting a film or Live TV is about 0.15 s quicker (the console's frame is just cleared).

## 1.0.36

> **In short:** Cameras 1.1.0 - Synology, Reolink, a network search and a smooth way to open a camera.
> - Cameras: search the network for Synology Surveillance Station, Reolink and other cameras, and add several at once
> - Cameras: Synology Surveillance Station with one login (also with a 2-step code), Reolink with IP, username and password - the best stream the box plays well is picked by itself
> - Cameras: you choose which cameras to show, also from Home Assistant, and they play in full quality
> - Cameras: OK on a camera gives its options (watch, rename, remove), and a camera grows smoothly from its tile to full screen
> - Fixed: the last Live TV channel no longer shows at the bottom of a camera or another live stream

<!-- tldr:da
Kort: Kameraer 1.1.0 - Synology, Reolink, søgning på netværket og en blød måde at åbne et kamera på.
- Kameraer: søg på netværket efter Synology Surveillance Station, Reolink og andre kameraer, og tilføj flere på én gang
- Kameraer: Synology Surveillance Station med ét login (også med engangskode), Reolink med IP, brugernavn og adgangskode - den bedste stream, boksen afspiller godt, vælges af sig selv
- Kameraer: du vælger selv, hvilke kameraer der vises, også fra Home Assistant, og de spiller i fuld kvalitet
- Kameraer: OK på et kamera giver dets muligheder (se, omdøb, fjern), og et kamera vokser blødt fra sin flise til fuld skærm
- Rettet: den sidste Live TV-kanal vises ikke længere i bunden af et kamera eller en anden live-stream
-->

## 1.0.35

> **In short:** A fix for the box freezing when Home is pressed during playback.
> - Home on the phone page while a video or channel plays no longer freezes the box - the remote and the phone page keep working

<!-- tldr:da
Kort: Rettelse af at boksen frøs, når man trykkede Hjem under afspilning.
- Hjem på telefonsiden mens en video eller kanal spiller fryser ikke længere boksen - fjernbetjeningen og telefonsiden virker videre
-->

### Fixed
- Pressing Home during playback (from the phone page, or a remote that sends Home) froze the user interface: the player
  passed Home on to the menus by putting it back in the key queue, and then read the queue again until it was empty, so
  it took the same Home again forever. The video kept playing, but no key from the remote or the phone page got through
  until the box was restarted. The player now stops reading keys once it is closing, and the menus get the Home.

## 1.0.34

> **In short:** A new phone page, subtitles without a key in Plex and Jellyfin, and Channels that zap quicker.
> - The phone page is new: swipe to move, type on the TV as you write, and see what is playing
> - Search subtitles asks your own Plex or Jellyfin server first - no OpenSubtitles key needed
> - Plex asks for surround sound when the server converts a film; Channels zap quicker and keep running
> - Peezy (experimental) is rebuilt as a real NotaTV app: Plex, Jellyfin and Emby in one

<!-- tldr:da
Kort: En ny telefonside, undertekster uden nøgle i Plex og Jellyfin, og Kanaler der zapper hurtigere.
- Telefonsiden er ny: swipe for at flytte, skriv på TV'et mens du skriver, og se hvad der spiller
- Søg undertekster spørger først din egen Plex- eller Jellyfin-server - ingen OpenSubtitles-nøgle nødvendig
- Plex beder om surround-lyd, når serveren omregner en film; Kanaler zapper hurtigere og kører videre
- Peezy (eksperimentel) er bygget om som en rigtig NotaTV-app: Plex, Jellyfin og Emby i én
-->

**Peezy 2.0 (experimental, in the App Store under Experimental apps)**
- Rebuilt from scratch as a NotaTV app (before: Plezy through Flutter): the download is about 0.5 MB instead of 90 MB, and it plays with NotaTV's own player (HDR, skip intro, next episode, subtitles).
- Plex, Jellyfin and Emby in one app, several servers at once; the layout follows Plezy's TV layout.
- Home: the focused title fills the screen, one row at a time; Continue watching across all servers, copies on two servers shown once.
- Side menu: Home, Libraries (grouped by server, hidden libraries folded away), Search, Settings. Hide, show and order libraries under Settings - Apps - Peezy - Manage libraries.
- Libraries: Recommended, Browse (sort, filters, an A-Z bar), Collections, Playlists and Genres; big libraries load only what is on screen.
- A title's page: seasons, cast, extras and trailer, related titles, and what Play will use (picture, audio, subtitles) - which can be changed there. Plex saves the choice on the server.
- In the player: Search subtitles asks your own server first.
- Settings: quality (Original, or the server converts to 1080p/720p/480p with surround sound when it can - also in the player's menu), and whether audio and subtitles follow the server or NotaTV's languages.
- When something fails it says what and offers Try again or Sign in again; a Plex server that changes address is found again by itself.

**Phone page**
- Rebuilt from scratch with three tabs: Remote, Set up and More.
- Remote: a touch area - swipe to move (keep the finger still to keep going), tap to select - or buttons; Back, Home, Menu, Play/pause.
- While something plays: title, position, play/pause and ±10 s (Live TV: channel up/down), and volume.
- When a text field opens on the TV, the phone opens its own: what you type shows on the TV at once, and *Done* finishes it.
- Set up (Live TV, YouTube, network drive) empties the fields once they are sent and says when to approve on the TV.
- What the page learns from the TV comes back encrypted with the QR code's key; the box only tells it while a phone page is open.
- Keys sent close together are no longer lost, and they reach the TV faster.

**Home screen**
- The carousel shows *Continue watching* / *Recent channels* for the app in focus again.

**Apps**
- Plex 1.0.13: surround sound when the server converts a film with 5.1; subtitle search via the server.
- Jellyfin 1.0.12: subtitle search via the server (needs a subtitle plugin on the server).
- Channels 1.0.1: a channel no longer jumps to the next one after a few programs, zapping back starts where the channel is now, zapping is quicker, and titles without a known length are left out.

## 1.0.33

> **In short:** A new on-screen keyboard, problem reports from the box, and Live TV that follows when you zap.
> - The keyboard is one row of letters at the top - hold the arrow to go faster (the old grid is a setting)
> - Send a problem report from Settings: you see what is sent, and addresses, codes and logins are removed first
> - Live TV: the channel list and the channel banner follow at once when you zap; Tesla has a new, calmer look

<!-- tldr:da
Kort: Et nyt skærmtastatur, fejlrapporter fra boksen og Live TV, der følger med, når du zapper.
- Tastaturet er én række bogstaver øverst - hold pilen nede for at gå hurtigere (det gamle gitter er en indstilling)
- Send en fejlrapport fra Indstillinger: du ser, hvad der sendes, og adresser, koder og logins fjernes først
- Live TV: kanallisten og kanalbanneret følger med med det samme, når du zapper; Tesla har fået et nyt, roligere udseende
-->

### System

- **On-screen keyboard:** no window any more - a band at the top with the text field and one row of characters
  (abc / ABC / 123#). Holding left or right goes faster the longer it is held, the same on every TV and keyboard
  (some TVs send a held key as new presses; those now count as held too). The keyboard from before is still there:
  *Settings → Language and subtitles → On-screen keyboard: Grid*.
- **Problem reports:** *Settings → System → Send a problem report*. Write what went wrong (or nothing), see what is
  sent, and press Send: the text, the version, the board, the uptime and the last lines of the log. IP and MAC
  addresses, e-mail addresses, server names, logins and secret values are removed on the box first. You get a
  report number.
- **Live TV:** the channel list on the side and the channel banner with its logo did not follow when zapping (the
  player could not read the new channel's file for up to 2 seconds). Fixed for every app that shows something in
  the player.
- **App Store:** a new section, *Experimental apps*, for apps that are not fully tested yet: Channels, Home
  Assistant, Cameras, Immich and Retro games.
- **Side menus:** OK did nothing when a menu was opened with no item chosen. Fixed.

### Apps

- **Tesla** 1.0.4: a new, calmer look. Tabs at the top with all your cars (left and right change car), a battery
  card with the route while driving, a place card where the map is dimmed into the dark design, four tiles
  (charging, climate, locks and doors, tyres) and one line about the car - all on one screen.

## 1.0.32

> **In short:** A warning when the power supply is too weak, and fast seeking in DRTV.
> - The box tells you once if it gets too little power (that can cause stutter and crashes)
> - DRTV: seeking takes under a second instead of a minute or more, and programmes start faster

<!-- tldr:da
Kort: En advarsel, når strømforsyningen er for svag, og hurtig spoling i DRTV.
- Boksen siger én gang til, hvis den får for lidt strøm (det kan give hak og nedbrud)
- DRTV: spoling tager under et sekund i stedet for et minut eller mere, og programmer starter hurtigere
-->

### System

- **Power supply warning:** when the Raspberry Pi's firmware reports under-voltage, a card in the corner (during video
  the player's message line) says the power supply is too weak and which one to use - once per start.
- **Log:** the line about under-voltage in the saved log never appeared (the firmware's value was read as a decimal
  number). Fixed.
- **Release build:** the Peezy step uses the workflow's token for GitHub's API and falls back to Buildroot's source
  mirror when a download site fails.

### Apps

- **DRTV** 1.0.4: DR's programmes are played from their .mp4 files directly instead of through HLS, so seeking takes
  under a second (it took 50-90 seconds or more) and programmes start faster. Subtitles still work. Live channels
  are unchanged.

## 1.0.31

> **In short:** Five new apps, photos in the screensaver, your own viewing statistics, notifications on the TV and a lighter load on the Raspberry Pi 4.
> - New apps in the App Store: Immich, Home Assistant, Cameras, Channels (your own TV channels) and Retro games
> - The screensaver can show your Immich photos, and Settings shows what you watch (only kept on the box)
> - The menus use less of the graphics chip, and rest at 30 frames a second when nobody uses the box

<!-- tldr:da
Kort: Fem nye apps, billeder i pauseskærmen, din egen forbrugsstatistik, beskeder på tv'et og mindre belastning af Raspberry Pi 4.
- Nye apps i App Store: Immich, Home Assistant, Kameraer, Kanaler (dine egne tv-kanaler) og Retrospil
- Pauseskærmen kan vise dine Immich-billeder, og Indstillinger viser, hvad du ser (gemmes kun på boksen)
- Menuerne bruger mindre af grafikchippen og hviler på 30 billeder i sekundet, når ingen bruger boksen
-->

### New apps (App Store)

- **Immich** 1.0.0: your photos and videos from your own Immich server - On this day, Recent, Albums, People, full
  screen with a slideshow (Play), videos in the player. Sign in with the server address and an API key.
- **Home Assistant** 1.0.0: lights, switches, climate, covers and scenes by room, brightness and temperature. Only the
  REST API with a long-lived access token, no open port on the box. Notifications: an automation sets the helper
  `input_text.notatv_notify` to a text, and the TV shows it.
- **Cameras** 1.0.0: cameras from Home Assistant and your own RTSP cameras, live on OK. Doorbell: choose a sensor and a
  camera, and a small live picture shows in the corner when someone rings.
- **Channels** 1.0.0: your Plex and Jellyfin movies and shows as TV channels that are already running (all movies,
  genres, decades, series with many episodes), zap with up and down.
- **Retro games** 1.0.0: your own NES, Game Boy, Game Boy Advance and PlayStation games with RetroArch and free cores
  (FCEUmm, mGBA, PCSX ReARMed), box art from libretro-thumbnails. Home on the remote stops a game.

### System

- **Screensaver with photos:** random Immich photos that glide slowly and fade every 20 seconds, with the clock in a
  corner that moves (burn-in). *Settings → System → Photos in the screensaver*. Without Immich: the clock as before.
- **Your viewing:** *Settings → System → Your viewing* shows hours watched, time per app and the most watched series and
  channels per week, month, year. Logged by the system, only on the box (two years), never sent. Signing out of an app
  deletes its lines; *Keep viewing statistics* off deletes everything.
- **Notifications** (`app_notify`): a small card at the top right, also over the screensaver; during video in the
  player's message line.
- **Pi 4 graphics:** solid areas share the text's GPU call where they can (home screen 71 -> 60 GPU calls a frame, Home
  Assistant 42 -> 28), the background is drawn without blending, and after 20 seconds without a key the menus draw 30
  instead of 60 frames a second (the first key brings 60 back at once). *Show FPS* now also logs GPU calls and overdraw.
- For apps: `app_run_fullscreen` (a program that takes the display), library sharing between Plex/Jellyfin and
  Channels, `app_request_redraw` now works.

### Apps

- **Plex** 1.0.12, **Jellyfin** 1.0.11: share the library with Channels.
- **TV 2 Play** 1.0.10: the background is drawn once instead of every frame (smoother scrolling on a Pi 4).

## 1.0.30

> **In short:** TVs that hide their HDMI hot-plug signal now get a stable picture, and playback works again after updates.
> - A TV that keeps saying "a device was connected" (e.g. some TCL models) now sees the box as one steady device
> - If a TV cannot take 4K60 RGB, the box notices it and switches to a signal the TV shows
> - Fixes playback, YouTube and AirPlay that stopped after updating from the menu

<!-- tldr:da
Kort: Tv'er, der skjuler deres HDMI-hotplug-signal, får nu et stabilt billede, og afspilning virker igen efter opdateringer.
- Et tv, der hele tiden siger "der er tilsluttet et apparat" (fx nogle TCL), ser nu boksen som ét fast apparat
- Kan et tv ikke tage 4K60 RGB, opdager boksen det og skifter til et signal, tv'et viser
- Retter afspilning, YouTube og AirPlay, der holdt op efter en opdatering fra menuen
-->

### System

- **TVs that hold hot-plug low:** some TVs (e.g. a TCL "Beyond TV" on HDMI 2) keep the HDMI hot-plug line low while
  they are on and only blip it. The kernel then said "disconnected" (the box showed nothing), and every blip took the
  box's HDMI-CEC address away and gave it back, so it announced itself again and again and the TV kept saying that a
  device had been connected. New kernel patch 0005: a TV that answers on the HDMI DDC bus counts as connected. The
  hot-plug interrupt still works (unlike `vc4.force_hotplug=1`, which is no longer needed). `vc4.notatv_ddc_detect=0`
  turns it off.
- **4K60 RGB that the TV does not take:** above 340 MHz the TV must switch on HDMI 2.0 scrambling when the box asks.
  The box now reads that back from the TV 3 seconds after setting such a mode and writes it in the log. If the TV did
  not switch it on, it asks "Can you see this?"; without *Keep* in 15 seconds it switches back to 4K60 as 4:2:0 (or
  1080p60). *Switch back*, or no answer twice, is remembered for that TV. `hdmi20=0` in notatv.conf keeps every TV at
  or below 340 MHz.
- **A TV that appears or changes** now always gets a full mode set (the output off, then on), so HDMI 2.0 is set up
  again for it. Before, a mode that was already set was kept, and a TV that had not been there stayed black.
- **Updates from the menu made new folders root-only** (tvshell's umask), e.g. `/usr/libexec/notatv/media`: mpv,
  ffprobe, yt-dlp and UxPlay could not start, so nothing played. New folders get 0755 again, and the update opens the
  ones earlier updates closed.
- *Settings → System → Display* showed "297000x2200" in the 4:2:0 mode; it now says 3840x2160 @ 60 Hz, YCbCr 4:2:0.

Thanks to dennispedersenmedia for the diagnosis and pull requests #4, #5 and #6.

## 1.0.29

> **In short:** 4K at 60 Hz now also works on TVs whose HDMI input only takes 4K60 as YCbCr 4:2:0.
> - No TV setting needed: the box sends 4K60 in the form the TV asks for
> - Also gives 4K60 on the Pi 4's second HDMI port

<!-- tldr:da
Kort: 4K i 60 Hz virker nu også på tv'er, hvis HDMI-indgang kun tager 4K60 som YCbCr 4:2:0.
- Ingen tv-indstilling nødvendig: boksen sender 4K60 i den form, tv'et beder om
- Giver også 4K60 på Pi 4's anden HDMI-port
-->

### System

- **4K60 as YCbCr 4:2:0:** many TVs (e.g. an HDMI input in "standard" mode) list 4K at 60 Hz only as 4:2:0. The Pi's
  HDMI block has no 4:2:0 encoder, so the kernel dropped those modes and the box ran 1080p60. On the wire 4K60 4:2:0
  is a 1920x2160 timing at 297 MHz where each pixel carries two Y samples and Cb or Cr, so NotaTV now packs the menus
  in that form on the GPU, and a kernel patch sends it untouched and tells the TV it is 4:2:0 (VIC 97/96). Used only
  when the input has no ordinary 4K60 but lists it as 4:2:0. 297 MHz also fits the Pi 4's second HDMI port.
- The first time a TV gets it, the box asks "Can you see this?" - choose *Keep*. Without an answer in 15 seconds (no
  picture) it switches back by itself and does not try 4:2:0 on that TV again.
- In that mode the menus are SDR and drawn with one GPU pass more (packing, one texture read per pixel); video still
  plays in an ordinary mode (4K at the video's frame rate, else 1080p).
- `y420_parity=1` in notatv.conf swaps Cb and Cr, should a TV show wrong colors; `y420=0` turns it off.

## 1.0.28

> **In short:** The picture now finds the right resolution on more TVs - 4K at 60 Hz on a 4K TV.
> - The box picks the TV's resolution itself and picks again when the TV wakes up or is changed
> - A message tells you if the TV's input cannot give 4K at 60 Hz

<!-- tldr:da
Kort: Billedet finder nu den rigtige opløsning på flere tv'er - 4K i 60 Hz på et 4K-tv.
- Boksen vælger selv tv'ets opløsning og vælger igen, når tv'et vågner eller skiftes
- En besked fortæller, hvis tv'ets indgang ikke kan give 4K i 60 Hz
-->

### System

- **Display mode:** the menus used the mode the kernel picked at boot. If the TV was in standby or on another input
  then (no EDID), the box could stay in an emergency mode or find no display until it was restarted. Now NotaTV
  picks the mode itself each time the video is set up: 4K at 60 Hz when the TV offers it, otherwise the TV's own
  mode at 50/60 Hz, otherwise its largest 60 Hz mode - never 24/30 Hz for the menus, unless the display has nothing
  else (there is always a picture). If setting the mode fails, the mode that worked is used.
- **TV woke up or was changed:** every 2 s the box checks the HDMI status and EDID. When they change, the video is set
  up again with the right mode. A TV that is connected but hides its EDID (e.g. Google TV in standby) is asked again
  every 5 s. A box started without a display now starts the menus and shows them when a TV is plugged in.
- **No 4K60 on this input:** a message says so once per TV - on a Pi 4 with the TV in HDMI 1 (only HDMI 0 does 4K60),
  otherwise to turn on the enhanced HDMI format for the input and use an Ultra High Speed cable.
- Frame rate match during playback keeps the resolution the menus run in.

## 1.0.27

> **In short:** NotaTV can now count how many boxes are in use - anonymously, and you can turn it off.
> - Once a day the box sends only its version number, nothing else
> - Turn it off under Settings → System → Send anonymous usage count

<!-- tldr:da
Kort: NotaTV kan nu tælle, hvor mange bokse der er i brug - anonymt, og du kan slå det fra.
- Én gang i døgnet sender boksen kun sit versionsnummer, intet andet
- Slå det fra under Indstillinger → System → Send anonym brugstælling
-->

### System

- **Anonymous usage count:** once a day (UTC) the box sends only its version number (e.g. `{"v":"1.0.27"}`) to
  our own Cloudflare Worker, `notatv-stats.notaapp.workers.dev`. No box id, account, settings or name is sent, and
  the Worker stores no IP address - only a count per day and version. The first try is about 2 minutes after
  start, then once an hour until that day's ping has gone through. On by default; turn it off under
  *Settings → System → Send anonymous usage count*. The Worker's code is in `server/stats`, and `PRIVACY.md`
  lists it.

## 1.0.26

> **In short:** The TV no longer turns itself back on after you turn it off.
> - Sleep stops playback and turns the TV off; the box stays on and wakes at a key press
> - Steadier image loading with older network libraries

<!-- tldr:da
Kort: TV'et tænder ikke længere sig selv igen, når du slukker det.
- Dvale stopper afspilningen og slukker TV'et; boksen bliver tændt og vågner ved et tastetryk
- Mere stabil hentning af billeder med ældre netværksbiblioteker
-->

Includes pull request #3 from czingenberg - thank you!

### System

- **Sleep is soft (PR #3):** the Raspberry Pi cannot suspend, so "sleep" went straight on to its wake-up part and
  turned the TV on again (turn the TV off, and it came back 1-2 seconds later). Now sleep stops playback, turns the
  TV off and tells it the box is in standby; the box stays on. A key on the remote, *Turn on* on the phone page or
  the TV switching to the box's input wakes it. What happens in the first 3 seconds of going to sleep does not
  count as a wake-up (sleep itself presses Back to stop the video).
- Image downloads share connections between threads only with libcurl 8.10 or newer; older versions could crash
  now and then (found by the new sanitizer test).

## 1.0.25

> **In short:** New Settings, an encrypted phone page, a beta channel and many fixes.
> - Settings in ten clear sections, the everyday ones first
> - The phone page connects with a QR code and sends everything encrypted
> - The Samsung TV remote works (CEC), and the box no longer turns the TV on after an unplanned restart

<!-- tldr:da
Kort: Nye Indstillinger, en krypteret telefonside, en beta-kanal og mange rettelser.
- Indstillinger i ti tydelige afsnit, det almindelige først
- Telefonsiden forbindes med en QR-kode og sender alt krypteret
- Samsung-fjernbetjeningen virker (CEC), og boksen tænder ikke tv'et efter en uplanlagt genstart
-->

Not tested on a TV yet. Includes pull request #2 from czingenberg (CEC) - thank you!

### System

- **Settings** in ten sections: Home screen, Network, Picture, Sound, Language and subtitles, Remotes and devices,
  Cast and sharing, Apps, System, Advanced. *Edit home screen* is under Home screen; rarely used things are in Advanced.
- **Phone page:** *Settings → Network → Connect a phone* shows a QR code with a key in the part of the address after
  `#` (never sent over the network). The page encrypts every request with it (XSalsa20-Poly1305, tweetnacl), and the
  key is also the login. With the code alone, keys and text still work, but logins, playlists, network drives and
  YouTube accounts are only accepted encrypted. The code is no longer kept in the browser for good.
- **Phone page without root:** the web server runs as its own user and only hands requests to a small service that
  checks them.
- **CEC (PR #2):** `cecd` opens the device non-blocking. Before, it hung waiting for the next event and never answered
  the TV, so a Samsung (Anynet+) remote did nothing. `cec status` checks every HDMI port.
- **Unplanned restarts:** the log's new lines are kept on the SD card (every 15 minutes, a few KB a day), the box
  logs why it started (a clean stop or not, no power, the kernel's crash message via ramoops), and a start nobody
  asked for no longer turns the TV on.
- **More room for updates:** yt-dlp and Node.js are no longer in the system (165 MB); the box fetches them from the
  App Store into `/data`. YouTube says so while they are downloaded the first time.
- **New kernels are tried once** with `tryboot`; if one does not start, the box goes back to the previous version
  by itself - no new flash.
- **Beta updates** (*Settings → Advanced*): get versions and apps before everyone else. Releases can be published as
  beta and promoted to everyone once tested.
- **Easier to read:** small text is at least 24 px, grey text has more contrast, and characters the main font lacks
  (Arabic, Hebrew, Greek, Georgian ...) come from DejaVu Sans instead of being left out.
- Empty screens and errors look the same everywhere, centered under their heading.
- Old passwords and tokens are cleared from memory a minute after they are replaced.
- Every screen is run with AddressSanitizer and UBSan before a release (GitHub Actions).

### Apps

- **Radio:** favourites at the top; *Try again* when the radio directory cannot be reached.
- **Seerr:** says so when the box is not signed in to Plex, with *Local login*; asks before your Plex login is used
  with a server found on the network.
- **Jellyfin:** asks before your login is sent to a server found on the network.
- **Plex:** a server address found on the network is only used when plex.tv lists it for your server.
- **DRTV:** Back during sign-in really cancels it; errors have *Try again*.
- **TV 2 Play:** a reserve address for the Widevine download.
- **YouTube:** one message with *Try again* when YouTube cannot be reached.
- **Twitch, Flimmer, Media:** centered messages; Media reads an empty folder without an error.

## 1.0.24

> **In short:** Security and stability fixes from a code audit.
> - TV 2 Play checks the video data from the network before decrypting it
> - Live TV and the other apps handle low memory without crashing

<!-- tldr:da
Kort: Sikkerheds- og stabilitetsrettelser fra en kodegennemgang.
- TV 2 Play tjekker videodata fra nettet, før de dekrypteres
- Live TV og de andre apps tåler lav hukommelse uden at gå ned
-->

From the audit of 11/11 (`docs/archive/audit-2026-11-11.md`, STATUS B1-B9). Not tested on a TV yet.
Also includes pull request #1 from czingenberg (checked allocations in Live TV, Plex, Jellyfin, YouTube and the
player, bounds checks in `wvserve`) - thank you!

### System

- Checked memory allocation everywhere (`xmalloc` and friends, header-only in `tv.h`, so apps need no new symbol).
  Out of memory ends tvshell cleanly and the session starts it again; it is not counted as an app crash.
- `shell_quote()` is shared and used for every path put into a shell command (TV 2, music pause/resume).
- Screenshots from the phone page (developer mode) can only be written to `/tmp/<name>.bmp`.
- Small clean-ups: one key table for the phone page and the UI test, `m3u_write()` for playlists, the player's
  start-up split into smaller functions.

### Apps

- **TV 2 Play:** the video segment parser in `wvserve` checks every length against the data (a segment could make
  it write past a 16-byte buffer); JSON to TV 2 is escaped; the token file is only replaced by a complete file.
- **Live TV:** the playlist keeps what was read when memory runs out; if the program guide runs out of memory,
  the old guide is kept and the box says so; line breaks in channel names can no longer shift the playlist.
- **Jellyfin, Seerr:** JSON sent to the server is built with cJSON.
- **All apps:** checked allocations; DRTV, Jellyfin, Twitch, TV 2, Plex and Weather share `json_util.h`.

## 1.0.23

> **In short:** New app in the App Store: Peezy, for Plex, Jellyfin and Emby, based on Plezy.
> - Plezy's interface, with NotaTV's own player for video
> - Everything is in the app: nothing is added to the system, and uninstalling removes it all

<!-- tldr:da
Kort: Ny app i App Store: Peezy, til Plex, Jellyfin og Emby, bygget på Plezy.
- Plezys brugerflade med NotaTVs egen afspiller til video
- Alt ligger i appen: intet lægges i systemet, og afinstallering fjerner det hele
-->

### Apps

- **Peezy 1.0.0 (new):** Plezy's interface (GPL-3.0) run by flutter-pi, with NotaTV's own player for video (same OSD,
  subtitles, HDR and passthrough as the Plex app) and libmpv for music. About 33 MB to download. Not made or endorsed
  by the Plezy project.
- The release builds Peezy with its Flutter toolchain (`src/apps/peezy/build/`, kept in `tools/` on the build machine).
- `apps-catalog.py` leaves out an app when a program listed in its `helpers` is missing.

## 1.0.22

> **In short:** A fix for 1.0.21: video plays again when the box is on Wi-Fi.
> - After a fresh install on Wi-Fi, nothing but TV 2 Play would play ("The server did not send ... in time")

<!-- tldr:da
Kort: En rettelse til 1.0.21: video spiller igen, når boksen er på Wi-Fi.
- Efter en ny installation på Wi-Fi kunne kun TV 2 Play afspille ("Serveren sendte ikke ... i tide")
-->

When Wi-Fi was connected from the box's menus (always the case right after a fresh install), the network
settings were saved so that only the system could read them. Since 1.0.21 the video player runs without system
rights, so it could not look up any server by name. The file is now readable again.

## 1.0.21

> **In short:** A safer and sturdier NotaTV, with a newer Linux kernel.
> - A broken app can no longer make the box restart over and over
> - A wrong Wi-Fi password keeps the network you had
> - Video, YouTube and AirPlay run without system rights

<!-- tldr:da
Kort: Et sikrere og mere robust NotaTV med en nyere Linux-kerne.
- En app i stykker kan ikke længere få boksen til at genstarte igen og igen
- En forkert Wi-Fi-kode beholder det netværk, du havde
- Video, YouTube og AirPlay kører uden systemrettigheder
-->

- **Apps that crash:** if the same app makes NotaTV stop twice in a row right after start, it is turned off and the box says so. A new version from the App Store is loaded again, and installing it again tries once more.
- **Wi-Fi:** joining a network with a wrong password no longer removes the network that works. The old one is only replaced when the new one has connected.
- **Without root:** mpv, ffprobe, yt-dlp and UxPlay now run as their own user `media` by default, so a bad video or web page cannot reach your sign-ins or the system. `media_user=0` in `notatv.conf` turns it off for troubleshooting.
- **Linux kernel 6.12.116** (from 6.12.61), with almost a year of fixes for Wi-Fi, Bluetooth, USB drives and security. It is installed with the normal update, no new image needed.
- **Keyboard:** two quick presses of OK no longer drop the second letter (also in password fields).
- **Playback:** if mpv or AirPlay mirroring hangs when you go back, it is stopped after 2 seconds instead of leaving a black screen.
- **Phone page:** a code you choose yourself must now be 6-8 digits. Existing codes keep working until you change them.
- **System:** the box turns on the kernel's protection against symlink tricks in `/tmp`, and the SD card is mounted without access times (fewer writes).
- **Releases** are published only when all files are uploaded, so a box that checks at that moment no longer gets "Download failed".
- PRIVACY.md now lists OpenSubtitles and iTunes (subtitle search and Bluetooth cover art).

## 1.0.20

> **In short:** A calmer home screen with a banner on top, and a new control center.
> - Smaller app tiles, and a banner that shows what you were watching
> - Control center: the button by the clock, or Red or Power on the remote
> - Shared Plex servers with the newest Let's Encrypt certificates can be chosen again

<!-- tldr:da
Kort: En roligere forside med et banner i toppen og et nyt kontrolcenter.
- Mindre app-fliser og et banner, der viser, hvad du var i gang med
- Kontrolcenter: knappen ved uret, eller Rød eller Power på fjernbetjeningen
- Delte Plex-servere med Let's Encrypts nyeste certifikater kan vælges igen
-->

- **Home screen (grid):** 7 smaller tiles per row. The banner stays at the top and fades into the background; the rows slide in under it. It shows what you can continue in Plex, Jellyfin, YouTube and DRTV.
- **Control center:** square buttons at the top right for sleep timer, Bluetooth, picture and sound, network and power. "Edit home screen" is now in here, and the tile in focus shakes a little while you edit.
- **Top bar:** weather, price and cars keep their place when music or radio starts. The date gives way when room is short, and the network icon only shows when there is no network.
- **App Store:** apps that need closed software stay under their check box after installing.
- **Plex:** servers whose certificate uses Let's Encrypt's new chain could not be chosen. The linking certificates (signed by roots already trusted) are now included.

## 1.0.19

> **In short:** The home screen can be a carousel: one row where the app in focus is the biggest.
> - Choose it the first time the home screen opens after the update, or any time under Settings → Home screen
> - New boxes choose it in the setup guide; the grid stays the default

- Home screen: a new layout, *Carousel*: the apps in one row that slides, with the app in focus clearly the biggest. *Edit home screen* moves the apps in it too. The grid is still the default.
- After the update the home screen asks once: *Try the carousel*, *Keep the grid* or *Later* (Later asks again the next time the box starts).
- Setup guide: a new last step, *Home screen*, with a small sketch of each layout.
- Settings: a new section *Home screen* at the top with *Layout*. The quick panel's shortcuts to Network, Picture and sound and Bluetooth still open the right section.

<!-- tldr:da
Kort: Forsiden kan nu være en karrusel: én række, hvor den valgte app er størst.
- Vælg den første gang forsiden åbner efter opdateringen, eller når som helst under Indstillinger → Forside
- Nye bokse vælger i setup-guiden; gitteret er stadig standard
-->

## 1.0.18

> **In short:** Typing an e-mail address works again: @ can be typed on the on-screen and the physical keyboard.
> - On-screen keyboard: Enter on a physical keyboard presses the key you moved to with the arrows (e.g. @)
> - Physical keyboard with a Danish layout: AltGr or Ctrl+Alt with 2 gives @ (and £ $ € { [ ] } | ~ \\ µ as usual)

- On-screen keyboard: after typing on a physical keyboard, Enter always meant Done - also when the arrows had moved to a key on the screen, so @ picked with the arrows could not be typed. Now Enter presses the key in focus after the arrows were used, and means Done after typing.
- Physical keyboard on the box: AltGr and Alt were not read, so a Danish keyboard could not type @ at all. AltGr (or Ctrl+Alt, as in Windows) now gives the third-level characters of a Danish keyboard, and Alt with a letter no longer types the plain letter.

<!-- tldr:da
Kort: Nu kan man skrive en e-mailadresse igen: @ kan skrives på skærmtastaturet og et fysisk tastatur.
- Skærmtastaturet: Enter på et fysisk tastatur trykker på den tast, du har gået hen til med pilene (fx @)
- Fysisk tastatur med dansk layout: AltGr eller Ctrl+Alt med 2 giver @ (og £ $ € { [ ] } | ~ \\ µ som normalt)
-->

## 1.0.17

> **In short:** One rule for the remote everywhere: OK on something you can watch or hear opens its choices.
> - OK on a channel, a video or a station opens a sheet with Play first (OK, OK plays) - nothing hides at the bottom of long lists any more
> - The player's menu has the app's own choices at the top (YouTube: Info and comments, Live TV: favorite)
> - New app in the App Store: Flimmer, for requesting movies and series on a Flimmertv server
> - The row below the apps on the home screen is switched off for now

- The bottom button bar could not be reached in long lists in 1.0.16 (YouTube, Live TV, Radio, Plex, TV 2, DRTV): it is gone from the lists. OK on an item opens its sheet, ← opens the app's menu.
- Player: apps can put their own items at the top of the player's menu (`player_set_actions`, for apps built for NotaTV after 1.0.16; older apps are not affected).
- New app: Flimmer 1.0.0 - Discover, search and request movies and series (choose the seasons) on a Flimmertv server, follow your requests and withdraw one that is still waiting. Finds the server on the network by itself (port 7676).
- Home screen: the row below the apps ("Continue watching", "Recent channels" ...) is switched off, and the text at the top no longer shows behind the grid when it scrolls to a third row.

<!-- tldr:da
Kort: Én regel for fjernbetjeningen overalt: OK på noget, man kan se eller høre, åbner dets valg.
- OK på en kanal, en video eller en station åbner et ark med Afspil øverst (OK, OK afspiller) - intet gemmer sig nederst i lange lister længere
- Afspillerens menu har appens egne valg øverst (YouTube: Info og kommentarer, Live TV: favorit)
- Ny app i App Store: Flimmer, til at anmode om film og serier på en Flimmertv-server
- Rækken under apps på forsiden er slået fra indtil videre
-->

## 1.0.16

> **In short:** NotaTV no longer needs the colored keys - everything can be done with the arrows, OK and Back.
> - Electricity price and Weather: the choices are buttons at the top of the app (grid company, area, surcharge, town)
> - Home screen: *Edit home screen* above the apps moves apps and removes items from the row below
> - Settings in the apps' own menus, and the menu buttons at the bottom no longer have color dots
> - The names under the third row of apps can be read again

<!-- tldr:da
Kort: NotaTV kræver ikke længere farveknapperne - alt kan gøres med pilene, OK og Tilbage.
- Elpris og Vejr: valgene er knapper øverst i appen (netselskab, område, tillæg, by)
- Forsiden: *Redigér forside* over apps flytter apps og fjerner punkter fra rækken nedenunder
- Indstillinger i appenes egne menuer, og knapperne nederst har ikke længere farveprikker
- Navnene under den tredje række apps kan ses igen
-->

- **Without colored keys:** everything can be reached with the arrows, OK and Back, so a controller, the phone page or a remote without colored keys can do it all. The colored keys and Menu still work as shortcuts. The buttons at the bottom of a screen (reached with down) no longer have color dots
- **Home screen:** *Edit home screen* (up from the first row of apps): OK picks up an app to move it, OK on the row below removes an item, Back ends it (Green still works as a shortcut). With all apps installed the grid slides up a little in a low row, so the names under the third row stay on screen
- **Settings in the apps:** *Settings* in the menu of Plex, Jellyfin, YouTube, TV 2 Play, Radio and Live TV, and at the bottom in Games - the same settings as under Settings → Apps, and Back goes back to the app
- **Live TV playback:** the right arrow opens the menu (up/down change channel); the menu shows *Right: menu*. Twitch: *Chat* on/off is in the player menu
- **Electricity price 1.0.1** (App Store): the full price with the grid tariff - choose your grid company at the top of the app (the first time, the app asks). Price area and supplier's surcharge are chosen at the top too. The app's id is now `electricity` (was `elpris`): a box that has it is moved over by itself and downloads the new package
- **Weather 1.0.1:** *Change town* and *Temperature on the home screen* are buttons at the top
- App updates in the App Store: Games 1.0.5, Live TV 1.0.9, Jellyfin 1.0.7, Plex 1.0.8, Radio 1.0.1, Tesla 1.0.2, TV 2 Play 1.0.6, YouTube 1.0.8, Media 1.0.3

## 1.0.15

> **In short:** New apps - DRTV, Weather and Electricity price - plus automatic sleep and power buttons on the phone page.
> - New in the App Store: DRTV (DR's channels and programmes, free), Weather and Electricity price
> - Live TV: reminders - Yellow on a coming program in the TV guide
> - Automatic sleep: after 4 hours without a key press the box and the TV go to sleep (after a warning) - not while music or radio plays
> - Phone page: Turn on (the TV turns on and switches to the box), Sleep and Restart
> - Games: Xbox controllers over Bluetooth work fully, games show the right buttons, and the controller vibrates

<!-- tldr:da
Kort: Nye apps - DRTV, Vejr og Elpris - plus automatisk dvale og strømknapper på telefonsiden.
- Nyt i App Store: DRTV (DR's kanaler og programmer, gratis), Vejr og Elpris
- Live TV: påmindelser - Gul på et kommende program i TV-guiden
- Automatisk dvale: efter 4 timer uden tastetryk går boksen og TV'et i dvale (efter en advarsel) - ikke mens der spilles musik eller radio
- Telefonsiden: Tænd (TV'et tænder og skifter til boksen), Dvale og Genstart
- Spil: Xbox-controllere over Bluetooth virker helt, spillene viser de rigtige knapper, og controlleren vibrerer
-->

- DRTV (new app): DR's live channels with now and next, the DRTV front page, categories, A-Z, kids and search, series with seasons, resume, skip the end credits and the next episode. Plain HLS, no DRM - no account needed; signing in with a DR account adds DR's own *Continue watching* and *My list*. A *Continue watching* row on the home screen
- Weather (new app): now, the next 24 hours and 7 days from Open-Meteo, the temperature in the home screen's top bar, the town from the time zone until you choose one
- Electricity price (new app): the Danish spot price with VAT hour by hour, today and tomorrow, from Energi Data Service - the price now in green/yellow/red, the cheapest hours and a chart, West or East Denmark
- Live TV 1.0.8: reminders - Yellow on a coming program in the TV guide (or choose it in the channel's program schedule); a minute before it starts the TV offers to switch, and after a video if one was playing
- Automatic sleep (*Settings → System*, off / 2 / 4 / 8 hours, 4 by default): a warning, then sleep a minute later unless a key is pressed. Not while music or radio plays; game streaming counts as use
- Phone page: a *Power* box - *Turn on* sends HDMI-CEC power-on and switches the TV to the box (and wakes the screen), *Sleep* and *Restart* ask first. A sleeping box cannot be reached from the phone; the remote wakes it
- Game streaming: Xbox controllers paired over Bluetooth report the triggers and the right stick on other axes - detected per controller, so both work; the PC is told whether it is an Xbox, PlayStation or Nintendo controller (the right button symbols in games); rumble from the PC is played on the controller
- New tile pictures for DRTV, Weather and Electricity price

## 1.0.14

> **In short:** NFS network drives work, controllers and keyboards can be paired from the TV, and apps can have their own picture.
> - Bluetooth: *Pair a controller or keyboard* finds the controller, keyboard or mouse and pairs it
> - NFS network drives mount (NFSv4, otherwise NFSv3)
> - Pi: the menus are drawn straight into the picture the TV shows - one less full-screen copy per frame
> - Samsung TVs: the TV remote works over HDMI-CEC (Anynet+)
> - Safer: only the local network can reach the box, DLNA asks before a new device plays, and Wi-Fi names with æ, ø and å work

<!-- tldr:da
Kort: NFS-netværksdrev virker, controllere og tastaturer kan parres fra TV'et, og apps kan have deres eget billede.
- Bluetooth: Par en controller eller et tastatur finder controlleren, tastaturet eller musen og parrer den
- NFS-netværksdrev monteres (NFSv4, ellers NFSv3)
- Pi: menuerne tegnes direkte i det billede, TV'et viser - én fuldskærms-kopi mindre pr. billede
- Samsung-TV: TV'ets fjernbetjening virker over HDMI-CEC (Anynet+)
- Mere sikker: kun det lokale net kan nå boksen, DLNA spørger før en ny enhed afspiller, og Wi-Fi-navne med æ, ø og å virker
-->

- Bluetooth: new *Settings → Bluetooth → Pair a controller or keyboard*. The box searches while it is open and lists the input devices nearby (strongest signal first); OK pairs, trusts and connects the chosen one. A keyboard that needs a code gets it shown on the TV. Only the device you chose is approved
- HDMI-CEC on Samsung TVs (Anynet+): a new helper, `cecd`, answers what the TV asks and the kernel did not - above all *Menu Request*, which Samsung needs before it sends the remote's keys, and also the power status and which input is active. Keys, switching to the box's input and "sleep when the TV turns off" go through it on every TV. Tip: skip the Samsung guide that asks which box is connected (Apple, Nvidia, Roku ...) - it sets up Samsung's universal remote, not CEC - and turn on *Anynet+ (HDMI-CEC)*
- NFS network drives: the address lookup gave the kernel the DNS server's address for an IP share, so NFS never mounted. BusyBox now resolves the name itself; NFSv4 first, then NFSv3, with a timeout so a dead server does not hang
- Pi display: the UI is drawn straight into the display buffer instead of a texture that was copied over every frame (about 16 MB less memory traffic per frame on a Pi 4). `kms_direct=0` in notatv.conf goes back to the old way
- tvshell no longer can crash while quitting (OpenSSL's cleanup ran under background downloads)
- Apps can have their own `icon.png`: it is packed with the app and published next to it in the App Store catalog (with SHA256), so the App Store shows it before the app is installed
- Firewall: the box's services only answer the local network (private and link-local addresses, and the networks the box is on); `firewall=0` turns it off for troubleshooting
- DLNA: the first time a phone or PC wants to play or control playback, the TV asks "Allow ... to play on the TV?" (like YouTube cast); a denial holds for 10 minutes
- Wi-Fi: networks with æ, ø, å, emoji or quotes in the name are shown correctly and can be joined
- Settings: a value longer than 4 KB could become a setting of its own after a restart; the file is now read without a line limit, and the phone page refuses fields over 2 KB. The App Store address from the settings must be https
- Developer mode: after an update or "Undo last update", the box's own SSH password is set again at once (before, the image's public one worked until the restart)
- TV 2 Play: the login token is no longer on the helper's command line, and the log bundle masks tokens shaped like a JWT
- yt-dlp can be updated through the App Store, without a new NotaTV version (it is not shown in the store; the box takes a newer one by itself)
- mpv, ffprobe, yt-dlp and UxPlay can run as their own user instead of root (`media_user=1`, off for now while it is tested)
- Smaller fixes: an https request is never redirected to http, the data partition is checked after a power cut, unanswered YouTube logins sent from the phone are deleted, reproducible app packages, and the App Store upload replaces one file at a time

## 1.0.13

> **In short:** Smoother on the Raspberry Pi 4, a softer channel change in Live TV, and network drives with a login.
> - Pi 4: text, images and screen transitions are prepared in a way that does not stall the graphics chip - about a quarter of the stutter is left, and the worst frames are half as long
> - Live TV: the channel banner fades in and out when you change channel, and the raw channel name in the top corner is gone
> - Network drive: asks for a username and password (empty = guest), with a *Network drive login* item to change it

<!-- tldr:da
Kort: Mere glat på Raspberry Pi 4, et blødere kanalskift i Live TV og netværksdrev med login.
- Pi 4: tekst, billeder og skærmskift forberedes, så grafikchippen ikke går i stå - omkring en fjerdedel af hakkene er tilbage, og de værste billeder er halvt så lange
- Live TV: kanalbanneret toner ind og ud, når du skifter kanal, og det rå kanalnavn i hjørnet er væk
- Netværksdrev: spørger efter brugernavn og adgangskode (tomt = gæst), med punktet Login til netværksdrev til at ændre det
-->

- Pi 4 smoothness: new glyphs are uploaded at the start of the next frame, text atlases start small and grow, learned text sizes are prepared in idle time, images are decoded at the size they are drawn (and again if drawn bigger), big images are uploaded in strips, and the transition textures are made in idle time. Measured on a Pi 4: seconds with stutter 10-11 -> 2-3, worst frame 67 -> 34 ms
- After playback the graphics are set up once instead of twice
- Live TV: the banner and channel logo fade in and out on a channel change; mpv's own title in the corner is no longer shown
- Network drive: username and password (saved apart from the address), empty = guest
- Sign out wipes more: rotated and helper logs, images in memory, late replies from Plex/YouTube/Twitch; the open troubleshooting log is emptied instead of deleted, so it keeps working
- The phone page code never ends up in the log
- Screensaver glides in over a second and fades quickly back out
- Setup guide: the app list scrolls so Continue can always be reached
- Fixes: no crash after playback (transition textures), keyboard pointer cleared with its screen
- Apps in the App Store (they also work on 1.0.12): Live TV 1.0.6 (TV guide without overlapping programmes, fading banner), Jellyfin 1.0.4 and Seerr 1.0.5 (https by default, warning for unencrypted sign-in), Media 1.0.2 (slow drives no longer freeze the screen), Music 1.0.3, Plex 1.0.5, Twitch 1.0.6, YouTube 1.0.6 (a new device must be allowed on the TV before it can cast)

## 1.0.12

> **In short:** Wi-Fi connects faster when the box starts, and a box set up in English stays in English.
> - Wi-Fi: after connecting, the box asks for an address again after 3 s instead of 20 s, and now knows your country's Wi-Fi rules (the regulatory database was missing, so all channels were treated by the strictest rules). Start-up steps and wpa_supplicant's messages are in the troubleshooting log
> - Language: choosing English in the setup guide was not saved, so the box switched to Danish after the first restart (e.g. after an update). If that happened to you, choose English again in *Settings*
> - New page [SELF-HOSTING.md](https://github.com/fjallefar/NotaTV/blob/main/SELF-HOSTING.md): the server software behind each app, with links

<!-- tldr:da
Kort: Wi-Fi forbinder hurtigere, når boksen starter, og en boks sat op på engelsk forbliver på engelsk.
- Wi-Fi: efter forbindelsen spørger boksen igen efter en adresse efter 3 s i stedet for 20 s, og kender nu dit lands Wi-Fi-regler (databasen manglede, så alle kanaler fulgte de strengeste regler). Opstartens trin og wpa_supplicants beskeder står i fejlsøgningsloggen
- Sprog: valgte man engelsk i opsætningsguiden, blev det ikke gemt, så boksen skiftede til dansk efter første genstart (fx efter en opdatering). Er det sket for dig, så vælg engelsk igen i Indstillinger
- Ny side SELF-HOSTING.md: serversoftwaren bag hver app, med links
-->

## 1.0.11

> **In short:** A Danish keyboard when the box is set to Denmark, and pairing a PC for games can be cancelled.
> - Keyboard: the on-screen keyboard and physical keyboards use the Danish layout when the country is Denmark, Greenland or the Faroe Islands, also with English menus
> - Games: Back (or Esc) cancels pairing while the code is shown

<!-- tldr:da
Kort: Dansk tastatur når boksen er sat til Danmark, og parring af en PC til spil kan afbrydes.
- Tastatur: skærmtastaturet og fysiske tastaturer bruger dansk layout, når landet er Danmark, Grønland eller Færøerne - også med engelske menuer
- Spil: Tilbage (eller Esc) afbryder parringen, mens koden vises
-->

## 1.0.10

> **In short:** TV 2 Play lets you choose who is watching, and apps with closed software only show up where you chose them.
> - TV 2 Play 1.0.1: choose your profile, and switch profile on My page
> - Setup guide: TV 2 Play is no longer offered there
> - App Store: apps that need closed software are listed below the check box

<!-- tldr:da
Kort: TV 2 Play lader dig vælge, hvem der ser med, og apps med lukket software dukker kun op, hvor du har valgt dem.
- TV 2 Play 1.0.1: vælg din profil, og skift profil på Min side
- Setup-guiden: TV 2 Play bliver ikke længere tilbudt dér
- App Store: apps, der kræver lukket software, står under fluebenet
-->

- Setup guide: apps that need closed software (TV 2 Play) are no longer offered - only through the App Store's check box.
- App Store: when the check box is ticked, those apps are listed below it, apart from the other apps.
- TV 2 Play 1.0.1: choose who is watching when the account has several profiles, and switch profile on My page.

## 1.0.9

> **In short:** TV 2 Play comes to the App Store as an opt-in app, behind a new check box for apps that need closed software.
> - App Store: tick *Show apps that need closed software* at the bottom to see apps that need a DRM module
> - TV 2 Play 1.0.0: sign in on the TV, front page, search, series, continue watching and subtitles

<!-- tldr:da
Kort: TV 2 Play kommer i App Store som en app, du selv vælger, bag et nyt flueben for apps, der kræver lukket software.
- App Store: sæt flueben i *Vis apps, der kræver lukket software* nederst for at se apps, der kræver et DRM-modul
- TV 2 Play 1.0.0: log ind på TV'et, forside, søgning, serier, fortsæt med at se og undertekster
-->

- App Store: a check box at the bottom, *Show apps that need closed software*. Apps that need a closed DRM module (TV 2 Play) are hidden until it is ticked.
- New app: TV 2 Play 1.0.0 (opt-in, see above). The first time you play, it downloads Google's Widevine module from Raspberry Pi's archive (about 8 MB).

## 1.0.8

> **In short:** Remove things from the row on the home screen, forget one Bluetooth device at a time, and Live TV shows the right channel name when you start from the home screen.
> - Home screen: press Green on something in the row below the apps to remove it - it comes back when you watch it again
> - Bluetooth: forget one phone, controller or keyboard instead of all of them
> - Live TV: the right channel name in the banner when you start a channel from the home screen

<!-- tldr:da
Kort: Fjern ting fra rækken på forsiden, glem én Bluetooth-enhed ad gangen, og Live TV viser det rigtige kanalnavn, når du starter fra forsiden.
- Forsiden: tryk Grøn på noget i rækken under apps for at fjerne det - det kommer tilbage, når du ser det igen
- Bluetooth: glem én telefon, controller eller ét tastatur i stedet for dem alle
- Live TV: det rigtige kanalnavn i banneret, når du starter en kanal fra forsiden
-->

**Home screen and settings**
- Remove something from the row below the apps (Continue watching, Recent channels, Radio, YouTube): press Green on it and confirm. It comes back by itself when you watch it again. Works for every app; what is removed is forgotten when you sign out of an app or uninstall it. It is only removed on the box - Plex and Jellyfin still have it in their own Continue watching.
- Bluetooth: *Forget paired devices* now lists the paired phones, controllers and keyboards, so you can forget one of them - or all, as before.

**Playback**
- Live TV from the home screen: the channel banner showed the wrong name (often the channel watched last) when the channel list was not loaded yet or the provider had given the channel a new address. The channel is now also found by name, and otherwise it gets a banner of its own. Starting a channel also no longer puts the first channel of the list in *Recently watched*.

**Apps**
- Live TV 1.0.5: the right channel name in the banner when a channel is started from the home screen.

## 1.0.7

> **In short:** NotaTV now also runs on the Raspberry Pi 5, there is a new Radio app, and movies start faster on displays that cannot change to the movie's frame rate.
> - Raspberry Pi 5: the same image starts on a Pi 4 and a Pi 5 (new and not fully tested yet)
> - New app: Radio, with stations from your country and the whole world (in the App Store)
> - The box checks which frame rates your display has before a movie starts

<!-- tldr:da
Kort: NotaTV kører nu også på Raspberry Pi 5, der er en ny Radio-app, og film starter hurtigere på skærme, der ikke kan skifte til filmens billedfrekvens.
- Raspberry Pi 5: det samme image starter på en Pi 4 og en Pi 5 (nyt og ikke fuldt testet endnu)
- Ny app: Radio med kanaler fra dit land og hele verden (i App Store)
- Boksen tjekker, hvilke billedfrekvenser skærmen har, før en film starter
-->

**Raspberry Pi 5**
- One image for both: the same `notatv-rpi4.img.xz` starts on a Raspberry Pi 4 and a Raspberry Pi 5 (also the Pi 400 and Pi 500), and the same update package updates both. The box finds out which board it runs on by itself and adapts. New and not fully tested on a Pi 5 yet.
- The Pi 5 decodes only HEVC in hardware (4K, 10-bit HDR). H.264 and VP9 up to 1080p are decoded in software by its faster CPU.
- Overclock has its own choices on a Pi 5: 2400 MHz (standard), 2600, 2800 and 3000 MHz; above 2400 the voltage is raised a little. Needs the active cooler and a 5 V/5 A power supply. The choice is saved per board, and an SD card moved to the other board starts at its standard frequency.
- Game streaming always uses HEVC on a Pi 5 (it has no H.264 decoder).

**Playback**
- Frame rate match reads the display's own list of modes first and only asks for one it has. Before, a 24 fps movie on a display without 24 Hz (e.g. many PC monitors) failed once and started again, about a second slower. When the exact rate is missing, an exact multiple (e.g. 48 Hz for 24 fps) or an almost equal rate (24 Hz for 23.976 fps) is used; otherwise the display stays as it is.
- Logos in the .ico format (many radio stations, e.g. DR) are shown. A card on the home screen without a logo shows its name instead of a TV icon.
- Background audio: an app that plays while you use the rest of the box (Radio) is stopped by itself when a video or game starts, since the HDMI audio takes one player at a time.

**Apps**
- New: Radio 1.0.0. Stations from radio-browser.info (free and open, no login). The country follows the one chosen in the setup guide, and another can be chosen in the app. Popular, genres, search, recently played and favourites (Yellow; the first nine get a number you press on the remote). It plays in the background with a *Now playing* box in the top bar, shows the station on the home screen, and the home row *Radio* starts a recent station with one press. Burn-in protection for OLED screens (on by default, like Music): the screen glides very slowly, the key hints go away after 30 seconds, and after a minute of only listening everything but *Now playing* dims. Stopping by itself before video needs NotaTV 1.0.7.
- YouTube 1.0.5: on a Raspberry Pi 5 the quality also stops at 1080p (YouTube has 1440p and 4K only as VP9/AV1, which the Pi 5 cannot decode in hardware).
- Games 1.0.2: on a Raspberry Pi 5 games always stream in HEVC, and the Codec choice is locked there.

## 1.0.6

> **In short:** Wi-Fi is ready sooner after starting, and Music gets a Disconnect button and smoother burn-in protection.
> - Wi-Fi connects early while the box starts, and gets its address the moment it is connected
> - Music: a Disconnect button below the player
> - Burn-in protection in Music glides instead of moving a pixel at a time
> - Music's Now playing box and Tesla's cars no longer lie on top of each other

<!-- tldr:da
Kort: Wi-Fi er klar hurtigere efter opstart, og Musik får en knap til at afbryde og en blødere beskyttelse mod indbrænding.
- Wi-Fi forbinder tidligt, mens boksen starter, og får sin adresse, så snart den er forbundet
- Musik: en knap til at afbryde forbindelsen under afspilleren
- Beskyttelsen mod indbrænding i Musik glider i stedet for at flytte sig en pixel ad gangen
- Musiks Spiller nu-boks og Teslas biler ligger ikke længere oven i hinanden
-->

**System**
- Wi-Fi starts at the very beginning of booting instead of after the other services: the driver is loaded at once and the box connects as soon as the adapter is there. It asks for an address the moment Wi-Fi is connected, instead of waiting up to 20 seconds between attempts.
- Overlays in the top bar (Music's *Now playing*, Tesla's cars) are placed side by side and never on top of each other. When there is no room, *Now playing* shrinks to the cover, or moves just below the bar.
- Burn-in protection can move things by fractions of a pixel, so it glides smoothly.

**Apps** (update in the App Store; the fixes in the top bar and the smooth movement need NotaTV 1.0.6)
- Music 1.0.2: a *Disconnect* button below the player (Down, then OK) ends AirPlay or Bluetooth. Burn-in protection glides instead of jumping a pixel at a time.
- Tesla 1.0.1: the cars on the home screen make room for Music's *Now playing* box.

## 1.0.5

> **In short:** A new, calmer look across the whole box, a quick panel with a sleep timer, sharper pictures and the new Tesla app.
> - What you choose lifts gently toward you, and apps open out of their tile
> - Our own app icons, glass menus and the same player bar in every app
> - Quick panel (Red on the home screen): sleep timer, shortcuts and power
> - Sharper pictures on the home screen and channel logos without a white box
> - New app: Tesla, your car's battery and charging from your own TeslaMate

<!-- tldr:da
Kort: Et nyt, roligere udseende i hele boksen, et hurtigpanel med sluk-timer, skarpere billeder og den nye Tesla-app.
- Det, du vælger, løfter sig blødt frem, og apps åbner ud af deres flise
- Egne app-ikoner, menuer af glas og samme afspillerbjælke i alle apps
- Hurtigpanel (Rød på forsiden): sluk-timer, genveje og sluk
- Skarpere billeder på forsiden og kanallogoer uden hvid boks
- Ny app: Tesla, bilens batteri og opladning fra din egen TeslaMate
-->

**New look**
- Home screen: one left edge for everything, calmer tiles with our own app icons, a soft glow in the color of the app in focus, and the name of every app under its tile. *Move app* (Green) shows after a few seconds on a tile.
- Focus is the same everywhere: the chosen poster, tile or button lifts toward you with a small spring and a soft glow, instead of a white frame (Plex, Jellyfin, YouTube, Twitch, Seerr, the Live TV guide, the App Store).
- An app grows out of its tile when you open it, and shrinks back into it on Back. What is underneath is drawn once instead of every frame, so the animations run smoothly on the Pi.
- Dialogs, lists, the keyboard and the apps' side menus are dark glass, with a white pill that glides to the chosen row. Settings has the same gliding pill.
- The App Store only shows a status when it matters (*Install*, *Update*, *Installing*).

**Quick panel**
- Red on the home screen (or the Power key) opens a panel from the right: the time, the box's name and address, a **sleep timer** (15 minutes to 2 hours, with a message one minute before), shortcuts to Bluetooth, Picture and sound, Network and all settings, and Sleep, Restart and Power off.

**Player**
- A soft fade at the bottom instead of dark bands (they drew lines across the picture), a rounded timeline, and LIVE as a red pill. The Live TV channel banner and channel list look the same as the rest.
- Short messages (volume, subtitles, audio, chat on/off) are a pill at the top, the same as the menus' own messages.
- The Red menu is a glass panel from the right. Game streaming's menu has the same look.

**Pictures**
- The home screen's row and top get pictures in twice the resolution from Plex and Jellyfin, and pictures shown smaller than they are stay smooth.
- Channel logos stand on their own: a white background is removed, dark text is made light, the empty frame around them is cut away, and small logos are enlarged smoothly. No white box any more, also not while changing channel.

**System**
- The clock starts from the last known time (or the build time) instead of 1970 until a time server answers.
- Bluetooth: a phone pairing for the first time is noticed, and the pairing screen closes when it is done.

**Apps** (update in the App Store; the new look needs NotaTV 1.0.5)
- Tesla 1.0.0 (new): battery, range, charging, climate, tyres, locks and doors, the car seen from above, route and arrival, read only from your own TeslaMate over MQTT. Up to 3 cars small at the top of the home screen.
- Music 1.0.1: a cover in the album's colors while the real one loads, covers from Apple or MusicBrainz (your choice), protection against burn-in on OLED, and a small *Now playing* box in the top bar.
- Plex 1.0.4, Jellyfin 1.0.3, YouTube 1.0.4, Twitch 1.0.4, Seerr 1.0.4 and Live TV 1.0.4: the new look, sharper pictures and channel logos without a box.
- Plex 1.0.4: *Plex cast* is removed for now. The new Plex app for phones only casts to Chromecast, and app.plex.tv cannot reach the box, so it did not work from anything in use today. It will come back in a form that works.

## 1.0.4

> **In short:** Series pages in Plex and Jellyfin, a TV guide in Live TV, a start-up animation, and many fixes.
> - Plex and Jellyfin: seasons and episodes on one page, and *Play* picks the right episode
> - Live TV: a TV guide with your favourites, and a smooth fade when you change channel
> - Bluetooth and AirPlay work again on boxes that were updated
> - YouTube opens video info at once, and Twitch lets you choose the quality

<!-- tldr:da
Kort: Seriesider i Plex og Jellyfin, TV-guide i Live TV, en opstartsanimation og mange rettelser.
- Plex og Jellyfin: sæsoner og afsnit på én side, og *Afspil* vælger det rigtige afsnit
- Live TV: TV-guide med dine favoritter og en blød overgang, når du skifter kanal
- Bluetooth og AirPlay virker igen på bokse, der er blevet opdateret
- YouTube åbner info om en video med det samme, og på Twitch kan du vælge kvaliteten
-->

**System**
- A start-up animation shows until the menus appear.
- Bluetooth, AirPlay and the PC search in Games work again on boxes that were updated, and those boxes start about 20 seconds faster.
- The clock keeps trying until a time server answers. A late network could leave the box in 1970, so the App Store and updates failed.
- Home screen: move an app with the Green key, the App Store tile shows how many app updates there are, and Jellyfin has a *Continue watching* row.
- The row below the apps only shows for the app in focus (it followed along all the way to Settings).
- The App Store shows the real size of each app (it said 0.0 MB).
- Player: short names for audio tracks (YouTube showed a long address), and seeking speeds up a little more gently.

**Apps** (update in the App Store)
- Plex 1.0.3 and Jellyfin 1.0.2: a series page with seasons and episodes. Jellyfin can also search for subtitles.
- Live TV 1.0.3: a TV guide replaces *All channels*, the picture fades on a channel change, and it says when the provider's guide is down.
- YouTube 1.0.3: video info opens at once, the chosen quality is also used for the next video, and 1440p/4K are greyed out on a Raspberry Pi 4.
- Twitch 1.0.3: choose the quality in the player menu.
- Seerr 1.0.3: Netflix top lists on *Discover*.
- Games 1.0.1: finds your PC even when its firewall blocks the normal search, and keeps searching while the list is open.

## 1.0.3

> **In short:** Kernel updates finish again, the App Store updates all apps at once, and the box is safer and smoother.
> - Fixed: updates that change the kernel could never finish
> - *Update all* in the App Store, with a short note on what is new in each app
> - Plex cast, SSH and AirPlay mirroring now need your account or the box's own code
> - Updates switch the kernel in one step, so a power cut cannot leave the box unable to start
> - Smoother menus and playback: less waiting on the network and on the SD card

<!-- tldr:da
Kort: Kerneopdateringer bliver færdige igen, App Store opdaterer alle apps på én gang, og boksen er mere sikker og mere flydende.
- Rettet: opdateringer, der skifter kernen, kunne aldrig blive færdige
- *Opdatér alle* i App Store, med en kort note om hvad der er nyt i hver app
- Plex-cast, SSH og AirPlay-spejling kræver nu din konto eller boksens egen kode
- Opdateringer skifter kernen i ét trin, så et strømsvigt ikke kan efterlade en boks, der ikke starter
- Mere flydende menuer og afspilning: mindre ventetid på netværket og SD-kortet
-->

**Important fix for updates**
- Updates that change the kernel could never finish: the box said "Restart the box to finish the (previous) update" again and again, also after a restart. This affected updating from 1.0.0 to 1.0.1 and from 1.0.1 to 1.0.2.
- A box installed from the 1.0.1 or 1.0.2 image updates straight to 1.0.3. It may say "Restart the box to finish the update" once - restart, and it finishes by itself (it restarts one extra time to start the new kernel).
- A box that got 1.0.1 or 1.0.2 as an update is stuck and needs a one-time fix: see "A box stuck on an update" in the README.
- *Undo last update* works again for the kernel after such an update.

**App Store**
- The version an app shows is now the one it really has. Before, every app said 1.0.0 and offered the same update again and again, also right after it was installed, and asked for a restart each time.
- When apps have updates, a bar at the top of the App Store updates them all at once (*Update all*).
- Before an update, a card shows what is new in it. An app with an update says "New: ..." under its name.
- An app updated while it is open shows "1.0.2 after a restart" until the user interface is restarted.

**Updates**
- The update card and *Settings → System → Update NotaTV* show a short summary of what is new in the version, in your language.
- The kernel and its files are switched in one step: the new set is put next to the old one, and one small file says which to use. A power cut during an update leaves the old or the new version, never a box that cannot start. *Undo last update* switches back to the old set. (From the next update after 1.0.3: this version is still installed by the updater already on the box.)
- A version that is installed but waiting for a restart is not offered again.

**Security**
- Plex cast: playing, pausing and the remote in the Plex app only work from the Plex account the box is signed in with (or its Plex Home). Before, anyone on the network could use the box's remote control this way. Not signed in to Plex: nobody can.
- *Developer mode (SSH)*: every box makes its own random password, shown right below the setting. Before, the password was `notatv` on every box.
- AirPlay screen mirroring: the first time a phone mirrors, it asks for the box's 4-digit code, which the TV shows (and *Settings → Cast and sharing*).
- Plex and YouTube cast accept a limited number of connections at a time, so the box cannot be overloaded from the network.
- The phone page's code: at most 10 wrong codes in 10 minutes also when many are sent at the same time.
- Casting to the box (DLNA) only plays addresses on the network (http, https, rtsp), never files on the box.
- A USB stick can no longer be taken for the box's own data or boot partition, drives are mounted without running anything from them, and a stick named ".." is mounted safely.
- Bluetooth: new devices can only pair while *Pair* is open (before: also while a phone was connected).
- Signing out of Seerr also removes the session from memory. Signing out of Live TV also removes the channel list with the stream addresses from the box's temporary files.
- The troubleshooting log and the log download hide more: `user:password@`, the Live TV login in short stream addresses, every password and token saved in the settings, and the AirPlay code.
- The Twitch chat is read over an encrypted connection.

**Smoother**
- Text is drawn with much less work (kerning remembered, lines measured once), shadows are one texture, and images no longer stay in memory twice after they are on screen.
- Saving a setting no longer waits for the SD card on the user interface.
- While a video plays, the phone page, Bluetooth pairing and App Store installs keep working; the music pause, subtitle search and Plex's intro/credits markers no longer hold up playback.
- Plex: a slow server no longer freezes the box before and after a video.
- The home screen fetches its rows when it opens, after playback and then every 5 minutes (before every 8 seconds, also with the screensaver on), and the network address is read in the background.
- Live TV: big channel lists and program guides load much faster, and the guide is only downloaded again when it changed.

**Fixes**
- The update screens say "Everything you have set up stays as it is" instead of listing what is kept.
- *Next episode* no longer starts twice when another menu (e.g. *Power*) was opened during the countdown.
- The Plex sign-in screen could open new Plex screens again and again when the server list was opened while signing in.
- The waiting spinner in Settings (e.g. connecting to Wi-Fi) can no longer lock the box: after 30 seconds *Back* closes it.
- After *Back* during AirPlay mirroring, it does not start again until the phone stops mirroring.
- The poster on the pause screen and the channel logo in Live TV are shown again for images that were no longer in memory.
- A physical keyboard uses one layout: Danish (with æ, ø, å) when NotaTV is in Danish, otherwise US.
- Live TV: *Frame rate for live TV* can be *Do not change* (for channel lists that mix 50 and 60 Hz).
- The setup guide can go on while apps download (*Back*); they finish in the background.
- Password fields are hidden while you type, and network drive addresses are shown without the password.
- Wi-Fi uses the rules of the country chosen in the setup guide (before: always Denmark).

**Apps** (updated in the App Store): Live TV 1.0.2, Plex 1.0.2, YouTube 1.0.2, Twitch 1.0.2, Seerr 1.0.2, Media 1.0.1.

## 1.0.2

**Updates**
- Installing an update shows a progress bar: percent and megabytes while it downloads, then checking, unpacking and installing.
- When the update is installed, you choose *Restart now* or *Restart later*. If something goes wrong, the card says what.
- You see the new update screens from the next update after this one (the version installed on the box shows the update).

**Settings**
- *Sign out* is only shown when you are signed in (Plex, Jellyfin, Twitch, Seerr, YouTube, Live TV and OpenSubtitles). Apps with nothing to set up while signed out are left out of *Settings → Apps*.
- Live TV only shows *Switch account* when you have two or more accounts.
- Left on a setting that cannot be changed (e.g. *Always HDR* on a screen without HDR) no longer changes it and makes the screen go black for a moment.

**Playback**
- Jellyfin: when a video could not start, it no longer drops out of *Continue watching*, and it is not counted as watched.
- Jellyfin and Plex: a video that could not start no longer jumps to the next episode.
- When a server does not answer, the TV says so ("The server did not send ... in time") after about 20 seconds, instead of waiting almost a minute.

**Network**
- Wi-Fi power saving is turned off. On the Raspberry Pi 4 it made videos load slowly or not at all, even with a strong signal.
- Cable and Wi-Fi: when you pull out the cable, Wi-Fi takes over right away. When you plug it in, the box gets an address at once and uses the cable.
- Renewing the network address no longer interrupts a video that is playing.
- The address shown on the TV and for the phone page is the one of the connection in use.

**Troubleshooting**
- *Settings → System → Troubleshooting log* logs more details (every network request) and keeps the logs across restarts.
- *Settings → System → Get the logs*: download all logs as one file from the phone page, with passwords, tokens and logins removed. Nothing is sent anywhere by itself.

**Apps** (updated in the App Store): Live TV, Jellyfin, Plex, Seerr, Twitch and YouTube 1.0.1.
