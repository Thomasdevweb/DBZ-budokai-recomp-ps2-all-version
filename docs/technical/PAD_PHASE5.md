# Jalons 5.12 et 5.13 — Pilote de manettes PADMAN côté IOP, natif, et DualShock 2

Dates : 2026-11-22 (5.12), 2026-11-23 (5.13). Plateforme : Linux x86-64. Décisions : DEC-024, DEC-025.

| Partie | Statut |
|---|---|
| Serveurs 0x80000100 et 0x80000101, aiguillage, version (0x12), `scePadInit` (0x10), commande 0x14, codes invalides | **Testé** (5.12) |
| `scePadPortOpen` (1), boucle VBLANK du module, fils de recherche, d'interrogation et de commande, trames envoyées à l'EE | **Testé** (5.13) |
| `scePadSetMainMode` (6), moteurs (7 et tampons DMA de l'EE), `scePadSetActAlign` (8), mode pression (0xa) | **Testé** (5.13) |
| Description de la DualShock 2 (`engine/input/ps2_ds2.{h,c}`) | **Testé** (5.13), contre les sources publiques ; rien n'est vérifié sur une vraie manette |
| Entrées de l'hôte (clavier, manettes SDL3) vers la DualShock 2 | **Testé** au jalon 5.15 (`INPUT_PHASE5.md`, DEC-027) ; clavier limité par ISSUE-054 |
| Autres commandes (3, 4, 5, 9, 0xb à 0x0f, 0x15, 0x16), fermeture d'un port, `scePadInit` avec des ports ouverts, multitap, type 0x31 | **Non commencé** (une faute visible signale leur appel) |

Rien n'est vérifié sur console.

## Sources
- `PADMAN.IRX` (« padman », version 0x403, sur le disque du jeu), étudié par **analyse statique** : désassemblage hors ligne avec `llvm-objdump`, table de sauts de l'aiguillage lue dans `.rodata` avec ses relocations. Le module n'a **pas** de table de symboles. Il n'est jamais chargé ni exécuté. Les fichiers extraits restent dans un répertoire temporaire hors du dépôt.
- La bibliothèque EE du jeu (libpad), recompilée :

  | Adresse | Rôle |
  |---|---|
  | 0x10aa7c | liaisons aux deux serveurs, vérification de la version (octet haut = 4) |
  | 0x10ab68 | `scePadInit` |
  | 0x10ac88 | `scePadPortOpen` |
  | 0x10af28 | trame la plus récente |
  | 0x10b058 | état (rend 5 si l'état est 6 et la requête 2) |
  | 0x10b438 | `scePadInfoMode` |
  | 0x10b570 | `scePadSetMainMode` |
  | 0x10b628 | moteurs, par DMA vers l'IOP |
  | 0x10b6e8 | `scePadSetActAlign` |
  | 0x10b928 / 0x10b988 | mode pression |

- Le protocole de la DualShock 2 :
  - psx-spx, « Controllers and Memory Cards » ;
  - CuriousInventor, « Interfacing a PS2 (PlayStation 2) Controller ».

  Ces deux pages sont des données publiques, lues sans exécuter de code. Aucun code d'émulateur n'a été consulté (DEC-006).

## Serveurs et commandes
- **Serveur 0x80000100** (fonction 0x76fc) : RPC numéro 1, tampon de 0x80 octets envoyé et reçu. Le code de la commande est le mot 0. La réponse est le tampon lui-même, où chaque commande écrit son résultat.

| Code | Gestionnaire | Effet | Runtime |
|---|---|---|---|
| 0x12 | 0x73dc | version du module (0x403) dans le mot 3 | reproduit |
| 0x10 | 0x72f0 → 0x3344 | `scePadInit` : `.data` 0x8078 = 1, états effacés, fils (boucle VBLANK 0x92c, transferts 0x8e8) et gestionnaires VBLANK. Résultat 1 dans le mot 3 | reproduit ; faute si des ports sont ouverts |
| 0x14 | 0x73a8 → 0x4768 | `.data` 0x8078 = mot 1, résultat 1 dans le mot 2 | reproduit |
| 0x13 | 0x7884 | rien | reproduit |
| 2, 0x11, 0, > 0x16 | 0x7870 | « invalid function code (%03x) », tampon renvoyé tel quel | reproduit, compté dans `invalid` |
| 1 | 0x7408 → 0x37ac | `scePadPortOpen(mot 1 = port < 2, mot 2 = emplacement < 4, mot 4 = zone EE)` : résultat dans le mot 3 (0 si hors limites ou déjà ouvert). Le mot 5 reçoit l'adresse IOP des tampons « moteurs » de l'emplacement, même s'il est déjà ouvert | reproduit |
| 6 | 0x7540 → 0x437c | `scePadSetMainMode(mot 3 = mode, mot 4 = verrou)`, résultat dans le mot 5. Refusé si l'activité n'est pas l'interrogation, sans mode configuration, si le mode ≥ nombre de modes ou si une requête est en cours | reproduit |
| 7 | 0x7580 → 0x42bc | valeurs des moteurs (6 octets à +0xc), résultat dans le mot 5, avec le budget de courant | reproduit |
| 8 | 0x75b8 → 0x442c | `scePadSetActAlign` (6 octets à +0xc), résultat dans le mot 5 | reproduit |
| 0xa | 0x7628 → 0x45a8 | mode pression (mot 3 = masque des boutons ; 0xfff pour entrer), résultat dans le mot 4. Exige le bit 1 du modèle | reproduit |
| 3, 4, 5, 9, 0xb à 0x0f, 0x15, 0x16 | table 0x7fb0 | fermeture, informations, arrêt, etc. | faute « command not implemented yet » |

- **Serveur 0x80000101** (fonction 0x792c) : il affiche « Extend Service : this service is not support » et renvoie le tampon tel quel. Le runtime fait de même et compte l'appel dans `ext`.

## État d'un emplacement et trames
L'état d'un emplacement occupe 0x1c4 octets, et 0x710 octets par port, dans le `.bss` du module (0x80a0). Le runtime le place en mémoire IOP **avec la même disposition**. Deux raisons :
- l'EE écrit dans cet état par DMA (tampons « moteurs » à +0x80 et +0xa0) ;
- la trame envoyée à l'EE est construite en place dans ses 0x80 premiers octets.

| Décalage | Contenu | Champ de trame |
|---|---|---|
| +0x00..0x1f | données des boutons (0x3b38) | +0x00 |
| +0x80, +0xa0 | tampons « moteurs » de l'EE : compteur, drapeau, 6 octets à +0xc | — |
| +0xc0 | 1 sans mode configuration, 2 avec | +0x64 |
| +0xc1 | identifiant | +0x65 |
| +0xc2 | modèle | +0x66 |
| +0xc3 | nombre de modes (≤ 4) | +0x68 |
| +0xc4 | décalage de mode (LED) | +0x69 |
| +0xc5 | nombre d'actionneurs (≤ 4) | +0x6a |
| +0xc6 | nombre de combinaisons (≤ 4) | +0x6b |
| +0xc7 | première recherche | — |
| +0xc8 | réponses 0x46, 4 octets par actionneur | +0x30 |
| +0xd8 | réponses 0x47 | +0x40 |
| +0xe8 | réponses 0x4c, un demi-mot par mode | +0x50 |
| +0xf0 | masque 0x4f | +0x75 |
| +0xf4 | réponse 0x41 | +0x79 |
| +0xf8 | 12 valeurs 0x40 | — |
| +0x106 | mode pression | +0x6c |
| +0x108 / +0x128 / +0x148 | émission / réception / copie de la réception | — |
| +0x168 | données prêtes | +0x67 |
| +0x16a / +0x16b | mode et verrou de 0x44 | +0x6d / +0x6e |
| +0x16c | valeurs des moteurs | +0x20 |
| +0x174 | nombre de valeurs | +0x6f |
| +0x176 | alignement 0x4d | +0x28 |
| +0x17c | état | +0x70 |
| +0x17e | état de la requête | +0x71 |
| +0x180 | compteur de trames | +0x58 |
| +0x184 | adresse EE | — |
| +0x188 | erreurs | +0x5c |
| +0x1b0 | activité | +0x72 |
| +0x1b2 | requête | +0x73 |
| +0x1b8 | multitap | +0x74 |

Activités : 1 interrogation, 2 recherche, 3 fermeture, 4 mode, 5 alignement, 6 et 7 mode pression.

**Envoi des trames** (0x340), une fois par VBLANK pour chaque emplacement ouvert :
- les champs ci-dessus sont copiés ;
- +0x60 vaut 0x20 si les données sont prêtes ;
- la trame est envoyée à la zone EE, à +0x80 si le compteur avant incrément est impair.

**Données des boutons** (0x3b38) :
- l'octet 0 vaut 0, l'octet 1 l'identifiant, l'octet 0x1f le 0x5a de la réponse, les octets 2 à 0x1e la réponse à partir de son octet 3 ;
- pour l'identifiant 0x79 : chaque pression vaut au moins 1 si le bouton est enfoncé, et 0 s'il est relâché ;
- l'identifiant 0x12 a un cas particulier, reproduit ; l'identifiant 0x31 donne une faute.

## Boucle VBLANK et fils (0x92c)
Les fils du module sont des boucles qui attendent un drapeau d'événement levé à chaque VBLANK, et qui font **un échange par VBLANK**. Le runtime les remplace par des machines à états natives, avancées d'un pas par VBLANK depuis la boucle de l'IOP. L'ordre est celui du module :
1. la requête d'une commande est démarrée si l'activité est l'interrogation, sinon elle échoue ;
2. un pas de l'activité ;
3. l'envoi des trames.

- **Interrogation** (0x2450) :
  - d'abord le tampon « moteurs » le plus récent de l'EE, s'il est marqué ;
  - puis 0x42 avec les moteurs, sur la longueur de l'identifiant connu (identifiant 0 compté comme 0x41).
  - Échec : état 7 et une erreur de plus ; au bout de 10 échecs, recherche.
  - Autre identifiant, ou 0xf3 : état 5, recherche.
  - Succès : données prêtes ; état 6, ou 2 sans mode configuration ; la requête terminée passe à 0.
- **Recherche** (0x25e0), dans l'ordre :
  1. identifiant ;
  2. 0x43 01 ;
  3. 0x45 (nombres limités à 4). Si c'est la première recherche et que la manette est en analogique, 0x44 00 00 pour revenir en numérique, **sans quitter le mode configuration**, puis fin ;
  4. 0x46 pour chaque actionneur ;
  5. 0x47 ;
  6. 0x4c pour chaque mode ;
  7. 0x4d ;
  8. 0x41 si le modèle a le bit 1, réponse gardée seulement si son sixième octet est 0x5a ;
  9. 0x43 00 ;
  10. identifiant.

  Chaque échange est retenté 10 fois.
- **Commandes** (0x2b30, 0x2c68, 0x2da0) : 0x43 01, puis 0x44, 0x4d ou 0x4f suivi de douze 0x40, puis 0x43 00.

## La DualShock 2 (DEC-025)
Le PC présente au jeu **une DualShock 2 sur le port 0**. Le port 1 est vide, et les emplacements 1 à 3 aussi (pas de multitap). La manette est une description native de ses réponses, octet par octet, pour chaque commande que PADMAN envoie. Ce n'est ni le bus SIO2 ni son minutage.

| Commande | Réponse (octets de données) | Source |
|---|---|---|
| 0x42 numérique | ID 0x41, 2 octets de boutons, actifs à 0 | psx-spx, CuriousInventor |
| 0x42 analogique | ID 0x73, boutons puis RX RY LX LY | idem |
| 0x42 avec 0x4f FF FF 03 | ID 0x79, 18 octets, pressions dans l'ordre D G H B △ ○ × □ L1 R1 L2 R2 | idem |
| 0x43 01 / 00 | entrée / sortie du mode configuration (ID 0xf3, réponses de 9 octets) | idem |
| 0x45 | 03 02 LED 02 01 00 | idem |
| 0x46 | 00 00 01 02 00 0A (index 0), 00 00 01 01 01 14 (index 1) | idem |
| 0x47 | 00 00 02 00 01 00 | idem |
| 0x4c | 00 00 00 04 00 00 (index 0), 07 à l'index 1 | idem |
| 0x4d | ancien alignement, initialement tout à FF | psx-spx |
| 0x44 | mode et verrou (verrou si clé = 3) ; remet le masque 0x4f à zéro ; LED > 1 : erreur FF | psx-spx |
| 0x41 | FF FF 03 00 00 5A en analogique, zéros en numérique | ⚠ psx-spx donne 00 pour le dernier octet, CuriousInventor 5A. Le module ne garde la réponse que si cet octet vaut 5A, ce qui est retenu |
| 0x40 | ancienne valeur, 2 par défaut ; FF au-delà de l'index 0x0b | psx-spx |

Points marqués ⚠ :
- Les sticks au repos valent 0x80. C'est un choix : une vraie manette varie.
- Une commande non documentée reçoit une réponse de sondage en mode normal, et des zéros en mode configuration.
- Un masque 0x4f qui donne un nombre impair d'octets est complété d'un octet nul. Les sources ne donnent que des masques pairs.
- Moteurs :
  - le petit moteur ne tourne que pour la valeur FF ;
  - le gros moteur reçoit la valeur.
- À la mise sous tension, la manette est en numérique et non verrouillée. Le jeu la passe lui-même en analogique.

**Pourquoi ce n'est pas de l'émulation** :
- aucune instruction IOP n'est exécutée ;
- les registres SIO2 et le DMA de l'IOP ne sont pas reproduits.

La logique de PADMAN est réécrite en C. La manette est un périphérique **externe** à la console, décrit par son protocole public. Les entrées de l'hôte la nourriront plus tard (DEC-025).

Ce dialogue est conservé, au lieu de fabriquer directement la trame stable, parce que le jeu observe ses étapes :
- les états, le nombre de VBLANK jusqu'à l'état stable ;
- les tables de modes et d'actionneurs ;
- le passage en analogique, le mode pression.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `ds2` | réponses de la DualShock 2 à chaque commande, contre les tables ci-dessus : numérique, analogique, pression, masque impair, mode configuration, 0x44 (verrou, erreur, remise du masque), 0x4d, 0x40, moteurs, manette absente | 323/323 |
| `iop`, scénario M (4 cas) | 5.12 : version, 0x14, `scePadInit`, 0x13, codes invalides, « Extend », redémarrage ; fautes pour la commande 0x0b, pour la commande 0x0d et pour une liaison sans le module | inclus ci-dessous |
| `iop`, scénario N (3 cas) | ouverture (hors limites, ports 0 et 1, réouverture) ; recherche complète en 13 VBLANK (champs de trame, parité, compteur) ; port vide (10 échecs puis recherche, état 0) ; `scePadSetMainMode` (refus, requête, nouvelle recherche, ID 0x73, sticks) ; `scePadSetActAlign` ; moteurs par les tampons DMA et la commande 7, budget de courant ; mode pression (12 × 0x40, ID 0x79, correction des pressions et son ordre) ; modèle sans bit 1, absence de mode configuration (état 2) ; emplacement 1 sans multitap ; `scePadInit` avec des ports ouverts (faute) ; manette laissée en analogique (retour au numérique à la première recherche) | 1563/1563 au total |
| `game-boot` (ISO) | SLPS-25174 : voir ci-dessous | frontière figée |

Mutations, jalon 5.12 : 15 erreurs volontaires, **15/15 détectées**.

Mutations, jalon 5.13 : 62 erreurs volontaires dans `ps2_ds2.c` et `ps2_iop_pad.c`.
- Au premier passage, 49 ont été détectées. Les tests ont été complétés pour 7 survivants : arrondi de l'ID, verrou, emplacements sans multitap, retour au numérique, ordre des pressions, modèle, FINDCTP1.
- **56/62 sont détectées.** Les 6 restantes sont équivalentes avec une DualShock 2, ou inatteignables :
  - masque initial toujours remis par 0x44 ;
  - longueur d'identifiant 0 sans effet, car la copie est bornée par la réponse ;
  - limite à 4 modes, alors que la manette en a 2 ;
  - contrôle 0x5a de 0x41, toujours satisfait ;
  - requête refusée hors interrogation : les commandes l'ont déjà vérifié ;
  - effacement « données prêtes » déjà fait par le démarrage du fil.

## Le jeu (SLPS-25174)
Le jeu lie les deux serveurs, lit la version, appelle `scePadInit`, puis ouvre les ports 0 et 1 : les deux ouvertures sont acceptées, avec l'état 5 et l'activité « interrogation ». Il s'arrête ensuite **hors du pilote de manettes**, avant le premier VBLANK vu par PADMAN, dans sa propre routine de démarrage DMA (0x14f4..) : `address fault at pc=0014f5b0 addr=10009080`. Cette routine écrit les registres génériques du canal VIF1 (canal 1), dont +0x80 (SADR), non pris en charge pour ce canal (ISSUE-051).

Le chemin que le jeu suivra après le premier VBLANK est connu par l'analyse de son code (0x14ff20) :
1. il détecte la manette numérique ;
2. il appelle `scePadSetMainMode(1, 0)` ;
3. il lit les actionneurs, puis appelle `scePadSetActAlign` [0, 1, FF…] ;
4. il passe en mode pression, puis lit les données.

Le scénario N couvre ce chemin, mais le jeu ne l'a pas encore parcouru.

## MTAPMAN (Budokai 3, DEC-187)

Serveur 0x80000900, version 0x310, chargé avant PADMAN ; un bloc de 0x80 octets envoyé à chaque VBLANK ; aucun multitap annoncé. PADMAN répond toujours la version 0x403 (Budokai 1), alors que Budokai 2 et 3 livrent 0x405 et 0x421 ⚠ : sans conséquence vue.
