#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile les definitions ebusd en un paquet JSON compact pour le firmware.

Entrees (produites sur la box, sans emettre sur le bus) :
  --dump      sortie de `ebusd --checkconfig --dumpconfig=json --configpath=...`
              (sans appareil : toutes les variantes y sont)
  --info      sortie de `ebusctl info` (fichiers charges par adresse, scan)
  --configpath  dossier des CSV, pour suivre les `!include` des fichiers charges

Filtre : messages des fichiers charges (ebusctl info) et de ceux qu'ils
incluent sans condition, recursivement ; conditions de scan (SW, HW...)
evaluees avec les valeurs scannees.

Sortie (conception §5) :
  {"v":1, "src":{...}, "sha256":"<msgs canoniques>",
   "msgs":[[circuit, name, flags, zz, "pbsbid", [[name, slave, type, len,
            div, values, unit], ...]], ...]}
  flags : 1 = ecriture, 2 = passif, 4 = enchaine (id "a;b").  div : 0 = aucun.  values : {} ou
  {"0":"auto",...}.  len : octets (bits pour BIx).

Bibliotheque standard uniquement.
"""
import argparse
import hashlib
import json
import os
import re
import sys

BUNDLE_VERSION = 1

# Limites strictes (refus au-dela, ici comme sur la cible).
LIMITS = {
    "max_bytes": 96 * 1024,
    "max_msgs": 1024,
    "max_fields": 24,     # par message
    "max_values": 64,     # par champ
    "max_name": 48,       # circuit, message, champ
    "max_unit": 8,
}

# Types que le codec du firmware connait (24 + variantes de longueur).
KNOWN_TYPES = {
    "BDA", "BDA:3", "BTI", "D1C", "D2B", "D2C", "EXP", "FLT", "HDA", "HDA:3",
    "HEX", "IGN", "SIN", "UCH", "UIN", "UIR", "ULG", "VTI",
    "BI0", "BI1", "BI2", "BI3", "BI4", "BI5", "BI6", "BI7",
}


class BundleError(Exception):
    pass


def parse_info(text):
    """Retourne ({zz: [fichiers charges]}, {zz: {MF, ID, SW, HW}})."""
    loaded, scanned = {}, {}
    for line in text.splitlines():
        m = re.match(r"address ([0-9a-f]{2}): (.*)$", line.strip())
        if not m:
            continue
        zz, rest = int(m.group(1), 16), m.group(2)
        s = re.search(r'scanned "([^"]*)"', rest)
        if s:
            scanned[zz] = dict(kv.split("=", 1) for kv in s.group(1).split(";") if "=" in kv)
        if "loaded " in rest:
            files = re.findall(r'"([^"]+\.(?:csv|inc))"', rest.split("loaded ", 1)[1])
            loaded.setdefault(zz, []).extend(files)
    return loaded, scanned


def follow_includes(files, configpath):
    """Ajoute recursivement les `!include` sans condition des fichiers."""
    seen, todo = set(), list(files)
    while todo:
        f = todo.pop()
        if f in seen:
            continue
        seen.add(f)
        path = os.path.join(configpath, f)
        if not os.path.isfile(path):
            raise BundleError("fichier charge introuvable : %s" % path)
        base = os.path.dirname(f)
        with open(path, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                if line.startswith("!include,"):
                    inc = line.split(",", 2)[1].strip()
                    todo.append(os.path.normpath(os.path.join(base, inc)))
    return seen


def scan_value(scan, field):
    """Valeur numerique d'un champ de scan (SW=0609 -> 609), ou texte."""
    v = scan.get(field)
    if v is None:
        return None
    return int(v) if v.isdigit() else v


def condition_holds(cond, scanned):
    """Vrai / faux, ou None si la condition ne peut pas etre evaluee."""
    if isinstance(cond, list):
        results = [condition_holds(c, scanned) for c in cond]
        if False in results:
            return False
        return None if None in results else True
    if not isinstance(cond, dict) or cond.get("circuit") != "scan":
        return None
    scan = scanned.get(cond.get("zz"))
    if scan is None:
        return None
    v = scan_value(scan, cond.get("field", ""))
    want = cond.get("value")
    if v is None or want is None:
        return None
    if isinstance(v, int) and isinstance(want, list) and len(want) == 2:
        return want[0] <= v <= want[1]
    if isinstance(want, list):
        return v in want
    return v == want


def format_id(ident):
    """[181, 16, 0] -> "b51000" ; message enchaine [[...], [...]] -> "a;b"."""
    if ident and isinstance(ident[0], list):
        return ";".join(format_id(part) for part in ident)
    return "".join("%02x" % b for b in ident)


def compact_field(f, where):
    ftype = f["type"]
    if ftype not in KNOWN_TYPES:
        raise BundleError("%s : type inconnu du codec : %s" % (where, ftype))
    name = f.get("name", "")
    if len(name) > LIMITS["max_name"]:
        raise BundleError("%s : nom de champ trop long" % where)
    unit = f.get("unit", "")
    if len(unit) > LIMITS["max_unit"]:
        raise BundleError("%s : unite trop longue" % where)
    values = f.get("values") or {}
    if len(values) > LIMITS["max_values"]:
        raise BundleError("%s : trop de valeurs" % where)
    return [name, 1 if f.get("slave") else 0, ftype, int(f.get("length", 1)),
            int(f.get("divisor", 0)), values, unit]


def build(dump, info_text, configpath, src_meta=None):
    loaded, scanned = parse_info(info_text)
    if not loaded:
        raise BundleError("ebusctl info : aucun fichier charge")
    files = follow_includes(sorted({f for fs in loaded.values() for f in fs}), configpath)

    msgs, seen, stats = [], set(), {"unresolved_conditions": 0, "skipped_conditions": 0}
    for m in dump.get("messages", []):
        if m.get("filename") not in files:
            continue
        cond = m.get("condition")
        if cond is not None:
            ok = condition_holds(cond, scanned)
            if ok is False:
                stats["skipped_conditions"] += 1
                continue
            if ok is None:
                stats["unresolved_conditions"] += 1
        where = "%s.%s" % (m.get("circuit"), m.get("name"))
        for key in ("circuit", "name"):
            if len(m.get(key, "")) > LIMITS["max_name"]:
                raise BundleError("%s : nom trop long" % where)
        fields = m.get("fielddefs", [])
        if len(fields) > LIMITS["max_fields"]:
            raise BundleError("%s : trop de champs" % where)
        flags = (1 if m.get("write") else 0) | (2 if m.get("passive") else 0)
        zz = m.get("zz")
        ident = format_id(m.get("id", []))
        if ";" in ident:
            flags |= 4  # message enchaine (plusieurs telegrammes)
        entry = [m["circuit"], m["name"], flags, zz if zz is not None else -1, ident,
                 [compact_field(f, where) for f in fields]]
        key = json.dumps(entry, sort_keys=True)
        if key in seen:
            continue
        seen.add(key)
        msgs.append(entry)

    msgs.sort(key=lambda e: (e[3], e[4], e[0], e[1], e[2]))
    if len(msgs) > LIMITS["max_msgs"]:
        raise BundleError("trop de messages : %d" % len(msgs))
    canonical = json.dumps(msgs, separators=(",", ":"), ensure_ascii=False).encode()
    bundle = {
        "v": BUNDLE_VERSION,
        "src": dict(src_meta or {}, files=sorted(files),
                    scan={"%02x" % k: v for k, v in sorted(scanned.items())}),
        "sha256": hashlib.sha256(canonical).hexdigest(),
        "msgs": msgs,
    }
    out = json.dumps(bundle, separators=(",", ":"), ensure_ascii=False).encode()
    if len(out) > LIMITS["max_bytes"]:
        raise BundleError("paquet trop gros : %d octets" % len(out))
    return bundle, out, stats


def verify(bundle):
    """Controle d'un paquet (le meme que fera la cible au televersement)."""
    if bundle.get("v") != BUNDLE_VERSION:
        raise BundleError("version de paquet inconnue")
    canonical = json.dumps(bundle["msgs"], separators=(",", ":"), ensure_ascii=False).encode()
    if hashlib.sha256(canonical).hexdigest() != bundle.get("sha256"):
        raise BundleError("empreinte SHA-256 invalide")
    for e in bundle["msgs"]:
        if len(e) != 6 or not isinstance(e[5], list):
            raise BundleError("message mal forme")
        for f in e[5]:
            if len(f) != 7 or f[2] not in KNOWN_TYPES:
                raise BundleError("champ mal forme dans %s.%s" % (e[0], e[1]))
    return True


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--dump", required=True)
    ap.add_argument("--info", required=True)
    ap.add_argument("--configpath", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ebusd-version", default="")
    args = ap.parse_args(argv)

    with open(args.dump, "rb") as fh:
        raw_dump = fh.read()
    with open(args.info, encoding="utf-8") as fh:
        info_text = fh.read()
    meta = {"ebusd": args.ebusd_version, "dump_sha256": hashlib.sha256(raw_dump).hexdigest()}
    try:
        bundle, out, stats = build(json.loads(raw_dump), info_text, args.configpath, meta)
        verify(bundle)
    except BundleError as e:
        print("refuse : %s" % e, file=sys.stderr)
        return 1
    tmp = args.out + ".tmp"
    with open(tmp, "wb") as fh:
        fh.write(out)
    os.replace(tmp, args.out)
    print("%d messages, %d octets, sha256 %s, conditions ecartees %d, non evaluees %d -> %s" % (
        len(bundle["msgs"]), len(out), bundle["sha256"][:12],
        stats["skipped_conditions"], stats["unresolved_conditions"], args.out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
