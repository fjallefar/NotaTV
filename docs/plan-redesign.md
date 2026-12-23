# Plan: redesign

## The look now (decided 2026-12-22, after 1.0.44)

The owner likes the look of the 1.0.44 home screen, but it felt unfinished: pictures behind some screens only, icons that
changed with the content in some apps and not in others, and apps that did not follow the new look. So:

- **One look everywhere:** the home screen's colours and type are the system's. See "The look" in
  [DEVELOPMENT.md](../DEVELOPMENT.md).
- **One rule for pictures:** an app's small picture never changes. Its photo is behind the app everywhere. Only the big
  picture on the home screen shows content (what you can continue).
- **The grid is back**, as a choice next to the list (*Settings → Home screen → Layout*). Both show the same.
- **Settings has more air:** smaller text, more rows on the screen, no boxes.
- [ ] Try it on a Raspberry Pi 4: speed, the photo behind Settings and apps, text size from the sofa.
- [x] Content on the home screen from TV 2, Peezy, Twitch, Seerr, Flimmer and Immich (the last one only if you turn it on),
      with a setting per app. Tried against test servers only, not the real services.
- [x] Home during a film keeps it on the home screen, ready to continue. Tried on a PC only, so it is off by default (`home_film`).
- [ ] Try Home during a film on a Raspberry Pi 4: 4K, HDR, memory, and how smooth the change is. Then
      decide whether it is on by default.

### Tried and rejected 2026-12-23: three new directions

The owner asked how the interface could look less AI-made. Codex drew three ideas as still pictures, and the owner hated
all of them. Do not bring them back:

- **The TV guide:** a programme in type, with almost no pictures.
- **The shelf:** films as coloured spines, with the one in focus pulled out.
- **The channel:** the film fills the screen, with a flat band at the bottom and ← → to zap.

What they shared was flat coloured areas, heavy sans type and little artwork. The owner did not say what was wrong with them,
or what looks AI-made in the current design. No new direction is chosen, so **the look in 1.0.46 stays as it is**. No code
was changed. Before drawing anything new, get a reference the owner likes, or one specific thing to change on the real
home screen. The pictures are in `/home/Claude/notatv-design/ny-retning` (local, not in git).

Everything below is older and kept for the history. Where it disagrees with this section, this section counts.

## Before that: "Light in the living room"

NotaTV 1.0.43 shipped on the stable channel on 2026-12-22. The design below records what shipped.
The preferred layout for the next revision is **07 · Sidelys**. Concepts 01–09 had appeal, while
10 was ruled out. The visual style still needs work. The original 1.0.43 decisions below are historical.

The local reference for 07 is `/home/Claude/notatv-design/10-bud/07-sidelys.png`.

## Decided 2026-12-22 for the next revision

- 07 · Sidelys **replaces** both the grid and the carousel: one home screen.
- The chosen picture is `/home/Claude/notatv-design/sidelys/a-forside.png`. Work with it as it is: full photograph behind
  everything, small pictures and names in the list, serif title, orange focus and the light **Fortsæt** button.
- The background follows the app in focus. Elpris, Tesla and similar apps show their information in the same place and style
  as the film does.
- **Tried and rejected:** a near-black version with coloured glows, Inter titles and drawn icons (`sidelys/mockup`), and all
  icon rounds in `icons`, `icons2` and `icons3`.
- **Status:** written in `ui_home.c`, with panels in Elpris, Tesla and Vejr. The layout choice is gone from Settings and
  the setup guide. It has not been run or tried on a Raspberry Pi yet.
- **Pictures:** an app's own content comes first (what you can continue, the album cover). Otherwise its photograph
  `src/shell/assets/home/bg-<id>.jpg`, with `thumb-<id>.jpg` in the list. An app without them gets `coast.jpg`.
- **Still missing:** content from TV 2, Peezy, Twitch, Seerr, Flimmer and other apps without a home row, new README screenshots, the changelog entry for the release, and Settings in the new colours if we want that.

## TODO

- [ ] Jeg hader det nye ui
- [ ] Try the new home screen on the TV: speed on a Raspberry Pi 4, text size from the sofa, long titles, white posters.
- [x] Explore **07 · Sidelys** with a vertically scrollable app list on the left. Keep the selected
      app visible as the list moves. Let the right side follow focus with cover art, the last title
      or episode watched, progress and time remaining. Blend the artwork and type into the background
      so the list and details read as one screen.
- [x] Prototype **returning Home during a film**. Let the film keep playing through the transition
      to Home and for another 2–3 seconds after the animation finishes. Then pause, hold that frame
      in the artwork area and offer **Fortsæt** at the exact position shown.
      - Moving focus through the app list keeps the quick resume available. Opening another app
        cancels it immediately, even during the delay. Release the player and keep normal watch history.
      - Check memory use and playback on Raspberry Pi 4. Explore saving the frame and playback
        position so the app can close. Verify whether resuming from that position is precise enough.
- [x] Scale down the entire Settings interface slightly, including titles, menu labels, rows, spacing,
      previews and the selection bar.
- [x] Fix the top overlays for TeslaMate, electricity prices and weather. They no longer line up or match
      visually. Use the same baseline, type size, icon size and spacing, both together and individually.
- [ ] Review the running interface alongside the original mockups and identify what should change.
- [ ] Check the [App Store updates](../CHANGELOG.md#app-store-updates-2026-12-22) on a Raspberry Pi 4.
      In Plex, hold Down past 15 rows, move back up and return from playback. Check that the selected
      title stays in view. In Games and Tesla, check lists with more than ten entries.

## Design references for 1.0.43

The source references are [grid](https://github.com/fjallefar/NotaTV/blob/54a1eea/.github/media/home-v4-1-gitter-levende.webp), [carousel](https://github.com/fjallefar/NotaTV/blob/54a1eea/.github/media/home-v4-3-karrusel.webp), [Picture](https://github.com/fjallefar/NotaTV/blob/54a1eea/.github/media/settings-v1-a-billede.webp) and [Home screen settings](https://github.com/fjallefar/NotaTV/blob/54a1eea/.github/media/settings-v1-b-forside.webp).

## Original design decisions
- **The idea:** light shows where you are. Everything is calm and dimmed, and only the selected thing is lit.
- **Colours:** petrol green as the base, warm off-white text, lamp yellow only on the selected thing and the light it throws.
- **Not cartoonish and not an icon pack:** refined and precise, no glossy tiles, no row of identical outline icons.
- **Dynamic background:** follows the app in focus (what you can continue, the weather, the album cover ...). Still pictures
  that fade, no video behind the menu.
- **Home screen:** both layouts stay. The grid has three rows (seven apps in a row), the carousel one row where the app in
  focus is the biggest.
- **Living apps, no icons:** each app is a small window that shows something real - what you can continue, 6°, 1.36 kr, the
  album cover. The grid and the carousel are the same design. In the carousel the app in focus also shows more, e.g. the
  weather for the next hours.
- **Calm at rest, colour in focus:** all apps are toned towards petrol, and the one in focus gets its real colours and the light.
- **An app with nothing to show** (a new box, not signed in) must look right too: its name and a sign. Solve this first.
- **Logo:** an "n" in a screen.
- **The new look applies to the whole system**, Settings included, not only to the home screen.

## Settings in 1.0.43

The original Picture and Home screen mockups were favourites during planning. Compare them with the
running Settings screens, especially the spacing, typography and focus bar.

**Design goals**
- Much empty space and few things: no boxes, no cards, no panels behind the menu or the list. The text stands straight on the petrol.
- One lit thing at a time. The lamp-yellow bar with dark text is the only strong colour on the screen, so the eye finds it at once.
- Large, calm type. The title of the section is by far the biggest, then the rows, then the help text.
- Name to the left, value to the right, a hairline between the rows. A value that is off is dimmer than one that is on.
- One line of help under the list, for the row in focus. No help text on the other rows.
- The menu stays put. The section you are in has bold, bright text and a thin upright line to the left; the others are dimmed.
- A choice that is about looks is shown, not described: Layout is two small drawings of the home screen, not a value to step through.

**Measures from the pictures, on 1920 x 1080** (a starting point, the eye decides)

| Part | Value |
|---|---|
| Background | `#02252B` |
| Lit bar | `#FECA63`, dark petrol text, about 100 high, corners about 20, a soft and short glow |
| Text | warm off-white, about `#FCEED6`; the menu, help and "Off" dimmed, about `#CCD8D2` |
| Menu | text from x = 80, 78 between the lines, the upright line at x = 44 |
| List | text from x = 632 to 1844, 102 between the rows; the lit bar goes about 34 further out on each side |
| Type | title about 90, rows about 40, menu about 38, help about 34 |

**How it is built**
- In `ui_settings.c` with the rows it has today (`IT_INFO`, `IT_TOGGLE`, `IT_CYCLE`, `IT_ACTION`), so no setting is lost or moved.
- The bar slides between the rows with `slide_to`, and the glow is drawn once and reused: the Pi 4 GPU is the limit.
- The menu, the row and the lit bar become shared parts, so the pages under Settings, the value pickers and the apps get the same look.
- Also design what the pictures do not show: focus in the menu, long lists that scroll, locked rows, long texts in both
  languages, and a value that is still loading.

The faint sunset in the top right corner and the yellow outline around the chosen layout belong to the look: they tie Settings to
the home screen. One slip in the pictures not to copy: "Billede" is fainter than the other sections in one of them.

## Home screen in 1.0.43

Both the grid and the carousel use the v4 mockups. The background follows the app in focus.

**Tried and rejected by the owner, do not go back to it:** `home-v5-a-vejr.png` and `home-v5-b-plex.png`, with a plain petrol
background, drawn curves instead of pictures and the whole selected app filled with yellow. Also rejected: the cartoonish first
picture, icons that look like an icon pack, and a loudspeaker as the sign for Radio.

## Implementation choices

- Bundled Inter in regular, semibold and bold. Text stays live and follows the selected language.
- Generated coastal photo and 16 offline scenes. Unknown apps get their initial. App Store and Settings use their names, with an update count when available. Radio gets a tuning dial.
- The six updated packages can supply weather, prices, music artwork, station logos, the first pinned car's battery and the last temperature from a single thermostat for up to five minutes. No extra sensor requests. Media rows supply recent artwork. Cameras and Immich keep illustrative photos.
- The first available media row can appear under carousel apps without their own row. App order, sign-in, opening an app and editing the home screen use the existing code.
- The README distinguishes design references from previous screenshots. Replace the old captures after the Pi trial.

## Step 1: the system
- [x] Shared colours, type and focus light (`gfx.c`, `ui_focus*`, `draw_panel`, `slide_to`)
- [x] Logo: start-up picture, home screen, screensaver, phone page, README
- [x] Home screen: grid, carousel, dynamic background, and what it shows when there is nothing to continue
- [x] Settings: all ten sections, the pages under them and the value pickers, as in [Settings in 1.0.43](#settings-in-1043)
- [x] App Store
- [x] Setup guide
- [x] Control center, on-screen keyboard, dialogs, sheets, short messages and the update card
- [x] Network monitor and *Your viewing*
- [x] Player: the on-screen controls (`notatv-osd.lua`)
- [x] Screensaver
- [x] Phone page (`rootfs-overlay/usr/share/notatv/www`)
- [x] Guide, README pictures and "The look" in DEVELOPMENT.md

## Step 2: the apps (later)
Shared colours and helpers reach the apps by themselves, so check every app after step 1. These need work of their own:
- [x] A way for an app to give the home screen its live content. New functions in `tv.h` are `NOTA_NEW`, so apps still run on
      an older NotaTV and old apps still run on a new one
- [ ] The most own colours in the code: Tesla, Plex, Live TV, YouTube, Seerr, Peezy
- [ ] The side menu, the same in all apps that have one: Plex, Jellyfin, Peezy, DRTV, TV 2 Play, YouTube, Twitch, Seerr, Radio,
      Flimmer, Tesla
- [ ] The rest: Music, Media, Weather, Electricity price, Games, Retro games, Channels, Cameras, Home Assistant, Immich
- [ ] App icons in the App Store (`scripts/gen-icons.py`): Cameras, Channels, Home Assistant, Immich, Retro
      games and TV 2 Play have no drawing of their own today

## One design in every app
Today every app uses the system's text colours, type and player, but draws its own screens, and nothing makes it use the
shared parts all the way. Plex, Jellyfin and Seerr, for example, have the system's near-black background typed in as
numbers, so their shadows would stay black on a petrol background.

In step 1, with the shared colours:
- [x] Shared names for what apps type in themselves: the fade into the background, text on a light surface, and the app's own colour
- [x] Shared parts for the side menu, cards, lists and the light on the selected thing, for the system and all apps
- [x] The rule in `src/apps/README.md`: layout, movement and the light on the selected thing come from the system. An app may
      keep its own colour (Plex yellow) and colours that mean something (Tesla's green, amber and red)
- [x] A check in `scripts/` that stops on a colour typed into an app. Colours that mean something are allowed by a short list.
      `scripts/ui-colors.py` stays out of the release workflow until all apps pass it

In step 2, app by app:
- [ ] Replace the typed-in colours with the shared names
- [ ] The shared light on the selected thing in the seven apps without it: Tesla, Weather, Electricity price, Games, Music,
      Media, Channels
- [ ] Peezy keeps Plezy's layout, but gets the shared colours, menu and light

## Pending checks on the TV
- Text is readable on bright pictures and from the sofa.
- Moving around is smooth on a Raspberry Pi 4 (the GPU is the limit).
- English and Danish texts fit, also the long ones.
- Every app opens with the new look, and an app that is not updated yet still looks right.
