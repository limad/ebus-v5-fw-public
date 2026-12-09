#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Compile une variante dans l'image Docker ESP-IDF fixee.
#   tools/build_fw.sh listen_only|normal
# DOCKER="sudo docker" si l'utilisateur n'est pas dans le groupe docker.
set -euo pipefail
variant="${1:?listen_only ou normal}"
case "$variant" in listen_only|normal) ;; *) echo "variante inconnue" >&2; exit 2;; esac
root="$(cd "$(dirname "$0")/.." && pwd)"
image="espressif/idf:v6.1"
docker_cmd="${DOCKER:-docker}"

"$root/tools/apply_patches.sh"
$docker_cmd run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp \
  -v "$root:/project" -w /project "$image" \
  idf.py -B "build-$variant" \
    -D SDKCONFIG="build-$variant/sdkconfig" \
    -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.$variant" \
    build size
