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

# La bibliotheque doit valoir exactement : version figee + patches/*.patch dans
# l'ordre. On compare l'etat actuel a ce resultat ; s'il differe, on repart de
# la version figee et on reapplique toute la pile (deux correctifs peuvent
# toucher le meme fichier : une verification correctif par correctif ne
# suffit pas).
want="$(mktemp -d)"
trap 'rm -rf "$want"' EXIT
git -C "$lib" diff --binary > "$want/actuel.diff"
git -C "$lib" stash push -q --include-untracked -m apply_patches >/dev/null 2>&1 || true
for p in "$root"/patches/*.patch; do
  git -C "$lib" apply --check "$p"
  git -C "$lib" apply "$p"
done
git -C "$lib" diff --binary > "$want/attendu.diff"
if cmp -s "$want/actuel.diff" "$want/attendu.diff"; then
  echo "correctifs deja appliques : $(ls "$root"/patches/*.patch | xargs -n1 basename | tr '\n' ' ')"
  git -C "$lib" stash drop -q >/dev/null 2>&1 || true
else
  echo "correctifs appliques : $(ls "$root"/patches/*.patch | xargs -n1 basename | tr '\n' ' ')"
  if [ -s "$want/actuel.diff" ]; then
    echo "ancien etat du sous-module garde : git -C components/ebus/ebus stash list" >&2
  fi
fi
