# moode-lvgl on the player

The native UI and moode's Chromium kiosk are both installed; one file picks
which one owns the display, at every boot:

| `/boot/firmware/moode-lvgl.enabled` | Display |
|---|---|
| present | `moode-lvgl.service` (this app, on tty1, framebuffer + touch) |
| absent  | `localdisplay.service` (moode's X + Chromium kiosk, as shipped) |

```bash
sudo moode-lvgl-mode lvgl      # native UI, now and at every boot
sudo moode-lvgl-mode browser   # browser kiosk, now and at every boot
moode-lvgl-mode                # which one, and the units' states
```

**Without SSH:** take the SD card out, delete `moode-lvgl.enabled` from its
boot partition (FAT, readable on any computer), boot: the browser is back.

moode's web server keeps running either way; phones and laptops are unaffected.

## How (a flag file on the boot partition)

- `moode-lvgl.service`: `ConditionPathExists=/boot/firmware/moode-lvgl.enabled`.
  Runs as a dynamic user (groups `video`, `input`, `tty`), on tty1 in `KD_GRAPHICS`
  (it stops tty1's getty when it starts, and sets tty1 back to `0620`: moOde 10's
  Trixie leaves it `0600`, which the `tty` group can't switch to graphics), cache in
  `/var/cache/moode-lvgl`, logs in the journal (`journalctl -u moode-lvgl`).
- Before the app starts, `moode-lvgl-mode backlight` sets the panel to moode's DSI
  brightness (full if it can't be read): the app takes the level it finds as "on".
- `localdisplay.service` is moode's and untouched; a drop-in
  (`localdisplay.service.d/50-moode-lvgl.conf`) adds the opposite condition, so it
  also skips when moode itself runs `systemctl start localdisplay`.
- Nothing edits `cmdline.txt` or `config.txt`. moode's panel rotation there
  (`video=…,rotate=180`) already applies to the framebuffer, and its touch
  inversion (`invx,invy`) to the touch driver, so the app needs neither.

## Install, update, remove

```bash
make deploy        # pi-build (Docker) + deploy/deploy.sh
```

`deploy.sh` copies the binary and these files to `~/moode-lvgl-deploy/` on the
player (`PLAYER`, through `JUMP` if set: see `.env.example`), runs `install.sh`, and copies
the backup it made into `./backups/` (not in git). Every install/uninstall first
backs up `cmdline.txt`, `config.txt`, `localdisplay.service`, each user's `.xinitrc` (as `xinitrc.<user>`) and the
units' states into `/var/backups/moode-lvgl/<time>/`.

```bash
sudo bash ~/moode-lvgl-deploy/install.sh uninstall   # back to moode as shipped
```

## Release

```bash
git tag -a moode-10-r3     # first line: the title; after a blank line: the notes
git push origin moode-10-r3
```

GitHub Actions (`.github/workflows/release.yml`) builds the binary and drafts a release with
`moode-lvgl-<tag>-arm64.tar.gz`, its checksum and the tag's message; check the draft and publish it.
Pull requests and pushes to `main` only build. `make dist` makes the same tarball locally, in `dist/`.
In the notes, use bold or `-` lists, not `#` headings: git drops lines starting with `#` from the message.
