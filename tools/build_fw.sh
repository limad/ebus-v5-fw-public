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

# Signature pour la mise a jour reseau (cle hors depot, keys/). Sans cle
# (CI), l'image reste non signee : flashable en USB, refusee par l'OTA.
key="keys/signing_key.pem"
bin="build-$variant/ebus-v5-fw.bin"
if [ -f "$root/$key" ]; then
  $docker_cmd run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$root:/project" -w /project "$image" \
    espsecure sign-data --version 2 --keyfile "$key" \
      --output "build-$variant/ebus-v5-fw-signed.bin" "$bin"
  echo "image signee : build-$variant/ebus-v5-fw-signed.bin"
else
  echo "pas de cle $key : image non signee (refusee par la mise a jour reseau)" >&2
fi
