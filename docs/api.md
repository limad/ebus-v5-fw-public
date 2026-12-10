# API HTTP du v5 (firmware ebus-v5-fw)

Base : `http://<v5>/api/v1`. Réponses JSON, `Cache-Control: no-store`, et
**chaque réponse ferme sa connexion** (`Connection: close`).

Le serveur a 6 sessions. Au-delà, l'ESP-IDF **coupe** les nouvelles connexions
(RST) au lieu de les mettre en file : un client ne doit pas ouvrir plus de 4
connexions à la fois (jeebusd : `CURLMOPT_MAX_HOST_CONNECTIONS = 4`).

Jeton : en-tête `Authorization: Bearer <jeton>` (fichier `keys/ota_token`).

Liste d'adresses autorisées (`/access`) :
- elle s'applique à toute requête, avant le jeton ; une adresse refusée reçoit 403 `{"error":"ip"}` ;
- l'envoi vers Jeedom (push), qui part du v5, n'est pas concerné ;
- si l'accès est perdu, taper `access clear` sur la console USB.

## Lecture (sans jeton)

| Requête | Rôle |
|---|---|
| `GET /status` | version, Wi-Fi, tas, piles, bus (télégrammes, erreurs, signal), `push` (état de l'envoi) |
| `GET /metrics` | compteurs détaillés, erreurs par type, **8 derniers télégrammes en erreur** (`last_errors`) |
| `GET /seen` | table des télégrammes observés (hexadécimal brut) |
| `GET /log?from=&max=` | journal interne |
| `GET /defs` | paquet de définitions actif, paquet précédent, cache (`used`, `overflow`, `unmatched`, `skipped`, `lock_max_us`), `persisted` |
| `GET /values?from=` | messages vus, décodés, par pages de 10 (`more`) — IHM |
| `GET /push` | configuration de l'envoi (URL sans sa requête), compteurs, coût du décodage |
| `GET /traffic` | mesures M4/M5 : trafic par maître et par message (voir plus bas) |
| `GET /access` | adresses autorisées, adresse du client, refus, état du filtre de glitch RX |

### Compatible micro-ebusd (client `microEbusdApi` de jeebusd)

| Requête | Rôle |
|---|---|
| `GET /ebus/list?from=` | `{files:[{name,file}], messages:[{f,e,circuit,name,write,passive}], more}`, 40 par page |
| `PUT /ebus/get?from=0\|1\|2` `{"f":…,"e":…}` | message par index |
| `GET /ebus/<circuit>/<nom>/get?from=0\|1\|2` | message par nom |
| `PUT /ebus/<circuit>/<nom>/set` | 409 `listen_only` en écoute seule |

Réponse d'un message : `{name, circuit, f, e, write, passive, zz, id, fields:[{name,type,master,unit?,divisor?,values?}], cached, data:{qq, cnt, snd, rcv, fields:{nom: valeur}}}`.
- `data` n'existe que si le message a été vu sur le bus ; `cached` = âge en secondes.
- **Écoute seule** : `from=2` (lecture forcée) répond aussi depuis le cache. Le v5 n'émet jamais ; la valeur est celle vue passer (lectures de la box ou du MiGo), son âge est dans `cached`.
- Valeurs comme ebusd :
  - nombre ;
  - texte pour une valeur nommée ;
  - `null` si absente (`-.-.-` / `-:-:-` pour une date ou une heure absente) ;
  - clés numérotées si des noms de champs se répètent.

## Écriture (jeton)

| Requête | Rôle |
|---|---|
| `PUT /defs` (corps : `.bin`) | charge un paquet de définitions (`docs/format_paquet.md`) |
| `POST /defs/rollback` | revient au paquet précédent |
| `PUT /push` `{"url","enabled","gap","full","filter"}` | configure l'envoi vers Jeedom (champs absents inchangés) |
| `POST /push/now` | envoi complet immédiat |
| `PUT /access` `{"allow":"192.168.1.0/24,…","rx_glitch_filter":true}` | limite l'API et l'IHM à 4 réseaux IPv4 au plus (vide = tout le réseau) ; refusé (409 `lockout`) si la liste exclut le client qui l'envoie. `Content-Type: application/json` exigé |
| `POST /traffic/reset` | recommence les mesures M4/M5 (`Content-Type: application/json` exigé) |
| `PUT /log/level`, `POST /log/clear` | journal (`Content-Type: application/json` exigé) |
| `POST /ota`, `POST /reboot` | mise à jour signée, redémarrage |

## Émission, lectures seulement (variante normale, E5)

Absente de la variante écoute seule (`/status` n'a alors pas de clé `ebus.tx`). Au démarrage, TX (IO10) n'est jamais routé : le v5 n'émet rien tant qu'on ne l'active pas, et chaque redémarrage le relâche.

| Requête | Rôle |
|---|---|
| `GET /tx` | `{available, state: off\|on\|fault, invert: null\|bool, fault, probes, sent, ok, failed, refused}` (aussi dans `/status`, `ebus.tx`) |
| `PUT /tx` `{"invert":false}` | règle la polarité de TX (NVS) ; refusé pendant l'émission. Par défaut : inversée, comme le firmware officiel sur la passerelle C6 (`TX=15(inv) RX=14(inv)`) ; la sonde la vérifie |
| `PUT /tx` `{"enable":true}` | sonde puis active : juste après un SYN, TX est routé, puis la ligne est surveillée 6 ms. Dominante plus de 4,5 ms (plus long qu'un octet `00`) : TX relâché, état `fault` gardé en NVS, 409 `held_low`. Autres refus 409 : `fault`, `no_signal`, `no_syn`, `busy` |
| `PUT /tx` `{"enable":false}` | relâche TX |
| `PUT /tx` `{"clear_fault":true}` | lève le défaut (aussi `tx clear` sur la console USB ; `tx off` y relâche TX) |
| `POST /bus/send` `{"hex":"08 b5 09 03 0d 29 00"}` | une lecture `ZZ PB SB NN DD…` (sans QQ ni CRC), notre adresse maître est 37. Réponse `{ok, attempts, error, master, slave}` (200, ou 502 si le bus a échoué, 504 sans résultat en 3 s) |

- **Lectures permises**, vers 08 seulement (403 `refused` sinon, avec `reason`) : `07 04` (identification), `B5 09 0D…` (registre), `B5 11 xx` (état), `B5 04 xx` (données de fonctionnement), `B5 16 10…` (énergie). Aucune écriture (`B5 09 0E`, `B5 10`…).
- **Une lecture à la fois**, 5 par seconde au plus (429 `busy` ou `rate`).
- **Surveillance** pendant que TX est routé : ligne dominante plus de 15 ms → TX relâché et état `fault`.
- Le v5 ne répond jamais à ce qui lui est adressé (37/3C) : ni ACK, ni réponse, ni SYN.
- `Content-Type: application/json` et jeton exigés pour `PUT /tx` et `POST /bus/send`.

## Envoi vers Jeedom (push)

Une tâche de basse priorité (sous le bus) envoie :
- toutes les `gap` secondes (1–3600, défaut 5), les messages du filtre **modifiés** depuis le dernier envoi réussi ;
- toutes les `full` secondes (10–65535, défaut 300), **tous** les messages du filtre, même inchangés (signe de vie).

Le filtre est une liste de motifs avec `*`, séparés par des virgules, appliqués au nom ou à `circuit.nom`. Il vaut `Status*` par défaut ; vide, il laisse tout passer.

`POST` JSON, lots de 4 Ko au plus :

```json
{"v5":1,"host":"ebus-v5","ver":"…","up":85,"ts":1796868630,"full":false,
 "bus":{"tel":112,"err":1},
 "messages":[{"c":"bai","n":"Status01","age":3,"qq":"10",
              "f":[["flowtemp",36.5],["returntemp",37.0],["outdoortemp",null],…]}]}
```

- `f` : champs visibles (sans les IGN), dans l'ordre, sous la forme `[nom, valeur]`.
- **Sémantique** : on envoie la dernière valeur, au moins une fois.
  - Plusieurs changements entre deux envois n'en font qu'un.
  - Un lot dont l'envoi échoue est renvoyé ; le récepteur doit donc accepter les doublons.
- **En cas d'échec** :
  - délai de réponse de 10 s ;
  - nouvel essai après 10 s, puis 20, 40 s… jusqu'à 5 min ;
  - échecs comptés dans `failures` et `consecutive`.
- **URL** :
  - `http://` seulement.
  - La clé API de Jeedom fait partie de l'URL : elle est stockée en NVS, n'est jamais réaffichée, mais circule en clair sur le réseau local.

### Réception dans jeebusd

`core/php/ebusd_callback.php` (protégé par la clé API) reconnaît `"v5"` et appelle `jeebusd::v5Push()`. Celui-ci met à jour **les mêmes commandes que le flux d'ebusd**, avec l'identifiant de `createCmds()` :
- `Msg` pour un seul champ ;
- `Msg::nom` pour 2 ou 3 champs ;
- `Msg::rang::nom` au-delà, ou si des noms se répètent.

Le résumé du dernier lot est dans le cache Jeedom `jeebusd::v5push` (nombre de messages, commandes mises à jour, commandes introuvables, durée du traitement).

## Mesures de trafic (M4/M5)

Le v5 compte lui-même qui parle sur le bus.

- **Une entrée par clé** `QQ ZZ PB SB`, plus le premier octet de données pour B509 et B524, ce qui distingue la lecture (`0d`) de l'écriture (`0e`) d'un registre. 24 entrées au plus.
- **Ce qui est compté** :
  - les télégrammes complets (`count`) ;
  - les télégrammes en erreur dont l'en-tête est lisible et l'émetteur une adresse de maître valide (`errs`).
- **Pour chaque entrée** :
  - première et dernière fois, en heure réelle ;
  - intervalle entre deux occurrences, en ms : minimum, moyen, maximum ;
  - histogramme des intervalles (`buckets_s` donne les bornes : 5, 15, 30, 60, 120, 300, 900 s, puis au-delà) ;
  - les 3 plus grands trous, avec l'heure de leur fin.
- **Redémarrages du v5** : un intervalle n'est jamais mesuré à travers un redémarrage. `observed_s` ne compte que le temps où le bus vit (SYN reçu depuis moins de 1 s).
- **Sauvegarde en NVS** :
  - toutes les 30 min ;
  - avant chaque redémarrage logiciel (mise à jour, bouton Redémarrer) ;
  - une coupure de courant perd au plus 30 min de mesures.

Rapport Markdown : `tools/m45_report.py report --v5 http://<v5>`. Instantanés horaires, facultatifs : `tools/m45_report.py snapshot …`. Ils ajoutent l'activité heure par heure.

## Capacité mesurée (2026-12-10, v5 en écoute seule sur le bus réel)

- **Décodage** : ~0,9 ms par message (un passage par message).
- **Test de 5 min** : envoi de tout le cache (127 messages) chaque seconde, plus 4 lectures en parallèle en continu.
  - Requêtes : 11 468 (38/s), **0 échec**, latence médiane 63 ms, 95 % sous 134 ms.
  - Envoi : 63 lots et 1 448 messages, **0 échec**.
  - Bus : aucune perte d'événement, aucune mise à jour du cache sautée.
  - Tas libre ~54 Ko, minimum 18,7 Ko.
- **Client de jeebusd** (lots de 10 lectures, `from=2`) : 300 requêtes sur 300 correctes, 0,22 s par lot.
- **Jeedom** : traitement d'un lot en 12 ms (médiane), 142 ms au plus. Un lot de 40 messages a une fois dépassé 4 s, d'où le délai de 10 s.
- **Erreurs de bus relevées** : uniquement du trafic réel.
  - La chaudière envoie des B512 à 0x64 et 0x05 (adresses sans équipement), toutes les ~5 s pendant les épisodes de pompe.
  - Quelques lectures de la box ne sont pas acquittées par l'esclave.
