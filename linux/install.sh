#!/usr/bin/env bash
set -euo pipefail

[[ -r /sys/devices/virtual/dmi/id/product_name ]] || exit 0
[[ "$(</sys/devices/virtual/dmi/id/product_name)" == "FAEX9" ]] || exit 0
cd -- "$(dirname -- "$0")"
modinfo -k "$(uname -r)" ec_sys >/dev/null
binary=./fanctl
if [[ -f fanctl.c ]]; then
  umask 077
  make -B fanctl
  binary=.build/fanctl
fi
"$binary" --help >/dev/null

restart=false
if systemctl is-enabled --quiet faex9-fan-quiet.service || systemctl is-active --quiet faex9-fan-quiet.service; then
  restart=true
  sudo systemctl stop faex9-fan-quiet.service
fi

sudo install -m 755 "$binary" /usr/local/bin/faex9-fanctl
sudo install -m 644 faex9-fan-quiet.service /etc/systemd/system/faex9-fan-quiet.service
sudo install -m 755 faex9-fans /usr/lib/systemd/system-sleep/faex9-fans
sudo systemctl daemon-reload
if "$restart"; then
  sudo systemctl start faex9-fan-quiet.service
fi
