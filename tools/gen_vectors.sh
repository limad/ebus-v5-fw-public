#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Produit les vecteurs de reference du codec a partir de l'ebusd de la box.
#
#   tools/gen_vectors.sh [sortie.json]     (defaut : test/vectors/ebusd.json)
#
# STRICTEMENT PASSIF SUR LE BUS : n'emploie que « ebusctl decode », « encode »
# (calculs locaux d'ebusd), « info » et « grab result all » (trames deja
# capturees). Jamais « read », « write » ni « hex », qui emettent.
# Dependances : bash, ebusctl, python3 (bibliotheque standard uniquement).
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
out="${1:-$root/test/vectors/ebusd.json}"
EBUSCTL="${EBUSCTL:-ebusctl}"

command -v "$EBUSCTL" >/dev/null || { echo "ebusctl introuvable" >&2; exit 1; }
"$EBUSCTL" info >/dev/null || { echo "ebusd ne repond pas" >&2; exit 1; }

EBUSCTL="$EBUSCTL" python3 -I - "$out" <<'PY'
import json, os, subprocess, sys, datetime

EBUSCTL = os.environ["EBUSCTL"]
ALLOWED = {"decode", "encode", "info", "grab"}

def ctl(*args):
    if args[0] not in ALLOWED:          # garde-fou : rien qui emette
        raise SystemExit("commande interdite : %s" % args[0])
    if args[0] == "grab" and list(args[1:]) != ["result", "all"]:
        raise SystemExit("seul « grab result all » est permis")
    r = subprocess.run([EBUSCTL] + list(args), capture_output=True, text=True, timeout=10)
    return r.stdout.strip()

# (definition, octets) : un champ ou plusieurs (separes par ;)
DECODE = [
    ("UCH", "00"), ("UCH", "0a"), ("UCH", "fe"), ("UCH", "ff"),
    ("D1C", "00"), ("D1C", "7b"), ("D1C", "c8"), ("D1C", "c9"), ("D1C", "ff"),
    ("D2B", "0000"), ("D2B", "1001"), ("D2B", "80ff"), ("D2B", "0180"), ("D2B", "ff7f"), ("D2B", "0080"),
    ("D2C", "0000"), ("D2C", "1001"), ("D2C", "f0ff"), ("D2C", "0180"), ("D2C", "0080"),
    ("FLT", "2c01"), ("FLT", "d4fe"), ("FLT", "0080"), ("FLT", "0000"),
    ("EXP", "0000803f"), ("EXP", "000080bf"), ("EXP", "00000000"), ("EXP", "0000c07f"),
    ("EXP", "cdcc4c3e"), ("EXP", "0000807f"),
    ("UIN", "0000"), ("UIN", "0102"), ("UIN", "feff"), ("UIN", "ffff"),
    ("UIR", "0102"), ("UIR", "fffe"), ("UIR", "ffff"),
    ("SIN", "ffff"), ("SIN", "0180"), ("SIN", "ff7f"), ("SIN", "0080"),
    ("ULG", "01020304"), ("ULG", "feffffff"), ("ULG", "ffffffff"),
    ("BDA", "09120326"), ("BDA", "31120726"), ("BDA", "ffffffff"), ("BDA", "0a120326"),
    ("BDA:3", "091226"),
    ("HDA", "090c031a"), ("HDA", "ffffffff"), ("HDA:3", "090c1a"),
    ("BTI", "563412"), ("BTI", "000000"), ("BTI", "595923"), ("BTI", "ffffff"), ("BTI", "0a0000"),
    ("VTI", "0c1e05"), ("VTI", "000000"), ("VTI", "3b3b17"), ("VTI", "636363"),
    ("HEX:1", "ff"), ("HEX:3", "010203"), ("HEX:8", "000074ffff01ff00"),
    ("IGN:2;UCH", "aabb05"), ("IGN:1;D1C", "ff7b"),
    ("BI0", "01"), ("BI0", "fe"), ("BI1", "02"), ("BI2", "04"), ("BI3", "08"),
    ("BI4", "10"), ("BI5", "20"), ("BI6", "40"), ("BI7", "80"), ("BI7", "7f"),
    ("BI0;BI1;BI2", "05"), ("BI0:2", "03"), ("BI3:2;BI5", "38"), ("BI6:2", "c0"),
    ("BI0;BI1;BI2;BI3;BI4;BI5;BI6;BI7", "a5"),
    ("UCH;BI0;BI1;UCH", "0a0302"),
    ("UIN,10", "1400"), ("UIN,-10", "1400"), ("SIN,10", "ffff"), ("UCH,2", "07"),
    ("ULG,1000", "e8030000"), ("D2C,10", "1001"), ("SIN,-2", "feff"),
    ("UCH,0=auto;1=off;2=water", "01"), ("UCH,0=auto;1=off;2=water", "05"),
    ("UCH,0=auto;1=off;2=water", "ff"),
]
DECODE_NUMERIC = [("UCH,0=auto;1=off;2=water", "01")]

ENCODE = [
    # Ordres.SetMode (B510 00), vecteurs de la conception :
    ("UCH;D1C;D1C;UCH;IGN;BI0;BI1;BI2;IGN;BI0;BI1;BI2", "0;50;60;-;0;0;0;0;0;0"),
    ("UCH;D1C;D1C;UCH;IGN;BI0;BI1;BI2;IGN;BI0;BI1;BI2", "0;61.5;55;-;0;1;1;0;0;0"),
    ("UCH", "10"), ("UCH", "-"), ("UCH", "255"),
    ("D1C", "61.5"), ("D1C", "0"), ("D1C", "100"), ("D1C", "61.3"), ("D1C", "-"),
    ("D2B", "-1.5"), ("D2B", "16.0625"), ("D2C", "12.5"), ("D2C", "-1"),
    ("FLT", "0.3"), ("FLT", "-0.3"), ("EXP", "1.5"), ("EXP", "-"),
    ("UIN", "258"), ("UIN", "65535"), ("UIR", "258"), ("SIN", "-2"),
    ("ULG", "67305985"),
    ("BDA", "09.12.2026"), ("BDA:3", "09.12.2026"), ("HDA", "09.12.2026"),
    ("BTI", "12:34:56"), ("VTI", "05:30:12"), ("BTI", "-:-:-"),
    ("HEX:3", "01 02 03"), ("HEX:3", "010203"), ("IGN:2;UCH", "5"),
    ("BI0;BI1;BI2", "1;0;1"), ("BI0:2", "3"), ("BI3:2;BI5", "3;1"),
    ("UIN,-10", "200"), ("UIN,10", "2"), ("SIN,10", "-0.1"),
    ("UCH,0=auto;1=off;2=water", "off"), ("UCH,0=auto;1=off;2=water", "2"),
    ("UCH;D1C;D1C;UCH;IGN;BI0;BI1;BI2;IGN;BI0;BI1;BI2", "0;45;58;-;0;0;0;0;0;0"),
]

def entry(kind, d, arg, master=False, numeric=False):
    args = [kind]
    if numeric: args.append("-n")
    if master: args.append("-m")
    out = ctl(*(args + [d, arg]))
    return {"def": d, ("hex" if kind == "decode" else "value"): arg,
            "master": master, "numeric": numeric, "out": out}

doc = {
    "generator": "tools/gen_vectors.sh",
    "ebusd": ctl("info").splitlines()[0] if ctl("info") else "?",
    "date": datetime.datetime.now().astimezone().isoformat(timespec="seconds"),
    "provisional": False,
    "note": "out = sortie texte d'ebusctl ; « ERR: ... » = refus d'ebusd ; « - » = valeur absente",
    "decode": [entry("decode", d, h) for d, h in DECODE]
              + [entry("decode", d, h, numeric=True) for d, h in DECODE_NUMERIC],
    "encode": [entry("encode", d, v) for d, v in ENCODE]
              + [entry("encode", d, v, master=True) for d, v in ENCODE[-1:]],
    "frames": [],
}
for line in ctl("grab", "result", "all").splitlines():
    if " / " not in line or " = " not in line:
        continue
    head, count = line.rsplit(" = ", 1)
    master, slave = head.split(" / ", 1)
    doc["frames"].append({"master": master.strip(), "slave": slave.strip(),
                          "count": count.split(":")[0].strip()})

os.makedirs(os.path.dirname(os.path.abspath(sys.argv[1])), exist_ok=True)
with open(sys.argv[1], "w") as f:
    json.dump(doc, f, indent=1, ensure_ascii=False)
    f.write("\n")
print("%d decode, %d encode, %d trames -> %s" % (len(doc["decode"]), len(doc["encode"]),
                                                 len(doc["frames"]), sys.argv[1]))
PY
