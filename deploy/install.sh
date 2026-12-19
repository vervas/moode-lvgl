#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# install.sh — install moode-lvgl on a moOde player, beside the browser
# kiosk (deploy/README.md). Run on the Pi as root, from the directory
# deploy.sh copied:
#   sudo bash install.sh             install / update (the mode is not changed)
#   sudo bash install.sh uninstall   back to moode as shipped (browser kiosk)
#
# Never touches cmdline.txt, config.txt or moode's own localdisplay.service;
# those, .xinitrc and the units' states are still backed up first, into
# /var/backups/moode-lvgl/<time>/. Idempotent.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
BACKUP_ROOT=/var/backups/moode-lvgl
DROPIN_DIR=/etc/systemd/system/localdisplay.service.d
DROPIN="$DROPIN_DIR/50-moode-lvgl.conf"

[ "$(id -u)" -eq 0 ] || { echo "install: run as root (sudo)" >&2; exit 1; }

backup() {
    local dir="$BACKUP_ROOT/$(date +%Y%m%d-%H%M%S)"
    mkdir -p "$dir"
    for f in /boot/firmware/cmdline.txt /boot/firmware/config.txt \
             /lib/systemd/system/localdisplay.service; do
        [ -e "$f" ] && cp -a "$f" "$dir/"
    done
    for f in /home/*/.xinitrc; do    # one per user: xinitrc.<user>
        [ -e "$f" ] && cp -a "$f" "$dir/xinitrc.$(basename "$(dirname "$f")")"
    done
    {
        for u in localdisplay getty@tty1 moode-lvgl; do
            printf '%s enabled=%s active=%s\n' "$u" \
                "$(systemctl is-enabled "$u" 2>/dev/null || true)" "$(systemctl is-active "$u" 2>/dev/null || true)"
        done
        echo "flag=$([ -e /boot/firmware/moode-lvgl.enabled ] && echo present || echo absent)"
    } > "$dir/units.txt"
    echo "install: backup in $dir"
}

case "${1:-install}" in
uninstall)
    backup
    if [ -x /usr/local/sbin/moode-lvgl-mode ]; then /usr/local/sbin/moode-lvgl-mode browser; fi
    systemctl disable --now moode-lvgl.service 2>/dev/null || true
    rm -f /etc/systemd/system/moode-lvgl.service "$DROPIN" /usr/local/sbin/moode-lvgl-mode \
          /usr/local/bin/moode-lvgl /boot/firmware/moode-lvgl.enabled
    rmdir "$DROPIN_DIR" 2>/dev/null || true
    systemctl daemon-reload
    echo "install: removed; moode's browser kiosk is back (backups kept in $BACKUP_ROOT)"
    exit 0 ;;
install) ;;
*) echo "usage: $0 [install|uninstall]" >&2; exit 2 ;;
esac

for f in moode-lvgl moode-lvgl.service localdisplay-lvgl.conf moode-lvgl-mode; do
    [ -e "$HERE/$f" ] || { echo "install: $HERE/$f missing" >&2; exit 1; }
done
"$HERE/moode-lvgl" --help >/dev/null 2>&1 || true   # loads: libs present
if ldd "$HERE/moode-lvgl" | grep -q "not found"; then
    ldd "$HERE/moode-lvgl" | grep "not found" >&2
    echo "install: missing libraries, nothing installed" >&2
    exit 1
fi

backup
# Binary: next to the target, then renamed over it (a running one is fine)
install -m 755 "$HERE/moode-lvgl" /usr/local/bin/.moode-lvgl.new
mv -f /usr/local/bin/.moode-lvgl.new /usr/local/bin/moode-lvgl
install -m 755 "$HERE/moode-lvgl-mode" /usr/local/sbin/moode-lvgl-mode
install -m 644 "$HERE/moode-lvgl.service" /etc/systemd/system/moode-lvgl.service
install -d -m 755 "$DROPIN_DIR"
install -m 644 "$HERE/localdisplay-lvgl.conf" "$DROPIN"
systemctl daemon-reload
systemctl enable moode-lvgl.service
if systemctl is-active -q moode-lvgl.service; then systemctl restart moode-lvgl.service; fi
echo "install: done."
/usr/local/sbin/moode-lvgl-mode status
echo "install: switch with: sudo moode-lvgl-mode lvgl   (back: sudo moode-lvgl-mode browser)"
