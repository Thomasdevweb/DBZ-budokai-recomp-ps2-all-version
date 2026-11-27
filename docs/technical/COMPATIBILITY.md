# Matrice de compatibilité

Aucune compatibilité ne doit être annoncée sans test reproductible.

| Fonctionnalité | Windows x86-64 | Linux x86-64 | ARM64 | Preuve / notes |
|---|---|---|---|---|
| Analyse ISO | Non testé | Réussi | Non testé | `ps2-tests` 34 tests + test réel SLPS-25174, GCC 15, ASan/UBSan, 2026-11-22 |
| Extraction | Non testé | Partiel | Non testé | images synthétiques uniquement ; pas encore lancée sur l'ISO réelle |
| Désassemblage | Non testé | Réussi | Non testé | 56 tests + oracles LLVM et GNU mips:5900 + référence SLPS-25174, 2026-11-22 |
| Compilation native (EE : entier, 10 MMI, FPU COP1) | Non testé | Partiel | Non testé | 470 431 vérifications d'exécution ; 4 536 fonctions SLPS-25174 compilées sans avertissement (depuis 5.17), chacune commençant par son bloc d'entrée (5.19, ISSUE-057) ; 9 fonctions libc correctes sur 1000 entrées ; jeu non exécutable (FPU/VU/noyau absents), 2026-11-22 |
| Noyau EE natif (threads sur fibres, interruptions, VSync) | Partiel (test `kernel` réussi en CI, MinGW x86-64 et x86) | Partiel | Partiel (test `kernel` réussi en CI, Debian ARM64 et Windows ARM64) | test `kernel` (254 vérifications) + homebrew `vsync` de -O0 à -O3 ; SLPS-25174 s'arrête avant son init graphique, sur SIF (`game-boot`) ; 2026-11-22 |
| SIF/IOP natifs (commandes, RPC, redémarrage, loadfile, tas, cdvdfsv) | Non testé | Partiel | Non testé | test `iop` (1584 vérifications) ; SLPS-25174 franchit son initialisation SIF/IOP (`game-boot`) ; 2026-11-22 |
| Pilote CRI ADX côté IOP (DTX, SJ, SJX, IOPRNA, sortie PSM à 48 kHz) | Non testé | Partiel | Non testé | test `iop-cri` (615 vérifications, mutations 32/32 puis PSM 19/22, 3 équivalentes) ; SLPS-25174 joue sa musique ADX (`game-boot`, 1 500 VBLANK) ; 2026-11-23 |
| Sortie audio de l'hôte (`platform/ps2_audio`, SDL3 48 kHz S16 stéréo, file bornée à 200 ms) | Non testé | Testé (pilote SDL « dummy », test `audio`) | Non testé | aucune écoute humaine encore ⚠ ; 2026-11-23 |
| Pilote AMSOUND côté IOP (serveur 0x11, `amInitModules`, fonctions 3 et 0x22, banques 0x17 à 0x1b avec mémoire SPU2 native, séquences d'effets 4 et 5, volume général 0x1d, coupure des notes 0x21, arrêt MIDI 0x14, volume des ports 0x1f, arrêt des séquences d'effets 8, notes d'effet SEIN 0x0f, volume des groupes de séquences 9 et 0x0a, lancement des séquences d'effets 7 avec MODSESQ natif, bloc des données MIDI 0x11 ; 14 fonctions non commencées, aucun son) | Non testé | Partiel | Non testé | test `iop` scénarios J à J4 (5 732 vérifications pour `iop`), mutations 24/24 pour les banques, 16/17 pour les séquences (1 équivalente), 5/5 pour le volume et 9/9 pour la coupure, 12/12 pour l'arrêt MIDI, 58/60 pour MODSESQ et la fonction 7 (2 équivalentes), 16/16 pour la fonction 0x11 ; SLPS-25174 charge sa banque 0 et les séquences du groupe 0, règle son volume, coupe ses ports, arrête sa séquence MIDI et arrive à la sortie son de CRI ADX ; avec START pressé, il joue 253 séquences d'effets (`game-boot`) ; 2026-11-26 |
| Pilote SDR côté IOP (serveur 0x80000701, aiguillage ; 22 services LIBSD non commencés) | Non testé | Partiel | Non testé | test `iop` scénario K, mutations 15/15 ; SLPS-25174 franchit la liaison à SDRDRV (`game-boot`) ; 2026-11-22 |
| Serveur de cartes mémoire MCSERV (initialisation, test de port, `sceMcGetInfo`, `sceMcGetDir`, ouverture, création de répertoire, lecture, écriture, fermeture, `sceMcFlush`, `sceMcSeek`, `sceMcChdir`, `sceMcSetFileInfo`, `sceMcDelete`, `sceMcGetEntSpace` ; formatage non commencé) | Non testé | Partiel | Non testé | tests `iop` scénario L et `mcard` (fichiers : 639 vérifications) ; SLPS-25174 crée sa sauvegarde (répertoire, `icon.sys`, icône, données) puis la recharge ; image jamais relue par une vraie PS2 ⚠ ; 2026-11-26 |
| Résolution interne 1x à 4x et menu en jeu (DEC-064, rendu Vulkan) | Non testé | Testé (`gs-vulkan` sur llvmpipe et RTX 5060, jeu à 2x en 1 280 × 896, échelle 1 identique au bit près) | Non testé | menu sans test d'interaction automatique ; textures à la résolution du GS ; 2026-11-27 |
| Réglages d'affichage (taille de fenêtre, plein écran, filtres nearest / linear / sharp, mise à l'échelle entière, 4:3 toujours) | Non testé | Partiel | Non testé | test `window` (71 vérifications, pilote offscreen) ; image du jeu rendue avec chaque filtre ; plein écran non testé sur un vrai écran ⚠ ; 2026-11-26 |
| Lanceur et compilation du jeu sur la machine (`ps2-launcher`, `ps2-game` + bibliothèque du jeu, DEC-063, DEC-068) | Partiel (CI : paquet .zip, Zig fourni, bibliothèque d'une fonction compilée puis chargée depuis un dossier avec accent et le seul PATH du système ; jeu complet jamais lancé sous Windows ⚠, ISSUE-094) | Partiel | Non testé | tests `launcher` (99 vérifications) et `launcher-toolchain` ; compilation complète de SLPS-25174 par le lanceur en 60 s (GCC, 12 tâches) ; jeu lancé depuis l'interface (script, 900 VBLANK) ; bibliothèque identique à l'exécutable lié statiquement sur 3 000 VBLANK, avec GCC comme avec clang ; Zig vérifié par la CI sur une bibliothèque d'une fonction seulement ; Steam Deck jamais essayé ⚠ (ISSUE-092) ; 2026-11-26 |
| Images de carte mémoire de 8 Mo (format brut, ECC, formatage, contrôle, espace libre, fichiers de l'hôte) | Non testé | Partiel | Non testé | test `mcard` (386, table ECC comparée au MCMAN de l'ISO) ; stockage Windows non testé ; jamais comparé à une vraie carte ⚠ ; 2026-11-23 |
| Pilote de manettes PADMAN (version, `scePadInit`, ouverture de port, boucle VBLANK, trames, modes, moteurs, pression ; fermeture et autres commandes non commencées) | Non testé | Partiel | Non testé | test `iop` scénarios M et N, mutations 15/15 puis 56/62 (6 équivalentes) ; SLPS-25174 ouvre ses deux ports (`game-boot`) ; 2026-11-23 |
| DualShock 2 (description du protocole ; entrées de l'hôte non branchées) | Non testé | Partiel | Non testé | test `ds2` (323 vérifications) contre psx-spx et CuriousInventor ; pas de vraie manette ; 2026-11-23 |
| Graphismes | Non testé | Partiel | Non testé | SLPS-25174 : logos BANDAI et Dimps affichés par le rendu Vulkan (lavapipe) ; plein écran depuis DEC-037 ; ≈ 3 fois moins vite que le temps réel (ISSUE-068) ; 2026-11-23 |
| DMA du scratchpad (canaux 8 et 9, mode normal ; chaîne et entrelacé non commencés) | Non testé | Partiel | Non testé | test `gs` (`spr_dma`, mutations 31/31) ; SLPS-25174 fait 1 279 copies vers le scratchpad avec START pressé (`game-boot`) ; 2026-11-25 |
| Lecture de la mémoire du GS par l'EE (TRXDIR = 1, tous formats ; canal 1 vers la mémoire en mode normal) | Non testé | Partiel | Non testé | tests `gs` (`transfers_read`) et `vu`, mutations 18/18 ; SLPS-25174 lit 32 pixels de profondeur avec START pressé ; 2 lectures sortent de l'espace 2048 × 2048, sans effet sur le jeu, qui ignore ces données (ISSUE-083) (`game-boot`) ; 2026-11-26 |
| Audio : bruitages (MODHSYN et voix SPU2 natifs, DEC-065 ; réverbération, DEC-066) | Non testé | Testé (test `hsyn`, 884 vérifications ; jeu jusqu'au combat contre Raditz, 529 notes jouées sans échec) | Non testé | réverbération à 24 kHz supposée (jugée bonne à l'écoute par l'utilisateur), interpolation linéaire, MIDI muet (ISSUE-093) ; jugés bons à l'écoute par l'utilisateur ; 2026-11-27 |
| Manettes (entrées de l'hôte → DualShock 2 ; SDL3) | Non testé | Partiel | Non testé | tests `input` (1008) et `host-input` (31, manette virtuelle SDL 3.4.2) ; aucune manette physique testée ; clavier lu par la fenêtre en direct (DEC-028), non testé avec un vrai clavier ; 2026-11-23 |
| Lecture disque native (cdvdfsv : statut, recherche, disque prêt, `sceCdRead` 2 048 octets, horloge à date fixe) | Non testé | Partiel | Non testé | test `iop` scénarios G et G2 (1 807 vérifications pour `iop`) ; SLPS-25174 lit 97 secteurs de son ISO (`game-boot`) ; lectures instantanées ⚠ ; 2026-11-23 |
| Minuteurs EE (comptage, horloges, remise à zéro sur COMP) | Non testé | Partiel | Non testé | test `timer` (187) + `vsync` de -O0 à -O3 ; interruptions, porte et HOLD refusés ; 2026-11-23 |
| Présentation en direct (fenêtre SDL3, cadence) | Non testé | Partiel | Non testé | test `live` (45, pilote offscreen) + `vsync` en direct dans `homebrew-selftest` ; aucun bureau réel testé automatiquement ; 2026-11-23 |

Utiliser les états : Non testé, En cours, Réussi, Échec, Partiel.

## Compilation par la CI GitHub (DEC-055, 2026-11-26)

| Cible | Compilation | Tests (`ctest`, sans ISO) |
|---|---|---|
| Arch Linux x86-64 | Réussie | 22/22 (lavapipe, Mesa 26.3, interlock de pixels) |
| Debian x86-64 | Réussie | 22/22 (lavapipe, Mesa 25.0, barrières) |
| Debian x86 (32 bits, `-m32`) | Réussie | 17/17 (sans SDL3 ni Vulkan) |
| Debian ARM64 | Réussie | 22/22 (lavapipe, Mesa 25.0, barrières) |
| Windows x86-64 (MinGW GCC) | Réussie | 22/22 dont `gs-vulkan` ignoré (pas de pilote Vulkan sur le runner) |
| Windows x86 (MinGW GCC, 32 bits) | Réussie | 17/17 (sans SDL3 ni Vulkan) |
| Windows ARM64 (Clang) | Réussie | 22/22 dont `gs-vulkan` ignoré (pas de pilote Vulkan sur le runner) |

Résultats du run 45836348405 (2026-11-26), après la correction d'ISSUE-085. Depuis DEC-056, le test `gs-cpu` (rendu CPU) tourne sur toutes les cibles, Windows et 32 bits compris, et les images homebrew sont aussi dessinées par le CPU partout où `homebrew-selftest` tourne (clang et ld.lld requis) : le nombre de tests passe à 23 (18 sans SDL3 ni Vulkan). Le rendu Vulkan n'est exécuté par la CI que sous Linux ; sous Windows il est seulement compilé ⚠.

Les tests du jeu (`game-boot`, `vu-game`, `recomp-game-probe`) sont ignorés en CI : aucune ISO n'y est disponible. Le jeu n'a été exécuté que sous Linux x86-64.
| Paquet Linux x86-64 (.tar.gz, .deb, .rpm, DEC-067) | — | Partiel (CI : construit sur Ubuntu 20.04, glibc ≤ 2.31 mesurée, libstdc++ liée, .deb installé et `--check-toolchain` réussi dans `ubuntu:20.04`) | — | jamais essayé sur une vraie Ubuntu 21.04 ni un Steam Deck ⚠ ; 2026-11-27 |
| Paquet Windows x86-64 (.zip, DEC-068) | Partiel (CI : `Lancer.exe` + DLL fournies, page de code UTF-8 vérifiée) | — | — | x86 32 bits et ARM64 non empaquetés ; macOS non pris en charge (pas de Vulkan natif) ; 2026-11-27 |
