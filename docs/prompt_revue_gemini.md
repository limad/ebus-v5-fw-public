# Prompt : revue indépendante d'ebus-v5-fw (pour Gemini)

À coller tel quel dans Gemini, sans pièce jointe : il lit le code sur GitHub, aux commits figés ci-dessous. Le dépôt public est `limad/ebus-v5-fw-public`, commit `c4ceb4f`. La bibliothèque est `yuhu-/ebus`, commit `1c9f4f9`.

Le prompt ne lui donne pas les conclusions de la revue GPT-6 (`docs/revues/`), pour qu'il ne s'appuie pas dessus. S'il ne peut pas ouvrir les liens, repli : `tools/pack_review.sh --with-lib` produit un fichier unique à joindre.

---

Tu es relecteur expert en firmware embarqué : ESP-IDF 6.1, FreeRTOS, ESP32-C3, C++17 sans exceptions, protocole eBUS. Fais une **revue indépendante** du projet ci-dessous, en français. **Lis le code sur GitHub** aux adresses données. Elles sont figées sur un commit : lis exactement ces versions, pas la branche courante. **Appuie-toi sur le code réel, pas sur des suppositions.** Si un lien ne s'ouvre pas, dis-le, et dis quelles conclusions en dépendent.

## Où lire

- **Notre dépôt** : https://github.com/limad/ebus-v5-fw-public/tree/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1
  - Conception : https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/docs/conception.md (§4 pour le secours, §7 pour la sortie TX, §10 pour la feuille de route).
  - Journal des résultats réels : https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/docs/journal.md
- **Notre code** : un fichier par ligne, au format brut.
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/bus_glue/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/bus_glue/include/bus_glue/listen_only_guard.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/bus_glue/include/bus_glue/observer.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/bus_glue/src/observer.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/include/codec/codec.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/src/datetime.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/src/fields.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/src/internal.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/src/number.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/codec/src/spec.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/ebus/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/observe/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/observe/include/observe/json_out.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/observe/include/observe/seen.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/observe/src/json_out.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/observe/src/seen.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/include/rescue/automaton.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/include/rescue/detector.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/include/rescue/setmode.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/src/automaton.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/src/detector.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/components/rescue/src/setmode.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/main/CMakeLists.txt
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/main/Kconfig.projbuild
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/main/app_main.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/main/http_api.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/main/net.cpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/main/shared.hpp
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/partitions.csv
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/patches/0001-esp-rx-only.patch
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/sdkconfig.defaults
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/sdkconfig.listen_only
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/apply_patches.sh
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/build_fw.sh
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/compare_e1.py
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/ebusd2bundle.py
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/flash_v5.sh
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/gen_vectors.sh
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/pack_review.sh
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/test_compare_e1.py
  - https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/tools/test_ebusd2bundle.py
- **Bibliothèque yuhu-/ebus**, fixée par sous-module : https://github.com/yuhu-/ebus/tree/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75

  Elle est publiée **sans** notre correctif. Lis https://raw.githubusercontent.com/limad/ebus-v5-fw-public/c4ceb4f64c14cc256eb35d4b07cb0ed01a23a8e1/patches/0001-esp-rx-only.patch et applique-le mentalement à `bus_esp.cpp`. Le firmware est compilé avec `EBUS_ESP_RX_ONLY=1` en `LISTEN_ONLY`. Les fichiers utiles :
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/src/ebus/platform/esp/bus_esp.cpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/src/ebus/core/handler.cpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/src/ebus/app/reactor.cpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/src/ebus/app/controller.cpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/src/ebus/app/scheduler.cpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/include/ebus/callbacks.hpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/include/ebus/controller.hpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/src/ebus/platform/service_thread.hpp
  - https://raw.githubusercontent.com/yuhu-/ebus/1c9f4f929d6bfb6bd1b23877b4bfbcd5c76f9b75/include/ebus/detail/protocol_limits.hpp
  - Ouvre tout autre fichier du même commit si une question l'exige.

## Contexte

- **Matériel** : l'eBUS Adapter Shield v5 (ESP32-C3, un seul cœur) est branché sur le bus d'une vraie chaudière, avec un thermostat MiGo (maître 0x10) et un ebusd (maître 0x31).
  - eBUS RX sur IO7, TX sur IO10.
  - Le bus est sur l'UART1. La console passe par l'USB-Serial-JTAG.
- **`LISTEN_ONLY`** : variante d'écoute seule, flashée aujourd'hui. Elle sera bientôt reliée au bus réel, puis comparée 24 h avec ebusd.
- **Module de secours** (`components/rescue`) : il écrira plus tard une consigne B510 quand ni le MiGo ni le régulateur PHP ne le font. Il doit se taire devant tout autre maître qui écrit B510. Aujourd'hui, il tourne en simulation.

## Questions auxquelles répondre avec le code de la bibliothèque

1. **Émission en `LISTEN_ONLY`.** Énumère **tous** les chemins par lesquels un octet peut partir sur le bus depuis les sources compilées : FIFO TX, `uart_write_bytes`, `uart_tx_chars`, GPIO, SYN, ACK et réponse d'esclave réactifs, `configure()` rappelé, reconfiguration à chaud, tâches de scan ou d'enquête. Pour chacun, dis s'il est neutralisé, avec `fichier:ligne`.
   - Que fait exactement la bibliothèque quand on configure l'adresse `0xff` avec `system_response=false`, et que le bus voit un télégramme adressé à `0xff + 5` ou à une autre adresse esclave ?
   - L'ESP32-C3 peut-il piloter IO10 alors qu'aucun `uart_set_pin` ne l'a routé ? Pense à l'état par défaut de la matrice GPIO, à la sortie de reset et au bootloader.
2. **Contrat de `ProtocolInfo`** (`components/bus_glue/src/observer.cpp`). Pour chaque `ProtocolError` traitée, la vue `master_view` est-elle échappée ou non ? Contient-elle le CRC ? Est-elle complète ? Vérifie dans `handler.cpp` et `reactor.cpp` que `rawMaster()` et la détection d'un B510 en échec (ACK absent, NAK) sont correctes, et qu'aucun cas réel ne fait manquer une trame B510 étrangère au secours.
3. **Tâches et contextes.** Dans quelle tâche, avec quelle pile et quelle priorité, s'exécutent `setProtocolCallback` et `setTraceCallback` ? Notre rappel (copie dans une file de FreeRTOS, attente nulle) peut-il bloquer ou déborder la pile ? À l'inverse, les rappels peuvent-ils être retardés au point de fausser la détection de SYN (signal à 1 s) ou l'ordre des événements ?
4. **Résultats de nos envois** (pour plus tard). Quels événements produit la bibliothèque pour une requête `enqueue()` : succès, arbitrage perdu, réessais, délai dépassé ? Une requête en file peut-elle partir après `cancel(session_id)` ? Indique les points précis où le secours devra annuler ou revérifier avant l'émission.
5. **`fetchMetrics()`**, appelé depuis la tâche du serveur HTTP : peut-il tenir un verrou que la tâche bus attend, et donc retarder la réception ?

## Ensuite, revue générale de notre code

- Bugs classés par gravité : `components/rescue`, `bus_glue`, `observe`, `codec`, `main/`.
- Pièges ESP-IDF 6.1 : Wi-Fi avec l'économie d'énergie coupée, `esp_http_server`, NVS, console REPL sur l'USB-Serial-JTAG, rollback, watchdog des tâches.
- Outils de la box (`tools/*.py`, `*.sh`) : ils ne doivent jamais lancer un `ebusctl` qui émet. Seuls `decode`, `encode`, `info` et `grab result all` sont permis.

## Hors sujet

- **Variante normale** : elle ne démarre pas le bus avant la caractérisation de la sortie TX sur banc (E3). C'est voulu.
- **Décisions déjà prises** :
  - silence temporisé pour les doutes (`no_syn`, taux d'erreurs), défaut verrouillé seulement sur une erreur TX ou de configuration ;
  - un maître qui échoue en boucle cesse d'imposer le silence après 600 s ;
  - ESP-IDF 6.1 ;
  - API sans authentification tant qu'elle est en lecture seule.
- **Style, formatage**, et toute proposition d'une autre architecture.

## Format attendu

1. **Réponse à chacune des questions 1 à 5**, avec `fichier:ligne` dans la bibliothèque ou dans notre code. Pour chaque réponse, dis si c'est **vérifié dans le code** ou **supposé**.
2. **Constats.** Pour chacun :
   - gravité : critique (émission possible ou conflit avec le MiGo), majeur (plantage, blocage, données fausses), mineur ;
   - `fichier:ligne` ;
   - le défaut, en une phrase ;
   - un **scénario concret** qui le déclenche ;
   - la correction, en quelques lignes au plus.
3. Tes questions restantes.

Si tu ne trouves rien de grave sur un point, dis-le simplement. Pas de remplissage.
