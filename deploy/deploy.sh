#!/usr/bin/env bash
# deploy.sh — copy build-pi/moode-lvgl and deploy/ to the player and run
# install.sh there (make deploy builds first). Doesn't change the mode.
#   PLAYER=pi@moode.local JUMP=user@jump-host ./deploy/deploy.sh
#   JUMP= ./deploy/deploy.sh      (no jump host)
# Pulls the backup install.sh made into ./backups/ (not in git).
set -euo pipefail
cd "$(dirname "$0")/.."
PLAYER="${PLAYER:-pi@moode.local}"
JUMP="${JUMP-}"
SSH_OPTS=()
[ -n "$JUMP" ] && SSH_OPTS=(-J "$JUMP")
BIN=build-pi/moode-lvgl
[ -x "$BIN" ] || { echo "deploy: $BIN missing (make pi-build)" >&2; exit 1; }

STAGE=moode-lvgl-deploy
ssh "${SSH_OPTS[@]}" "$PLAYER" "rm -rf ~/$STAGE && mkdir -p ~/$STAGE"
scp -q "${SSH_OPTS[@]}" "$BIN" deploy/install.sh deploy/moode-lvgl.service \
    deploy/localdisplay-lvgl.conf deploy/moode-lvgl-mode "$PLAYER:$STAGE/"
ssh "${SSH_OPTS[@]}" "$PLAYER" "sudo bash ~/$STAGE/install.sh"

latest=$(ssh "${SSH_OPTS[@]}" "$PLAYER" "ls -1d /var/backups/moode-lvgl/* | tail -1")
mkdir -p backups
scp -q -r "${SSH_OPTS[@]}" "$PLAYER:$latest" backups/
echo "deploy: backup copied to backups/$(basename "$latest")"
