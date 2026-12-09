# Revue Codex du 2026-12-09 (commit c4ceb4f) : suivi

Revue brute : `2026-12-09_codex_c4ceb4f.md`. Points deja traites apres la revue
Gemini (`2026-12-09_gemini_suivi.md`) : non repris ici sauf correction.

## Corriges

| Constat | Verification | Correctif |
|---|---|---|
| Vue maitre des erreurs : **logique** avec CRC, pas echappee. `rawMaster()` la desechappait une 2e fois. | Confirme : `Telegram::createMaster()` fait `sequence.reduce()` sur place (telegram.hpp:114). **Reproduit** : un B510 non acquitte avec un 0xA9 dans les donnees etait manque. **La revue Gemini affirmait le contraire et se trompait.** | `rawMaster()` copie la vue telle quelle, verifie longueur et CRC. Test « A9/AA dans les donnees ». |
| NAK au 1er essai puis abandon du maitre : rien n'est signale. | **Reproduit** (test « NAK puis abandon »). | `patches/0004` : 1er essai garde ; au SYN sans reprise, `error_passive_master_ack` avec ce 1er essai. |
| Eviction de `protocol_queue` non comptee (le compteur ne bouge que si la reinsertion echoue). | Confirme (reactor.cpp:104-121). Notre releve des compteurs (apres Gemini) ne voyait donc pas ces pertes. | `patches/0004` : eviction comptee des qu'elle a lieu (files protocole et signaux) ; les signaux d'octets passent par `pushSignal` (perte comptee). Remonte au secours par `lib_queue_dropped`. |
| SYN horodate au traitement (`nowMs()`), pas a la reception. | Confirme. L'horloge de la bibliotheque est `esp_timer` (types.hpp:47), meme domaine. | `onTrace` prend `info.timestamp`. |
| Demarrage confirme a tort : `ServiceThread::start()` ignore l'echec de creation de tache. | Confirme (service_thread.hpp:47-59). | Chaque seconde, `fetchStatus` : `ebus_bus` et `ebus_reactor` doivent avoir une pile entamee (une tache absente annonce sa pile entiere libre). `threads_ok` et piles libres dans `/api/v1/status`. Validation OTA conditionnee a `threads_ok`. |
| Commentaires : rappels attribues a la tache bus. | Confirme. | Corriges (tache `ebus_reactor`, 4 Ko, priorite 5). |
| `esp_wifi_set_ps` non verifie. | Confirme. | Avertissement journalise. |

## Deja traites (revue Gemini) ou ecartes

- Validation OTA immediate : remplacee par la validation apres 60 s de bus,
  Wi-Fi et taches de la bibliotheque en marche (retour arriere a 3 min).
- Retours NVS de la console : corriges apres Gemini.
- `fetchMetrics` : d'accord avec la revue, pas de verrou pendant l'envoi.
- Codec, outils de la box : rien a corriger (d'accord).

## Reportes

- E10 : `cancel()` n'interrompt pas une tentative active (`session_id` garde,
  reverification avant `enqueue`, `max_attempts = 1`).
- E3 : etat electrique d'IO10 (et maintenant polarite TX) sur banc.
- E4 : suivi de vie des taches de la bibliotheque par le chien de garde.
- Mesures sur cible : retards de la tache reactor, piles au plus bas (exposees
  maintenant dans `/api/v1/status`).
