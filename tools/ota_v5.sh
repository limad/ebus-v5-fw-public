#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Mise a jour du v5 par le reseau (image signee, jeton keys/ota_token).
#   tools/ota_v5.sh [URL]          URL par defaut http://192.168.1.157
#   tools/ota_v5.sh reboot [URL]   redemarrage a distance
# La variante envoyee est LISTEN_ONLY : le v5 refuse une image qui emet
# (passer a l'emission demande l'USB).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
action=ota
[ "${1:-}" = reboot ] && { action=reboot; shift; }
URL="${1:-http://192.168.1.157}"
tok="$(cat "$ROOT/keys/ota_token")"
auth="Authorization: Bearer $tok"
status() { curl -sS -m 5 "$URL/api/v1/status"; }

if [ "$action" = reboot ]; then
  curl -sS -m 10 -X POST -H "$auth" "$URL/api/v1/reboot"; echo
  exit 0
fi
variant="${VARIANT:-listen_only}"
img="$ROOT/build-$variant/ebus-v5-fw-signed.bin"
[ -f "$img" ] || { echo "image signee absente : tools/build_fw.sh $variant" >&2; exit 3; }
want="$(python3 -I -c 'import sys; d=open(sys.argv[1],"rb").read(); print(d[48:80].split(b"\0")[0].decode())' "$img")"
echo "envoi de $want ($(stat -c %s "$img") octets) a $URL"
curl -sS -m 300 --fail-with-body -X POST -H "$auth" \
  -H "Content-Type: application/octet-stream" --data-binary "@$img" "$URL/api/v1/ota"; echo
echo "attente du redemarrage..."
for _ in $(seq 1 60); do
  sleep 5
  s="$(status 2>/dev/null)" || continue
  v="$(printf '%s' "$s" | python3 -I -c 'import json,sys; d=json.load(sys.stdin); print(d["build"]["version"], d["ota"]["partition"], "a_l_essai" if d["ota"]["pending"] else "validee")' 2>/dev/null)" || continue
  echo "$v"
  case "$v" in "$want "*validee) echo "mise a jour validee"; exit 0;; esac
done
echo "pas de validation en 5 min : verifier /api/v1/status (retour arriere possible)" >&2
exit 1
