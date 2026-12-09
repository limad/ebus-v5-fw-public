#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Regroupe le code du projet (hors bibliotheque yuhu-/ebus et vecteurs) en un
# seul fichier texte, pour une revue externe : build-review/ebus-v5-fw-<commit>.txt
#   --with-lib : ajoute les fichiers de yuhu-/ebus utiles aux invariants
#                (chemin d'emission ESP, rappels, taches), correctif applique.
set -euo pipefail
WITH_LIB=0
[ "${1:-}" = "--with-lib" ] && WITH_LIB=1
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
rev="$(git rev-parse --short HEAD)"
suffix=""; [ "$WITH_LIB" = 1 ] && suffix="+lib"
out="build-review/ebus-v5-fw-$rev$suffix.txt"
LIB_FILES="src/ebus/platform/esp/bus_esp.cpp src/ebus/core/handler.cpp
src/ebus/app/reactor.cpp src/ebus/app/controller.cpp src/ebus/app/scheduler.cpp
include/ebus/callbacks.hpp include/ebus/controller.hpp
src/ebus/platform/service_thread.hpp include/ebus/detail/protocol_limits.hpp"
mkdir -p build-review
{
  echo "# ebus-v5-fw, commit $rev ($(git log -1 --format=%cd --date=short))"
  echo "# Bibliotheque yuhu-/ebus : sous-module fixe a $(git -C components/ebus/ebus rev-parse --short HEAD), non incluse"
  echo "# Fichiers :"
  git ls-files | grep -vE '^components/ebus/ebus$|^test/vectors/|^test/data/|^LICENSE$|\.pdf$' | sed 's/^/#   /'
  for f in $(git ls-files | grep -vE '^components/ebus/ebus$|^test/vectors/|^test/data/|^LICENSE$|\.pdf$'); do
    echo
    echo "===== FICHIER : $f ====="
    cat "$f"
  done
  if [ "$WITH_LIB" = 1 ]; then
    tools/apply_patches.sh >/dev/null
    for f in $LIB_FILES; do
      echo
      echo "===== BIBLIOTHEQUE yuhu-/ebus (correctif applique) : $f ====="
      cat "components/ebus/ebus/$f"
    done
  fi
} > "$out"
echo "$out ($(wc -c < "$out") octets, $(wc -l < "$out") lignes)"
