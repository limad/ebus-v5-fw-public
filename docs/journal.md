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
- Taille du niveau 0 : 624 lignes (sources + en-tetes, commentaires compris), un peu
  au-dessus de la cible de 600.
- Pile du chemin execute dans la tache bus (`glue::fromProtocolInfo`) : 16 + 96 octets
  (`-fstack-usage`, x86-64), loin des 2 Ko de la tache bus.

## Jalon 3 : codec, outils de la box, CI — 2026-12-09

- `tools/gen_vectors.sh` lance sur la box (ebusd 26.1) : 93 decodages, 42 encodages,
  403 trames reelles -> `test/vectors/ebusd.json` (vecteurs definitifs, pas provisoires).
  Les vecteurs SetMode de la conception sont retrouves (`006478ff00000000`,
  `007b6eff00060000`).
- Codec (`components/codec`, 1 277 lignes hors CMake) : les 135 vecteurs passent, 14 cas de test,
  323 assertions, aucune allocation dans decode/encode (compteur d'`operator new`).
  Comparaison aleatoire hors depot avec `ebusctl` (ASan/UBSan) : 1 460/1 477 identiques,
  les 17 autres sont des valeurs vides qu'ebusctl ne sait pas recevoir.
  Compile pour esp32c3 (`libcodec.a`), pas encore lie a `main`.
- `tools/ebusd2bundle.py` sur le vrai dump : 578 messages dans les fichiers charges,
  **436 uniques** (142 doublons exacts), **44 870 octets**, conditions de scan
  evaluees (0 non resolue). L'estimation « ~573 » de la conception comptait les
  doublons. `ebusctl info` annonce 458 messages charges (dont scan et internes).
  15 tests unitaires OK sur l'extrait reel (`test/data/`).
- `ctest --test-dir build-host` : 58/58 (dont `ebusd2bundle`).
- CI GitHub Actions ecrite (`.github/workflows/ci.yml`) ; premier passage : voir la PR.

## E1, partie 1 : code et outils (sans materiel) — 2026-12-09

- `glue::Event` porte aussi la reponse esclave et un indicateur `observed` (tout
  telegramme complet, diffusions et maitre-maitre compris) ; `kind` reste reserve
  au secours. Nouveau cas sur le bus virtuel : reponse esclave et diffusion observees.
- `components/observe` : table `/seen` (cle QQ ZZ PB SB + 4 DB au plus, 1 pour une
  diffusion, comme `Message::createKey()` d'ebusd pour un inconnu ; 256 cles,
  debordement compte) et ecriture JSON par morceaux sans allocation.
- Firmware : Wi-Fi station (identifiants en NVS par la console USB : `wifi set`),
  economie d'energie coupee ; console `wifi`, `status`, `reboot` ; API HTTP en
  **lecture seule** `/api/v1/status`, `/api/v1/seen`, `/api/v1/metrics` (les
  metriques de la bibliotheque y sont reprises). Aucune route d'ecriture.
- Tailles : LISTEN_ONLY 1 046 030 octets (43 % libres dans la partition),
  DRAM statique 136 304 / 321 296 ; normale 917 264 octets, DRAM 131 198.
- `tools/compare_e1.py` (box) : instantanes v5 + `ebusctl grab result all` +
  `ebusctl info` + lignes `[bus]` du journal ebusd ; ecarts par QQ ZZ PB SB,
  donnees identiques, erreurs. `tools/flash_v5.sh` : port trouve par
  l'identifiant USB Espressif (jamais ttyUSB*), sauvegarde de la flash
  d'origine exigee avant tout flashage.
- `ctest` : 65/65.
- Reference box avant le v5 : lignes `[bus]` WARNING/ERROR du journal ebusd par
  heure le 2026-12-09 : 231, 68, 57, 82, 60, 225, 187 (15 h-22 h). Tres variable :
  la comparaison « perturbation » demande une fenetre longue avant et pendant.

## E1, partie 2 : premier flashage du v5 — 2026-12-09

- v5 sur debsff en USB : `ttyACM0` (Espressif USB-JTAG, MAC 64:e8:33:09:69:c8),
  hors bus. Firmware d'origine : build 20241027, PCB 1.20.1, flash 4 Mo,
  partitions nvs 0x9000/0x6000, phy_init, ota_0 0x10000, otadata 0x200000, ota_1.
- Sauvegarde : le stub d'esptool echoue toujours a 0x2b4000 (« Packet content
  transfer stopped », 3 essais) ; lecture par la ROM (`--no-stub`) correcte.
  `backup/v5-origine-20261209-222720.bin`, SHA-256 `5ae68b25...c488b1`,
  `verify-flash` : empreinte identique sur la puce. Hors depot (contient la NVS
  d'origine, donc les identifiants Wi-Fi), droits 600.
- Flashage LISTEN_ONLY apres effacement complet (tables de partitions
  differentes) : ecriture verifiee. Retour arriere : `tools/flash_v5.sh restore`.
- Demarrage : bootloader IDF 6.1, nos 6 partitions, « variante LISTEN_ONLY (RX IO7,
  TX non configure) », bus demarre en ecoute seule, tas libre 138 412 octets avec
  le Wi-Fi demarre, aucune erreur. Hors bus : `signal non`, 0 telegramme.
- `/api/v1/status` renvoyait un JSON invalide (pas de virgule apres un booleen) :
  corrige dans `JsonOut` (booleen, null et valeur brute posent la virgule), test ajoute.
- Mise a jour sans effacement (`flash_v5.sh update`) : esptool direct par la ROM,
  car `idf.py app-flash` passe `--diff-with` (relecture par le stub). Premier essai
  rate parce qu'une console `idf.py monitor` tenait encore le port (application
  a moitie effacee, NVS intacte) ; reecriture complete verifiee ensuite.
- Wi-Fi saisi par la console : connecte (RSSI -48 dBm), garde apres mise a jour.
  `/status`, `/seen`, `/metrics` valides (JSON), hors bus.

## E1, partie 3 : revue Gemini — 2026-12-09

- Revue sur le paquet `pack_review.sh --with-lib` (commit c4ceb4f). Suivi point
  par point : `docs/revues/2026-12-09_gemini_suivi.md`.
- Vrai defaut de la bibliotheque trouve et reproduit : un esclave muet apres
  l'ACK maitre laisse le Handler en `passive_receive_slave`, et le B510 du MiGo
  qui suit est manque. Corrige par `patches/0002-passive-slave-syn.patch`.
- Corriges aussi : soustractions non signees (faux `no_syn`), pertes muettes
  dans les files de la bibliotheque (relevees et remontees au secours),
  priorite de la boucle, reconnexion Wi-Fi espacee, console NVS sans panique,
  `compare_e1` (redemarrage d'ebusd, journal tronque).
- 72/72 tests hote ; v5 mis a jour (LISTEN_ONLY), API valide, hors bus.

## E1, partie 4 : premier branchement au bus, ligne RX — 2026-12-09/10

- Branchement en parallele de la passerelle v6, sur les memes bornes. Pendant
  la manipulation, la v6 a ete debranchee (box sans bus 23:22-23:30), puis
  rebranchee. Le v5 n'a pas perturbe le bus (aucune trame de lui vue par la box,
  taux d'erreurs inchange).
- Le v5 ne recoit **aucun octet** du trafic reel (~50 symboles/s cote box) :
  seulement 18 trames `ff 00 a7 ff 01 xx` pendant les manipulations. Chargeur
  change (un redemarrage sur baisse de tension a ete vu), fils inverses :
  toujours rien. Le meme v5 fonctionnait sur ce bus avec le firmware d'origine.
- Indice dans l'image d'origine : `setup_uart` journalise
  `UART %d on TX=%d%s RX=%d%s` avec un suffixe `(inv)`. Hypothese : lignes
  eBUS inversees par le materiel ; une ligne RX inversee au repos est lue
  « basse en permanence » par l'UART, qui ne recoit rien.
- Correctif `patches/0003-rx-invert.patch` (`BusConfig::rx_invert` : reception
  UART inversee, interruption de debut de bit sur front montant). Polarite
  detectee au demarrage : IO7 mesure 400 ms avant le bus, inversee si basse
  plus de la moitie du temps (Kconfig : auto / normale / inversee).
  Diagnostic dans `/api/v1/status` : `ebus.rx` (polarite, mesure au demarrage,
  part du temps bas sur 10 s, niveau).
- **Consequence pour l'emission (E3/E5)** : si TX est aussi inverse par le
  materiel, une UART TX non inversee tiendrait le bus a l'etat bas en continu.
  La polarite TX se mesure sur banc avant toute emission.
- Mise a jour par le reseau : `POST /api/v1/ota` (jeton NVS pose par la console
  USB, `tools/flash_v5.sh token`), images signees RSA-3072 (cle dans `keys/`,
  hors depot ; verification a la fin du transfert, sans eFuse), une LISTEN_ONLY
  n'accepte qu'une LISTEN_ONLY (version en `-lo`), nouvelle image validee
  quand bus et Wi-Fi tournent depuis 60 s, retour arriere a 3 min sinon.
  `POST /api/v1/reboot` (jeton). Outil : `tools/ota_v5.sh`.
- `tools/apply_patches.sh` applique toute la pile de correctifs depuis la
  version figee (0001 et 0003 touchent le meme fichier).

## E1, partie 5 : revue Codex — 2026-12-10

- Suivi : `docs/revues/2026-12-09_codex_suivi.md`. Deux pertes de B510 en
  echec reproduites et corrigees (0xA9 logique dans les donnees ; NAK puis
  abandon, `patches/0004`), evictions des files enfin comptees, SYN horodate a
  la reception, taches de la bibliotheque verifiees (validation OTA).
- La revue Gemini se trompait sur le contrat de la vue maitre des erreurs
  (echappee selon elle, logique en realite) : verifier les revues par des tests.
- 79/79 tests hote ; les deux variantes compilent et sont signees.

## E1, partie 6 : sur le bus — 2026-12-10 00:17

- Flashage USB e86a5ec-lo (NVS gardee), jeton OTA pose, mise a jour reseau
  verifiee : refus (jeton, variante emettrice, image non signee) puis
  installation sur ota_1 validee apres 60 s. Retour arriere non provoque.
- A la chaudiere : **ligne RX inversee confirmee** (IO7 bas 708 pour mille au
  demarrage, 90 % ensuite). Detection automatique correcte ; le v5 voit le bus
  (signal, B510 du MiGo acquittes, B511/B503 du MiGo, lectures de la box),
  0 erreur, 0 perte, aucune ligne d'erreur cote box.
- Pile libre au plus bas de la tache ebus_bus : 980 octets sur 2048 (a suivre).
- Comparaison 24 h lancee : `runs/e1-20261210-0018/` (hors depot).
- LED verte (IO20) allumee a la reception (100 ms apres tout octet hors SYN).
  Elle est **active a l'etat bas** sur le v5 (constate : a l'etat haut, elle
  restait allumee). Installe par la mise a jour reseau (41ab786-lo).

## E2 : IHM et journal interne — 2026-12-10

- IHM d'une page (français, sans dépendance, ~8 Ko compressés) servie par le
  v5 : État, Bus (copie), Journal, Maintenance (mise à jour réseau).
- Journal interne en anneau (128 lignes) qui survit à un redémarrage logiciel
  (16 dernières), format et niveaux à la Jeedom, messages explicites en
  français, heure réelle par NTP, bouton Effacer.
- Étude des risques du mode autonome du secours :
  `docs/secours_mode_autonome_risques.md` (niveau 0 « observer et alerter »
  par défaut).

## E3 : définitions — 2026-12-10

- Paquet binaire EBB1 compilé sur la box (`docs/format_paquet.md`) : 457
  messages, 36 Ko. Lecteur embarqué validant tout le paquet, puis lecture en
  place dans la flash projetée.
- Un champ `BI7` de longueur 1 était refusé par le codec : les bits isolés
  sont désormais écrits avec une longueur implicite (0).
- Sur le v5 : deux emplacements dans `storage`, envoi par l'IHM (page
  Fichiers) ou `PUT /api/v1/defs`, retour arrière. Vérifié : paquet corrompu
  refusé (empreinte), envoi sans jeton refusé, bascule et retour arrière,
  paquet rechargé après redémarrage, **0 erreur de bus** pendant l'écriture
  flash.
- Cache des messages reconnus alimenté par l'écoute ; API au format
  micro-ebusd (`/api/v1/ebus/list`, `PUT /api/v1/ebus/get`,
  `/api/v1/ebus/:circuit/:nom/get?from=0|1`), `from=2` et `set` refusés en
  écoute seule. Page Messages de l'IHM.
- **Comparaison avec ebusd : 48 valeurs sur 48 identiques** (cache HTTP
  d'ebusd sur la box, lecture seule).
- Tas libre : ~82 Ko (contre ~102 Ko avant E3 ; cache 192 entrées et tampons
  de réponse).

## E4 : envoi vers Jeedom et interrogation — 2026-12-10

- Demande : les deux modes (le v5 pousse, Jeedom interroge), au minimum les
  StatusXX. Référence et mesures : `docs/api.md`.
- **Le v5 décode lui-même** (codec embarqué et paquet compilé sur la box). Le
  cache garde les octets bruts ; le décodage se fait à la demande (API, IHM,
  envoi).
- Le « cron » du v5 est une tâche FreeRTOS de priorité 2 : changements toutes
  les 5 s, tout le filtre toutes les 5 min, reprise avec attente croissante.
  Réception dans jeebusd : `jeebusd::v5Push()` via `ebusd_callback.php`, mêmes
  commandes que le flux d'ebusd. Tous les messages vus testés (filtre `*`) :
  96 commandes mises à jour ; les seules introuvables sont des messages
  qu'ebusd n'a jamais décodés (aucune commande créée).
- **Défauts trouvés en testant, et corrigés** :
  - **Pile du serveur HTTP** : il ne restait que 100 octets libres (décodage
    de ~3 Ko sur la pile). Tampons déplacés en statique.
  - **Coût du décodage** : il était en n² (6 à 10 ms par message), il passe à
    ~0,9 ms.
  - **Lots de 10 lectures de jeebusd** : 4 requêtes sur 10 échouaient.
    L'ESP-IDF coupe les connexions en trop au lieu de les mettre en file, et
    `curl_multi` réutilisait une connexion fermée. Corrections : chaque
    réponse annonce `Connection: close` et ferme sa connexion, plus d'éviction
    de session, et jeebusd ouvre 4 connexions à la fois au plus.
  - **`GET /defs`** revalidait l'autre paquet (SHA-256) en tenant le verrou,
    d'où des mises à jour du cache sautées. La validation se fait maintenant
    hors verrou, et son résultat est gardé.
  - **Délai d'envoi** : Jeedom a mis plus de 4 s sur un gros lot ; le délai
    passe à 10 s.
  - **Date ou heure absente** : rendue comme ebusd (`-.-.-`).
- Revue GPT-6 : `docs/revues/2026-12-10_gpt6_e4.md` et son suivi.
- **Erreurs de bus** : la chaudière envoie des B512 à 0x64 et 0x05 (adresses
  sans équipement) pendant les épisodes de pompe. Ce n'est pas un défaut du
  v5 : couper l'envoi n'y change rien, et le CRC est toujours valide. Les 8
  derniers télégrammes en erreur sont désormais dans `/api/v1/metrics`.
- Pile du bus (bibliothèque) : 812 octets libres au plus bas sur 2048, à
  surveiller.

## M4/M5 : mesures de trafic en écoute seule — démarrées le 2026-12-10 à 09:17

- **But** (`docs/secours_mode_autonome_risques.md`, §6) :
  - M4 : rythme et trous du MiGo sur plusieurs jours, pour fixer la fenêtre de prise de relais (R9) ;
  - M5 : inventaire des maîtres et des B5xx écrits sur 7 jours.
- **Méthode** : le v5 compte lui-même (`observe::TrafficStats`, `GET /api/v1/traffic`, page Trafic de l'IHM).
  - Les compteurs sont gardés en NVS et survivent aux mises à jour : vérifié, 2 démarrages sans perte.
  - Rapport : `tools/m45_report.py report --v5 http://192.168.1.157`.
- **Premiers chiffres** (minutes) :
  - SetMode (B510) du MiGo toutes les 10 s (de 10,0 à 10,9 s) ;
  - B511 du MiGo toutes les ~4 s ;
  - 3 maîtres : 10 (MiGo), 31 (box ebusd), et 03 (la chaudière, seulement ses B512 vers 0x64 sans réponse).
- **À relire le 2026-12-17** pour les chiffres sur 7 jours.
  - Ne pas remettre à zéro d'ici là.
  - Les mises à jour du v5 restent possibles : elles ne perdent pas les mesures.

## E5 : émission sous garde, lectures seulement — code prêt le 2026-12-10, rien d'installé

- **Variante normale** : le bus démarre comme en écoute seule, avec notre adresse 37 ; la bibliothèque ne répond jamais à 37/3C (correctif 0005, `setReactive(false)`).
- **TX jamais routé au démarrage** : IO10 reste dans son état de reset, comme en écoute seule. Il n'est routé que par `PUT /api/v1/tx {"enable":true}`, après :
  - polarité réglée (`{"invert":…}`, inconnue par défaut : activation refusée) ;
  - SYN frais, ligne au repos ;
  - sonde de 6 ms : ligne dominante plus de 4,5 ms → TX relâché, défaut gardé en NVS.
- **Lectures seulement** : `POST /api/v1/bus/send`, vers 08, `07 04`, `B5 09 0D`, `B5 11`, `B5 04`, `B5 16 10` ; une à la fois, 5/s au plus. Toute écriture est refusée (403).
- **Coupure** : `{"enable":false}`, `tx off` sur la console, ou redémarrage.
- **Installation** : par l'USB seulement (`tools/flash_v5.sh update normal`), la mise à jour réseau refusant une image qui émet depuis l'écoute seule. Après la fin d'E1 (2026-12-11 ~09:20), en ta présence.
- **Vérifié** : les deux variantes compilent ; l'image écoute seule ne contient aucune route d'émission ; tests PC des règles de garde.
- **Pas encore vérifié** : rien sur le matériel (polarité de TX, sonde, première lecture).
- **Polarité** : la .81 (même firmware officiel, carte C6 de la même famille) journalise `TX=15(inv) RX=14(inv)` : TX inversé très probable sur le v5 aussi. Choix du 2026-12-10 : inversé par défaut dans le firmware. Confirmée par la sonde (« inversé » d'abord, puis « normal » si défaut), sans passer par le firmware d'origine. Pire cas : le bus tenu bas ~5 ms une fois.

