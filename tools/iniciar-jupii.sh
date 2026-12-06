#!/bin/sh
set -eu

script_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
unit_dir="${XDG_CONFIG_HOME:-$HOME/.config}/systemd/user"

flatpak info --user net.mkiol.Jupii//stable >/dev/null
if ! cmp -s "$script_dir/jupii.service" "$unit_dir/jupii.service"; then
    install -D -m 644 "$script_dir/jupii.service" "$unit_dir/jupii.service"
    systemctl --user daemon-reload
fi
systemctl --user start jupii.service

url=http://127.0.0.1:9093/
attempt=0
while [ "$attempt" -lt 15 ]; do
    if systemctl --user is-active --quiet jupii.service &&
        curl --noproxy '*' --fail --silent --max-time 1 "$url" >/dev/null; then
        printf 'Jupii em execução em segundo plano. Controle pelo navegador: %s\n' "$url"
        exit 0
    fi
    attempt=$((attempt + 1))
    sleep 1
done

printf 'O controle web do Jupii não respondeu em %s.\n' "$url" >&2
journalctl --user -u jupii.service -n 15 --no-pager >&2
exit 1
