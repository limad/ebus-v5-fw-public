# Revue Gemini du 2026-12-09 (commit c4ceb4f, bibliotheque 1c9f4f9) : suivi

Chaque point a ete verifie dans le code avant d'etre retenu ou ecarte.

## Corriges

| # | Constat | Verification | Correctif |
|---|---|---|---|
| 2b-2, 3b | Esclave muet apres l'ACK maitre (SYN a la place de NN) : `passiveReceiveSlave` remet les tampons a zero sans changer d'etat ; le telegramme suivant dont QQ <= 0x10 (le MiGo) est lu comme une reponse d'esclave. | **Reproduit** sur le bus virtuel : le B510 du MiGo qui suit est manque. | `patches/0002-passive-slave-syn.patch` : erreur `error_passive_slave` puis retour a `passive_receive_master` ; tout autre octet invalide : resynchro. Exige par CMake dans toutes les variantes. Test « esclave muet puis B510 du MiGo ». A proposer en amont. |
| 5 | `now - last_syn` non signe : un SYN horodate par la tache reactor juste apres la lecture de `now` donne une duree enorme, donc un faux `no_syn` et `last_syn_age_ms` absurde. | Confirme (lecture). | `elapsed()` bornee a 0 partout dans l'automate ; meme garde dans `app_main` et `/api/v1/status`. |
| 2b-3, 3c | Files internes de la bibliotheque (8/16/16) evincees sans rappel. | Confirme (`reactor.cpp` 104-140). | Files agrandies a 16/48/32 ; les compteurs `*_queue_dropped` de la bibliotheque sont releves chaque seconde : une perte declenche `onEventsLost` (silence) et apparait dans `/api/v1/metrics` (`lib_queue_dropped`) et dans le rapport de `compare_e1`. |
| 7 | `log_level` non fixe : la bibliotheque filtre les rappels d'erreur sous ce niveau. | Defaut deja `error` (`config.hpp:25`) : pas de bug. | Rendu explicite dans `startListening()`. |
| 8 | Boucle secours dans `app_main` a priorite 1, sous httpd et reactor (5). | Confirme. | Priorite 6. Tache dediee et suivi de vie des taches de la bibliotheque : E4. |
| 10 | Reconnexion Wi-Fi immediate ; `%s` sur un SSID de 32 octets sans terminateur. | Confirme. | Reconnexion par minuterie (2 s doublee jusqu'a 30 s) ; `%.32s`. |
| 13 | Cle JSON `other` repetee. | Confirme. | Somme dans une seule cle. |
| 14 | Recul d'horloge : fenetre d'erreurs non remise a zero ; soustractions non gardees. | Confirme. | Fenetre remise a zero ; `elapsed()`. Cycle de vie de `pending_` : E10 (avec `session_id`). |
| 15 | `ESP_ERROR_CHECK(nvs_open)` dans la console ; retours ignores ; effacement NVS muet. | Confirme. | Erreurs affichees sans redemarrage ; `ESP_LOGE` avant effacement. |
| 17 | `compare_e1` : redemarrage d'ebusd et journal tronque non signales. | Confirme (Jeedom tronque ses journaux). | `box_restarted` (compteurs remis a zero, delta = b seul) et `box_log_partial` (1re ligne du journal posterieure au debut de la periode). Tests ajoutes. |

## Ecartes apres verification

| # | Constat | Pourquoi |
|---|---|---|
| 6 | `fetchMetrics` tiendrait le verrou pendant l'ecriture HTTP. | `bus_monitor.cpp:359` : copie sous verrou, rappel **apres** liberation (« Execute callback outside the lock »). La tache bus n'est jamais bloquee par un client lent. |
| 12 | Codec : `BDA -.-.-` donnerait `ffff00ff`, `24:00:30` accepte. | ebusd 26.1 fait exactement pareil (`ebusctl encode` sur la box : `ffff00ff`, `09ff0526`, `300024`, `1e0018`). Le codec doit rester identique a ebusd ; vecteurs ajoutes. |
| 16 | `flash_v5.sh` configurerait sans `sdkconfig.listen_only`. | Le script refuse deja sans binaire construit et sans `CONFIG_EBUS_V5_LISTEN_ONLY=y` dans `build-listen_only/sdkconfig` (l. 56-59). |
| 9 | Adresse 0xff : chemin reactif pour ZZ = 0xff ou 0x04. | Aucun appareil en 0x04 sur ce bus (`ebusctl info` : 03, 08, 10, 15, 31, 36) ; en LISTEN_ONLY les ACK/NAK/SYN sont sans effet. Pour E5+ : adresse propre ou vrai mode passif, a trancher. |
| 3c (ordre) | Telegrammes livres avant l'octet SYN qui les entoure. | `s_last_syn_ms` ne sert qu'a la vivacite (1 s) ; l'ordre est sans effet. |

## Reportes

- **1 (IO10 flottant)** : mesure sur banc (E3, conception §7). D'ici la, branchement en observant `signal` et les erreurs de la box, debranchement a la moindre degradation.
- **2, 4, Q4 (E10)** : `max_attempts = 1` pour les envois du secours, `cancel()` immediat sur toute detection etrangere ou echec, filtrage des resultats par `session_id`, `message_type` non rempli sur erreur et `invalid_message` absent de `isActiveError()`, retrait d'une requete deja dans `active_item_` (patch `withdrawBusRequest` a evaluer).
- **2b-1** : B510 NAK au 1er essai puis abandonne par son maitre : disparait sans erreur. Le MiGo renvoie periodiquement ; a traiter avec E10 (erreur a emettre, test a ecrire).
- **11** : validation OTA apres 2 min de bus sain (E8).
- Console USB sans hote : la v5 reste branchee en USB sur debsff pendant E1 ; essai sur chargeur seul avant tout deploiement autonome.
