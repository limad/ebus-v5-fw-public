# ebus-v5-fw

Firmware libre pour l'adaptateur **eBUS Adapter Shield v5** (ESP32-C3) : écoute du bus, définitions ebusd compilées, API compatible micro-ebusd, push JSON et module de secours SetModeOverride.

**État : étape E0.** Code et tests sur PC, compilation `esp32c3`. **Rien n'émet sur un bus réel** : la variante `LISTEN_ONLY` ne configure jamais la broche TX, et la variante normale ne démarre pas le bus.

Licence : GPL-3.0-or-later (voir `LICENSE`).

## Arborescence

| Chemin | Rôle |
|---|---|
| `components/ebus/ebus` | [yuhu-/ebus](https://github.com/yuhu-/ebus), sous-module fixé à `1c9f4f9`, à ne jamais modifier à la main |
| `components/ebus/CMakeLists.txt` | composant ESP-IDF de la bibliothèque. En `LISTEN_ONLY`, il refuse de compiler si le correctif n'est pas appliqué. |
| `patches/0001-esp-rx-only.patch` | correctif RX seul (`EBUS_ESP_RX_ONLY`) : TX non routé, générateur de SYN coupé, aucune écriture dans la FIFO TX. Il est proposable en amont. |
| `components/rescue` | niveau 0, en C++ pur : encodeur B510, politique de consigne, détection, automate de secours |
| `components/bus_glue` | pont entre les rappels de la bibliothèque et l'automate, plus le verrou de compilation `LISTEN_ONLY` |
| `components/codec` | niveau 1 : codec des 24 types ebusd |
| `main/` | `app_main()` et les options Kconfig (`EBUS_V5_LISTEN_ONLY`, broches) |
| `host/` | compilation des tests sur PC (Catch2, bus virtuel de yuhu-/ebus) |
| `test/` | tests C++, vecteurs ebusd (`test/vectors/ebusd.json`), extrait réel de la box (`test/data/`) |
| `tools/` | `apply_patches.sh`, `build_fw.sh`, `gen_vectors.sh` (sur la box), `ebusd2bundle.py` et ses tests |
| `docs/journal.md` | résultats réels, jalon par jalon |

## Commandes

```bash
git submodule update --init
tools/apply_patches.sh
```

Tests sur PC (cmake ≥ 3.16, ninja, g++) :

```bash
cmake -S host -B build-host -G Ninja && cmake --build build-host
ctest --test-dir build-host --output-on-failure
python3 -I tools/test_ebusd2bundle.py
```

Firmware, compilé dans `espressif/idf:v6.1`. Ajouter `DOCKER="sudo docker"` si l'utilisateur n'est pas dans le groupe docker :

```bash
tools/build_fw.sh listen_only
tools/build_fw.sh normal
```

Sur la box Jeedom, où tournent ebusd et ebusctl, ces commandes n'émettent rien sur le bus :

```bash
tools/gen_vectors.sh
```

```bash
ebusd --checkconfig --dumpconfig=json --dumpconfigto=dump.json --configpath=CHEMIN
```

```bash
ebusctl info > info.txt
```

```bash
tools/ebusd2bundle.py --dump dump.json --info info.txt --configpath CHEMIN --out defs.json
```
