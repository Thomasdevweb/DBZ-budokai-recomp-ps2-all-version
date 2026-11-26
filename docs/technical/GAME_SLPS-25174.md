# Rapport d'analyse préliminaire — SLPS-25174

Statut : analyse manuelle exploratoire, **confirmée le 2026-11-22 par `ps2-analyze`** (test `real-iso`, mêmes valeurs).
Date : 2026-11-22.

## Identification

| Champ | Valeur | Source |
|---|---|---|
| Fichier | `Dragon Ball Z (Japan).iso` | fourni par l'utilisateur |
| Taille | 4 698 767 360 octets (2 294 320 secteurs de 2048) | PVD ISO 9660, cohérent avec la taille du fichier |
| SHA-1 | `c5a931ae970967c073be2659eb0046113b7f8c41` | `sha1sum` |
| SHA-256 | `9ca06c05b30f98e9d97ead5c77b1ec85cc9e43b82aa44197a886b36ff5a8c025` | `ps2-analyze --sha256`, identique à `sha256sum` |
| Système | `PLAYSTATION` (identifiant système du PVD) | PVD |
| Exécutable de boot | `cdrom0:\SLPS_251.74;1` | `SYSTEM.CNF` |
| Version disque | `VER = 1.01` | `SYSTEM.CNF` |
| Région / vidéo | Japon (préfixe SLPS), `VMODE = NTSC` | `SYSTEM.CNF` |
| Jeu (probable) | Dragon Ball Z (« Budokai » au Japon), Bandai / Dimps, 2003 | numéro de série ; non vérifié contre une base de référence (Redump) |

Le hash n'a pas été comparé à Redump : l'intégrité « conforme au pressage » n'est donc **pas** établie, seulement la cohérence structurelle.

## Système de fichiers (ISO 9660, 20 fichiers, ~1,42 Go de données)

| Fichier | Taille | Rôle (hypothèse argumentée) |
|---|---|---|
| `SYSTEM.CNF` | 57 o | configuration de boot |
| `CACHE.LST` | 35 o | liste des archives : `/usr/data_jp.afs`, `/usr/adx_jp.afs` |
| `SLPS_251.74` | 2,49 Mo | exécutable EE (ELF) |
| `MODULES/*.IRX` (14) | 0,6 Mo | modules IOP : `CRI_ADXI`, `LIBSD`, `MODHSYN`, `MODMIDI`, `MODSESQ`, `MODSEIN`, `AMSOUND`, `PADMAN`, `MCMAN`, `USBD`, `USBKB`, … |
| `MODULES/IOPRP243.IMG` | 253 Ko | image de remplacement du noyau IOP (Sony) |
| `USR/DATA_JP.AFS` | 854 Mo | archive AFS (CRI), 2572 entrées, sans table de noms |
| `USR/ADX_JP.AFS` | 567 Mo | archive AFS, 1531 entrées, audio CRI ADX |

Le reste de l'image (~3,2 Go) n'est référencé par aucun fichier (remplissage).

## Exécutable `SLPS_251.74`

- ELF32 little-endian, `EM_MIPS`, flags `0x20924000` (machine 5900 = R5900, ABI eabi64).
- Point d'entrée `0x00100008`. Un seul segment chargé : `0x00100000`, 0x25FA80 octets sur fichier, 0x50FB00 en mémoire (BSS ~2,9 Mo).
- **Aucun symbole** (`.symtab` vide). Les fonctions devront être découvertes par analyse.
- Chaînes de diagnostic présentes : noms de fichiers source (`title.c`, `menu.c`, `tournament.c`, `story_save.c`, …) et messages des bibliothèques Sony (`sceGsSyncPath`, `libpad`, `libmc`, `sceSdRemoteInit`, `sceCd…`). Utile pour nommer des fonctions par référence croisée.
- Aucune chaîne Sofdec/MWSFD trouvée : pas d'indice de vidéos FMV CRI (à confirmer).

### Mélange d'instructions (heuristique grossière)
Comptage par opcode sur tout le segment (code **et** données confondus, donc surestimé) : ~19 600 `JAL`, ~20 600 COP1 (FPU), ~17 400 MMI (SIMD 128 bits EE), ~19 300 `LQ/SQ`, ~2 650 COP2 (VU0 en mode macro), ~1 080 `LQC2/SQC2`, ~300 `SYSCALL`. ~325 mots ressemblant à une commande VIF `MPG` (envoi de microprogrammes VU) : indice fort de microcode VU embarqué.

### Preuve qu'un désassembleur MIPS générique ne suffit pas
`llvm-objdump --triple=mips64el` décode le mot `0x7c400000` à `0x100018` comme `ext` (MIPS32r2). Sur l'EE, l'opcode `0x1F` est `SQ` (store 128 bits) : l'instruction est `sq $zero, 0($v0)` (boucle de mise à zéro du BSS). Sur l'ensemble du segment, ~70 000 mots ne sont pas décodés par LLVM. **Un décodeur R5900 propre est nécessaire.**

## Archives AFS

Format AFS (CRI) : en-tête `AFS\0`, nombre d'entrées, table (offset, taille). Toutes les entrées sont dans les bornes.

`DATA_JP.AFS` — signatures des premiers octets (formats propriétaires Dimps, à étudier) :

| Signature | Nb | Hypothèse |
|---|---|---|
| `#AMT` | 939 | textures ? |
| `#AMO` | 399 | modèles/objets ? |
| `IECS` (`IECSsreV…`) | 328 | banques son Sony (format HD/BD/SQ), en-tête « SCEI » inversé |
| `#AMM` | 197 | mouvements/animations ? |
| `#SPX` | 192 | ? |
| `#AMB`, `#AMA`, `#AMP`, `#BCM`, `#BFC`, `#BSK` | 25–158 | ? |
| vide / zéros | 164 | entrées vides ou format sans signature |

Les hypothèses sur `#AM*` ne reposent que sur le nom et devront être confirmées par l'analyse du code de chargement.

`ADX_JP.AFS` — 1473 entrées commencent par `80 00 00 20` : en-tête CRI ADX (format ADPCM documenté publiquement). Musiques et voix.

## Conséquences pour le projet
1. Jeu « mono-ELF » sans overlay détecté (à confirmer : aucune signature ELF parmi les premières signatures AFS).
2. Pile logicielle standard Sony (libgraph/libdma/libpad/libmc/libsd) + middleware CRI ADX : services à réimplémenter bien identifiés.
3. Usage important du SIMD EE (MMI), de VU0 macro et très probablement de microcode VU1 : le rendu 3D ne pourra pas être reconstruit sans traiter les VU.
