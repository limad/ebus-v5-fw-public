#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Regroupe le code du projet (hors bibliotheque yuhu-/ebus et vecteurs) en un
# seul fichier texte, pour une revue externe : build-review/ebus-v5-fw-<commit>.txt
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
rev="$(git rev-parse --short HEAD)"
out="build-review/ebus-v5-fw-$rev.txt"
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
} > "$out"
echo "$out ($(wc -c < "$out") octets, $(wc -l < "$out") lignes)"
