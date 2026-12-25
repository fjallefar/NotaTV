# NotaTV apps

Everything on the NotaTV home screen is an app. The system (`src/shell`) has the basic parts that every app uses:
drawing, the player, the on-screen keyboard and dialogs, network calls, settings, jobs and translations. An app only
adds its own screens and logic.

Every app is a package, i.e. a folder here in `src/apps/`: Live TV (`iptv`), Plex, Jellyfin, YouTube, Twitch, TV 2 Play (`tv2`), DRTV (`drtv`), Weather (`weather`), Electricity price (`electricity`),
Seerr, Flimmer, Music, Radio, Games, Tesla, Media, Peezy (Plex, Jellyfin and Emby in one app), Channels, Cameras, Home Assistant (`homeassistant`),
Immich and Retro games (`retro`). Each one is built into its own `app.so`. Only Settings and the App Store are part of
`tvshell` itself. The image comes without apps: they are downloaded from the App Store (the GitHub release `apps`)
into `/data/notatv/apps-pkg/<id>/`.

Every app describes itself with a `NotaApp` (see `src/shell/tv.h`). The app register (`src/shell/apps.c`) uses it
for the home screen, the App Store, *Settings → Apps*, background services, phone-page messages and uninstalling.

## A package

```
src/apps/<id>/
  manifest.json     id, version, api + what the App Store shows before the app is installed:
                    name, desc, icon (tv, plex, youtube, play, star, music, film, folder ...), c1/c2/fg colors,
                    order and default (was on by default in NotaTV 1.0; only used to move
                    1.0 boxes to App Store apps - nothing is ticked beforehand in the setup guide),
                    changes: what is new in this version (see below), and nonfree: true when the app
                    needs closed software (e.g. a DRM module) - the App Store only lists it when the user
                    ticks "Show apps that need closed software" (cfg store_nonfree), and experimental: true
                    when the app is not fully tested yet - the App Store lists it under "Experimental apps"
                    helpers: programs in the package besides app.so (built by <id>/app.mk via APP_EXTRA,
                    stripped by apps-catalog.py), e.g. tv2's wvserve
  *.c, <id>.h       the app (any number of files; <id>.h has what the files share)
  lang/<code>.po    the app's translations (e.g. lang/da.po)
  app.mk            optional: extra compiler flags as CFLAGS_<id>
```

The installed package is `manifest.json`, `app.so` and `lang/`.

- `id` contains only lowercase letters, digits, `-` and `_`. It must match the folder name and the id in `nota_app`.
  **It is English** (or a name like `plex`), like everything in the code - never Danish (`electricity`, not `elpris`).
  The id is the folder, `app_<id>` in the settings, the data folder and the App Store entry, so it cannot simply be
  changed later: a renamed app needs an entry in `RENAMED_APPS` in `src/shell/apps.c`. `scripts/i18n-check.py` stops
  on an id it does not know - add a new one to `APP_IDS` there on purpose.
- Settings keys (`cfg`) start with a short English prefix of the id (`wx_`, `el_`, `tw_`).
- `version` is the app's own version. The code gets it as `APP_VERSION` (src/apps/Makefile reads it from the
  manifest), so write `APP_VERSION` in `nota_app` - never a version number.
- `api` is `NOTA_API` from `tv.h`. If a package is built for another API version, it is skipped when NotaTV starts.
- Make every function `static` except the descriptor. The package then exports only `nota_app`.

## The descriptor

```c
#include "tv.h"

static Screen *my_screen(void) { ... }
static void my_forget(void) { ... }          /* delete everything saved: tokens, files, cfg keys */

static void act_logout(void) { app_ask_signout("My app", my_forget); }
static const char *signed_out(void) { return *cfg_get("myapp_token", "") ? NULL : ITEM_HIDDEN; }
static const Item my_settings[] = {
    {N_("Sign out of My app"), IT_ACTION, .action = act_logout, .locked = signed_out},
};

const NotaApp nota_app = {
    NOTA_API, "myapp", "My app", N_("One line about what it does"), APP_VERSION, 55, 0,
    ICON_PLAY, {145, 70, 255, 255}, {88, 38, 170, 255}, {255, 255, 255, 255},
    .open = my_screen, .forget = my_forget,
    .settings = my_settings, .n_settings = sizeof my_settings / sizeof my_settings[0],
};
```

| Field | Purpose |
|---|---|
| `order` | Position on the home screen. Live TV is 10, Channels 15, Plex 20, Peezy 22, Jellyfin 30, TV 2 Play 35, DRTV 36, YouTube 40, Twitch 50, Seerr 60, Flimmer 61, Music 70, Radio 75, Weather 77, Electricity price 78, Games 80, Retro games 82, Tesla 85, Home Assistant 86, Cameras 87, Immich 88, Media 90. |
| `flags` | `APP_DEFAULT_OFF`: not installed from the start. `APP_ROW_LOGOS`: the home row shows logos. `APP_ROW_OPENS`: OK on the home row opens a page, so the button says *Show* and not *Continue*. `APP_ROW_ASK`: the row is off until it is turned on, for personal things like photos. An older NotaTV does not know that flag, so leave the row empty when `home_row_on` is NULL. |
| `init` | Runs once per run of NotaTV: when it starts, or when the app is installed. Not again if the app is uninstalled and installed again before a restart. |
| `tick` | Runs every frame while the app is installed. Use it for background services. |
| `apply` | Runs when the app is installed or uninstalled. Start or stop background services here, and check `app_on("<id>")`. |
| `forget` | Called on sign-out and on uninstall. It must delete everything saved for the account, and leave the app ready to be used again (what `init` made stays). |
| `settings` | Shown under *Settings → Apps → name*. When the app is uninstalled, the keys are reset to their defaults. An item's `locked` returns a text to show it locked, or `ITEM_HIDDEN` to hide it (e.g. *Sign out* while nobody is signed in). An app whose items are all hidden is left out of the list. |
| `row`, `row_title`, `row_open`, `row_refresh` | What the app shows on the home screen, e.g. "Continue watching". `HomeRow` with `home_row_clear` and `home_row_add` holds the texts. The app gets the setting *Show on the home screen* by itself. |
| `shelf_label`, `draw_shelf` | The large area at the top of the home screen when the app has focus. |
| `inbox` | A message from the phone page (`/tmp/notatv-inbox/_<name>`). Return true when the app takes it. YouTube uses it for accounts sent from the phone. |
| `iface` | Functions the app offers the system or other apps. They are reached with `app_iface("<id>")`, which returns NULL when the app is not installed. |

## Between apps

Apps never call each other directly. A package cannot see the functions of another package. Instead an app offers
an interface struct (declared in `tv.h`), and the other side asks the register for it:

```c
const SeerrIface *seerr = app_iface("seerr");   /* NULL: Seerr is not installed - skip the feature */
if (seerr) seerr->ratings(false, tmdb, got_ratings, ctx);
```

Plex uses Seerr's ratings this way. The system's Bluetooth code sends "Now playing" to Music (`MusicIface`) the
same way.

Keep your own files in `app_data(&nota_app)`, i.e. `/data/notatv/apps/<id>/`. When the app is uninstalled, that
folder is wiped. Settings go through `cfg_get`/`cfg_set`. Prefix the keys with something unique to the app.

## Shared code

Code that several apps need is in header-only files (`static inline`). It is built into each app that includes it, so every
package still stands alone and works on an older NotaTV. Look here before you write your own:

| File | What |
|---|---|
| `common/request_ui.h` | Seerr and Flimmer: poster cards, shelves, status, the season picker, the setup page |
| `common/server_find.h` | Look for a server on the home network by its port |
| `common/address.h` | Check and tidy an address the user typed |
| `common/now_playing.h` | Music and Radio: the *Now playing* box, the moving bars, burn-in protection |
| `json_util.h` | Read fields from JSON, and fetch JSON (`json_get`) |
| `lan_scan.h` | The box's own networks, and which addresses have a port open |
| `file_replace.h` | Save a file in one step, so a power cut never leaves half a file. Use it for everything you save |

`common/` is in `src/apps`, the others are next to `tv.h` in `src/shell`: `#include "../common/address.h"`, `#include "json_util.h"`.
A change in one of them changes every app that includes it, so raise the `version` of them all.

## Building

```
make -C src/apps                     # every package -> src/apps/out/<id>/
TVSHELL_APPS=$PWD/src/apps/out scripts/uitest.sh /tmp/t "w:60;s:home;q"
python3 scripts/i18n-check.py        # also checks each package's lang/*.po
```

The Buildroot package `tvshell` builds the packages together with `tvshell` (into its build folder, not into the
image). The release workflow then runs `scripts/apps-catalog.py`, which packs each app as
`<id>-<version>-api<N>.tar.gz` and writes the catalog `apps-api<N>.json` (with translated names and descriptions
from `lang/*.po`), and uploads them to the release `apps`. Raise `version` in `manifest.json` when an app changes,
so boxes see *Update* in the App Store. Keep `name`, `desc`, `icon`, colors and `order` the same as in `nota_app`.

When you raise `version`, write what is new in `changes` - one very short summary and a few points. The App Store
shows it on the app ("New: ...") and on the card before the update, and *Update all* lists it per app:

```json
"changes": {
  "summary": "Casting from the Plex app needs your Plex account",
  "points": ["Nobody else on the network can control the box through Plex", "Fewer freezes when a server is slow"]
}
```

Translate the texts in `lang/<code>.po` like the app's other texts (`scripts/i18n-check.py` finds them).
Without `changes`, *Update* installs right away.

To try the App Store locally: `python3 scripts/apps-catalog.py src/apps/out /tmp/dist`, then run tvshell with
`TVSHELL_APPS=/nonexistent TVSHELL_APPCAT_URL=file:///tmp/dist`. `tvshell` is linked with `-rdynamic`, so a package can call every function in `tv.h`, and
cJSON as well.

## Look and feel

The system owns navigation, card movement and focus. Use `side_*` for menus, `C_BG` and `bg_fade(alpha)` for the background, and `C_INK` on `C_FOCUS`. Use `F_TITLE` for the title of a page, a film or a series. Keep your brand colour in the app descriptor (`nota_app.c1`). Status colours may carry information such as charging, a warning or a high electricity price. Document these in `scripts/ui-colors.py` when migrating an app.

For scrollable lists, use the same row measurements for drawing and scrolling. Include headings, artwork
and spacing. In [Plex](plex/plex.c), `row_layout()` supplies both calculations. A 25 px difference per row
used to move the selection 300 px off target after 12 rows. In fixed-height lists, reserve space for the
bottom action bar and keep the selected row inside the visible range.

For the home screen, register `if (app_set_panel) app_set_panel("yourid", panel, chart);` in the app's init function.
`bool panel(HomePanel *out)` fills in the label, title, bar and lines that are shown at the bottom right when your app is in
focus, and an optional `icon` + `status` for the line by the clock. Return false when there is nothing to show. `chart` can be
NULL. Otherwise it draws in the given box instead of the bar and the lines. Use `HOME_TEXT`, `HOME_FOCUS` and the `F_SANS` fonts
in it. Both run on the UI thread, so use data you already have. An app with a home row needs no panel: its titles are shown. Keep
the preview and the shelf callback below for older systems. See `price_panel` in [Electricity price](electricity/electricity.c).

For a live tile, register `if (app_set_preview) app_set_preview("yourid", preview);` in the app's init function. The shell calls `void preview(HomePreview *out)` on its UI thread with zeroed storage. Copy existing data only. Leave unavailable fields empty. The shell can use a value, three short lines in the expanded tile, a cover URL, or a headline and detail for the top of the screen. Existing home rows already supply artwork. Keep the old shelf callback for older systems.


Use the system's helpers, so every app looks and moves the same (all are `NOTA_NEW`; the `ui_*` wrappers are
inline and fall back to the old look on an older NotaTV, so they can be called without checks):

```c
/* a card (poster, tile, button) that can have focus: it lifts with a spring, a shadow and a soft glow */
float f = ui_focus(item, focused);               /* 0..1, animated; the key is anything stable per card */
float sc = 1 + 0.07f * f, w2 = w * sc, h2 = h * sc, x2 = x - (w2 - w) / 2, y2 = y - (h2 - h) / 2;
ui_focus_under(x2, y2, w2, h2, 14, f);
/* ... draw the card at x2, y2, w2, h2 ... */
ui_focus_over(x2, y2, w2, h2, 14, f);
```

- `slide_to(key, target)`: a position that glides (for the orange bar that moves between rows).
- `draw_panel(x, y, w, h, r, alpha)`: a dialog or panel in dark glass.
- `img_get_logo(url)`: a channel logo cleaned to stand on the dark background without a box.
- `app_set_origin(x, y, w, h, r)` right before `app_push()`: the new screen grows out of that card and shrinks back
  into it on Back.
- A letter typed on a keyboard (`A_CHAR`) that opens a search: `ch_text(ev->ch, buf)` gives it as UTF-8 for
  `keyboard_open()`. Never cast it to `char`, which breaks æ, ø, å and every other letter outside ASCII. It is inline,
  so it also works on an older NotaTV.
- `Backdrop` with `backdrop_page(&b, url)`: artwork behind a page, with its shading painted once and the fade to the next
  picture. Use it instead of drawing a full-screen picture with gradients on top every frame: the Pi 4 is limited by how
  many pixels are painted. `backdrop_draw` takes your own paint function. Call `backdrop_free` when the page closes. Inline.
- `player_set_again(id, again, offset)` (NotaTV 1.0.46+) right before `player_run`: Home during the film keeps it on the
  home screen, and `again(pos)` plays it from there. Keep your own copy of the item, and check that the function is there.
- `img_drop(url)` (after 1.0.46): a picture that is not shown again, e.g. a camera's last still. It does not push others out of the
  cache. Check that it is there.
- `phone_page_url(out, n, part)` (after 1.0.46): the phone page's address with its key, for a QR code. `part` opens a form (`"youtube"`).
  Without the key a phone cannot send logins. Check that it is there.
- `num_text(s)`: a number for the screen with the language's decimal mark (`2,30`). Never for a server or a file. Inline.
- The side menu (`side_*`) and dialogs (`confirm_open`, `choice_open` ...) already have the look.
- The app's picture is `src/shell/assets/home/thumb-<id>.jpg`, with the photo `bg-<id>.jpg` behind the app. They are the same
  everywhere: home screen, App Store, setup guide and the app's own pages. An app without them gets the coast picture.
- Keep 96 px from the left screen edge, like the rest of the system.
- `app_set_overlay(id, draw)`: a small layer on top of every screen. In the top bar, get the x from
  `app_overlay_place(right, w)` (NotaTV 1.0.6+), so overlays from different apps stand side by side.
- `audio_bg_set(stop)` (NotaTV 1.0.7+): an app that plays audio while the UI runs (Radio) registers its stop function.
  The Pi's HDMI audio takes one player at a time, so the system calls it before video or game streaming starts.
- `gfx_drift_begin(x, y, w, h)` ... `gfx_drift_end(ox, oy)` (NotaTV 1.0.6+): burn-in protection that glides - what is
  drawn in between is shown moved by fractions of a pixel. Check that they are there (`if (gfx_drift_begin)`).

## Rules

- `player_run`, `app_wait_frame` and the dialogs keep running finished jobs, so your lists can change or be freed meanwhile.
  Give them copies, never a pointer into a row.
- An answer from a job finds its screen by a number of its own (a generation or id), never by address: a closed page's address may
  be used again. Raise the number at sign-out, so late answers are dropped.
- Never hold a lock during a network call if the UI thread takes it too: the picture freezes until the server answers.
- mpv runs as the user `media` and cannot read what `tvshell` writes. Name subtitle files `/tmp/notatv-sub-*.srt` (WebVTT inside is
  fine) and call `media_share_tmp()` before `sub-add`. Files with that name are also deleted at sign-out.
- Use only what is in `tv.h` (and the shared headers above). `src/shell/shell.h` is tvshell's own and may change at any time. If an
  app needs something from it, move it to `tv.h`.
- Bump `NOTA_API` in `tv.h` whenever something an app uses changes: a struct, a function signature or an enum.
  Packages for the old version are then skipped instead of crashing.
- A new function can be added to `tv.h` without bumping `NOTA_API`: mark it `NOTA_NEW` (a weak symbol). An app
  that calls it must check it first (`if (app_close) app_close(s); else ...`), because a box with an older NotaTV
  (same `NOTA_API`) gives NULL. Otherwise the package cannot be loaded there at all.
- An app that crashes `tvshell` twice in a row (the second time within a minute of start) is skipped from the
  next start until a newer version is installed or the user installs it again (`apps.c`, crash guard). The crash is
  traced to the app whose code is on the crashing stack, also from its own threads.
- A package is never unloaded while `tvshell` runs. An uninstalled app stays in memory until the next start, so
  jobs and threads still running cannot call code that is gone.
- A package is checked before it is used: its SHA256 must match the catalog, and it may only hold plain files and
  folders (`/usr/libexec/notatv/apppkg`). An old version is replaced by renames and deleted, never overwritten,
  because tvshell keeps the loaded `app.so` mapped until it restarts.
