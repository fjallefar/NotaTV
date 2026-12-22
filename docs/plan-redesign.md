# Plan: redesign "Light in the living room"

Status 2026-12-22: the direction is approved, nothing is built yet. Work on a separate branch. No release before it has
been tried on a Raspberry Pi 4.

## Decided
- **The idea:** light shows where you are. Everything is calm and dimmed, and only the selected thing is lit.
- **Colours:** petrol green as the base, warm off-white text, lamp yellow only on the selected thing and the light it throws.
- **Not cartoonish and not an icon pack:** refined and precise, no glossy tiles, no row of identical outline icons.
- **Dynamic background:** follows the app in focus (what you can continue, the weather, the album cover ...). Still pictures
  that fade, no video behind the menu.
- **Home screen:** both layouts stay. The grid has three rows (seven apps in a row), the carousel one row where the app in
  focus is the biggest.
- **Logo:** an "n" in a screen.
- **The new look applies to the whole system**, Settings included, not only to the home screen.

## To decide
- What an app shows on the home screen: something live (a picture, 6°, 1.36 kr), NotaTV's own signs, or both.
- Whether an app gets its own colour in focus (Plex, YouTube and DRTV are known by theirs).
- The typeface. It must be free to ship and readable from three metres.

## Step 1: the system
- [ ] Shared colours, type and focus light (`gfx.c`, `ui_focus*`, `draw_panel`, `slide_to`)
- [ ] Logo: start-up picture, home screen, screensaver, phone page, README
- [ ] Home screen: grid, carousel, dynamic background, and what it shows when there is nothing to continue
- [ ] Settings: all ten sections, the pages under them and the value pickers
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

## Check before release
- Text is readable on bright pictures and from the sofa.
- Moving around is smooth on a Raspberry Pi 4 (the GPU is the limit).
- English and Danish texts fit, also the long ones.
- Every app opens with the new look, and an app that is not updated yet still looks right.
