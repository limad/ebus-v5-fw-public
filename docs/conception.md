# Firmware maison pour le Shield v5 : conception (2026-12-09)

Rédigé le 2026-12-09 et revu le même jour d'après l'avis de GPT-6 ([avis_gpt6_firmware_v5_2026-12-09.md](avis_gpt6_firmware_v5_2026-12-09.md)) ; les arbitrages sont au §12. Ce document a vocation à devenir le README du projet firmware, qui sera un dépôt à part du plugin jeebusd.

**Principe directeur** : la bibliothèque réduit le risque protocolaire, mais elle ne prouve ni la sûreté électrique de la sortie TX, ni les marges de temps sur le C3, ni la justesse de la consigne de secours. **Chaque capacité d'émission est donc prouvée séparément, par des mesures, avant d'être activée.**

But : un firmware **léger, fiable et maintenable** pour l'eBUS Adapter Shield v5 (ESP32-C3), avec deux rôles :

1. **Les capacités de micro-ebusd** :
   - décodage des messages, cache, scan, interrogation périodique (polling), lecture et écriture ;
   - API HTTP compatible ;
   - **plus deux ajouts** que micro-ebusd n'a pas : l'envoi de JSON vers une URL (mode push) et la gestion des fichiers de définitions par API.
2. **Un module de secours SetModeOverride** autonome. Il empêche la chaudière de passer dans son mode autonome, inopérant ici, quand ni le MiGo ni le régulateur PHP n'écrivent. Il fonctionne sans réseau, sans box et sans MiGo.

## 1. Faits établis (sources vérifiées le 2026-12-09)

| Sujet | Fait | Source |
|---|---|---|
| Matériel v5 | ESP32-C3. eBUS RX = **IO7**, TX = **IO10**. Bouton + LED bleue = IO9, LED verte = IO20, LED rouge = IO21, USB natif sur IO18/19. **Aucun microcontrôleur annexe** : l'arbitrage est fait par le firmware de l'ESP. Le schéma n'est pas publié. | adapter.ebusd.eu/v5 |
| Retour arrière | Le firmware officiel se réinstalle par le flasheur web : garder le bouton appuyé en branchant l'USB, puis lancer le flasheur. Le firmware n'est **pas** bloqué. | adapter.ebusd.eu/v5/firmware |
| micro-ebusd | Fonctions : arbitrage local, envoi et réception actifs, écoute passive, polling (plusieurs niveaux), cache partiel, scan avec choix automatique des définitions (ebusd-configuration intégrée ou téléchargée), chargement de définitions personnelles (32 Ko max), décodage JSON dans les deux sens, envoi hexadécimal, interface web, MQTT et découverte Home Assistant, niveaux d'accès, syslog, mise à jour à distance (OTA). **Il n'a ni push HTTP, ni règles locales.** Jeton payant, essai de 30 jours. | token.ebusd.eu, CHANGELOG d'ebusd-esp32 |
| API micro-ebusd | `GET /api/v1/ebus[/:circuit]/:name/list` ; `GET …/get?from=0` (cache), `from=1` (cache ou bus), `from=2` (lecture forcée) ; `PUT …/get` ; `PUT …/set` avec `{"fields":{…}}` | token.ebusd.eu/api |
| Plugin | Il **parle déjà** cette API (`core/php/microEbusdApi.class.php`), plus `/api/v1/status`, `/api/v1/config` et `/api/v1/log` (`ebusAdapterApi.class.php`). Le schéma de `/api/v1/status` a été relu sur l'adaptateur C6. | dépôt jeebusd |
| Bibliothèque `yuhu-/ebus` | GPL-3.0+, C++, ESP-IDF et POSIX, avec un **bus virtuel** pour les tests sur PC. Elle gère l'arbitrage octet par octet (interruption sur le front descendant de RX, minuteur matériel), le CRC-8, une file d'envoi à priorités (`enqueue`), un rappel sur chaque télégramme observé (`setProtocolCallback`) et le polling (`addPollItem`). Broches réglables (`BusConfig`). Dernier commit : 29/11/2026. | GitHub |
| `esp-ebus-firmware` | GPL-3.0+, ESP-IDF, bâti sur `yuhu-/ebus`. Environ 14 400 lignes, plus 23 000 pour la bibliothèque. Son format de commandes JSON est propre au projet (orienté Weishaupt) ; son planificateur ne fait que des tâches à heure fixe. Broches de son propre matériel : TX 20 / RX 21. | GitHub |
| Définitions | `ebusd --checkconfig --dumpconfig=json` exporte les définitions **déjà résolues** : modèles, inclusions et conditions appliqués. Pour cette installation : **573 messages, 55 Ko** en JSON compact, 6 Ko compressés, **24 types** (BDA, BI0-7, BTI, D1C, D2B, D2C, EXP, FLT, HDA, HEX, IGN, SIN, UCH, UIN, UIR, ULG, VTI). | essai sur la box |
| Trame de secours | `QQ 08 B5 10 09 \| 00 \| 8 octets`. Le bit 2 de l'octet 5 est `escboostoff`. Le MiGo (`10`) remplit les octets ignorés avec `ff`. Encodeur vérifié contre `ebusctl encode -m`. | bus et ebusd de la box |

## 2. Décision : quelle base

**Choix : ESP-IDF 5.x en C++17, plus la bibliothèque `yuhu-/ebus` intégrée telle quelle à un commit fixé, plus un code applicatif à nous.**

On n'écrit jamais nous-mêmes la couche bus : le CRC et l'arbitrage sont le risque n°1 du projet, d'après tous les avis.

Options écartées :

| Option | Pourquoi non |
|---|---|
| Écrire la couche bus à partir de `bushandler.cpp` d'ebusd | C'est exactement le risque principal à éviter. ebusd s'appuie en plus sur un adaptateur qui arbitre ; il ne gère pas le bus bit à bit. |
| Reprendre `esp-ebus-firmware` en entier | 14 000 lignes qui ne servent pas notre cas : profils Weishaupt et Home Assistant, portail captif, ADC, PWM, format de commandes maison. Il faudrait le combattre et suivre ses mises à jour. On y **reprend des morceaux** (mise à jour à distance, utilitaires HTTP), en respectant la GPL, et on y apprend des pièges (voir §8). |
| Arduino | Il cache des réglages dont la fiabilité dépend : priorités et piles des tâches, chien de garde, retour arrière des mises à jour, économie d'énergie du Wi-Fi. |

**Licence : GPL-3.0-or-later**, imposée par `yuhu-/ebus`. C'est sans conséquence pour un usage privé.

**Les définitions ne sont pas interprétées sur l'adaptateur.** micro-ebusd embarque un moteur de CSV et de TypeSpec ; nous, non. **L'ebusd de la box sert de compilateur** : un outil `ebusd2bundle` prend son export JSON et ne garde que les fichiers chargés pour cette installation. Il produit un paquet compact, téléversé sur l'adaptateur.

- Le firmware ne contient que le codec des 24 types utiles. Il est plus petit et sans risque de divergence, puisque ebusd reste la seule référence.
- Les définitions locales (dossier `data/ebusw_next` avec sa couche locale) sont prises en compte automatiquement.

## 3. Architecture : des couches isolées par criticité

```
  Niveau 0  CRITIQUE   bus (yuhu-/ebus) + module de secours      tâches à haute priorité, mémoire statique,
                                                                 aucune dépendance au réseau ni au tas
  Niveau 1  SERVICE    observation -> codec -> cache -> polling   paquet de définitions, file d'écritures
  Niveau 2  RÉSEAU     API HTTP, push JSON, MQTT (option)         s'arrête ou redémarre sans toucher aux niveaux 0-1
  Niveau 3  CONFORT    pages web statiques (option)               entièrement facultatif
```

Règle : **un niveau ne peut jamais bloquer un niveau inférieur.** Les échanges passent par des files à taille fixe, et aucune tâche n'attend une file pleine. Le niveau 0 ne fait aucune allocation dynamique après le démarrage.

Le comportement d'une file pleine dépend de ce qu'elle transporte :

| Classe | Exemples | File pleine |
|---|---|---|
| **Commandes** | écritures `set`, envois `hex`, envoi du secours | **refus explicite** à l'appelant (`503` ou code d'erreur) : une commande n'est jamais perdue en silence |
| **Événements critiques** | transitions du secours, défaut TX, erreurs bus | file dédiée, réservée : ils ne sont jamais évincés par des valeurs. Si elle déborde malgré tout, un drapeau `critical_overflow` persiste dans l'état, est poussé et apparaît dans `/status` |
| **Valeurs** | changements de valeurs, battements de cœur | la plus ancienne est perdue, la perte est comptée dans `dropped` |

Ces garanties d'architecture ne suffisent pas pour le temps réel : les latences réelles sont **mesurées** (§9, E4) avant toute émission.

### Tâches (ESP32-C3, un seul cœur)

| Tâche | Priorité | Rôle |
|---|---|---|
| interruption RX + minuteur (bibliothèque) | interruption, en IRAM | détection du SYN et arbitrage |
| `bus` (bibliothèque) | 22 | automate du protocole, file d'envoi |
| `secours` | 20 | automate du module de secours, réveillé toutes les 1 s et par les événements B510 |
| `service` | 10 | décodage, cache, polling, détection des changements |
| `http`, `push`, `mqtt` | 5 | réseau |
| Wi-Fi et lwIP (système) | selon ESP-IDF | économie d'énergie du Wi-Fi **désactivée** (`WIFI_PS_NONE`) pour limiter la gigue |

Toutes les tâches sont surveillées par le chien de garde des tâches d'ESP-IDF. Les piles sont dimensionnées d'après leur niveau le plus bas mesuré.

## 4. Module de secours (niveau 0)

Le principe vient du modèle Python déjà écrit et testé (`docs/secours_pizero/ebus_rescue.py`, 22 tests). Le firmware voit **chaque télégramme** passer sur le bus : la détection est donc directe et plus fiable que les compteurs de `grab` d'ebusd.

- **Ce qui compte comme maître actif** : un télégramme `QQ 08 B510 09 00 …` d'une source `QQ` différente de la nôtre, avec un CRC maître valide **et acquitté par la chaudière**. Il nous fait taire immédiatement.
- **Tentatives étrangères non acquittées** : elles nous font taire aussi, mais **pour une durée bornée**. Si une source ne produit que des échecs pendant 600 s, ses tentatives ne comptent plus. On lève alors l'alerte `foreign_failing` (journal et push), et la fenêtre normale reprend. Sans cette borne, un MiGo en panne qui essaie sans réussir bloquerait le secours indéfiniment, et la chaudière repasserait en autonome.
- **Ce qui compte comme doute** (on se tait et une fenêtre complète repart) :
  - aucun SYN reçu pendant plus d'1 s (bus coupé ou adaptateur débranché) ;
  - un taux d'erreurs de protocole supérieur à un seuil sur une minute ;
  - un de nos envois en échec (pas d'acquittement, ou écho différent de ce qu'on a envoyé) ;
  - la configuration du secours invalide (contrôle CRC) ;
  - un redémarrage (fenêtre complète au démarrage).
- **Temporisations**, avec leur origine (elles seront revérifiées sur site, voir E10) :

  | Valeur | Origine |
  |---|---|
  | prise de relais après **300 s** sans maître actif, plus un délai aléatoire de 0 à 60 s (`esp_random`) | supérieure au pire cas de reprise du régulateur PHP |
  | pire cas de reprise du PHP : **~165 s** | calculé d'après ses constantes : `FOREIGN_WINDOW` 120 s + `BUS_CHECK_PERIOD` 30 s + boucle et envoi |
  | envoi toutes les **9 s** | identique au PHP ; le MiGo envoie toutes les ~10 s |
  | **pause de 240 s toutes les 600 s** d'émission | laisse au PHP, qui voit nos trames comme étrangères, le temps de reprendre la main |
  | retour de la chaudière en autonome : **~840 s** sans consigne | **mesuré** le 2026-12-08 (`docs/regulateur.md`) |

- **Machine d'état complète** : ÉCOUTE, ÉMISSION, PAUSE, DÉFAUT. Chaque transition a sa condition et sa temporisation maximale, sans état d'où l'on ne sorte pas. DÉFAUT est un état verrouillé (défaut TX, configuration corrompue) dont on ne sort que par une intervention.
- **Consigne de repli** :
  - fixe et configurée ;
  - la spécification de la trame est **complète** : tous les octets sont fixés, y compris les octets ignorés et les bits `remoteControlHcPump`, `releaseBackup` et `releaseCooling`, à 0 ;
  - la validation **refuse `disablehc=1`** et le mode `off`, et impose un départ entre 20 et 80 °C par pas de 0,5. Les bornes définitives dépendent de l'installation : départ maximal limité par d.71 = 68 °C ;
  - elle est vide tant qu'elle n'est pas validée, et une consigne vide interdit toute émission.
  - Une trame bien encodée **ne prouve pas** que la consigne est sûre : la preuve, c'est l'état réellement appliqué par la chaudière (`Status05.flowtempset`, d.21, d.05), vérifié à l'étape E10.
- **Situations où le secours ne doit pas émettre** :
  - pas armé, ou consigne absente ou invalide ;
  - fenêtre d'écoute pas encore écoulée, y compris après un démarrage ;
  - un maître actif présent ;
  - un doute en cours ;
  - l'état DÉFAUT ;
  - la version `LISTEN_ONLY`.
- **Arrêt immédiat** dès le premier envoi en échec, à la première trame étrangère acquittée, sur un défaut TX ou au désarmement.
- **Armement** en deux temps :
  1. `POST /api/v1/rescue/arm`, authentifié ;
  2. un **appui long sur le bouton** du v5 dans les 60 s qui suivent.

  On ne peut donc pas l'activer par erreur à distance. Le désarmement, lui, est immédiat, par l'API ou par le bouton.
- **L'armement survit aux redémarrages** : il est conservé dans la NVS avec un CRC. C'est un choix délibéré, contraire à l'avis de GPT-6 (§12) : après une coupure de courant, un secours à réarmer à la main manquerait justement quand il sert. En compensation, chaque démarrage impose une **fenêtre d'écoute complète** avant toute émission, et une configuration au CRC invalide désarme le secours.
- **Mode simulation**, par défaut : l'automate tourne complètement, mais on journalise et on pousse `would_send` au lieu d'émettre.
- **Indicateurs** : LED bleue, interrogeable par `GET /api/v1/rescue` et poussée à chaque changement d'état (§6).

## 5. Définitions et configuration (niveau 1)

### Paquet de définitions

- **Production sur la box** : `tools/ebusd2bundle.py` lit `ebusd --dumpconfig=json` et `ebusctl info`, qui donne les fichiers chargés par adresse. Il garde ces messages, les simplifie et y joint la version, l'empreinte des sources et la date.
- **Format** : JSON compact versionné (`{"v":1,"src":…,"sha256":…,"msgs":[[circuit,name,flags,zz,id,[[field,slave,type,div,values,unit]…]]…]}`), avec un schéma strict.
  - Il est analysé **une seule fois au démarrage**, puis rangé dans des tableaux compacts : index de recherche par `PBSB+ID`, chaînes dans un réservoir commun.
  - Le coût en mémoire est **mesuré** sur le paquet réel (pic pendant l'analyse et occupation finale), pas estimé. Si la mémoire est serrée, le compilateur produit un format binaire à la place du JSON.
  - Limites strictes : taille du fichier, nombre de messages, de champs et de valeurs, longueur des noms.
- **Téléversement** avec `POST /api/v1/defs` :
  1. le fichier est écrit en `defs.tmp` ;
  2. il est validé : empreinte SHA-256, schéma, types connus, longueurs cohérentes, limites ;
  3. on le bascule par renommage atomique ; l'ancien devient `defs.bak`, et `POST /api/v1/defs/rollback` permet d'y revenir.
- **Isolement** : l'analyse se fait dans la tâche `service`, avec une mémoire bornée. Un paquet malformé ou trop gros est refusé sans toucher au bus ni au secours. Une coupure de courant pendant l'écriture laisse l'ancien paquet en place.
- **Hors secours** : sans paquet valide, le firmware fonctionne en mode hexadécimal seul (observation brute, envoi hexadécimal). Le module de secours **n'utilise jamais** le paquet : sa trame est codée en dur et testée.

### Réglages

- **Stockage** : un seul document JSON (Wi-Fi, adresse eBUS, liste de polling, push, MQTT, authentification, secours), dans la NVS avec numéro de version et CRC.
- **Accès** : `GET` et `PUT /api/v1/config`, qui fusionne et valide selon un schéma. Les secrets ne sont jamais relus. `GET /api/v1/config/backup` et `PUT …/restore` servent à sauvegarder et restaurer.
- **Migrations** : chaque version du schéma a sa migration vers la suivante. Une configuration illisible ou au CRC invalide ramène aux valeurs par défaut sûres (secours désarmé, aucune écriture planifiée) et lève une alerte.
- **Application des changements** : une modification touchant le niveau 0 (adresse, secours) s'applique de façon atomique dans la tâche concernée, sans redémarrage.

### Observation, cache et polling

- **Messages connus** : chaque télégramme observé, à nous ou à un autre maître, est cherché dans l'index. Le cache garde les **octets bruts** avec leur heure ; le décodage en JSON se fait à la demande, ce qui économise de la mémoire.
- **Messages inconnus** : ils vont dans une table à la `grab` (clé `QQZZPBSB+ID`, compteur, dernier hex, âge), exposée par `GET /api/v1/seen`. Elle sert à retro-décoder des registres et à comparer avec la box.
- **Polling** : par message, avec un intervalle propre (`addPollItem`). Priorités de la file : secours > écritures > polling > scan.
- **Scan** : `07 04` des esclaves vus. Il ne sert qu'à l'information et à vérifier que le paquet correspond bien à la chaudière (une alerte si l'identifiant diffère).

## 6. Réseau (niveau 2)

### API HTTP (`esp_http_server`)

| Groupe | Endpoints | Compatibilité |
|---|---|---|
| micro-ebusd | `GET /api/v1/ebus/list`, `GET /api/v1/ebus/:circuit/:name/get?from=0\|1\|2`, `PUT …/get`, `PUT …/set` | **sous-ensemble précis**, documenté champ par champ (formats, sémantique de `from`, valeurs absentes, erreurs, délais). Vérifié par des **tests contractuels** contre les exemples de token.ebusd.eu/api et contre les appels réels de `microEbusdApi.class.php`. On ne parle de « compatibilité » qu'après ces tests, écritures comprises. |
| adaptateur | `GET /api/v1/status` (mêmes clés que le firmware officiel : `running`, `build`, `chip`, `id`, `sta`, `hostname`, `uptime`, `heap`, `ebus{signal,…}`, `resetCause`), `GET/PUT /api/v1/config`, `GET /api/v1/log` | `ebusAdapterApi.class.php` |
| propres au projet | `/api/v1/defs` (infos, téléversement, suppression, retour arrière), `/api/v1/seen`, `/api/v1/devices`, `/api/v1/metrics` (erreurs, arbitrages, occupation du bus, niveau bas du tas), `POST /api/v1/hex` (admin), `/api/v1/rescue` (état, armement, désarmement, consigne), `/api/v1/push` (configuration et état), `POST /api/v1/ota`, `GET /api/v1/coredump` | — |

- **Authentification** : jeton `Authorization: Bearer` obligatoire pour toute écriture (`set`, `hex`, `config`, `defs`, `ota`, `rescue`). Les lectures sont ouvertes ou protégées selon la configuration.
- **Sécurité** :
  - le jeton est stocké dans la NVS, jamais relu par l'API, et **changeable** par la console USB ou l'API ;
  - les écritures sont réservées aux adresses du réseau local (liste blanche configurable) ;
  - les requêtes d'écriture exigent un en-tête `Content-Type: application/json`, ce qui bloque les formulaires d'un site tiers (CSRF) ;
  - chaque changement critique (armement, consigne, paquet, mise à jour, jeton) est journalisé et poussé ;
  - le jeton circule en clair sur le réseau local en HTTP : c'est accepté pour un réseau domestique maîtrisé, et l'API n'est jamais exposée hors du réseau local.
- **Protection mémoire** : au-delà de 2 requêtes simultanées, ou si le tas libre passe sous un seuil, la réponse est `503` plutôt qu'un plantage.

### Push JSON vers une URL

C'est la fonction que micro-ebusd n'a pas.

- **Destinations** : jusqu'à 2 URL, en `POST` JSON, avec un en-tête d'authentification réglable. Le HTTPS est possible ; il coûte environ 40 Ko de tas, et le HTTP suffit sur le réseau local.
- **Déclencheurs** :
  - changement de valeur d'un message choisi (liste blanche, plus une zone morte par champ numérique) ;
  - **événements du secours, envoyés immédiatement et en priorité** ;
  - erreurs bus ;
  - battement de cœur avec l'état toutes les N secondes.
- **Charge utile** :

  ```json
  {"dev":"ebus-v5","seq":1234,"ts":1796840000,"up":86400,
   "events":[{"t":"value","circuit":"bai","name":"Status01","qq":"10","age":0,
              "fields":{"flowtemp":44.5,"returntemp":34.0}},
             {"t":"rescue","state":"ECOUTE","why":"foreign 10"}]}
  ```

- **Regroupement** : 1 s ou 20 événements au plus.
- **Files** : celles du §3. Les valeurs (64 au plus) sont perdues de la plus ancienne à la plus récente, et la perte est comptée dans `dropped`. Les événements critiques ont leur propre file réservée.
- **Réessais** : délai croissant de 1 à 60 s. `seq` permet au destinataire de repérer les trous.
- **Côté Jeedom**, plus tard et en accord avec le dépôt jeebusd : soit un point d'entrée dédié, soit un adaptateur dans `ebusd_callback.php`, protégé par `jeedom::apiAccess`.

### MQTT (option, étape ultérieure)

Mêmes sujets que micro-ebusd : `circuit/name` en JSON, avec `/get`, `/set`, `/list`. La découverte Home Assistant n'est pas prévue au début.

### Wi-Fi

- **Station uniquement.** La configuration initiale passe par la **console USB** (`wifi set …`). Il n'y a ni point d'accès ni portail captif : ce serait une surface d'attaque inutile pour un appareil de secours.
- Une coupure Wi-Fi ne touche que le niveau 2.

## 7. Fiabilité

- **Mise à jour à distance** avec deux partitions et **retour arrière automatique** (`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`). Elle n'arrive qu'à l'étape E8 ; avant, on flashe par l'USB.
  - **Images signées** : `CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT` refuse toute image non signée par notre clé, sans verrouiller la puce (pas de secure boot ni d'eFuse brûlé).
  - Une version plus ancienne que la version en place est refusée.
  - La nouvelle image n'est déclarée valide qu'après 2 min de bus en bon état et la réussite d'un auto-test du secours (encodage de la trame, contrôle de la configuration).
- **Mode sans échec** : un compteur en mémoire RTC compte les redémarrages anormaux. À 3 en 10 min, le firmware démarre avec le bus, le secours, `/status` et `/ota` seulement : ni paquet de définitions, ni push, ni polling.
- **Diagnostic** : vidage mémoire (core dump) en flash, détecteur de sous-tension, chien de garde des tâches, niveau bas du tas exposé dans `/metrics`.
- **Journaux** : tampon circulaire en mémoire, plus la console USB ; syslog en option. La logique n'utilise que l'horloge monotone (`esp_timer`) ; SNTP sert seulement aux horodatages.
- **Alimentation** : par l'USB, avec une alimentation fiable. Ne **jamais** alimenter l'adaptateur par les bornes eBUS : la doc esp-ebus prévient que cela grille l'étage d'émission.

### Sortie TX : caractériser d'abord, émettre ensuite

Le schéma du v5 n'est pas publié, donc le comportement électrique de sa sortie TX n'est pas connu : polarité, état au repos, état quand IO10 est flottant. On sait seulement que le circuit fonctionne, puisque le firmware officiel émet par la même broche IO10.

- **La protection principale, c'est la caractérisation** (étape E3) : un **banc hors chaudière**, et non une surveillance logicielle.
  - **Montage** : une alimentation de labo à ~20 V, limitée en courant, avec une **résistance en série** qui joue le rôle de l'impédance de la source du bus. L'émetteur eBUS fait baisser la tension en absorbant du courant ; la valeur de la résistance se calcule d'après les niveaux eBUS, environ 9 à 12 V pour le niveau bas. Un analyseur logique (ou un oscilloscope) mesure la ligne bus, RX (IO7) et TX (IO10).
  - **Mesures** :
    1. avec le firmware officiel au repos et en émission, pour avoir la référence ;
    2. avec notre firmware : au démarrage, pendant un reset, avec IO10 flottant, après un plantage provoqué et en sous-tension.
  - **Critère de réussite** : dans tous ces états, la ligne bus reste au niveau haut (repos) ; elle ne descend que pendant une émission voulue.
  - Si un état met la ligne au niveau bas, ce sont la configuration de la broche au démarrage et l'inversion UART (`uart_set_line_inverse`) qui le corrigent. On ne passe pas à l'étape suivante tant que le critère n'est pas rempli.
- **Version d'écoute seule** (option de compilation `LISTEN_ONLY`) : IO10 n'est **jamais** configuré, et la bibliothèque est initialisée sans TX. On ne présume pas que l'entrée flottante est sûre : c'est l'une des mesures du banc. D'ici là, cette version n'est branchée sur le vrai bus qu'en observant `signal` sur la box.
- **Surveillance logicielle** quand TX est actif : c'est un **diagnostic de plus, pas une protection**. Si RX lit un niveau bas pendant plus de 20 ms, TX est relâché, l'état passe en DÉFAUT verrouillé et `tx_fault` est poussé.
- Le v5 n'offre pas de coupure matérielle de l'émetteur indépendante du firmware (pas de broche dédiée connue). C'est noté comme une limite du matériel.

## 8. Pièges connus (repris d'esp-ebus)

- Le rappel de protocole s'exécute **dans la tâche bus**, qui n'a que 3 Ko de pile. Un `printf` ou un `snprintf` à cet endroit a provoqué un débordement de pile, constaté chez esp-ebus. Dans ce rappel : copie des octets dans une file, et rien d'autre.
- Le minuteur matériel et la file d'interruptions de la bibliothèque doivent être en IRAM, sinon la gigue d'accès à la flash fausse l'arbitrage.
- Les adresses maître : la nôtre doit être libre. Sur ce bus, `03`, `10` (MiGo) et `31` (ebusd de la box) sont déjà prises ; on prend **`37`**.

## 9. Tests et vérification

Le bus virtuel valide la logique, **pas** l'électrique ni le minutage réel. Ceux-là se prouvent sur le matériel (banc, puis bus réel).

1. **Sur PC, sans matériel** :
   - la bibliothèque, le codec et l'automate du secours sont compilés pour Linux et tournent sur le **bus virtuel** de `yuhu-/ebus` ;
   - les scénarios du modèle Python sont repris : MiGo présent, prise de relais, pause et reprise par le PHP, doute, deux instances, coupure du bus ;
   - s'y ajoutent les **scénarios hostiles** : arbitrage simultané, collision, octet perdu, trame tronquée, mauvais CRC, acquittement absent, écho différent, bus bloqué haut ou bas, maître étranger qui échoue en boucle, plusieurs maîtres actifs.
2. **Codec, contre ebusd** :
   - **trames réelles** : chaque télégramme vu par la box (`grab result all`) et sa valeur décodée par ebusd ; notre décodage doit être **identique** ;
   - **cas générés** : pour chacun des 24 types, des valeurs limites, des signes, des diviseurs, des valeurs absentes (`0xFF…`), des énumérations hors liste et des longueurs fausses. Les vecteurs sont produits par `ebusctl encode -m` et `ebusctl decode` sur la box, aller et retour, et couvrent ce que le bus n'a jamais montré.
3. **Paquet de définitions** : on vérifie que `ebusd2bundle` ne perd rien. Le même vecteur doit donner le même résultat avec le paquet qu'avec ebusd. Sont aussi testés : un paquet de taille maximale, malformé, à l'empreinte fausse, et une coupure de courant pendant l'écriture.
4. **API, tests contractuels** : chaque endpoint de la colonne « micro-ebusd » est comparé aux exemples de token.ebusd.eu/api et aux appels réels de `microEbusdApi.class.php`, écritures et cas d'erreur compris. Sont aussi testés : requêtes non authentifiées, jeton faux, JSON malformé, requêtes simultanées, fragments réseau.
5. **Mémoire et durée** : files pleines, 24 h sous charge HTTP et push, puis contrôle du niveau bas du tas et des piles.
6. **Reprise après défaut** : image non signée, image invalide, coupure pendant une mise à jour ou pendant l'écriture d'un paquet, configuration corrompue, boucle de redémarrages (le mode sans échec doit s'enclencher).
7. **Minutage sur le C3** (étape E4), en écoute puis sur le banc :
   - mesures à l'analyseur logique : fronts RX, délai de réaction de TX, fenêtres d'arbitrage. Ce sont les **maximums** qui comptent, pas les moyennes ;
   - sous charge : trafic HTTP et push, déconnexion et reconnexion Wi-Fi, écritures en flash (NVS, paquet, journaux) ;
   - **critères chiffrés**, fixés avant la mesure : par exemple 0 arbitrage raté dû au firmware sur 10 000 essais au banc, et une gigue maximale de réaction inférieure à une marge fixée d'après la norme eBUS.
8. **Taille et marges** : binaire, mémoire statique et niveaux bas de pile mesurés en intégration continue (GitHub Actions et ESP-IDF dans Docker).
9. **Alimentation** : consommation, température et tenue à une sous-tension de l'USB.

## 10. Feuille de route

Une capacité d'émission par étape. Chaque étape a un critère de passage mesurable et un retour arrière vérifié : version précédente reflashée par l'USB, ou firmware officiel par le flasheur web.

| Étape | Contenu | Émet ? | Critère de passage |
|---|---|---|---|
| **E0** | Squelette ESP-IDF, bibliothèque intégrée, tests sur PC (codec, secours, scénarios hostiles), `ebusd2bundle.py`, intégration continue | non | tous les tests PC passent |
| **E1** | Version `LISTEN_ONLY` sur le v5, sur le vrai bus, en surveillant `signal` sur la box : `/status`, `/seen`, `/metrics`. Comparaison pendant 24 h avec l'ebusd de la box (sources, nombre de télégrammes, données) | **non**, TX jamais configuré | écart nul ou expliqué ; aucune perturbation du bus vue par la box |
| **E2** | Paquet de définitions, codec, cache, API micro-ebusd **en lecture**, push JSON (qui ne fait que lire). Le plugin lit le v5 avec `microEbusdApi` | non | parité des valeurs avec ebusd ; tests contractuels de lecture |
| **E3** | **Caractérisation de la sortie TX sur banc** hors chaudière (§7) | sur le banc seulement | ligne au niveau haut dans tous les états non émetteurs |
| **E4** | **Minutage sous charge** : écoute sur le bus réel, arbitrage sur le banc (§9.7) | sur le banc seulement | critères chiffrés tenus, avec marge |
| **E5** | TX sur le bus réel : **lectures seulement**, d'abord `07 04` vers 08, observée sur la box | lectures | aucune erreur bus supplémentaire vue par la box pendant 24 h |
| **E6** | Polling | lectures | idem, sur 48 h |
| **E7** | `set` : écritures sur demande, avec tests contractuels | écritures sur demande | valeur appliquée relue sur la chaudière |
| **E8** | Mise à jour à distance signée avec retour arrière, mode sans échec | — | tests de reprise après défaut (§9.6) passés |
| **E9** | Secours en **simulation** pendant 48 h, comparé à des captures horodatées du MiGo, du PHP et de la chaudière : MiGo branché, MiGo débranché, PHP actif. **On vérifie que le PHP reprend effectivement la main pendant une pause.** | non | les transitions simulées correspondent à ce qui aurait dû se passer |
| **E10** | Secours **armé**, en ta présence, avec des critères d'arrêt immédiat fixés d'avance : MiGo débranché ; on vérifie `Status05.flowtempset`, d.21 et d.05, puis on rebranche le MiGo, qui doit nous faire taire. Essai de durée ensuite | oui | consigne réellement appliquée, et retour au silence devant le MiGo et le PHP |
| plus tard | MQTT, découverte Home Assistant, pages web, pont « enhanced » pour un ebusd distant (la bibliothèque le permet déjà) | — | — |

**E5 sans banc (choix du 2026-12-10)** : pas de résistance ni d'analyseur pour E3-E4. À la place :
1. polarité de TX trouvée par la sonde elle-même : schéma du v5 non publié (adapter.ebusd.eu/v5 ne donne que IO7 = RX, IO10 = TX, et « la polarité des fils ne compte pas »). On essaie d'abord « inversé » : la passerelle .81 (Shield C6, même firmware officiel, même famille de carte « v5-c6 ») journalise `setup_uart: eBUS UART 1 on TX=15(inv) RX=14(inv)` (`GET /api/v1/log`, 2026-12-10), et le RX du v5 est inversé lui aussi ; si la sonde passe en défaut, on lève le défaut et on essaie « normal ». Le passage par le firmware d'origine n'est plus nécessaire (`tools/flash_v5.sh bootlog` reste disponible) ;
2. **sonde gardée** sur le vrai bus, en ta présence : TX routé juste après un SYN, ligne surveillée 6 ms, relâché et verrouillé en défaut si elle reste dominante plus de 4,5 ms. Dans le pire cas (polarité fausse), le bus est tenu bas au plus ~5 ms une seule fois, ce qui abîme au plus un télégramme, que son émetteur répète ;
3. pendant l'émission, surveillance de la ligne toutes les 1 ms (défaut au-delà de 15 ms dominante) ;
4. `07 04` vers 08, puis quelques lectures `B5 09 0D`, puis 24 h à faible cadence en comptant les erreurs vues par la box.

Code : correctif `patches/0005-tx-garde.patch` (TX jamais routé à la configuration, `routeTx`, adresse propre sans réaction), `components/observe/txguard` (lectures permises, seuils, testés sur PC), `main/tx.cpp` (API `/api/v1/tx` et `/api/v1/bus/send`, `docs/api.md`).

Taille estimée du code à nous : 3 000 à 4 000 lignes de C++, plus environ 300 lignes de Python pour `ebusd2bundle`. Le reste vient de `yuhu-/ebus` (fixée à un commit) et d'ESP-IDF. Ce chiffre mesure le périmètre, pas un objectif : le niveau 0 (bus et secours) reste isolé et court, pour pouvoir être relu en entier.

## 11. Décisions à prendre

1. **Périmètre de la v1** : E0 à E8 ; le secours (E9-E10) ensuite ; MQTT et les pages web plus tard.
2. **Emplacement du projet** : un dépôt distinct, `limad/ebus-v5-fw` (code publié dans `limad/ebus-v5-fw-public`). Dossier local à choisir, hors de `/var/www/html`.
3. **Chaîne de compilation** : ESP-IDF 5.x en Docker sur la box (plus de 2 Go), ou sur ton poste. Et sur quelle machine le v5 sera branché en USB pour le premier flash.
4. **Matériel de mesure pour E3-E4** : un analyseur logique (un modèle USB à ~10 € compatible sigrok suffit) et une alimentation de labo limitée en courant, ou à défaut un oscilloscope.

## 12. Avis de GPT-6 : ce qui a été retenu ou non

Avis complet : [avis_gpt6_firmware_v5_2026-12-09.md](avis_gpt6_firmware_v5_2026-12-09.md).

**Retenu**, et intégré plus haut :
- la protection TX logicielle n'est qu'un diagnostic : caractérisation sur banc d'abord (§7, E3) ;
- les tentatives étrangères non acquittées ne font taire le secours que pour une durée bornée (§4) ;
- machine d'état complète, cas où le secours ne doit pas émettre, arrêt immédiat, consigne entièrement spécifiée et vérifiée sur la chaudière (§4) ;
- classes de files sans perte silencieuse des commandes ni des événements critiques (§3) ;
- compatibilité micro-ebusd limitée à un sous-ensemble vérifié par des tests contractuels (§6) ;
- images signées, jeton changeable, écritures réservées au réseau local, journal des changements critiques (§6, §7) ;
- intégrité du paquet de définitions par SHA-256, limites, schéma strict, mémoire mesurée (§5) ;
- codec testé sur des cas générés, pas seulement sur les trames vues ; scénarios hostiles ; reprise après défaut ; minutage mesuré avec critères chiffrés (§9) ;
- une étape distincte par capacité d'émission, chacune avec son critère de passage (§10).

**Non retenu**, avec la raison :
1. **Réarmer le secours à chaque redémarrage** : après une coupure de courant, il manquerait justement quand il sert. L'armement est conservé, avec une fenêtre d'écoute complète à chaque démarrage (§4).
2. **« Les délais sont arbitraires »** : 840 s a été mesuré et 165 s se déduit des constantes du PHP (§4). Ce qui manquait, et qui est ajouté, c'est la preuve sur site que le PHP reprend la main pendant une pause (E9).
3. **Repousser le push et l'OTA** :
   - le push reste en E2 : il ne fait que lire et c'est une exigence du projet ;
   - l'OTA passe en E8, après la validation de l'émission ; d'ici là, on flashe par l'USB ;
   - le MQTT et les pages web sont bien repoussés.
4. **Coupure matérielle de l'émetteur indépendante du firmware** : le v5 n'en offre pas. C'est noté comme une limite du matériel (§7).
