# IHM, API, configuration, journaux, push, commandes : proposition (2026-12-10)

Complète `conception.md` §5–§6. Rien n'est codé ; ce document sert à décider.

## 1. Ce que fait la passerelle officielle (v6, firmware 20261109)

Observé en lecture seule sur 192.168.1.81 et dans la documentation (adapter.ebusd.eu, token.ebusd.eu, CHANGELOG d'ebusd-esp32). Le firmware officiel est **fermé** : on s'en inspire pour les usages, on ne reprend rien de son code.

### Interface web
- Application Vue 3 + Vuetify servie par l'adaptateur : `index.html` (406 o) + `app.js` (220 Ko gzip, 655 Ko décompressé) + `app.css` (52 Ko), versionnés par chemin (`/as6b09/`).
- Onglets :
  - **État** : signal, participants vus, scan, fichiers chargés, histogramme d'arbitrage ;
  - **Messages** : liste, recherche, lecture, écriture avec contrôle des champs, niveau de polling par message, colonne Home Assistant ;
  - **Configuration** : Wi-Fi, Ethernet, eBUS, MQTT, sauvegarde et restauration ;
  - **Broches** ;
  - **Journal et console** : suivi en direct, vidage, téléchargement `log.json`, console texte.
- Mise à jour : vérification de version sur Internet (`files/latest.json`) et OTA à deux partitions.

### API utilisée par cette interface (préfixe `/api/v1`)

| Endpoint | Usage |
|---|---|
| `GET /status` | état : `running`, `build`, `chip`, `id`, `hostname`, `uptime`, `heap`, `ram`, `cpu`, `temp`, `ebus{on,connected,proto,host,signal,arbitration[]}`, `busCount`, `hostCount`, `ota{partition,running,status}`, `resetCause` |
| `GET/PUT /config`, `/config/sta`, `/config/ap`, `/config/eth` | réglages en JSON (`ebus`, `mqtt`, `pin`, `poll`…) |
| `GET /ebus/list[?from=N]` | messages, paginés (`more` = index suivant) |
| `PUT /ebus/get[?from=0\|1\|2]` | corps `{f,e[,fields][,zz]}` : lecture par index de message |
| `POST /ebus/reload` `{full}` | recharger les définitions |
| `GET/POST /ebus/remote` | fichiers de définitions téléchargés : liste, suppression |
| `GET /log[?from=N\|clear=1]` | journal paginé : `entries[{index,…}]`, `total`, `to` |
| `POST /repl` | commande console, la sortie revient par `/log` |
| `POST /ota` | `{file}`, `{swap}`, `{erase}`, `{cancel}`, `{test}` |

Mode micro-ebusd (sous jeton payant) : `GET /ebus[/:circuit]/:name/list`, `GET|PUT /ebus[/:circuit]/:name/get?from=`, `PUT …/set` avec `{"fields":{…}}`. Les définitions viennent du dépôt ebusd-configuration, intégrées au firmware ou téléchargées depuis le service de l'auteur. Les définitions personnelles s'écrivent en **TypeSpec**, sont converties par un service en ligne (`tsp2ebusd`) et ne dépassent pas 32 Ko.

Ce que l'officiel **n'a pas** : push HTTP vers une URL, règles locales, secours, liste blanche d'écritures, fonctionnement entièrement hors Internet.

## 2. Principes retenus pour le v5

1. **Tout en local**, sans Internet ni service tiers ; tout est livré dans l'image signée (OTA).
2. **Le niveau 0 (bus, secours) ne dépend jamais du niveau 2** (HTTP, IHM, push) : une requête lente ou une IHM ouverte ne retarde pas le bus.
3. **Compatibilité micro-ebusd prouvée par des tests contractuels**, d'abord contre ce qu'utilise `microEbusdApi.class.php` de jeebusd.
4. **Écritures sur le bus : opt-in strict** (liste blanche, jeton, journalisées, poussées), et impossibles en LISTEN_ONLY.

## 3. IHM

- **Technique** : HTML, CSS et JS **sans framework** ni CDN, minifiés et gzipés, **embarqués dans l'image** (`EMBED_FILES`). Budget ≤ 60 Ko gzip, contre 270 Ko pour l'officielle. L'IHM est mise à jour avec l'OTA, donc toujours cohérente avec l'API.
- **Pages** :

| Page | Contenu | Disponible dès |
|---|---|---|
| État | signal, télégrammes, erreurs, pertes, RX (polarité, niveau), tâches et piles, tas, Wi-Fi, uptime, version, secours | E2 (listen-only) |
| Bus | table « vu sur le bus » (`/seen`) : filtre maître/esclave/PBSB, hex, âge ; participants | E2 |
| Journal | suivi en direct, niveaux, filtre, téléchargement, vidage | E2 |
| Maintenance | envoi d'une image OTA (fichier), redémarrage, sauvegarde/restauration de la config, changement de jeton | E2 |
| Messages | liste des messages décodés (cache), lecture, écriture si autorisée | E3 / E5 |
| Secours | état de l'automate, raison, armement (avec confirmation), consigne, historique | E6 |
| Configuration | réseau, push, MQTT, polling, liste blanche d'écritures, niveaux de journal | E3+ |

- **Accès** : consultation ouverte sur le réseau local. Toute action demande le jeton, saisi une fois et gardé dans `sessionStorage` (onglet). Les écritures exigent `Content-Type: application/json` (anti-CSRF).

## 4. API

- **Compatible micro-ebusd**, dans l'ordre exact de ce qu'appelle jeebusd :
  - `GET /api/v1/ebus/list` paginé (`from`, `more`) ;
  - `GET /api/v1/ebus/:circuit/:name/get?from=0|1|2` ;
  - `PUT /api/v1/ebus/get` `{f,e}` ;
  - `PUT /api/v1/ebus/:circuit/:name/set` `{"fields":{…}}`.

  En LISTEN_ONLY, seul `from=0` (cache des télégrammes observés) répond ; `from=1|2` et `set` renvoient une erreur explicite.
- **`/status`** reprend les clés de l'officiel (ci-dessus), plus les nôtres (`rx`, `threads_ok`, `stack_free`, `rescue`, `ota.pending`).
- **Propres au projet** : `/seen`, `/metrics`, `/log`, `/defs`, `/config`, `/push`, `/rescue`, `/ota`, `/reboot`.
- **Pagination unique** `from` / `to` / `total` pour la liste, le journal et `/seen` (même logique que l'officiel).

## 5. Définitions : comment on charge les fichiers de configuration

**Recommandation : un paquet compilé sur la box, pas un zip de CSV ebusd analysé par l'ESP.**

Pourquoi pas les CSV bruts (zip) :
- le format ebusd a des gabarits, conditions, inclusions, types multiples (voir `jeebusd/docs/ebusd-csv-format.md`) ;
- les analyser sur l'ESP revient à réécrire ebusd en C++ embarqué : risque d'écart et de bugs, mémoire importante ;
- le zip n'apporte rien : un seul fichier gzipé suffit (décompression par le `miniz` de la ROM).

Proposition :
1. **Compilateur** `tools/ebusd2bundle.py` (sur la box) : il part de la configuration qu'ebusd a réellement chargée (`data/ebusw` ou la nouvelle base amont) et garde seulement les circuits présents (08, 15, 36…). Il résout gabarits et conditions et produit **un JSON compact gzipé** (`defs.json.gz`), avec version, date, empreinte et liste des circuits.
2. **Chargement** : un champ fichier dans la page Configuration, ou `PUT /api/v1/defs` (jeton) ; jeebusd pourra plus tard le pousser automatiquement.
3. **Sur le v5** : écriture dans `defs.tmp` (partition LittleFS de 384 Ko), validation complète, bascule atomique, l'ancien gardé en `defs.bak` (`POST /defs/rollback`).
4. **Contrôle** : les vecteurs de décodage de `test_codec.cpp` (vérifiés contre `ebusctl decode`) + une comparaison automatique v5/ebusd sur les télégrammes réels (outil `compare_e1.py` étendu).
5. **Mesurer** la taille réelle et la mémoire au chargement sur le paquet de la chaudière avant de figer le format (JSON ou binaire).

## 6. Journaux internes

- **Anneau en RAM** de 16 Ko (environ 200 lignes), indexé, lu par `GET /api/v1/log?from=N`. La page Journal le suit en direct.
- **Niveaux** erreur/avert./info/debug par composant (bus, secours, réseau, push, ota), réglables à chaud.
- **Survie au plantage** : les dernières lignes sont copiées en mémoire RTC non initialisée, donc relues après un reset logiciel, un chien de garde ou une panique. Le `coredump` (partition existante) est téléchargeable.
- **Événements critiques** (secours, OTA, configuration, jeton, écriture bus) également dans un journal persistant en LittleFS (32 Ko, rotatif), et poussés.
- **Option syslog UDP** vers la box.

## 7. Push vers Jeedom ou autre

Déjà décrit dans `conception.md` §6 : jusqu'à 2 URL, POST JSON groupé (1 s ou 20 événements), `seq` pour détecter les trous, nouvelle tentative de 1 à 60 s, file réservée pour les événements du secours.

- **Déclencheurs** : changement de valeur d'un message choisi (avec zone morte), erreurs bus, événements du secours, battement de cœur.
- **Côté Jeedom** : un point d'entrée dans jeebusd (`ebusd_callback.php` adapté ou dédié), protégé par la clé API. Le v5 devient alors une **source de valeurs en temps réel sans polling** pour Jeedom.
- **Autres destinations** : MQTT plus tard (sujets micro-ebusd `circuit/name`, `/get`, `/set`, `/list`).

## 8. Commandes distantes (Jeedom lit ou écrit un registre)

- **Lecture** :
  - `GET …/get?from=0` : valeur observée en cache, sans trafic, disponible en LISTEN_ONLY ;
  - `from=1|2` : lecture active sur le bus, seulement après E5 (émission validée sur banc).
- **Écriture** : `PUT …/set`, plus `POST /hex` (admin) pour la rétro-ingénierie. Garde-fous :
  - jeton obligatoire, et appel uniquement depuis le réseau local ;
  - **liste blanche** `circuit/name` des messages écrivables, vide par défaut ;
  - B510 SetModeOverride **réservé au secours** tant qu'il est armé : l'API ne peut pas le concurrencer ;
  - limite de débit, priorité de la file secours > écritures > lectures > polling ;
  - chaque écriture est journalisée et poussée (qui, quoi, résultat).
- **Polling piloté** : Jeedom envoie la liste des messages à lire et leur intervalle (`PUT /config` `poll`). Le v5 les lit et pousse les changements, et Jeedom n'interroge plus.

## 9. Découpage proposé

| Étape | Contenu | Émission ? |
|---|---|---|
| E2 | journal interne (anneau + RTC), IHM : État, Bus, Journal, Maintenance (OTA par fichier) | non |
| E3 | compilateur de définitions, téléversement, décodage, API micro-ebusd `from=0`, page Messages | non |
| E4 | push HTTP vers Jeedom + point d'entrée jeebusd | non |
| E5 | caractérisation TX sur banc, puis lecture active `from=1/2`, polling, `set` sous liste blanche | **oui, avec accord** |
| E6 | secours armable depuis l'IHM | **oui, avec accord** |
| plus tard | MQTT, syslog | — |

## 10. À décider

1. Format des définitions : **décidé (2026-12-10) : paquet compilé sur la box.**
2. Langue de l'IHM : **décidé (2026-12-10) : français seul.**
3. Intégration Jeedom : **décidé (2026-12-10) : A puis B.** D'abord le v5 à côté d'ebusd (source poussée dans jeebusd, ebusd et la v6 restent la voie principale) ; plus tard, une fois l'émission validée et le v5 éprouvé, il remplace ebusd et la v6 (jeebusd via `microEbusdApi.class.php`).

## 11. Pistes relevées sur la v6 (2026-12-10)

- **mDNS** : la v6 s'annonce (`ebus-c6.local`). L'option `mdns:` d'ebusd (≥ 24.1) découvre seule un adaptateur **en protocole enhanced** (`ens`, port 9999). Le v5 ne parle pas ce protocole. Seul gain utile : le nom `ebus-v5.local` à la place de l'IP, si le DHCP la change. Le coût est faible (composant `espressif/mdns`). À ajouter avec E4 (push), pour que jeebusd trouve le v5 par son nom.
- **Point d'accès Wi-Fi** : la v6 en a un (`EbusV6_AP`, éteint). Un point d'accès permanent ou automatique quand le Wi-Fi tombe ouvrirait un accès à chaque panne de box : refusé. Option retenue : **à la demande, par appui long sur le bouton au démarrage**, limité à 10 min, protégé par WPA2 avec un mot de passe propre à l'appareil, et ne servant qu'à la page de réglage du Wi-Fi. Il servirait de secours si le mot de passe Wi-Fi change sans PC sous la main. Priorité basse, car la console USB fait déjà ce travail.
- **Authentification HTTP** de la v6 (`httpd.user/pass`, basique, désactivée) : on pourrait la proposer en option pour protéger aussi la **consultation** de l'IHM.
- **`/api/v1/pin`** de la v6 : commande des LED (couleur, luminosité) par l'API. Côté v5, les LED restent réservées aux états (bleue = secours, verte = réception), sans commande externe.
- **`cmds`** (commandes au démarrage), **syslog** (`log.slevel`), **chien de garde réseau** (`watchdog`, `watchact`) : à reprendre plus tard (syslog prévu au §6).
