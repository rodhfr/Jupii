#!/bin/sh
set -eu

load_state=$(systemctl --user show --property=LoadState --value jupii.service)
if [ "$load_state" = not-found ]; then
    exec "$(dirname -- "$0")/iniciar-jupii.sh"
fi
exec systemctl --user restart jupii.service
