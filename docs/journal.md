# Journal E0

Resultats reels, dans l'ordre des jalons. Machine : debsff (Debian 13, g++ 14.2),
ESP-IDF v6.1 dans `espressif/idf:v6.1` (Docker).

## Jalon 1 : squelette, LISTEN_ONLY, compilation esp32c3 — 2026-12-09

- Version d'ESP-IDF : **v6.1**, deduite de `dependencies.lock` d'esp-ebus-firmware
  (`idf: version: 6.1.0`, PlatformIO `espressif32@7.1.3`) qui compile yuhu-/ebus
  au meme commit. Le tag Docker `v6.1.0` n'existe pas ; `v6.1` est la 6.1.0.
  Ecart avec la conception (« ESP-IDF 5.x ») : la bibliotheque vise la 6.x.
- `tools/build_fw.sh listen_only` : OK. Image 407 907 octets, Flash Code 273 878,
  DRAM 68 113 / 321 296 (21,2 %).
- `tools/build_fw.sh normal` : OK. Image 181 447 octets, DRAM 55 291. Le bus
  n'est pas demarre en E0, la bibliotheque est donc retiree a l'edition de
  liens ; ses sources (dont le chemin TX) sont compilees.
- Sous-module non corrige + LISTEN_ONLY : `idf.py reconfigure` echoue avec
  « LISTEN_ONLY : patches/0001-esp-rx-only.patch n'est pas applique ».
- Verrou de compilation : `listen_only_negative` (appel a `enqueue()`) refuse
  (« attempt to use poisoned "enqueue" ») ; la meme source sans verrou compile
  (`listen_only_control`) ; l'ecoute seule compile (`listen_only_positive`).

## Jalon 2 : niveau 0 et tests — 2026-12-09

- `ctest --test-dir build-host` : 43/43 (3 executions consecutives : 42/42 avant
  l'ajout du test de verrou).
- `test_rescue` : 33 cas, 390 assertions (encodeur, politique, detection, CRC
  compare a `ebus::Sequence::calculateCRC` sur 256 valeurs, automate).
- `test_hostile` : 9 cas sur le bus virtuel de yuhu-/ebus.
- Taille du niveau 0 : voir `wc -l components/rescue/src/*.cpp components/rescue/include/rescue/*.hpp`.
