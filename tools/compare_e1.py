#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""E1 : compare l'ecoute du v5 a l'ebusd de la box, sans rien emettre.

Sur la box (ebusd + ebusctl), avec le v5 sur le bus en LISTEN_ONLY :

  compare_e1.py snapshot --v5 http://IP_DU_V5 --dir DOSSIER
  compare_e1.py run --v5 http://IP_DU_V5 --dir DOSSIER --hours 24 --every 3600
  compare_e1.py compare DOSSIER/snap-A.json DOSSIER/snap-B.json

Un instantane contient : /api/v1/seen, /status et /metrics du v5,
`ebusctl grab result all` et `ebusctl info` (lectures locales d'ebusd), et
les lignes d'avertissement ou d'erreur [bus] du journal ebusd de la box.
La comparaison porte sur la difference entre deux instantanes : nombre de
telegrammes par groupe QQ ZZ PB SB vu par chaque cote, donnees identiques,
erreurs du v5 et taux d'erreurs bus de la box (perturbation).

Seules `ebusctl grab result all` et `ebusctl info` sont appelees.
Bibliotheque standard uniquement.
"""
import argparse
import datetime as dt
import json
import os
import re
import subprocess
import sys
import time
import urllib.request

EBUSD_LOG = "/var/www/html/log/jeebusd_daemon"
LOG_LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)\]\[(WARNING|ERROR)\] \[bus\]")


def ebusctl(*args):
    if list(args) not in (["grab", "result", "all"], ["info"]):
        raise SystemExit("commande ebusctl refusee : %s" % " ".join(args))
    return subprocess.run(["ebusctl", *args], capture_output=True, text=True,
                          timeout=30, check=True).stdout


def parse_grab(text):
    """[{master, slave, count}] depuis `ebusctl grab result all`."""
    out = []
    for line in text.splitlines():
        if " / " not in line or " = " not in line:
            continue
        head, count = line.rsplit(" = ", 1)
        master, slave = head.split(" / ", 1)
        m = re.match(r"\s*(\d+)", count)
        if not m:
            continue
        out.append({"master": master.strip().lower(), "slave": slave.strip().lower(),
                    "count": int(m.group(1))})
    return out


ANY_LINE = re.compile(r"^\[(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)\]")


def bus_log_times(path):
    """(horodatages des lignes [bus] WARNING/ERROR, horodatage de la 1re ligne).

    La 1re ligne sert a savoir si le journal couvre toute la periode : Jeedom
    tronque ses journaux, et un journal tronque sous-compterait les erreurs."""
    times, first = [], None
    try:
        with open(path, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                if first is None:
                    m = ANY_LINE.match(line)
                    if m:
                        first = m.group(1)
                m = LOG_LINE.match(line)
                if m:
                    times.append(m.group(1))
    except OSError:
        pass
    return times, first


def http_json(base, path, timeout=15):
    with urllib.request.urlopen(base.rstrip("/") + path, timeout=timeout) as r:
        return json.loads(r.read().decode())


def snapshot(v5, log_path):
    snap = {"ts": dt.datetime.now().strftime("%Y-%m-%d %H:%M:%S"), "v5": {}, "box": {}}
    for name in ("status", "seen", "metrics"):
        try:
            snap["v5"][name] = http_json(v5, "/api/v1/" + name)
        except Exception as e:  # v5 injoignable : note et on continue
            snap["v5"][name] = {"error": str(e)}
    snap["box"]["grab"] = parse_grab(ebusctl("grab", "result", "all"))
    snap["box"]["info"] = ebusctl("info")
    snap["box"]["bus_log"], snap["box"]["log_first"] = bus_log_times(log_path)
    return snap


def group(master_hex):
    return master_hex[:8]  # QQ ZZ PB SB


def counts_by_group(entries, key_master="master"):
    out = {}
    for e in entries:
        g = group(e[key_master])
        out[g] = out.get(g, 0) + int(e["count"])
    return out


def compare(a, b):
    """Rapport (dict) sur la periode entre les instantanes a et b."""
    rep = {"from": a["ts"], "to": b["ts"]}
    seen_a = a["v5"].get("seen", {}).get("entries")
    seen_b = b["v5"].get("seen", {}).get("entries")
    if seen_a is None or seen_b is None:
        rep["error"] = "v5 injoignable dans un des instantanes"
        return rep
    if b["v5"]["status"].get("uptime", 0) < a["v5"]["status"].get("uptime", 0):
        rep["v5_rebooted"] = True  # compteurs remis a zero : delta = b seul
        seen_a = []
    v5a, v5b = counts_by_group(seen_a), counts_by_group(seen_b)
    boxa, boxb = counts_by_group(a["box"]["grab"]), counts_by_group(b["box"]["grab"])
    if any(boxb.get(g, 0) < n for g, n in boxa.items()):
        rep["box_restarted"] = True  # compteurs d'ebusd remis a zero : delta = b seul
        boxa = {}
    groups = sorted(set(v5b) | set(boxb))
    rows = []
    for g in groups:
        dv = v5b.get(g, 0) - v5a.get(g, 0)
        db = boxb.get(g, 0) - boxa.get(g, 0)
        if dv == 0 and db == 0:
            continue
        rows.append({"group": g, "v5": dv, "box": db, "diff": dv - db})
    rep["groups"] = rows
    rep["total_v5"] = sum(r["v5"] for r in rows)
    rep["total_box"] = sum(r["box"] for r in rows)

    # Donnees : dernieres trames identiques quand les deux cotes ont la meme
    # partie maitre (les reponses peuvent differer si la valeur a change
    # entre les deux derniers passages : comptees a part, pas en erreur).
    box_last = {e["master"]: e["slave"] for e in b["box"]["grab"]}
    same = differ = 0
    differ_list = []
    for e in seen_b:
        s = box_last.get(e["master"])
        if s is None:
            continue
        if s == e["slave"]:
            same += 1
        else:
            differ += 1
            differ_list.append({"master": e["master"], "v5": e["slave"], "box": s})
    rep["data_same"], rep["data_differ"] = same, differ
    rep["data_differ_samples"] = differ_list[:10]

    fa = a["v5"].get("metrics", {}).get("fw", {})
    fb = b["v5"].get("metrics", {}).get("fw", {})
    rep["v5_lib_queue_dropped"] = b["v5"].get("metrics", {}).get("fw", {}).get("lib_queue_dropped", 0)
    rep["v5_errors"] = fb.get("errors", 0) - (0 if rep.get("v5_rebooted") else fa.get("errors", 0))
    rep["v5_queue_dropped"] = fb.get("queue_dropped", 0)
    rep["v5_seen_overflow"] = b["v5"]["seen"].get("overflow", 0)
    rep["v5_signal"] = b["v5"]["status"].get("ebus", {}).get("signal")
    rep["v5_heap_min"] = fb.get("heap_min")
    rep["box_bus_log_lines"] = sum(1 for t in b["box"]["bus_log"] if a["ts"] < t <= b["ts"])
    first = b["box"].get("log_first")
    if first is None or first > a["ts"]:
        rep["box_log_partial"] = True  # journal tronque ou absent : sous-compte
    rep["box_signal"] = "signal: acquired" in b["box"]["info"]
    return rep


def print_report(rep):
    print("periode %s -> %s" % (rep["from"], rep["to"]))
    if "error" in rep:
        print("  ERREUR : " + rep["error"])
        return
    if rep.get("v5_rebooted"):
        print("  ATTENTION : le v5 a redemarre pendant la periode")
    print("  telegrammes : v5 %d, box %d" % (rep["total_v5"], rep["total_box"]))
    print("  %-10s %8s %8s %8s" % ("QQZZPBSB", "v5", "box", "ecart"))
    for r in rep["groups"]:
        mark = "" if r["diff"] == 0 else "  <-"
        print("  %-10s %8d %8d %+8d%s" % (r["group"], r["v5"], r["box"], r["diff"], mark))
    print("  donnees : %d identiques, %d differentes" % (rep["data_same"], rep["data_differ"]))
    for d in rep["data_differ_samples"]:
        print("    %s : v5 %s / box %s" % (d["master"], d["v5"], d["box"]))
    print("  v5 : erreurs %d, file pleine %d, table pleine %d, signal %s, tas min %s" % (
        rep["v5_errors"], rep["v5_queue_dropped"], rep["v5_seen_overflow"],
        rep["v5_signal"], rep["v5_heap_min"]))
    print("  box : signal %s, lignes [bus] avertissement/erreur %d%s%s" % (
        "acquis" if rep["box_signal"] else "PERDU", rep["box_bus_log_lines"],
        " (journal tronque : sous-compte)" if rep.get("box_log_partial") else "",
        ", ebusd redemarre" if rep.get("box_restarted") else ""))
    if rep.get("v5_lib_queue_dropped"):
        print("  v5 : %d evenements perdus dans les files de la bibliotheque"
              % rep["v5_lib_queue_dropped"])


def save(snap, directory):
    os.makedirs(directory, exist_ok=True)
    name = "snap-%s.json" % snap["ts"].replace(" ", "_").replace(":", "")
    path = os.path.join(directory, name)
    with open(path + ".tmp", "w") as fh:
        json.dump(snap, fh)
    os.replace(path + ".tmp", path)
    return path


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("snapshot")
    s.add_argument("--v5", required=True)
    s.add_argument("--dir", required=True)
    s.add_argument("--log", default=EBUSD_LOG)
    r = sub.add_parser("run")
    r.add_argument("--v5", required=True)
    r.add_argument("--dir", required=True)
    r.add_argument("--log", default=EBUSD_LOG)
    r.add_argument("--hours", type=float, default=24)
    r.add_argument("--every", type=int, default=3600, help="secondes")
    c = sub.add_parser("compare")
    c.add_argument("a")
    c.add_argument("b")
    c.add_argument("--json", action="store_true")
    args = ap.parse_args(argv)

    if args.cmd == "snapshot":
        print(save(snapshot(args.v5, args.log), args.dir))
    elif args.cmd == "run":
        first = prev = snapshot(args.v5, args.log)
        print(save(first, args.dir), flush=True)
        end = time.monotonic() + args.hours * 3600
        while time.monotonic() < end:
            time.sleep(min(args.every, max(1, end - time.monotonic())))
            cur = snapshot(args.v5, args.log)
            save(cur, args.dir)
            print_report(compare(prev, cur))
            sys.stdout.flush()
            prev = cur
        print("=== bilan complet ===")
        print_report(compare(first, prev))
    else:
        with open(args.a) as fa, open(args.b) as fb:
            rep = compare(json.load(fa), json.load(fb))
        if args.json:
            print(json.dumps(rep, indent=1))
        else:
            print_report(rep)
    return 0


if __name__ == "__main__":
    sys.exit(main())
