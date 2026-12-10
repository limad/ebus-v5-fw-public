#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Mesures M4/M5 du secours (docs/secours_mode_autonome_risques.md, §6).

Le v5 compte lui-meme le trafic (GET /api/v1/traffic) et garde ses compteurs
en NVS. Cet outil :
  m45_report.py snapshot --v5 http://IP --dir DOSSIER [--until AAAA-MM-JJ]
      enregistre un instantane (a lancer chaque heure, par cron) ; ne fait
      rien apres la date --until ;
  m45_report.py report --v5 http://IP [--dir DOSSIER]
  m45_report.py report --file INSTANTANE.json [--dir DOSSIER]
      rapport Markdown : M4 (rythme et trous de chaque maitre), M5
      (inventaire des maitres et des B5xx). Avec --dir, activite heure par
      heure d'apres les instantanes successifs.
"""
import argparse
import datetime as dt
import glob
import json
import os
import sys
import urllib.request

KNOWN = {"03": "chaudière (maître)", "10": "MiGo", "31": "box ebusd"}
NAMES = {"b510": "SetMode", "b511": "état", "b512": "pompe/ordres", "b516": "énergie",
         "b503": "erreurs", "b504": "date/heure", "b519": "données", "b505": "programme",
         "0700": "heure (diffusion)", "0704": "identification",
         "b509:0d": "lecture de registre", "b509:0e": "écriture de registre",
         "b524:02": "lecture", "b524:01": "écriture"}
# Messages qui changent l'etat de la chaudiere (ce qu'un regulateur ecrit).
WRITES = {"b510", "b509:0e", "b524:01", "b512"}
BUCKETS = ["≤ 5 s", "≤ 15 s", "≤ 30 s", "≤ 1 min", "≤ 2 min", "≤ 5 min", "≤ 15 min", "> 15 min"]


def fetch(url):
    with urllib.request.urlopen(url.rstrip("/") + "/api/v1/traffic", timeout=10) as r:
        return json.load(r)


def key(e):
    return e["id"] + (":" + e["op"] if e.get("op") else "")


def name(e):
    return NAMES.get(key(e)) or NAMES.get(e["id"], "")


def when(s):
    if not s:
        return "?"
    return dt.datetime.fromtimestamp(s).strftime("%d/%m %H:%M")


def dur(ms):
    if ms is None:
        return "—"
    s = ms / 1000
    if s < 60:
        return f"{s:.1f} s"
    if s < 3600:
        return f"{s / 60:.1f} min"
    return f"{s / 3600:.1f} h"


def who(q):
    return f"{q} ({KNOWN[q]})" if q in KNOWN else f"**{q} (inconnu)**"


def report(d, snaps):
    out = []
    p = out.append
    since, now = d.get("since"), d.get("now")
    wall = (now - since) if since and now else None
    p(f"# Mesures M4/M5 — {when(now)}\n")
    p(f"- Début des mesures : {when(since)} ; observé {d['observed_s'] / 3600:.1f} h"
      + (f" sur {wall / 3600:.1f} h ({100 * d['observed_s'] / wall:.0f} %)" if wall else "")
      + f" ; {d['boots']} démarrage(s) du v5.")
    if d.get("overflow"):
        p(f"- **{d['overflow']} occurrences hors table** (dernière clé {d['overflow_key']}).")
    p("- Un intervalle n’est mesuré qu’à l’intérieur d’un même démarrage du v5.\n")

    ents = d["entries"]
    p("## M4 — rythme de chaque message\n")
    p("| De | Vers | Message | Nb | Err. | min | moyen | max | 3 plus grands trous (fin) |")
    p("|---|---|---|---:|---:|---:|---:|---:|---|")
    for e in sorted(ents, key=lambda e: (e["qq"], -e["count"])):
        gaps = ", ".join(f"{dur(g[0])} ({when(g[1])})" for g in e["gaps"])
        p(f"| {who(e['qq'])} | {e['zz']} | {key(e)} {name(e)} | {e['count']} | {e['errs']} | "
          f"{dur(e.get('min_ms'))} | {dur(e.get('avg_ms'))} | {dur(e.get('max_ms'))} | {gaps or '—'} |")
    p("")
    p("### Répartition des intervalles des écritures\n")
    p("| De | Message | " + " | ".join(BUCKETS) + " |")
    p("|---|---|" + "---:|" * len(BUCKETS))
    for e in ents:
        if key(e) in WRITES or e["id"] in WRITES:
            p(f"| {who(e['qq'])} | {key(e)} {name(e)} | " + " | ".join(str(c) for c in e["hist"]) + " |")
    p("")
    reg = [e for e in ents if e["id"] == "b510" and e["count"] > 0]
    for e in reg:
        mx = e.get("max_ms")
        p(f"**SetMode de {who(e['qq'])}** : toutes les {dur(e.get('avg_ms'))} en moyenne, "
          f"de {dur(e.get('min_ms'))} à {dur(mx)} ; dernier il y a "
          f"{dur(e['last_age_s'] * 1000) if e.get('last_age_s') is not None else '?'}.")
        if mx:
            p(f"Fenêtre de prise de relais selon R9 (≥ 3 × le plus grand intervalle observé) : "
              f"**{dur(3 * mx)}** à ce jour.\n")

    p("## M5 — inventaire des maîtres\n")
    masters = sorted({e["qq"] for e in ents})
    p("| Maître | Messages | Telegrammes | Erreurs | B5xx écrits | Premier | Dernier |")
    p("|---|---:|---:|---:|---|---|---|")
    for q in masters:
        es = [e for e in ents if e["qq"] == q]
        wr = [f"{key(e)} → {e['zz']}" for e in es if (key(e) in WRITES or e["id"] in WRITES) and e["count"]]
        first = min((e["first"] for e in es if e.get("first")), default=None)
        last = max((e["last"] for e in es if e.get("last")), default=None)
        p(f"| {who(q)} | {len(es)} | {sum(e['count'] for e in es)} | {sum(e['errs'] for e in es)} | "
          f"{', '.join(wr) or '—'} | {when(first)} | {when(last)} |")
    p("")
    unknown = [q for q in masters if q not in KNOWN
               and any(e["count"] for e in ents if e["qq"] == q)]
    if unknown:
        p(f"**Maître(s) inconnu(s) : {', '.join(unknown)}** — le secours serait bloqué (R9).\n")
    else:
        p("Aucun maître inconnu n’a envoyé de télégramme complet.\n")
    only_err = [e for e in ents if e["count"] == 0 and e["errs"]]
    if only_err:
        p("Télégrammes uniquement en erreur (destinataire absent ou en-tête abîmé) : "
          + ", ".join(f"{e['qq']}→{e['zz']} {key(e)} ×{e['errs']}" for e in only_err) + ".\n")

    if len(snaps) >= 2:
        p("## Activité heure par heure (instantanés)\n")
        tracked = sorted({(e["qq"], key(e)) for e in ents if e["qq"] != "31"})
        p("| Heure | " + " | ".join(f"{q} {k}" for q, k in tracked) + " |")
        p("|---|" + "---:|" * len(tracked))
        for a, b in zip(snaps, snaps[1:]):
            if a.get("since") != b.get("since"):
                continue  # remise a zero entre les deux
            ca = {(e["qq"], key(e)): e["count"] for e in a["entries"]}
            cb = {(e["qq"], key(e)): e["count"] for e in b["entries"]}
            p(f"| {when(a.get('now'))} | " + " | ".join(str(cb.get(t, 0) - ca.get(t, 0)) for t in tracked) + " |")
        p("")
    return "\n".join(out)


def load_snaps(d):
    snaps = []
    for f in sorted(glob.glob(os.path.join(d, "traffic-*.json"))):
        try:
            with open(f) as fh:
                snaps.append(json.load(fh))
        except (OSError, ValueError):
            pass
    return snaps


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("snapshot")
    s.add_argument("--v5", required=True)
    s.add_argument("--dir", required=True)
    s.add_argument("--until")
    r = sub.add_parser("report")
    r.add_argument("--v5")
    r.add_argument("--file")
    r.add_argument("--dir")
    a = ap.parse_args()
    if a.cmd == "snapshot":
        if a.until and dt.date.today() > dt.date.fromisoformat(a.until):
            return 0
        d = fetch(a.v5)
        os.makedirs(a.dir, exist_ok=True)
        f = os.path.join(a.dir, dt.datetime.now().strftime("traffic-%Y%m%d_%H%M.json"))
        with open(f, "w") as fh:
            json.dump(d, fh)
        return 0
    if a.file:
        with open(a.file) as fh:
            d = json.load(fh)
    elif a.v5:
        d = fetch(a.v5)
    else:
        ap.error("--v5 ou --file")
    print(report(d, load_snaps(a.dir) if a.dir else []))
    return 0


if __name__ == "__main__":
    sys.exit(main())
