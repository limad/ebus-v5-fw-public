# Prompt : audit et revue de code d'ebus-v5-fw (pour GPT-6)

À coller tel quel, avec en pièce jointe le fichier produit par `tools/pack_review.sh` (`build-review/ebus-v5-fw-<commit>.txt`). Ajoute `docs/firmware_v5_conception.md` du dépôt jeebusd si tu veux qu'il juge aussi la conformité à la conception.

---

Tu es relecteur expert en firmware embarqué : ESP-IDF, FreeRTOS, ESP32-C3, C++17 sans exceptions, protocole eBUS et ebusd. Fais un **audit de sécurité de fonctionnement et une revue de code** du projet joint. Réponds en français.

## Le projet

Firmware libre pour l'**eBUS Adapter Shield v5** (ESP32-C3, un seul cœur, 4 Mo de flash, 320 Ko de RAM). Il est branché sur le bus eBUS d'une vraie chaudière Saunier Duval ThemaPlus, à côté d'un thermostat MiGo (maître 0x10) et d'un ebusd (maître 0x31).

- **Brochage du v5** :
  - eBUS RX sur IO7, TX sur IO10 ;
  - LED sur IO9, IO20 et IO21. IO20/21 sont aussi les broches de l'UART0 : la console passe donc par l'USB-Serial-JTAG, et le bus par l'UART1.
- **Couche bus** : la bibliothèque [yuhu-/ebus](https://github.com/yuhu-/ebus), fixée par sous-module. Elle n'est pas jointe : seul notre correctif `patches/0001-esp-rx-only.patch` l'est.
- **ESP-IDF v6.1**, compilé dans le conteneur Docker `espressif/idf:v6.1`.
- **Niveaux** :
  - **niveau 0** : `components/rescue` (module de secours SetModeOverride B510) et `components/bus_glue` (pont entre les rappels de la bibliothèque et le secours) ;
  - **niveau 1** : `components/codec` (24 types ebusd) et `components/observe` (table `/seen`, JSON borné) ;
  - **niveau 2** : `main/` (Wi-Fi, console USB, API HTTP en lecture seule).
- **Outils** dans `tools/` :
  - en Python, qui tournent sur la box Jeedom à côté d'ebusd : `ebusd2bundle.py`, `compare_e1.py`, `gen_vectors.sh` ;
  - en shell, pour le PC de développement : `build_fw.sh`, `flash_v5.sh`, `apply_patches.sh`, `pack_review.sh`.
- **Tests** : Catch2 sur PC (`host/`, `test/`), y compris un bus virtuel fourni par la bibliothèque.

**Étape actuelle : E1.** La variante `LISTEN_ONLY` est flashée et tourne. Elle sera bientôt reliée au vrai bus pour être comparée 24 h avec ebusd.

## Invariants à vérifier en priorité

Pour chacun, dis s'il tient, en citant le code qui le garantit, ou montre le chemin qui le casse.

1. **`LISTEN_ONLY` n'émet jamais rien sur le bus**, quel que soit l'état, y compris démarrage, erreur, reconfiguration ou watchdog :
   - IO10 jamais configurée en sortie UART ;
   - aucune écriture dans la FIFO TX ;
   - générateur de SYN coupé ;
   - aucun ACK réactif.

   Vérifie le correctif, le contrôle CMake (`components/ebus/CMakeLists.txt`) et le verrou de compilation `listen_only_guard.hpp`. Cherche tout contournement, par exemple un appel indirect, une API non empoisonnée, la réponse d'esclave pour 0x3C ou l'adresse 0xFF, ou `configure()` rappelé avec une autre config.
2. **Le module de secours ne peut pas entrer en conflit avec le MiGo ni avec le régulateur PHP.** Il se tait dès qu'un autre maître écrit B510. Il ne peut émettre que s'il est armé, avec une consigne valide et hors simulation. Il passe en défaut verrouillé sur toute anomalie. Vérifie l'automate (`automaton.cpp`), la détection (`detector.cpp`) et la politique de consigne (`setmode.cpp`), y compris :
   - les horloges : débordement, `uint64_t`, horloge qui recule ;
   - un maître qui échoue en boucle ;
   - les erreurs de comptage.
3. **Aucune tâche ne bloque ni ne déborde.**
   - Pile des rappels de la bibliothèque : on copie dans une file, sans attente.
   - Un seul mutex partagé (`main/shared.hpp`), jamais tenu pendant un envoi réseau.
   - Chien de garde.
   - Concurrence entre la tâche principale, le serveur HTTP et la console.
4. **Le codec reproduit ebusd 26.1 à l'identique** : sémantique, texte et arrondis. Il n'alloue rien dans `decode`/`encode`. Cherche les dépassements de tampon, les cas limites et les différences entre newlib et glibc.
5. **Les outils de la box n'appellent jamais d'`ebusctl` qui émet** : seuls `decode`, `encode`, `info` et `grab result all` sont permis. `flash_v5.sh` ne peut viser que le v5 et refuse tout autre port série.

## Ensuite, revue générale

- **Bugs**, du plus grave au moins grave.
- **Pièges ESP-IDF 6.1 / ESP32-C3** : interruptions en IRAM, cache, Wi-Fi et économie d'énergie, `esp_http_server`, NVS, console, rollback.
- **Robustesse réseau** : requêtes simultanées, clients lents, réponses découpées.
- **Sécurité** de l'API, qui ne fait que de la lecture aujourd'hui.
- **Tests manquants** qui auraient détecté un vrai défaut.
- **Simplifications** utiles, seulement si elles réduisent le risque.

## Déjà connu : à ne pas re-signaler, sauf si tu y vois une erreur de raisonnement

- **Variante normale** : elle compile le chemin d'émission mais ne démarre pas le bus. C'est voulu jusqu'à la caractérisation de la sortie TX sur banc (E3).
- **Sauvegarde de la flash** : le stub d'esptool échoue toujours à l'adresse 0x2b4000 de ce v5. La sauvegarde, vérifiée par la puce, a été faite par la ROM (`--no-stub`).
- **Codec** : le formatage par `snprintf`/`strtod` n'est vérifié qu'avec glibc.
- **Écarts assumés** :
  - ESP-IDF 6.1 plutôt que 5.x ;
  - 624 lignes au niveau 0 au lieu de la cible de 600 ;
  - API sans authentification tant qu'elle est en lecture seule ;
  - Pi Zero écarté.
- **Hors sujet** : le choix de la bibliothèque yuhu-/ebus.

## Format attendu

1. **Verdict sur chaque invariant 1 à 5** : tient, ne tient pas, ou incertain. Justifie avec `fichier:ligne`.
2. **Constats classés par gravité.** Gravités : critique (émission possible ou conflit avec le MiGo), majeur (plantage, blocage, données fausses), mineur, suggestion. Pour chaque constat :
   - gravité ;
   - `fichier:ligne` ;
   - le défaut, en une phrase ;
   - un **scénario concret** qui le déclenche : entrées, état, enchaînement ;
   - la correction proposée, en quelques lignes de code au plus.
3. Distingue ce que tu as **vérifié dans le code** de ce que tu **supposes**, notamment sur le comportement de yuhu-/ebus que tu ne vois pas. Dans ce cas, dis quelle partie de la bibliothèque il faudrait lire.
4. Tes questions, s'il en reste.

Ne réécris pas le projet. Ne propose pas d'autre architecture. Ne signale pas de style ni de formatage.
