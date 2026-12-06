#!/bin/sh
set -eu

script_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
unit_dir="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"

flatpak info --user net.mkiol.Jupii//stable >/dev/null
install -D -m 644 "$script_dir/jupii.service" "$unit_dir/jupii.service"
systemctl --user daemon-reload
exec systemctl --user start jupii.service
