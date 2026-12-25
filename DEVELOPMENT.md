# Building and developing NotaTV

[Back to the README](README.md).

## Building

You need a Linux machine with the usual Buildroot dependencies (gcc, make, git, rsync, bc, cpio, unzip, wget, python3 …) and about 25 GB of free disk space. The first build takes a few hours.

```sh
git clone https://github.com/fjallefar/NotaTV.git
cd NotaTV
make               # -> notatv-rpi4.img + notatv-rpi4-update.tar.gz (same as make rpi4)
make shell         # run the user interface in a window on your PC
make menuconfig    # change the Buildroot configuration
```

The Makefile downloads Buildroot 2026.08.1 by itself, and Raspberry Pi's ffmpeg fork at the commit pinned in `external/board/rpi4/rpi-ffmpeg.commit` with the patches in `external/board/rpi4/rpi-ffmpeg-patches/`.

**Twitch** needs a Client ID from your own app at [dev.twitch.tv](https://dev.twitch.tv/console) ("Public" client type, device code flow enabled). Put it in `secrets/twitch-client-id` (not in git) before building.

## Making a release

Releases are built by GitHub Actions (`.github/workflows/release.yml`), either on GitHub's own runner or on a self-hosted runner (the build machine, label `notatv`). A tag push builds where the repository variable `BUILD_ON` says (`github` or `build-machine`; not set = the build machine; `build-machine` since 2026-11-29). **Run workflow** in the Actions tab builds any existing tag on the runner you pick. GitHub's runner always does a full build (about 1.5 hours; `dl/` and `.ccache/` are kept in the Actions cache), the build machine keeps its build folder (see below).


1. Raise `VERSION` (e.g. `1.0.2`), write what is new under `## 1.0.2` in [CHANGELOG.md](CHANGELOG.md) (it becomes the release text; start it with the short summary the boxes show, see the top of the file), and push.
2. Tag it: `git tag v1.0.2 && git push origin v1.0.2`. The tag must match `VERSION`.
3. The runner publishes `notatv-rpi4.img.xz`, `notatv-rpi4-update.tar.gz` and its `.sha256`, and packs the apps (`scripts/apps-catalog.py`) into the pre-release `apps`, the App Store. Raise an app's `version` in its `manifest.json` when it changes, and write what is new in its `changes` (see [src/apps/README.md](src/apps/README.md)).
4. The Android app follows by itself: `android.yml` builds it after the release and adds `notatv-remote.apk`. It needs the repository secrets `ANDROID_KEYSTORE_B64` and `ANDROID_KEYSTORE_PASSWORD` (see [android/README.md](android/README.md)); without them there is no APK. For a release that exists already: **Run workflow** under *Android* with its tag.
5. Only apps changed? Push a tag `apps-YYYY-MM-DD` instead (`.github/workflows/apps.yml`): no new system version is needed. The workflow refuses it when `src/shell/tv.h` has changed since the latest `v*` tag, because the apps could then need a tvshell the boxes do not have: make a system release instead.

On the build machine the build folder is kept between releases, so normally only NotaTV's own packages are rebuilt (minutes). Changes to the Makefile, defconfig, packages, kernel fragments, patches, `config.txt`/`cmdline.txt` or the rpi-ffmpeg commit trigger a full build. After a kernel lift, `post-build.sh` removes the old `/lib/modules/<version>` (Buildroot keeps old files in the target folder). The tvshell package is copied from `src/shell` only once, so run `make clean-shell` before a local build that must include shell changes. The Twitch Client ID comes from the repository secret `TWITCH_CLIENT_ID` (likewise `TV2_CLIENT_ID`, `DRTV_CLIENT_ID` and `ELPRISAPI_KEY`; without the last one Electricity price uses Energi Data Service only).

**Beta first:** a pushed tag is a stable release for every box, unless the repository variable `RELEASE_CHANNEL` (*Settings → Secrets and variables → Actions → Variables*) is `beta`. **Run workflow** has the same choice in its form. A beta is a pre-release that only boxes with *Settings → Advanced → Beta updates* take, and its apps go to the release `apps-beta`. When it has been tested on a TV, run the workflow **Promote** with the tag: the same files become the latest release and the apps are copied to `apps`. Nothing is built again.

Release, Apps and Promote share one concurrency group (`release-builds`), so they never run at the same time: they use the same build folder and the same releases. Keep the name the same in all three files.

## Working on the code

Code and comments are in English, and user-facing text goes through `T("…")` and the language files. **Making an app:** see [src/apps/README.md](src/apps/README.md).

**Commits and pull requests:** in English, one fix or app per commit. No `Co-Authored-By` lines for AI tools and no "Generated with" lines, in commits or in pull request texts: GitHub counts such a co-author as a contributor. Check with `git log main..HEAD --format=%B | grep -i co-authored-by` before you open or merge a pull request.

**Live updates on a running Pi:** turn on *Settings → Advanced → Developer mode (SSH)* and log in with `ssh root@<ip>` (the password is shown right below the setting). Copy a new `tvshell` to `/usr/bin/tvshell.new`, check that it is not empty, `mv` it into place and run `killall tvshell`; it restarts by itself. Before you replace a shared library, compare its dependencies (`readelf -d … | grep NEEDED`) with what is on the box.

**UI tests without a TV:** `scripts/uitest.sh <dir> "<script>"` runs the UI headless with the app packages from `src/apps/out` and saves screenshots. Example: `w:60;s:home;k:right;k:ok;w:30;s:app;q`. Commands: `w:<frames>` wait, `s:<name>` screenshot, `k:<key>` a key press (up/down/left/right/ok/back/home/menu/pp/bs/yellow/red/green/blue), `r:<key>` the same key as a repeat (held), `t:<text>` typed text, `k:enter` Enter (the on-screen keyboard: Done after `t:`), `o:keyboard` / `o:keyboard-pw` the on-screen keyboard, `o:appstore`, `o:app:<id>` an app directly, `o:settings:<n>` section n of Settings (0 = the first), `o:report` the problem report, `q` quit. `TVSHELL_NOSCAN=1` keeps tvshell and the apps from looking for servers on your network (`ci-uitest.sh` sets it). Fake servers for apps are in `scripts/mocks/` (TeslaMate over MQTT, Seerr and Flimmer: `request-mock.py`, Energi Data Service + ElprisAPI, Plex/Jellyfin/Emby for Peezy: `peezy-mock.py <video>`, Cameras: `cameras-mock.py <video.ts> <still.jpg>` (`MOCK_SNAP_DELAY=1` makes every still a second slow; use a video of a minute or more, a short one ends the popup) = Reolink, Synology Surveillance Station with a 2-step code, Home Assistant with WebSocket/HLS and a dead RTSP port on 127.0.0.2-5, start tvshell with `NOTATV_CAMSCAN_HOSTS=127.0.0.2,127.0.0.3,127.0.0.4,127.0.0.5 NOTATV_CAMSCAN_PORTOFF=20000` so the network search only looks there); never point tests at real accounts or servers.

**Phone page:** `python3 scripts/mocks/phone-mock.py` serves the page and runs the real handlers (`libexec/notatv/phone/set`, `state`, `logs`) in a sandbox; it prints the address with the QR key and the code. Start tvshell next to it with `TVSHELL_PHONE_DIR=/tmp/phone-mock/run` (what set sends lands in `/tmp/notatv-inbox`, which tvshell reads), e.g. `TVSHELL_PHONE_DIR=/tmp/phone-mock/run scripts/uitest.sh /tmp/out "w:100;o:keyboard;w:5000000"`.

**Problem reports:** `TVSHELL_REPORT_SCRUB=<file> ./tvshell` prints a file scrubbed the way a report's log is (check new log lines here), `TVSHELL_REPORT_LOG=<file>` and `TVSHELL_REPORT_URL=http://localhost:8787/report` send a test report to `wrangler dev` (see server/stats/README.md).

**A/B system:** two tests on the PC, run both after any change to the updater, the initramfs or the boot scripts.
- `scripts/ab-test.sh <dir> <static x86 busybox>` starts the real `external/board/rpi4/initramfs/init` in QEMU with the PC's kernel against a small copy of a NotaTV card (25 checks: a and b, a missing/cut short/not squashfs, a tryboot start that fails, both missing, the limit of two switches, the old system partition, a disk with another id, developer mode, the watchdog, an overclock tryboot without it). The BusyBox: `make defconfig`, `CONFIG_STATIC=y`, `# CONFIG_TC is not set` in `dl/busybox`'s source, built in a scratch folder. QEMU runs with `-cpu host` (the PC compiler uses newer CPU instructions than QEMU's default CPU has).
- `scripts/ab-update-test.sh <dir>` runs the updater's own functions against a fake boot partition, `/data` and release (51 checks: the first A/B update from the old system, the trial, made permanent, a failed trial, Undo both ways, the next update into the root set, Undo and the rescue at start after a failed update into the root set, what must be refused).
Both need `make -C buildroot O=$PWD/output-rpi4 BR2_EXTERNAL=$PWD/external host-squashfs` once (mksquashfs/unsquashfs).

**Sanitizer test (A6):** `scripts/ci-uitest.sh [outdir]` builds the UI and all apps with AddressSanitizer and UBSan and
walks the home screen, every app and every Settings section headless (about 2 minutes). It fails on the first memory
error or undefined behaviour. On GitHub it only runs by hand (Actions > Test, `.github/workflows/test.yml`): since
11/11 Release and Apps no longer wait for it. It rebuilds `src/shell` and `src/apps` with the sanitizers: run `make clean && make` there afterwards.

**Debug inbox:** `echo ok > /tmp/notatv-inbox/_key` sends a key (up/down/left/right/ok/back/home/menu/playpause), and `echo /tmp/x.bmp > /tmp/notatv-inbox/_shot` takes a screenshot.

**The look**

- One look everywhere: a dark aubergine background, warm text, and orange only on the thing in focus. The colours are in `gfx.c` (`C_BG`, `C_SURFACE`, `C_TEXT`, `C_FOCUS` ...). Apps get them from the system, so a change reaches all apps without building them again. Layout uses a 1920 × 1080 canvas.
- Type: Albert Sans for everything (`F_REG`, `F_SEMI`, `F_BOLD`), and Source Serif 4 for titles (`F_SERIF`, in apps `F_TITLE`). Inter is only there for letters the two do not have.
- One rule for pictures: every app has one photo and one small picture, and they never change. They are `src/shell/assets/home/bg-<id>.jpg` (1920 × 1080, dark on the left) and `thumb-<id>.jpg`. The small picture is the app's sign in the list, the grid, the App Store and the setup guide. The photo is behind the app on the home screen and, dimmed, behind the app's own pages (`draw_background`). On the home screen, what you can continue replaces the photo.
- Use `ui_focus_under` and `ui_focus_over` on artwork and `draw_selection` with `C_INK` for text lists. Move the selection with `slide_to`. Use `bg_fade()` for a picture that fades into the background, never a typed-in near-black.
- Use `draw_panel` for overlays, `choice_open` for choices and `app_toast` for short messages. Keep the player (`notatv-osd.lua`, colours in ASS byte order), the start-up picture (`splash.c`) and the phone page in sync.
- Use `app_set_panel` for what an app tells on the home screen.
- Paint a full-screen picture and its shading once, into a layer (`Backdrop` in `tv.h`), never picture plus gradients every frame. `show_fps=1` in `notatv.conf` logs how many times each pixel is painted (*overdraw*). Keep it under 3.
- After 20 seconds without a key the menus run at 30 frames a second, and at about 4 while every frame is the same (`idle_skip_frame` in `main.c`, `gfx_frame_sig` in `gfx.c`). An app does nothing for this. New code in `src/shell` that puts new pixels into a texture that is already on the screen, like `vview.c`, must call `gfx_changed()`, or its picture drops to 4 a second.
- Home during a film: `player.c` (LEAVE_*) draws the home screen over the film through mpv, then freezes its last frame. `again.c` remembers what to continue.
- Keep animation short and reuse cached shadows and layers. Track existing app colour literals with `python3 scripts/ui-colors.py`.
- README pictures and video: `scripts/readme-media.sh`, and `scripts/readme-room.py` for the living room in Blender.

## Project layout

```
external/                       Buildroot BR2_EXTERNAL tree
  configs/                      notatv_rpi4_defconfig
  board/notatv/                 shared: rootfs overlay, post-build/post-image scripts
    rootfs-overlay/usr/libexec/notatv/   helper scripts (network, audio, CEC, Bluetooth, update …)
    rootfs-overlay/usr/share/notatv/mpv/ player OSD (Lua)
    rootfs-overlay/usr/share/notatv/www/ phone page
  board/rpi4/                   Pi: config.txt, kernel/mpv/ffmpeg patches, overclock, updater
  package/                      tvshell, tvmoon, libgamestream, yt-dlp (config only - yt-dlp and Node.js are App Store tools, see src/tools), uxplay, rpi-tools
src/shell/                      the user interface (C11 + SDL3)
  tv.h           what the apps may use; a change here needs a system release before the apps' own
  shell.h        what only tvshell's own files use (includes tv.h)
  json_util.h lan_scan.h file_replace.h   header-only helpers, also built into apps (lan_scan.h into tvmoon too): JSON,
                 searching the network, replacing a file in one step
  main.c         screen stack, main loop, inbox
  gfx.c          drawing, text, images, icons, HDR conversion
  input.c        evdev (keyboard, CEC, IR, gamepads), color keys, hold detection
  player.c       mpv control over IPC, frame rate matching
  vview.c        video drawn in the UI (libmpv in a GL context sharing SDL's): the Cameras popup
  widgets.c      on-screen keyboard, dialogs, sheets, lists
  apps.c         the app register: loads the app packages, install/uninstall
  ui_*.c         the system's screens: home, App Store, settings, setup guide, network monitor
  bt.c dlna.c mirror.c netdisc.c moon.c   Bluetooth, DLNA, AirPlay mirroring, server discovery, game streaming
  i18n.c subs.c tz.c quick.c   translations, OpenSubtitles, time zones, the control center
  update_notice.c usage_ping.c   update reminder, anonymous daily version ping
  assets/        fonts, home screen photos, app icons and language files
src/apps/                       the apps, one package per folder, downloaded from the App Store into /data/notatv/apps-pkg
  common/        header-only code several apps share, built into each of them
src/moon/                       tvmoon: game streaming client (Moonlight protocol); takes i18n and the header-only helpers from src/shell
android/                        the Android app: the phone page with a kept key, quick buttons, lock screen (see its README)
server/stats/                   Cloudflare Worker + D1 for the anonymous usage count and problem reports, with a dashboard (see its README)
scripts/                        i18n check, UI tests, app catalog, app icons, time zone list
.github/workflows/              release.yml (v* tags), android.yml (the APK, after a release) and apps.yml (apps-* tags)
```

## Adding a language

the source text is English, and the other languages are gettext `.po` files: [`src/shell/assets/lang/`](src/shell/assets/lang/) for the system, and `src/apps/<id>/lang/` for each app.
1. Run `python3 scripts/i18n-check.py --pot` to write the template `src/shell/assets/lang/notatv.pot`.
2. Copy it to `<code>.po` (e.g. `sv.po`) and fill in every `msgstr`. Do the same for each app: copy its `lang/da.po` to `lang/<code>.po` and translate it (e.g. with Poedit).
3. Add the language to `i18n_langs[]` in `src/shell/i18n.c`.
4. Run `python3 scripts/i18n-check.py`. It reports missing texts and placeholders (`%s`, `%d`) that do not match.
