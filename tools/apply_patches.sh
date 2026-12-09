#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Applique patches/*.patch au sous-module yuhu-/ebus. Idempotent : un correctif
# deja applique est saute ; un correctif qui ne s'applique pas fait echouer.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
lib="$root/components/ebus/ebus"
pin="1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75"

[ -f "$lib/CMakeLists.txt" ] || git -C "$root" submodule update --init components/ebus/ebus
head="$(git -C "$lib" rev-parse HEAD)"
if [ "$head" != "$pin" ]; then
  echo "yuhu-/ebus est a $head, attendu $pin" >&2
  exit 1
fi

for p in "$root"/patches/*.patch; do
  name="$(basename "$p")"
  if git -C "$lib" apply --reverse --check "$p" 2>/dev/null; then
    echo "deja applique : $name"
  else
    git -C "$lib" apply --check "$p"
    git -C "$lib" apply "$p"
    echo "applique : $name"
  fi
done
