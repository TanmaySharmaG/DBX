#!/bin/sh
set -eu
# Railway mounts volumes as root. Give only the data volume to the app user,
# then drop privileges before starting Node and its C++ subprocess.
DBX_DATA_DIR="$(realpath -m -- "${DBX_DATA_DIR:-/data}")"
export DBX_DATA_DIR
case "$DBX_DATA_DIR" in
  /data|/data/*) ;;
  *) echo 'Container DBX_DATA_DIR must be /data or a directory beneath /data.' >&2; exit 1 ;;
esac
mkdir -p "$DBX_DATA_DIR"
if [ "$(id -u)" = 0 ]; then
  chown -Rh node:node "$DBX_DATA_DIR"
  exec gosu node "$@"
fi
exec "$@"
