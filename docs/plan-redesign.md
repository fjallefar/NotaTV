# Plan: redesign "Light in the living room"

Status 2026-12-22: the direction, the home screen and Settings are approved, nothing is built yet. Work on a separate branch. No release before it has
been tried on a Raspberry Pi 4.

## Decided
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

## Settings: the approved look
The owner loves these two pictures. The code must catch what makes them work, not just their colours. They are kept outside the
repo, on the development machine: `/home/Claude/notatv-design/settings-v1-a-billede.png` (Picture) and
`settings-v1-b-forside.png` (Home screen). Open them before writing any code.

**What makes it work**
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
| Text | warm off-white; dimmed towards petrol for the menu, help and "Off" |
| Menu | text from x = 80, 78 between the lines, the upright line at x = 44 |
| List | text from x = 632 to 1844, 102 between the rows; the lit bar goes about 34 further out on each side |
| Type | title about 90, rows about 40, menu about 38, help about 34 |

**How it is built**
- In `ui_settings.c` with the rows it has today (`IT_INFO`, `IT_TOGGLE`, `IT_CYCLE`, `IT_ACTION`), so no setting is lost or moved.
- The bar slides between the rows with `slide_to`, and the glow is drawn once and reused: the Pi 4 GPU is the limit.
- The menu, the row and the lit bar become shared parts, so the pages under Settings, the value pickers and the apps get the same look.
- Also design what the pictures do not show: focus in the menu, long lists that scroll, locked rows, long texts in both
  languages, and a value that is still loading.

**Suggested changes, not confirmed by the owner yet**
- No sunset in the top right corner: plain petrol.
- "Carousel" is lit from within instead of with a yellow outline.
- The lit bar a little softer, so a full-width bar is not harsh in a dark room.
- The layout drawings follow the final home screen. All sections in the menu are equally dimmed ("Billede" is too faint in one picture).

## Home screen: newest pictures, waiting for the owner
`home-v5-a-vejr.png` and `home-v5-b-plex.png` in the same folder, made because the first ones felt like XBMC:
- Plain petrol, no wallpaper behind the menu. A picture is only shown when it is the user's own content, in its own clean frame.
- Weather and electricity price are drawn (a curve, bars), not photographed. Radio is an FM scale, never a loudspeaker.
- The selected app is lit from within like a lampshade, with no outline.

If approved, this replaces "Dynamic background" and "it gets its real colours" under Decided, and the grid is redrawn the same way.

## To decide
- The sign for an app with nothing to show, and for App Store and Settings (or something useful, like "3 updates").
- Whether an app gets its own colour in focus (Plex, YouTube and DRTV are known by theirs).
- The typeface. It must be free to ship and readable from three metres.

## Step 1: the system
- [ ] Shared colours, type and focus light (`gfx.c`, `ui_focus*`, `draw_panel`, `slide_to`)
- [ ] Logo: start-up picture, home screen, screensaver, phone page, README
- [ ] Home screen: grid, carousel, dynamic background, and what it shows when there is nothing to continue
- [ ] Settings: all ten sections, the pages under them and the value pickers, as in "Settings: the approved look"
- [ ] App Store
- [ ] Setup guide
- [ ] Control center, on-screen keyboard, dialogs, sheets, short messages and the update card
- [ ] Network monitor and *Your viewing*
- [ ] Player: the on-screen controls (`notatv-osd.lua`)
- [ ] Screensaver
- [ ] Phone page (`rootfs-overlay/usr/share/notatv/www`)
- [ ] Guide, README pictures and "The look" in DEVELOPMENT.md

## Step 2: the apps (later)
Shared colours and helpers reach the apps by themselves, so check every app after step 1. These need work of their own:
- [ ] A way for an app to give the home screen its live content. New functions in `tv.h` are `NOTA_NEW`, so apps still run on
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
- [ ] Shared names for what apps type in themselves: the fade into the background, text on a light surface, and the app's own colour
- [ ] Shared parts for the side menu, cards, lists and the light on the selected thing, for the system and all apps
- [ ] The rule in `src/apps/README.md`: layout, movement and the light on the selected thing come from the system. An app may
      keep its own colour (Plex yellow) and colours that mean something (Tesla's green, amber and red)
- [ ] A check in `scripts/` that stops on a colour typed into an app. Colours that mean something are allowed by a short list.
      It runs with `i18n-check.py` in the release workflow, but only when all apps pass it

In step 2, app by app:
- [ ] Replace the typed-in colours with the shared names
- [ ] The shared light on the selected thing in the seven apps without it: Tesla, Weather, Electricity price, Games, Music,
      Media, Channels
- [ ] Peezy keeps Plezy's layout, but gets the shared colours, menu and light

## Check before release
- Text is readable on bright pictures and from the sofa.
- Moving around is smooth on a Raspberry Pi 4 (the GPU is the limit).
- English and Danish texts fit, also the long ones.
- Every app opens with the new look, and an app that is not updated yet still looks right.
