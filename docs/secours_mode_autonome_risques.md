# Mode autonome du secours : faut-il écrire un SetMode par défaut ? Étude des risques (2026-12-10)

Question posée : quand aucun régulateur n'écrit `SetModeOverride` (B510), le v5 doit-il en écrire un lui-même ? Si oui, avec quelles valeurs ? Les installations varient : chauffage seul sans eau chaude, ballon séparé, plancher chauffant, pompe à chaleur, plusieurs régulateurs…

**Conclusion proposée** : jamais par défaut. Par défaut, le v5 **observe et alerte**. Écrire reste une option, activée explicitement, réservée aux installations décrites par un profil et vérifiées automatiquement, et seulement après les mesures listées au §6.


> **Décision du 2026-12-10** : à terme, le v5 et jeebusd **remplacent le MiGo** (mode principal). La cohabitation avec le MiGo, décrite ici sous le nom de secours (prise de relais à son silence), devient le **mode combiné, en option**.
>
> - Les risques R1 à R15 valent pour les deux modes, sauf ceux propres à la cohabitation, comme R9 (conflit avec un régulateur vivant).
> - M1, M2 et M3 servent aux deux modes.
> - M4 sert surtout au mode combiné.
> - M5 sert aux deux : un maître inconnu qui écrit B5xx doit bloquer toute écriture.
> - Références pour le mode principal : thriftherm et hestiaworks (`jeebusd/docs/comparatif_esp-ebus-firmware_2026-12-10.md`, §8).

## 1. Ce que commande B510 (`08 B510 00`, 9 octets)

Définition ebusd : `hcmode, flowtempdesired, hwctempdesired, hwcflowtempdesired, IGN, disablehc|disablehwctapping|escboostoff, IGN, remoteControlHcPump|releaseBackup|releaseCooling`.

| Champ | Effet | Danger s'il est faux |
|---|---|---|
| `hcmode` | mode du circuit (0 = auto) | arrêt du chauffage, ou forçage |
| `flowtempdesired` | consigne de départ chauffage | **trop haut** : surchauffe d'un plancher (chape, revêtement), surconsommation ; **trop bas** : maison froide |
| `hwctempdesired` | consigne d'eau chaude | **trop haut** : brûlure au robinet ; **trop bas** avec un ballon : risque de légionelle ; **sans ECS** : effet inconnu |
| `hwcflowtempdesired` | départ pendant la charge ECS | surchauffe d'un échangeur ou d'un ballon |
| `disablehc` | coupe le chauffage | maison froide, **gel** |
| `disablehwctapping` | coupe le puisage ECS | plus d'eau chaude |
| `escboostoff` | coupe la charge ECS (vu : `dhwrelease` = son inverse) | plus d'eau chaude (ou ballon froid) |
| `remoteControlHcPump`, `releaseBackup`, `releaseCooling` | pompe, appoint, rafraîchissement (**PAC, hybride**) | sur une PAC : appoint électrique ou froid déclenché à tort |

La chaudière limite elle-même le départ (`d.71` = 68 °C ici ; `Status05.flowtempset` est écrêté). C'est une protection, **pas une garantie** : sur un plancher mal réglé, d.71 peut rester à 75 °C.

## 2. Ce que fait la chaudière sans consigne : mal connu, et c'est central

Deux observations, sur cette installation, ne disent pas la même chose :

1. **2026-12-08** (`regulateur.md`, `decodage_setmode_b510`) : sans nouvelle écriture, la chaudière revient à ses propres réglages au bout de ~14 min 20 s.
2. **2026-12-09**, MiGo débranché : elle a **continué à chauffer vers la dernière consigne du MiGo (59 °C)**, demande de chauffe permanente, **jusqu'à un reset sur le panneau**, qui l'a ramenée à la consigne du panneau (25 °C).

Sans sonde extérieure, la courbe interne (d.43) est inopérante. Le « mode autonome » de la chaudière est donc, au choix :
- **une chauffe continue** à la dernière consigne, ce qui coûte cher et surchauffe ;
- ou **la consigne du panneau**, ce qui peut donner une maison froide ou une chaudière quasi arrêtée (12 °C au panneau).

Tant que ce point n'est pas tranché, on ne sait pas si écrire **réduit** un risque ou en **ajoute** un. → Mesure M1 (§6).

## 3. La diversité des installations

| Installation | Particularité | Risque d'une écriture par défaut |
|---|---|---|
| Chaudière mixte, ECS instantanée ou micro-accumulation (**ici** : ThemaPlus) | ECS sans stockage | faible si `hwctempdesired` reste raisonnable |
| Chaudière + **ballon séparé** (sonde ballon, vanne 3 voies) | stockage | légionelle si la consigne ECS est trop basse ; brûlure si elle est trop haute |
| **Chauffage seul**, pas d'ECS | champs ECS sans objet | effet d'une valeur ECS inconnu ; il faut pouvoir **ne pas** l'écrire |
| **Plancher chauffant direct** (sans vanne mélangeuse) | départ max 45–50 °C | **surchauffe grave** si départ trop haut et d.71 mal réglé |
| Multi-zones avec **module de zones / vanne mélangeuse** (VR 61, VR 70…) | un régulateur de zones pilote aussi | conflit ; consigne chaudière sans rapport avec les zones |
| **PAC / hybride** (fichiers `ehp`, `hmu`) | B510 a d'autres effets (appoint, froid) | **à refuser** |
| **Plusieurs régulateurs** (MiGo, sonde d'ambiance, VRC 470, sensoCOMFORT, régulateur PHP) | périodes d'émission différentes | **prise de main à tort** si un régulateur écrit rarement (par exemple seulement à chaque changement) |
| Thermostat **tout-ou-rien 230 V** sur les bornes 3-4 | hors eBUS, combiné à la demande eBUS | invisible pour le v5 ; la demande réelle peut différer |

## 4. Risques

Gravité : **3** = dommage matériel ou sanitaire, **2** = inconfort ou coût important, **1** = gêne.

| # | Scénario | Cause | Grav. | Parade |
|---|---|---|---|---|
| R1 | Plancher surchauffé | départ de secours trop haut, d.71 laxiste | 3 | profil « émetteurs » obligatoire ; plafond par profil (plancher ≤ 45 °C) ; jamais au-dessus de d.71 lu sur le bus |
| R2 | Maison surchauffée, surconsommation | consigne fixe sans retour d'ambiance, jour et nuit, été compris | 2 | départ modéré ; durée bornée puis alerte ; réduit de nuit (heure NTP) ; consigne apprise (§5) |
| R3 | Gel ou maison froide | `disablehc`, mode off, départ trop bas, ou secours muet quand il le faudrait | 3 | refus de `disablehc` et du mode off (déjà codé) ; départ minimal ; alerte poussée dès la perte du régulateur |
| R4 | Brûlure ECS | `hwctempdesired` trop haut | 3 | borne 35–65 °C (actuellement 35–65 en demi-degrés : 70..130) ; valeur apprise |
| R5 | Légionelle | ECS trop basse **avec ballon** | 3 | profil ballon : ECS ≥ 55 °C ou champ non écrit |
| R6 | Plus d'eau chaude | `disablehwctapping` ou `escboostoff` à 1 | 2 | ces bits sont **toujours 0** (codé en dur, testé) |
| R7 | Écriture ECS sur une chaudière sans ECS | champ sans objet | 1–2 ? | profil « pas d'ECS » : champ à `ff` (absent), **si** la chaudière l'accepte (M2) |
| R8 | Effets d'une PAC (appoint, froid) | B510 sur une PAC | 3 | refus si l'identité de l'esclave 08 (`07 04`) n'est pas une chaudière autorisée |
| R9 | **Conflit avec un régulateur vivant** | régulateur qui écrit rarement, adresse inconnue, période plus longue que la fenêtre de 300 s | 2 | apprendre la période de chaque maître sur plusieurs jours ; fenêtre ≥ 3 × la période max observée ; tout maître inconnu qui écrit B5xx **bloque** le secours |
| R10 | **Bus bloqué** (plus de communication, MiGo compris) | TX inversé : la ligne tenue à l'état bas | 3 | banc TX obligatoire (E3) ; vérifier l'écho de chaque octet, arrêt au premier écart ; écoute seule par défaut |
| R11 | Émission qui ne s'arrête pas | bogue | 2 | automate borné, chien de garde, fenêtre d'écoute complète à chaque démarrage, état DÉFAUT verrouillé |
| R12 | Configuration périmée | nouvelle chaudière, nouveau régulateur, autre installation | 2–3 | empreinte de l'installation (identités `07 04`, maîtres vus) gardée à l'armement ; désarmement si elle change |
| R13 | Armement involontaire ou malveillant | API exposée | 3 | jeton + **appui long sur le bouton** du v5 (déjà prévu) ; désarmement immédiat |
| R14 | Garantie, responsabilité | écriture tierce dans la chaudière | — | à assumer explicitement ; documenter, désactivé par défaut |
| R15 | Sans écrire, la chaudière chauffe sans fin à 59 °C | §2, observation 2 | 2 | c'est justement le cas où le secours sert ; à confirmer (M1) |

## 5. Proposition

**Trois niveaux, choisis explicitement. Le niveau 0 est celui par défaut.**

0. **Observer et alerter** (par défaut, aucune émission).
   - Le v5 voit tous les B510 et sait quand le régulateur se tait (déjà journalisé).
   - Il pousse une alerte vers Jeedom, et par la LED, après N minutes de silence.
   - Il garde la **dernière consigne vue**.

   Ce niveau couvre déjà l'essentiel : un humain est prévenu à temps.
1. **Relais par consigne apprise** (option).
   - Le v5 rejoue les champs du dernier régulateur actif : ECS et bits, inchangés.
   - Le départ est une **valeur de référence apprise** (médiane de la dernière heure, pas le dernier pic), bornée par le profil et par d.71.
   - Le relais a une **durée limitée** (par exemple 24 h), puis l'alerte reprend.
   - Avantage : la consigne est celle que le régulateur de l'installation trouvait juste, ECS comprise, et rien n'est inventé.
2. **Consigne fixe** (option) : la consigne est saisie, avec les mêmes bornes, le même profil et la même durée limitée.

**Profil d'installation obligatoire avant tout armement** (page Secours de l'IHM) :
- générateur : chaudière mixte, chauffage seul, chaudière + ballon ; une PAC ou une hybride est **refusée** ;
- émetteurs : radiateurs ou plancher, avec le départ maximal ;
- ECS : aucune, instantanée ou micro-accumulation, ballon ;
- présence d'un module de zones ou d'une vanne mélangeuse : **refusée** au début ;
- régulateurs attendus : appris automatiquement, puis confirmés.

**Conditions vérifiées en continu par le v5** (sinon, pas d'émission) :
- l'identité de la chaudière correspond au profil ;
- au moins un régulateur a été observé plusieurs jours, et sa période est connue ;
- aucun maître inconnu n'écrit B5xx ;
- le banc TX a été validé ;
- c'est la variante normale (jamais en écoute seule).

## 6. Mesures à faire avant de décider (avec ton accord, MiGo branché sauf M1)

| # | Mesure | Pourquoi |
|---|---|---|
| M1 | Débrancher le MiGo et suivre `Status05.flowtempset`, `heatdemand` et le brûleur pendant 1 h, sans reset | trancher §2 : chauffe continue à la dernière consigne, ou retour au panneau |
| M2 | Effet de `hwctempdesired = ff` (absent) sur `hwctempset` | savoir si on peut **ne pas** toucher l'ECS (chauffage seul, ballon) |
| M3 | Effet de `flowtempdesired = 0` | « pas de demande » propre pour l'été et la nuit |
| M4 | Période du MiGo sur plusieurs jours : min, max, trous | fixer la fenêtre de prise de relais (R9) ; le v5 peut le mesurer seul, en écoute |
| M5 | Inventaire des maîtres et des B5xx écrits sur 7 jours | repérer un régulateur rare (R9) ; en écoute, sans risque |

M4 et M5 se font **dès maintenant**, en écoute seule (en cours depuis le 2026-12-10, voir `docs/journal.md` et `tools/m45_report.py`). M1, M2 et M3 demandent une écriture sur le bus, donc l'étape E5 et ton accord.
