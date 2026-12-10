# Format du paquet de définitions « EBB1 »

Le v5 ne lit ni CSV ni zip : la box compile la configuration d'ebusd en un
paquet binaire, que le v5 lit **en place** (flash projetée en mémoire, aucune
copie). Producteur : `tools/ebusd2bundle.py --out defs.bin` ; lecteur de
référence : `read_binary()` du même script ; lecteur embarqué :
`components/defs` (`defs::Bundle`).

## Production sur la box

```bash
ebusd --checkconfig --dumpconfig=json -c <configpath> -d ens:127.0.0.1:9 > dump.json   # sans toucher au bus
ebusctl info > info.txt
python3 -I tools/ebusd2bundle.py --dump dump.json --info info.txt \
    --configpath <configpath> --ebusd-version 26.1 --out defs.bin
```

Puis page **Fichiers** de l'IHM, ou `PUT /api/v1/defs` avec le jeton.

## Disposition (petit-boutiste, sans alignement)

| Partie | Taille | Contenu |
|---|---|---|
| En-tête | 64 | voir ci-dessous |
| Circuits | 8 × nc | `name_off u32, first_msg u16, count u16` |
| Messages | 24 × nm | `name_off u32, flags u8, zz u8, id_len u8, n_fields u8, id[10], first_field u16, circuit u16, 2 octets nuls` |
| Champs | 20 × nf | `name_off u32, unit_off u32, divisor i32, first_value u16, type u8, length u8, master u8, n_values u8, 2 octets nuls` |
| Valeurs | 8 × nv | `value u32, name_off u32` (triées par valeur dans chaque champ) |
| Chaînes | slen | chaînes UTF-8 terminées par NUL ; l'offset 0 est la chaîne vide |

En-tête : `magic "EBB1"`, `version u16 = 1`, `header_len u16 = 64`,
`total_len u32`, `sha256[32]` (de tout ce qui suit l'en-tête), `nc, nm, nf, nv u16`,
`slen u32`, `created u32` (secondes Unix), `meta_off u32` (JSON
`{"sha256_json", "src"}` dans le réservoir).

- **Messages** : `flags` 1 = écriture, 2 = passif, 0x80 = sans ZZ fixe.
  `id` = PB SB puis l'identifiant (2 à 10 octets). Les messages enchaînés
  d'ebusd sont écartés. Les messages d'un circuit sont contigus ; `e` de l'API
  est le rang dans le circuit, `f` le rang du circuit.
- **Champs** : `type` = rang dans `TYPE_CODES` (UCH, D1C, D2B, D2C, FLT, EXP,
  SIN, UIN, UIR, ULG, BI0…BI7, BDA, BDA:3, HDA, HDA:3, BTI, VTI, HEX, IGN) ;
  `length` 0 pour les types de longueur fixe et les bits isolés ; `master` 1
  si le champ est dans les données maître.

## Validation par le lecteur

`Bundle::open()` refuse le paquet (et l'ancien reste actif) si : taille
différente de `total_len`, empreinte fausse, sections qui ne couvrent pas
exactement le fichier, décalage de chaîne hors réservoir, réservoir non
terminé par NUL, circuits non contigus, champs ou valeurs non consécutifs,
code de type inconnu, ou définition refusée par `codec::check()`. Après
`open()`, aucun accesseur ne peut sortir du tampon (testé par 3000 mutations
aléatoires sous ASan/UBSan, `test/test_defs.cpp`).

## Stockage sur le v5

Partition `storage` (384 Ko, fixe : la table de partitions ne change pas par
mise à jour réseau), deux emplacements de 192 Ko (taille de paquet maximale
96 Ko). L'emplacement actif est noté en NVS (`defs/slot`). Un envoi efface et
écrit l'emplacement libre, le valide entièrement, puis bascule ; en cas de
refus, l'ancien reste actif mais l'emplacement libre (paquet précédent) a été
effacé. Au démarrage, si l'emplacement noté est invalide, l'autre est essayé.
