# NotaTV Remote for Android

The box's phone page as an app: scan the QR code once, and the phone stays connected.

- The page, its script and the translations are packed into the app at build time from the box's own files
  (`external/board/notatv/rootfs-overlay/usr/share/notatv/www`, `src/shell/assets/lang`), so there is one page to
  maintain. It is shown as `http://<box>/`; only requests to `/cgi-bin/` go to the box. Nothing from the network is run
  as a page.
- The page talks to the app through `window.NotaApp` (`APP` in `index.html`); in a browser it does not exist.
- The phone page code can be used instead of the QR code: the app finds the box over mDNS and tries the code there.
- The key (or code) is stored encrypted with a key in the phone's Keystore and is not part of backups.
- When the box does not answer, the app looks for boxes over mDNS (`_notatv-mirror._tcp`) and tries the page with
  each; only a box that accepts the key or code is used.
- The volume keys belong to the TV while something plays, otherwise to the phone.

- The page's settings (`PREFS`) are kept by the app, because the page's own storage belongs to the box's address.
- What works without the page (quick buttons `Tiles.kt`, lock screen `ControlService.kt`, Share `ShareActivity.kt`) uses
  `BoxClient.kt`, which makes the same encrypted requests as the page (`SecretBox.kt`, checked against the page's
  tweetnacl in `SecretBoxTest`).
- A box older than the app: the page shows only what the box says it can do (see `phone_state.c`).

## Build

Needs the Android SDK (platform 37.2) and Java 17 or newer. The version comes from `../VERSION`.

```sh
NOTATV_KEYSTORE_PROPERTIES=/path/to/keystore.properties ./gradlew assembleRelease
```

`keystore.properties` has `storeFile`, `storePassword`, `keyAlias` and `keyPassword`. It and the key must never be in
git, and must be backed up: without the same key a new version cannot update an installed app.

On GitHub `.github/workflows/android.yml` does the same after each release. It needs two repository secrets:
`ANDROID_KEYSTORE_B64` (`base64 -w0 release.jks`) and `ANDROID_KEYSTORE_PASSWORD`. The key's alias is `notatv`.
