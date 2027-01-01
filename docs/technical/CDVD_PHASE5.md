# Jalon 5.19 — Commandes disque natives et ordre des blocs du recompilateur

Date : 2026-11-23. Plateforme : Linux x86-64. Décision : DEC-031.

| Partie | Statut |
|---|---|
| `sceCdStatus` (S-command 0x0c) → 0x0a, « pause » ⚠ | **Testé** (`iop` scénario G, `game-boot`) |
| `sceCdReadClock` (S-command 1) : date de départ fixe + temps invité (jalon 5.31, DEC-045) | **Testé** (`iop` scénario G, `game-boot` avec START pressé, mutations 14/14) |
| `sceCdSearchFile` avec la requête de 0x128 octets du jeu (en plus de celle de 292 octets) | **Testé** (`iop` scénario G, `game-boot`) |
| N-command 14 : `sceCdDiskReady` → 2 (prêt) | **Testé** (`iop` scénario G, `game-boot`) |
| N-command 1 : `sceCdRead`, secteurs de 2 048 octets, copie directe dans la mémoire EE | **Testé** (`iop` scénarios G et G2, `game-boot`) |
| `sceCdRead` en secteurs de 2 328 ou 2 340 octets, délais du lecteur, erreurs de lecture | **Non commencé** : la requête est refusée avec une faute qui dit pourquoi |
| Recompilateur : le bloc d'entrée est toujours émis en premier (ISSUE-057) | **Testé** (`unit`, `game-boot`) |

Rien n'est vérifié sur console.

## Sources
- Le code de libcdvd lié au jeu, recompilé et lu :
  - 0x10ca38 : N-command 14, sans donnée envoyée, réponse de 4 octets ;
  - 0x10d2f0 (`sceCdRead`) : il appelle d'abord la N-command 14 et renonce à lire si elle répond 6. Il remplit ensuite la requête de 0x18 octets à 0x316980, puis appelle la N-command 1 sans attente, avec une fonction de fin (0x10c2f8) ;
  - 0x10c2f8 : la fonction de fin. Elle copie `size1` octets d'un bloc de 0x90 octets vers `dest1`, puis `size2` vers `dest2`, et libère la commande.
- Pour la numérotation des N-commands (1 = lecture, 14 = disque prêt), les sources de libcdvd de ps2sdk ont été lues comme documentation, sans rien en copier ⚠. Le jeu la confirme : il ne teste que la valeur 6 (« pas prêt »).

## Modèle
- **Requête `sceCdRead`** :
  - +0 : LSN ;
  - +4 : nombre de secteurs ;
  - +8 : tampon EE ;
  - +0xc : mode (essais, rotation, format des secteurs) ;
  - +0x10 : adresse EE du bloc de 0x90 octets ;
  - +0x14 : adresse EE d'un mot que l'EE met à 0.
- **Lecture.** Les secteurs sont lus dans l'image par `ps2_disc` et écrits directement dans le tampon EE, quel que soit son alignement. Les tailles de début et de fin du bloc de 0x90 octets sont donc 0, et la fonction de fin du jeu ne copie rien. Le mot +0x14 n'est pas écrit : le jeu ne le relit jamais ⚠.
- **Délais.** La lecture se termine tout de suite et la réponse part au point d'événement suivant ⚠. Le lecteur n'est pas modélisé (DEC-031).
- **Refus (faute IOP avec la raison) :**
  - format de secteur autre que 2 048 octets ;
  - aucun secteur, ou plus que la mémoire EE ;
  - secteurs hors de l'image ;
  - pas de disque.
- **Comptes visibles** : `cd_reads`, `cd_read_sectors` et les N-commands par numéro. Le runner les affiche sur la ligne `runner: cdvd`.
- **Ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et le lecteur n'est pas reproduit. Le service est réécrit en C et lit l'image avec `ps2_disc`.

## Bogue du recompilateur (ISSUE-057)
- **Symptôme.** Après les premières lectures, le jeu tournait sans fin sur des images noires. Il n'avait lu que `CACHE.LST`.
- **Cause.** Un thread CRI (0x123978) finit par `j 0x101820`, le talon d'`ExitDeleteThread`. Ce talon n'est appelé par aucun `jal` : l'analyse l'a donc rangé comme un bloc de la fonction, placé sous son entrée.
  - Le lifter suivait l'ordre des adresses, et le C commençait donc par ce talon. Le thread se terminait 3 cycles après son démarrage.
  - Le flux de fichiers CRI (ADXF) attendait alors indéfiniment.
  - 47 des 4 536 fonctions du jeu avaient un bloc sous leur entrée et commençaient au mauvais endroit.
- **Correction.**
  - `engine/ir/lift.cpp` traduit le bloc d'entrée d'abord, puis les autres par adresse.
  - `ir::verify` refuse désormais une fonction qui ne commence pas par l'étiquette de son entrée.
- **Comment il a été trouvé.** Le runner peut désormais :
  - s'arrêter à une VBLANK donnée (`PS2_RUNNER_VBLANKS`) ;
  - afficher l'état des threads ;
  - lire des mots de la mémoire invitée (`PS2_RUNNER_PEEK=adresse,...`).
  
  Une trace temporaire des appels système de threads a ensuite montré la fin immédiate du thread 3.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `iop` scénario G | `sceCdStatus`, `sceCdGetError`, recherche (deux formats), N-command 14, `sceCdRead` de 2 secteurs vers un tampon non aligné : octets lus, rien d'écrit autour, tailles du bloc à 0, octets du bloc et mot +0x14 intacts, compteurs ; format de 2 340 octets refusé | réussi |
| `iop` scénario G2 | `sceCdRead` refusé : 0 secteur, secteurs hors de l'image, pas de disque ; aucun compteur ne bouge | réussi (1 807 vérifications pour `iop`) |
| `unit` | fonction dont un bloc (talon d'appel système atteint par `j`) est sous l'entrée : l'IR et le C commencent par l'entrée ; le vérificateur refuse l'ordre inverse | réussi (67 tests) |
| `game-boot` | nouvelle frontière figée (ci-dessous) | réussi |

Suite complète avec l'ISO : 19/19.

Mutations (`ps2_iop.c`, `lift.cpp`, `ir.cpp`) : 17/17 détectées, 15 par `iop` et 2 par `unit`.

## Le jeu (SLPS-25174)
- Avant la correction de la recherche, la première image rendue (Vulkan, VBLANK 60) était l'écran d'erreur de lecture du jeu. La cause : trois `sceCdSearchFile` envoyés avec un nom vide, faute de connaître le format de 0x128 octets.
- Maintenant :
  - les trois recherches trouvent leur fichier ;
  - `CACHE.LST` est lu, puis 20 autres requêtes, soit 97 secteurs ;
  - le pilote ADX échange 116 transferts avec l'EE ;
  - les threads CRI tournent (121 commutations) ;
  - la boucle principale (0x155640) fait une image par VBLANK, avec un paquet GS et une primitive. L'écran reste noir.
- Au bout de 64 VBLANK, le jeu s'arrête sur la fonction 0x17 d'AMSOUND, pas encore écrite (ISSUE-058).
- Pendant le redémarrage de l'IOP, le jeu interroge SMFLG en boucle : 1,8 million de `sceSifGetReg` en 0,1 s de temps invité. C'est le comportement attendu.

## Jalon 5.31 — horloge de la console (S-command 1)
Date : 2026-11-25. Décision : DEC-045 (choix de l'utilisateur : « Fixed date »).

- **Le jeu** : la libcdvd du jeu (0x10d6d8, chaînes « Libcdvd call Clock read 1 / 2 ») appelle le serveur 0x80000593, fonction 1. Elle n'envoie aucune donnée, demande 16 octets de réponse, recopie les 8 octets situés à +4 dans l'horloge de l'appelant et rend le mot +0. Trois appelants (0x1fbe7c, 0x21f2b8, 0x237ff8) ignorent le résultat et gardent l'horloge, l'un d'eux dans une variable globale (gp − 0x7490).
- **Format** (`sceCdCLOCK`, d'après ps2sdk lu comme documentation ⚠) : stat, seconde, minute, heure, octet de remplissage, jour, mois, année, en BCD ; année = 2000 + aa.
- **Réponse native** :
  - résultat 1, stat 0 ;
  - date = date de départ fixe + secondes de temps invité. Par défaut, la date de départ est le 2003-01-01 12:00:00, choix de ce projet ⚠ (`PS2_IOP_CLOCK_DEFAULT_EPOCH`, modifiable par `Ps2Iop.clock_epoch`).
  - Une exécution est donc identique à chaque fois, et l'heure avance avec le jeu : une horloge figée pourrait bloquer un jeu qui attend le changement de seconde.
  - Le reste de la réponse est mis à zéro.
- **Tests** : `iop` scénario G.
  - L'oracle est indépendant : l'algorithme `civil_from_days` de H. Hinnant, différent de la boucle du runtime.
  - Dates testées : date par défaut, 29 février 2004, fins d'années, 2068, 2099, 2100 (non bissextile, mars, 31 décembre) et 2101.
  - Le temps invité est avancé de 3 s.
  - La réponse entière est réécrite.
- **Mutations** : 14/14 détectées. Le premier passage en laissait survivre 4 : le temps invité, les règles du siècle et le remplissage. Les tests ont été complétés.
- **Le jeu (SLPS-25174)**, avec START pressé à 1 300 VBLANK : il lit l'horloge une fois, puis s'arrête sur sa première écriture du registre MADR du canal DMA 9 (vers le scratchpad, 0x1000d410), par sa routine DMA générique (0x14f598) : `address fault at pc=0014f598 addr=1000d410` (ISSUE-075). 1 438 VBLANK. Depuis le jalon 5.32 (DEC-047), ce canal est réécrit et le jeu va jusqu'à 2 771 VBLANK (ISSUE-076).

## Bibliothèque disque de Budokai 2 et 3 (DEC-187)

Serveur « disque prêt » 0x8000059c, recherche de fichier par une demande de 0x12c octets, chemins avec séparateurs doublés (`\\USR\...`). Test `iop`.
