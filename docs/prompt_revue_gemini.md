# Prompt : revue indépendante d'ebus-v5-fw (pour Gemini)

À coller tel quel, avec en pièce jointe le fichier produit par `tools/pack_review.sh --with-lib` (`build-review/ebus-v5-fw-<commit>+lib.txt`, ~440 Ko). Cette fois, le fichier contient aussi les sources utiles de la bibliothèque yuhu-/ebus, avec le correctif appliqué. Ajoute `docs/firmware_v5_conception.md` du dépôt jeebusd si tu veux qu'il juge aussi la conformité à la conception.

Le prompt ne lui donne pas les conclusions de la revue GPT-6 (`docs/revues/`), pour qu'il ne s'appuie pas dessus.

---

Tu es relecteur expert en firmware embarqué : ESP-IDF 6.1, FreeRTOS, ESP32-C3, C++17 sans exceptions, protocole eBUS. Fais une **revue indépendante** du projet joint, en français. Le fichier contient notre code **et** les fichiers de la bibliothèque yuhu-/ebus dont dépend la sécurité. Ceux-ci sont marqués `BIBLIOTHEQUE`, et le correctif `patches/0001-esp-rx-only.patch` y est déjà appliqué. **Appuie-toi sur leur code réel, pas sur des suppositions.**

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
