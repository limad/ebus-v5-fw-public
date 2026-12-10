#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Flashe le v5 par l'USB (USB-Serial-JTAG de l'ESP32-C3), dans espressif/idf.
#   tools/flash_v5.sh backup            sauvegarde la flash entiere (4 Mo), lue
#                                       par la ROM : le stub esptool echoue a
#                                       0x2b4000 sur ce v5 (USB-JTAG)
#   tools/flash_v5.sh info              puce, MAC, taille de flash
#   tools/flash_v5.sh listen_only       flashe la variante LISTEN_ONLY
#   tools/flash_v5.sh update            reflashe chargeur, partitions, otadata et
#                                       image signee (garde la NVS : Wi-Fi, jeton)
#   tools/flash_v5.sh token             pose le jeton OTA (keys/ota_token, cree
#                                       au besoin) par la console USB
#   tools/flash_v5.sh monitor           console USB (Ctrl+] pour sortir)
#   tools/flash_v5.sh restore FICHIER   reecrit une sauvegarde (retour arriere)
# Le port est celui du v5 lui-meme : lien /dev/serial/by-id de l'USB-JTAG
# Espressif portant son numero de serie (= sa MAC, V5_SERIAL). Un autre
# ESP32 branche n'est jamais vise ; tout autre port est refuse.
# Le flashage de LISTEN_ONLY exige une sauvegarde prealable (retour arriere).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DOCKER="${DOCKER:-docker}"
IMAGE="espressif/idf:v6.1"
BACKUP_DIR="${BACKUP_DIR:-$ROOT/backup}"
V5_SERIAL="${V5_SERIAL:-64:E8:33:09:69:C8}"

port() {
  local link="/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_${V5_SERIAL}-if00"
  if [ ! -e "$link" ]; then
    echo "v5 ($V5_SERIAL) introuvable dans /dev/serial/by-id" >&2
    exit 2
  fi
  local dev; dev="$(readlink -f "$link")"
  case "$dev" in
    /dev/ttyACM*) echo "$dev" ;;
    *) echo "port inattendu $dev : refuse" >&2; exit 2 ;;
  esac
}

run() {
  local dev="$1"; shift
  local tty=(-i); [ -t 0 ] && tty=(-it)
  $DOCKER run --rm "${tty[@]}" -u "$(id -u):$(id -g)" --group-add "$(stat -c %g "$dev")" \
    -e HOME=/tmp --device "$dev" -v "$ROOT:/project" -w /project "$IMAGE" "$@"
}

cmd="${1:-}"
case "$cmd" in
  info)
    dev="$(port)"; run "$dev" esptool --port "$dev" flash-id ;;
  backup)
    dev="$(port)"; mkdir -p "$BACKUP_DIR"
    out="backup/v5-origine-$(date +%Y%m%d-%H%M%S).bin"
    run "$dev" esptool --port "$dev" --no-stub read-flash 0 0x400000 "/project/$out"
    sha256sum "$ROOT/$out" | tee "$ROOT/$out.sha256" ;;
  listen_only)
    dev="$(port)"
    ls "$BACKUP_DIR"/v5-origine-*.bin >/dev/null 2>&1 || {
      echo "aucune sauvegarde dans $BACKUP_DIR : lancer d'abord « backup »" >&2; exit 3; }
    [ -f "$ROOT/build-listen_only/ebus-v5-fw.bin" ] || {
      echo "compiler d'abord : tools/build_fw.sh listen_only" >&2; exit 3; }
    grep -q "^CONFIG_EBUS_V5_LISTEN_ONLY=y" "$ROOT/build-listen_only/sdkconfig" || {
      echo "build-listen_only n'est pas LISTEN_ONLY : refuse" >&2; exit 3; }
    # Table de partitions differente de celle d'origine : effacement complet
    # (la sauvegarde verifiee permet le retour arriere : « restore »).
    run "$dev" idf.py -B build-listen_only -p "$dev" erase-flash flash ;;
  update)
    # Sans effacement : la NVS (Wi-Fi, jeton OTA) est gardee. Chargeur et
    # otadata reecrits : apres une mise a jour reseau, le demarrage peut
    # pointer ota_1 ; on revient a ota_0 avec l'image signee (l'application
    # en marche verifie les suivantes avec sa propre cle : elle doit l'etre).
    # esptool direct par la ROM : le stub echoue sur ce v5.
    # « update normal » (E5) : variante qui peut emettre, TX relache au
    # demarrage ; le reseau la refuse depuis une ecoute seule, d'ou l'USB.
    dev="$(port)"; v="${2:-listen_only}"; b="build-$v"
    case "$v" in
      listen_only) grep -q "^CONFIG_EBUS_V5_LISTEN_ONLY=y" "$ROOT/$b/sdkconfig" || {
        echo "$b n'est pas LISTEN_ONLY : refuse" >&2; exit 3; } ;;
      normal) grep -q "^# CONFIG_EBUS_V5_LISTEN_ONLY is not set" "$ROOT/$b/sdkconfig" || {
        echo "$b n'est pas la variante normale : refuse" >&2; exit 3; } ;;
      *) echo "variante inconnue : $v" >&2; exit 2 ;;
    esac
    [ -f "$ROOT/$b/ebus-v5-fw-signed.bin" ] || {
      echo "image signee absente : tools/build_fw.sh $v (cle keys/)" >&2; exit 3; }
    run "$dev" esptool --chip esp32c3 --port "$dev" --no-stub write-flash \
      --flash-mode dio --flash-freq 80m --flash-size 4MB \
      0x0 $b/bootloader/bootloader.bin \
      0x8000 $b/partition_table/partition-table.bin \
      0xe000 $b/ota_data_initial.bin \
      0x10000 $b/ebus-v5-fw-signed.bin ;;
  token)
    # Jeton aleatoire garde dans keys/ (hors depot), envoye a la console USB.
    dev="$(port)"; mkdir -p "$ROOT/keys"; chmod 700 "$ROOT/keys"
    tok="$ROOT/keys/ota_token"
    [ -s "$tok" ] || { (umask 077; head -c 24 /dev/urandom | od -An -tx1 | tr -d ' \n' > "$tok"); }
    run "$dev" python3 -c '
import serial, sys, time
t = open("/project/keys/ota_token").read().strip()
s = serial.Serial(sys.argv[1], 115200, timeout=0.5)
s.write(b"\r\n"); time.sleep(0.5); s.read(4096)
s.write(("ota token " + t + "\r\n").encode()); time.sleep(1.0)
out = s.read(4096).decode(errors="replace")
s.write(b"ota\r\n"); time.sleep(1.0)
out += s.read(4096).decode(errors="replace")
print(out.replace(t, "<jeton>"))
' "$dev" ;;
  restore)
    dev="$(port)"; img="$(readlink -f "${2:?image de sauvegarde}")"
    (cd "$(dirname "$img")" && sha256sum -c "$(basename "$img").sha256")
    run "$dev" esptool --port "$dev" write-flash 0 "/project/${img#"$ROOT"/}" ;;
  monitor)
    dev="$(port)"; run "$dev" idf.py -B build-listen_only -p "$dev" monitor ;;
  bootlog)
    # Redemarre le v5 (RTS) et garde ses ${2:-12} premieres secondes de console
    # (E5 : ligne « UART %d on TX=..(inv) » du firmware d'origine).
    dev="$(port)"
    run "$dev" python3 -c '
import serial, sys, time
s = serial.Serial(sys.argv[1], 115200, timeout=0.2)
s.dtr = False; s.rts = True; time.sleep(0.2); s.rts = False
end = time.time() + float(sys.argv[2]); out = b""
while time.time() < end:
    out += s.read(4096)
sys.stdout.write(out.decode(errors="replace"))
' "$dev" "${2:-12}" ;;
  *)
    echo "usage : $0 info|backup|listen_only|update [normal]|token|monitor|bootlog [SECONDES]|restore FICHIER" >&2; exit 1 ;;
esac
