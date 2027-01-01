# Phase 5 — graphismes : chemin de données GS, rendu, textures (jalons 5.1 à 5.4)

Date : 2026-11-22. Plateforme : Linux x86-64. Statut des jalons 5.1 à 5.4 : **Testé** contre les règles des manuels GS et EE (et, pour les organisations mémoire 16/8/4 bits et Z, contre une description publique de rétro-ingénierie, voir 5.3), sur lavapipe et sur une NVIDIA RTX 5060. **Rien n'est vérifié sur console.**

## Découpage de la phase 5
| Jalon | Contenu | Critère | Statut |
|---|---|---|---|
| 5.1 | DMA canal 2, FIFO GIF, paquets GIF, registres GS, file de sommets, mémoire locale (PSMCT32/24), transferts, lecture PCRTC | homebrew 2D : image transférée par DMA puis affichée, identique à l'oracle hôte | **Testé** |
| 5.2 | Rendu Vulkan des primitives (sprites, triangles plats et Gouraud, Z, alpha, scissor) et fenêtre SDL3 | homebrew 2D avec primitives affichées correctement, comparées à des attentes calculées d'après les règles du GS | **Testé** (voir ci-dessous) |
| 5.3 | Textures : tous les PSM, CLUT, TEXA, TEX0/TEX1/TEX2, CLAMP, filtrage, UV et STQ | homebrew texturé identique à la référence | **Testé** (voir ci-dessous) |
| 5.4 | VIF1, PATH2 (DIRECT), microprogrammes VU1 recompilés, XGKICK (PATH1), commande VU1 (`cfc2`/`ctc2` vi28/vi29) | homebrew 3D simple | **Testé** (`VU1_PHASE5.md`) |
| 5.5 | VSync et interruptions natives (INTC, gestionnaires du noyau), threads du noyau EE, horloge invitée | attente VSync d'un homebrew, puis initialisation graphique de SLPS-25174 | homebrew : **Testé** ; jeu : **En développement**. Grâce au jalon 5.6, le jeu atteint son initialisation graphique (`SetGsCrt`, `GsPutIMR`), puis franchit `sceGsResetPath` (jalon 5.7) et s'arrête sur la liaison au serveur audio CRI ADX (`KERNEL_PHASE5.md`, `SIF_PHASE5.md`) |
| 5.6 | SIF et IOP natifs : commandes, RPC, redémarrage IOP, loadfile, tas IOP, cdvdfsv (sans lecture), accès au disque | SLPS-25174 franchit son initialisation SIF/IOP | **Testé** (`SIF_PHASE5.md`) |
| 5.7 | Registres VIF1 et FIFO VIF1 en accès mémoire | SLPS-25174 franchit `sceGsResetPath` | **Testé** (`VU1_PHASE5.md`). Le jeu s'arrête ensuite sur le serveur audio CRI ADX (ISSUE-044) |
| 5.8 | Pilote son CRI ADX côté IOP, natif (DEC-020) | SLPS-25174 franchit l'initialisation CRI ADX | **Testé** pour le protocole (`CRI_ADX_PHASE5.md`) ; sortie PSM non écrite (ISSUE-045). Le jeu s'arrête ensuite sur le serveur 0x11 d'AMSOUND (ISSUE-046) |
| 5.9 | Pilote AMSOUND côté IOP, natif : serveur 0x11 et initialisation (DEC-021) | SLPS-25174 franchit la liaison à AMSOUND | **Testé** pour le serveur et `amInitModules` (`AMSOUND_PHASE5.md`) ; 33 fonctions non commencées. Le jeu s'arrête ensuite sur le serveur 0x80000701 de SDRDRV (ISSUE-047) |
| 5.10 | Pilote SDR côté IOP, natif : serveur 0x80000701, démarrage et aiguillage (DEC-022) | SLPS-25174 franchit la liaison à SDRDRV | **Testé** (`SDR_PHASE5.md`) ; 22 services LIBSD non commencés. Le jeu s'arrête ensuite sur le serveur 0x80000400 de MCSERV (ISSUE-048) |
| 5.11 | Serveur de cartes mémoire MCSERV côté IOP, natif : initialisation et test de port (DEC-023) | SLPS-25174 franchit la liaison à MCSERV | **Testé** (`MC_PHASE5.md`) ; 16 fonctions d'accès et stockage non commencés. Le jeu s'arrête ensuite sur le serveur 0x80000100 de PADMAN (ISSUE-049) |
| 5.12 | Pilote de manettes PADMAN côté IOP, natif : version, `scePadInit`, commande 0x14, codes invalides (DEC-024) | SLPS-25174 franchit la liaison et l'initialisation de PADMAN | **Testé** (`PAD_PHASE5.md`) ; `scePadPortOpen` bloqué (modèle de manette à décider), autres commandes non commencées. Le jeu s'arrête sur `scePadPortOpen` (ISSUE-050) |
| 5.13 | DualShock 2 (DEC-025) et logique native de PADMAN : `scePadPortOpen`, boucle VBLANK, recherche, interrogation, trames, `scePadSetMainMode`, moteurs, `scePadSetActAlign`, mode pression | SLPS-25174 ouvre ses deux ports | **Testé** (`PAD_PHASE5.md`, tests `ds2` et `iop` scénario N, mutations 56/62 et 6 équivalentes) ; entrées de l'hôte non branchées (ISSUE-052). Le jeu s'arrête dans sa routine DMA, sur +0x80 du canal VIF1 (ISSUE-051) |
| 5.14 | File DMA du jeu : +0x80 du canal VIF1 accepté sans effet (DEC-026) ; alignement de DIRECT avec TTE corrigé | SLPS-25174 lance ses deux transferts VIF1 (1 paquet GS) | **Testé** (`VU1_PHASE5.md`, `vu`, mutations 6/6). Le jeu s'arrête sur la fonction 3 d'AMSOUND (ISSUE-053) |
| 5.15 | Entrées de l'hôte vers la DualShock 2 : table de correspondance, manettes et clavier SDL3, vibrations, rappel par VBLANK de PADMAN (DEC-027) | entrée de l'hôte présente dans la trame PADMAN du même VBLANK | **Testé** (`INPUT_PHASE5.md`, `input`, `host-input` avec une manette virtuelle, `iop`, mutations 24/24) ; clavier seulement avec une fenêtre au premier plan (ISSUE-054) ; le jeu n'a pas encore lu d'entrée |
| 5.16 | Présentation en direct : image PCRTC à chaque VBLANK invité, cadence 59,94 / 50 Hz sans rattrapage, fermeture = arrêt `PS2_FAULT_STOP` (DEC-028) | `vsync` affiché en direct en au moins 33 périodes, image finale identique | **Testé** (`LIVE_PHASE5.md`, `live`, `kernel`, `homebrew-selftest`, mutations 14/14) ; pilote offscreen seulement ; le jeu montre 6 trames noires |
| 5.17 | Fonctions 3 et 0x22 d'AMSOUND, `iFlushCache`, gestionnaire VBLANK du jeu trouvé par l'analyse (DEC-029) | le jeu dépasse AMSOUND | **Testé** (`AMSOUND_PHASE5.md`, `iop`, `kernel`, `unit`, mutations 18/20, 2 équivalentes). Le GS reçoit 6 paquets (une image de 516 qwords, 4 primitives) ; arrêt sur le minuteur EE 0 (ISSUE-055) |
| 5.18 | Minuteurs EE natifs (DEC-030) | le jeu dépasse son minuteur 0 | **Testé** (`TIMER_PHASE5.md`, `timer`, `vsync`, mutations 26/26) ; 14 paquets GS, 9 primitives ; arrêt sur cdvdfsv, fonction 12 (ISSUE-056) |
| 5.19 | Commandes disque natives, bloc d'entrée en premier dans le recompilateur (DEC-031) | le jeu lit ses fichiers | **Testé** (`CDVD_PHASE5.md`, `iop`, `unit`, mutations 17/17) ; 21 lectures (97 secteurs), 64 VBLANK, images noires ; arrêt sur AMSOUND, fonction 0x17 (ISSUE-058) |
| 5.20 | Banques AMSOUND : fonctions 0x17 à 0x1b, mémoire SPU2 native, tic de 240 Hz rejoué à la demande (DEC-032) | le jeu dépasse la fonction 0x17 | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J2, mutations 24/24) ; banque 0 chargée (5 transferts), 23 lectures (112 secteurs), 71 VBLANK, images noires ; arrêt sur AMSOUND, fonction 4 (ISSUE-060) |
| 5.21 | Séquences d'effets AMSOUND : fonctions 4 et 5 (DEC-033) | le jeu dépasse la fonction 4 | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 16/17, 1 équivalente) ; groupe 0 chargé, 30 lectures (505 secteurs), 94 VBLANK, images noires ; arrêt sur AMSOUND, fonction 0x1d (ISSUE-062) |
| 5.22 | Volume général d'AMSOUND : fonction 0x1d (DEC-034) | le jeu dépasse la fonction 0x1d | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 5/5) ; 94 VBLANK, images noires ; arrêt sur la carte mémoire, MCSERV fonction 1 (ISSUE-063, décision de l'utilisateur attendue) |
| 5.23 | Cartes mémoire en image brute de 8 Mo, `sceMcGetInfo` (DEC-035) | le jeu dépasse la fonction 1 de MCSERV | **Testé** (`MC_PHASE5.md`, test `mcard` 386, `iop` scénario L, mutations 28/34 puis 3 manques couverts, 6 équivalentes) ; 176 VBLANK, images noires ; arrêt sur `sceMcGetDir`, MCSERV fonction 0x0d (ISSUE-064) |
| 5.24 | Répertoires des cartes mémoire, `sceMcGetDir` (DEC-036) | le jeu dépasse la fonction 0x0d de MCSERV | **Testé** (`MC_PHASE5.md`, `mcard` 494, `iop` scénario L, mutations 35/39, 4 équivalentes) ; pas de sauvegarde (−4) ; **logos BANDAI et Dimps affichés** (moitié basse unie, ISSUE-023) ; 1 141 VBLANK ; arrêt sur AMSOUND 0x21 `amSoundOff` (ISSUE-067) |
| 5.25 | Lecture du PCRTC en mode entrelacé « frame » (DEC-037) ; script `scripts/play_game.py` (fenêtre en direct, clavier et manette) | image du jeu entière | **Testé** (`gs`, mutations 4/4) ; logos BANDAI et Dimps en plein écran ; le jeu tourne environ 3 fois moins vite que le temps réel (ISSUE-068) |
| 5.26 | Coupure des notes d'AMSOUND, `amSoundOff` (DEC-038) | le jeu dépasse la fonction 0x21 d'AMSOUND | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 9/9) ; les 16 ports coupés ; arrêt sur AMSOUND 0x14 `amMidiStopSq` (ISSUE-069), toujours 1 141 VBLANK |
| 5.27 | Arrêt des séquences MIDI d'AMSOUND, `amMidiStopSq` (DEC-040) | le jeu dépasse la fonction 0x14 d'AMSOUND | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 12/12) ; 1 150 VBLANK, premiers enregistrements ADX ; arrêt sur `PSM_Start`, sortie son CRI ADX (ISSUE-045) |
| 5.28 | Sortie son PSM de CRI ADX, premier son du jeu (DEC-041) | le jeu dépasse `PSM_Start` et produit du son | **Testé** (`CRI_ADX_PHASE5.md`, `iop-cri` 615 vérifications, `audio`, mutations 19/22, 3 équivalentes) ; plus aucune faute avant 1 500 VBLANK (`game-boot` arrêté là), musique ADX dans le WAV ; écoute humaine à faire ⚠ |
| 5.29 | Volume des ports HSYN d'AMSOUND, `amHsynSetVolume` (DEC-043) ; appuis scriptés `PS2_RUNNER_PRESS` | le jeu dépasse la fonction 0x1f quand on appuie sur START | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 11/12, 1 équivalente) ; avec START à 1 300 VBLANK, arrêt sur la fonction 8 `amSesqStopSq` après 1 401 VBLANK (ISSUE-073) |
| 5.30 | Arrêt des séquences d'effets d'AMSOUND, `amSesqStopSq` (DEC-044) | le jeu dépasse la fonction 8 quand on appuie sur START | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 17/17) ; avec START à 1 300 VBLANK, arrêt sur la fonction 1 de cdvdfsv (horloge, ISSUE-074) après 1 438 VBLANK |
| 5.31 | Horloge de la console, `sceCdReadClock` : date de départ fixe + temps invité (DEC-045) | le jeu dépasse la lecture de l'horloge | **Testé** (`CDVD_PHASE5.md`, `iop` scénario G, mutations 14/14) ; avec START à 1 300 VBLANK, arrêtait sur le canal DMA 9 (scratchpad, ISSUE-075) après 1 438 VBLANK |
| 5.32 | DMA du scratchpad, canaux 8 (depuis) et 9 (vers) : copies synchrones RAM ↔ scratchpad en mode normal (DEC-047) | le jeu dépasse sa première copie vers le scratchpad | **Testé** (`gs`, fonction `spr_dma` ; mutations 31/31 après ajout de tests) ; avec START à 1 300 VBLANK, 1 279 copies vers le scratchpad (163 712 quadwords), arrêt sur la fonction 0x0f d'AMSOUND (note d'effet SEIN, ISSUE-076) après 2 771 VBLANK |
| 5.33 | Notes d'effet SEIN d'AMSOUND, `amSeinNoteOn` (fonction 0x0f, DEC-048) | le jeu dépasse sa première note d'effet | **Testé** (`AMSOUND_PHASE5.md`, `iop` scénario J3, mutations 20/21, 1 équivalente) ; avec START à 1 300 VBLANK, 5 notes, puis arrêtait après 2 779 VBLANK sur l'écriture de VIF1_STAT (ISSUE-078) |
| 5.34 | Sens de la FIFO VIF1 : VIF1_STAT.FDR accepté en écriture et rendu en lecture (DEC-049) | le jeu dépasse sa remise de FDR | **Testé** (`vu`, `vif_regs`, mutations 11/11 après ajout d'un test) ; avec START à 1 300 VBLANK, FDR mis puis effacé autour d'une lecture du GS, non faite avant 5.35 (ISSUE-079), puis arrêt après 2 780 VBLANK sur la fonction 0x0a d'AMSOUND (ISSUE-080) |
| 5.35 | Lecture de la mémoire du GS par l'EE : TRXDIR = 1 (`ps2_gs_trx_read`, tous formats) et canal 1 « vers la mémoire » avec FDR = 1 (DEC-050) | le jeu reçoit les pixels qu'il demande | **Testé** (`gs` `transfers_read` : 270 allers-retours aléatoires hôte → local → hôte identiques sur 9 formats, ordre explicite, remplissage ; `vu` : copie, FDR à 0 refusé, QWC trop grand, chaîne refusée, faute hors RAM ; mutations 18/18, 2 opérations redondantes retirées) ; avec START, le jeu lit 32 pixels de profondeur, résultats identiques avec et sans fils ; `pipe` `readback` : 40 lectures avec et sans fils identiques, TSan propre, mutation de la synchro détectée |

## Principe (DEC-004, niveau A)
- **Ce que reçoit le module :** le flux GIF est une suite de **données** (valeurs de registres, coordonnées, octets d'image). Le module ne décode ni n'exécute aucune instruction invitée.
- **Ce que fait le module :**
  - il tient l'état des registres du GS ;
  - il assemble les sommets en primitives et les transmet à un rappel `prim`, qui sera le moteur de rendu ;
  - il exécute les transferts d'image dans une mémoire locale de 4 Mio, avec l'organisation des pixels du GS.
- **Point d'honnêteté :** cela reproduit la sémantique d'un composant matériel, comme un pilote qui traduit une API vers Vulkan. Ce n'est pas un interpréteur de code.
- **Le DMA :** c'est la seule partie qui « parcourt » des structures en mémoire invitée : la chaîne de DMAtags. Ce sont aussi des données, lues avec des bornes vérifiées.

## Composants
| Fichier | Rôle |
|---|---|
| `engine/graphics/ps2_gs.{h,c}` | flux GIF (PACKED, REGLIST, IMAGE, EOP, PRE, NREG = 0 → 16, tags répartis sur plusieurs envois), registres généraux, file de sommets, transferts, registres privilégiés, lecture PCRTC |
| `engine/runtime/ps2_hw.{h,c}` | registres matériels EE : DMA canal 2 (modes normal et chaîne), D_CTRL/D_STAT, GIF_CTRL/MODE/STAT, FIFO GIF `0x10006000`, registres privilégiés GS `0x12000000`, crochets `io_store`/`io_load` |
| `engine/runtime/ps2_kernel.c` | ajout du service 2 `SetGsCrt` : le mode vidéo est enregistré, sans autre effet |
| `engine/runtime/ps2_runtime.h` | nouveau crochet `io_load` (lectures de registres) et pointeur `hw` |

## Sémantique retenue (⚠ = à confirmer)
- **Mémoire locale PSMCT32/24 :**
  - une page fait 64×32 pixels (8 Kio) ; un bloc 8×8 pixels contient 4 colonnes de 8×2 pixels ;
  - tables de blocs et de colonnes du manuel GS ;
  - les adresses bouclent à 4 Mio ⚠ ;
  - les coordonnées de transfert bouclent à 2048 ⚠ (le dépassement est compté).
- **PSMCT24 :** 3 octets par pixel côté hôte. Les bits 24..31 de la mémoire locale sont conservés ⚠ (partagés avec PSMT8H/4HL/4HH).
- **Transferts :**
  - hôte → local par IMAGE ou HWREG ;
  - local → local exécuté immédiatement, sens DIR = 0 uniquement ;
  - local → hôte non pris en charge (compté).
- **File de sommets :**
  - XYZ2/XYZF2 dessinent, XYZ3/XYZF3 complètent sans dessiner ;
  - un bandeau prend chaque nouveau sommet avec les deux précédents, un éventail garde le premier ;
  - une écriture de PRIM vide la file ;
  - PRMODECONT.AC choisit PRIM ou PRMODE pour les attributs ;
  - le contexte (CTXT) sélectionne FRAME/ZBUF/TEST/ALPHA/TEX0/… _1 ou _2, copiés dans chaque primitive.
- **PACKED :**
  - RGBAQ prend le Q du dernier ST en mode PACKED ;
  - le bit ADC (bit 111) fait de XYZ2/XYZF2 un XYZ3/XYZF3 ;
  - PRE n'agit qu'en mode PACKED ⚠ ;
  - FLG = 3 se comporte comme IMAGE.
- **REGLIST :** quand le nombre de registres est impair, la dernière moitié de quadword est du remplissage. A+D et les descripteurs réservés ne produisent rien (compté).
- **DMA canal 2 :**
  - le transfert est exécuté en entier au moment où STR est écrit, puis le canal se lit comme terminé ; CIS2 passe à 1 dans D_STAT ⚠ (pas de durée simulée) ;
  - mode chaîne : refe, cnt, next, ref, refs (sans contrôle de stall), call (pile de 2 adresses), ret, end ; IRQ + TIE arrête la chaîne ; CHCR.TAG est mis à jour ;
  - un QWC non nul en mode chaîne est envoyé d'abord ⚠ ;
  - l'adresse est en RAM physique, ou dans le scratchpad si le bit 31 est à 1 ; hors limites → faute `address` ;
  - au-delà de 2²⁴ quadwords, le transfert est arrêté (compté) ;
  - le mode entrelacé et le sens « vers la mémoire » sont refusés (comptés) ; depuis le jalon 5.35, le canal 1 « vers la mémoire » en mode normal avec VIF1_STAT.FDR = 1 copie les données d'une lecture du GS (DEC-050).
- **D_CTRL.DMAE :** vaut 1 au départ (état laissé par le noyau au démarrage ⚠).
- **Registres privilégiés :**
  - accès 64 bits, ou deux moitiés de 32 bits : basse puis haute ⚠ ;
  - CSR : SIGNAL/FINISH positionnent des événements, effacés en écrivant 1 ; RESET réinitialise le flux GIF et les transferts ⚠ ; FIFO lue « vide », REV/ID = 0 ⚠ ;
  - SIGNAL/LABEL mettent à jour SIGLBLID avec leur masque.
- **Lecture PCRTC :**
  - largeur = (DW + 1)/(MAGH + 1), hauteur = (DH + 1)/(MAGV + 1) ;
  - DBX/DBY donnent l'origine dans le framebuffer ;
  - formats PSMCT32/24 seulement ;
  - si les deux circuits sont actifs, seul le circuit 1 est montré : la fusion PMODE n'est pas modélisée (compté) ⚠ ;
  - l'entrelacement n'est pas pris en compte ⚠.
- **Sans support → compteur :** toute valeur non prise en charge incrémente un compteur `unsupported`, que le runner affiche. Rien n'est approché en silence.

## Tests
### `ctest -R gs` (`tests/gs/test_gs.c`)
Les valeurs attendues sont écrites d'après les règles des manuels, pas produites par le code testé. 219 vérifications, 0 échec.
- **Organisation de la mémoire :** adresses de pixels précis (colonnes, blocs, pages, base) et bijection d'une page entière.
- **Transferts :**
  - CT32 d'un rectangle décalé dans un tampon de largeur 2, et aucune écriture en dehors ;
  - copie local → local ;
  - CT24 avec octet haut conservé ;
  - HWREG ;
  - refus de local → hôte et de PSMCT16, et données IMAGE sans transfert actif.
- **PACKED :** conversions ST/RGBAQ (Q)/XYZF2/XYZ2/UV, PRE, ADC.
- **Expansion des primitives :** bandeau, éventail, bandeau de lignes, sprite ; XYZ3 sans dessin ; remise à zéro par PRIM ; PRIM = 7 compté.
- **Contexte :** contexte 2, PRMODECONT/PRMODE.
- **Découpage du flux :** REGLIST impair, REGLIST sur plusieurs boucles (l'index de descripteur revient à 0 au milieu d'un quadword), NLOOP = 0 avec EOP, deux paquets dans un même envoi, NREG = 0, envoi quadword par quadword, registres indéfinis.
- **Affichage :** PCRTC (MAGH, DBX/DBY, FBP/FBW), tampon trop petit, fusion comptée, PSM refusé ; CSR, SIGNAL et LABEL.
- **DMA :**
  - mode normal (MADR, QWC, STR, CIS2) ;
  - chaîne complète cnt → next → ref → call → cnt → ret → refe ;
  - deux `call` imbriqués (chaque `ret` revient à son appelant), puis débordement de la pile d'adresses ;
  - IRQ + TIE puis reprise ; source dans le scratchpad ;
  - chaîne qui boucle sur elle-même, arrêtée par la limite ;
  - adresse hors RAM → faute ; modes refusés ;
  - FIFO GIF par `sq`, moitiés 32 bits des registres privilégiés ;
  - registre inconnu → faute.
- **Robustesse :** flux aléatoires, transferts et lectures PCRTC avec des registres aléatoires, sous ASan/UBSan.

### `ctest -R homebrew-selftest` (`tests/homebrew/gs2d.c`)
- **Ce que fait le programme :** il calcule une image 256×224, appelle `SetGsCrt`, réinitialise le GS, construit une chaîne DMA (cnt : A+D BITBLTBUF/TRXPOS/TRXREG/TRXDIR + tag IMAGE ; ref : l'image ; end : sprite + FINISH), puis exécute `FlushCache`. Il lance le canal 2, attend STR puis FINISH comme un programme console, et programme PMODE, DISPFB1 et DISPLAY1 avec des écritures 32 bits.
- **Ce qui est comparé :** l'image lue sur le PCRTC du programme recompilé doit être identique octet pour octet au PPM que le même source écrit quand il est compilé pour l'hôte. Il faut aussi exactement 1 primitive, 0 cas non pris en charge et un code de sortie 0.
- **Résultat :** -O0, -O1, -O2, -Os, -O3 : image identique (172 047 octets), 2 paquets, 14 336 quadwords d'image, 0 cas non pris en charge.

### Mutations (11/11 détectées)
| Mutation | Unitaires | Homebrew |
|---|---|---|
| table des blocs PSMCT32 | détectée | non |
| octet haut de PSMCT24 écrasé | détectée | non |
| bandeau traité comme un éventail | détectée | non |
| fin de REGLIST au retour de l'index | détectée (test ajouté après un premier passage manqué) | non |
| bit ADC ignoré | détectée | non |
| facteur MAGH | détectée | détectée |
| Q de PACKED RGBAQ | détectée | non |
| position du champ PRIM de PRE | détectée | détectée |
| tag suivant d'un `ref` | détectée | détectée (le programme attend FINISH indéfiniment : arrêt après 60 s) |
| pile d'adresses de `ret` | détectée (test ajouté après un premier passage manqué) | non |
| adresse des données de `refe` | détectée | non |

### Limites des tests
- **Organisation des pixels :** l'envoi et la lecture utilisent la même fonction d'adresse. Le homebrew ne détecte donc pas une erreur dans les tables de blocs ou de colonnes. Seuls les tests unitaires la contrôlent, et ils reprennent les tables du manuel telles que je les ai retranscrites, sans référence externe (DEC-006).
- **Primitives :** elles ne sont que comptées et vérifiées dans leur structure. Le rendu viendra au jalon 5.2.

## Jalon 5.2 — rendu Vulkan (`engine/graphics/ps2_vk.{h,cpp}`, `shaders/gs_draw.{vert,frag}`)
### Conception
- **Source de vérité :** la mémoire locale du GS reste l'unique référence. Au vidage (`flush`) :
  1. le CPU recopie le rectangle touché par les primitives en attente, en ordre linéaire, dans deux images de stockage `r32ui` 2048×2048 (framebuffer et Z) ;
  2. le GPU dessine ;
  3. le rectangle est relu et réécrit avec l'organisation des pixels du GS.
- **Quand on vide :** l'affichage (PCRTC) et les transferts déclenchent un vidage par le crochet `flush` de `ps2_gs` ; ils voient donc toujours les pixels dessinés, dans l'ordre. Un changement de cible (FRAME ou ZBUF) vide aussi ce qui est en attente.
- **Pipeline pixel exact :** le fragment shader applique les règles du GS en arithmétique entière, dans l'ordre :
  - scissor (bornes incluses) ;
  - test alpha (8 comparaisons, AFAIL KEEP / FB_ONLY / ZB_ONLY / RGB_ONLY) ;
  - test alpha de destination (DATE/DATM) ;
  - test Z (NEVER / ALWAYS / GEQUAL / GREATER, Z32 et Z24, ZMSK) ;
  - mélange `((A − B) × C >> 7) + D` avec les 81 sélections, FIX et PABE ;
  - COLCLAMP (saturation ou masque), FBA, FBMSK bit à bit ; PSMCT24 conserve les bits 24..31.

  Le mélange fixe de Vulkan ne peut pas reproduire `>> 7` exactement ; c'est pourquoi tout passe par le shader.
- **Ordre :** avec l'interlock de pixels ordonné (`VK_EXT_fragment_shader_interlock`, DEC-042), tout le shader s'exécute dans la section critique et l'appareil ordonne les fragments d'un même pixel selon l'ordre des primitives : un vidage est un seul dessin. Sans cette extension, une primitive qui chevauche la boîte d'une primitive du groupe courant ouvre un nouveau groupe, séparé du précédent par une barrière mémoire. Les primitives disjointes sont dessinées en un seul appel. La boîte vaut `[ceil(min), ceil(max) − 1]`, c'est-à-dire exactement les échantillons qu'une primitive peut couvrir avec la règle top-left.
- **Coordonnées :**
  - les coordonnées 12.4 diminuées de XYOFFSET sont décalées de +0,5 pixel : le GS échantillonne le pixel (x, y) au point entier (x, y) ⚠, Vulkan au centre (x + 0,5) ;
  - la conversion est exacte en flottant ;
  - même règle de remplissage top-left ⚠.
- **Attributs :**
  - un sprite prend la couleur et le Z du 2ᵉ sommet ; un triangle plat ceux du 3ᵉ sommet (sommet de déclenchement) ⚠ ;
  - en Gouraud, la couleur est interpolée en flottant puis arrondie au plus proche ⚠ (écart ≤ 1 avec l'interpolation exacte) ;
  - un Z constant est transmis exactement ; un Z variable est interpolé en flottant 32 bits, donc approché au-delà de 2²⁴ ⚠ ;
  - en PSMCT24, l'alpha de destination est lu comme 0x80 ⚠.
- **Z :** le tampon Z utilise la largeur FBW de FRAME ⚠ et, depuis le jalon 5.3, l'organisation PSMZ32 (le mot entier est déplacé ; en Z24 le shader conserve les bits 24 à 31).
- **Non pris en charge, compté :**
  - primitive ignorée : texture de PSM non défini ou TW/TH > 10, points, lignes, autres formats de framebuffer, Z16 ;
  - niveaux de mipmap > 0 (le niveau 0 est utilisé) ;
  - attribut ignoré : brouillard, antialiasing, tramage (DTHE).
- **Performance :** non optimisée (vidage synchrone, aller-retour CPU à chaque vidage). Phase 11.

### Fenêtre (`engine/platform/ps2_window.{h,c}`, SDL3)
- **Ce qu'elle affiche :** l'image lue sur le PCRTC, dans le plus grand rectangle 4:3 centré de la fenêtre, avec un agrandissement au plus proche voisin. Les proportions ne sont jamais déformées.
- **Comment :** l'image est envoyée depuis le CPU, puisqu'elle est déjà en mémoire locale après le vidage. Un swapchain Vulkan direct viendra quand les images resteront sur le GPU.
- **Pour voir un programme :** le runner construit avec `-DPS2_RUNNER_WINDOW` ouvre l'image finale dans une fenêtre, que l'on ferme avec Échap.

### Tests
- **`ctest -R gs-vulkan` (`tests/gs/test_render.c`, renommé avec DEC-056)**, sur lavapipe avec la couche de validation ; `PS2_VK_HARDWARE=1` utilise le GPU. Résultats identiques sur lavapipe et sur la RTX 5060 : 40 vérifications, 0 échec, 0 message de validation.
  - **Couverture :** sprites entiers, fractionnaires et inversés ; scissor ; XYOFFSET.
  - **Triangles :** 300 triangles aléatoires, dont la moitié sur la grille entière (beaucoup d'égalités), comparés pixel par pixel à une référence par fonctions d'arêtes entières avec règle top-left : 300/300 identiques.
  - **Bandeau :** chaque pixel est couvert exactement une fois (mélange additif).
  - **Ombrage :** triangle plat (couleur du dernier sommet) ; sprite ; Gouraud sur 16 270 pixels, écart maximal 1.
  - **Mélange :** 65 536 pixels couvrant les 81 sélections A/B/C/D avec COLCLAMP, PABE et FBA aléatoires sur un fond aléatoire : 0 différence avec la formule.
  - **Tests de pixel :** test alpha (8 comparaisons × 4 AFAIL, effets sur le framebuffer et sur Z) ; tests Z en Z32 et Z24 ; ZMSK ; DATE/DATM ; FBMSK ; PSMCT24.
  - **Ordre :** 10 sprites additifs superposés ; 64 couches pleines superposées ; primitives disjointes regroupées en un seul appel ; contexte 2.
  - **Vidages :** un transfert ou une lecture PCRTC voit les pixels dessinés avant lui.
  - **Refus :** comptage des primitives ignorées.
- **`ctest -R window`** : calcul du rectangle 4:3 vérifié exactement ; affichage par le pilote SDL `offscreen`, sans écran (24 vérifications).
- **`ctest -R homebrew-selftest`, programme `gs2d_draw.c` :**
  - le homebrew décrit une scène (fond, sprites, sprite fractionnaire, sprite translucide `Cs·As + Cd·(1 − As)`, bande additive, triangles, triangle translucide, sprite limité par le scissor) et l'envoie en un paquet GIF par DMA ;
  - le même source, compilé pour l'hôte, dessine la scène avec une référence indépendante ;
  - de -O0 à -O3 : image identique octet pour octet, 9 primitives dessinées en 6 groupes, 0 cas non pris en charge, 0 erreur Vulkan, 0 message de validation.
  - Image produite sur la RTX 5060 : `docs/technical/images/gs2d_draw.png`, agrandie ×3 (le PNG n'est pas corrigé en 4:3).

### Mutations (12/12 détectées, après ajout de tests)
- **Détectées dès le premier passage (10) :**
  - décalage `>> 7` remplacé par une division ;
  - seuil PABE ;
  - alpha avec RGB_ONLY ;
  - DATE inversé ;
  - GEQUAL traité comme GREATER ;
  - alpha de destination en CT24 ;
  - scissor exclusif ;
  - décalage d'un demi-pixel supprimé ;
  - boîte englobante trop étroite ;
  - vidage absent avant un transfert.
- **Manquées au premier passage, puis détectées (2) :**
  - **Couleur plate prise sur le premier sommet :** test de triangle plat ajouté.
  - **Barrière entre groupes supprimée :** test de 64 couches ajouté. La mutation est détectée sur la RTX 5060 (course réelle), mais **pas sur lavapipe**, qui traite les fragments dans l'ordre ; la couche de validation ne la signale pas non plus. Le test sur GPU (`PS2_VK_HARDWARE=1`) est donc nécessaire pour ce point.

### Limites
- **Choix non vérifiés sur console :** les règles d'échantillonnage, de remplissage, d'arrondi Gouraud et de sommet « plat » sont celles décrites ci-dessus (⚠).
- **Références sans rapport avec le GS réel :** la référence du test et celle du homebrew reprennent ces mêmes règles. Elles prouvent que le rendu Vulkan les applique exactement, pas qu'elles correspondent au GS réel.
- **Fuites mémoire :** la détection de fuites d'ASan est désactivée pour `gs-vulkan` et `window`. Les fuites signalées venaient des threads du pilote lavapipe et des bibliothèques de SDL, dans des modules déchargés à la sortie : on ne peut pas les attribuer au projet.

## Jalon 5.3 — textures

### Source des organisations mémoire
- **PSMCT32/24 :** manuel GS (jalon 5.1).
- **PSMCT16/16S, PSMT8, PSMT4, PSMZ32/24/16/16S, CLUT en CSM1 :** le manuel GS n'a pas pu être consulté (copies en ligne inaccessibles). Les tables viennent d'une description publique de rétro-ingénierie du « swizzling » du GS (gist de TellowKrinkle, `https://gist.github.com/TellowKrinkle/bd6c6e1735cf5e03110ec57ddeea43a9`). Elles concordent avec mes connaissances pour CT32 et CT16, mais **ne sont pas une source primaire** ⚠ (ISSUE-028).
- Chaque table de colonnes est une permutation (vérifié) ; chaque page de chaque format est une bijection sur ses 8 Kio (test).

### Organisation (`ps2_gs_read_pixel` / `ps2_gs_write_pixel` / `ps2_gs_word`)
| Format | Page | Bloc | Colonne | Pages par ligne |
|---|---|---|---|---|
| CT32/24, Z32/24, T8H, T4HL, T4HH | 64×32 | 8×8 | 8×2 | TBW |
| CT16/16S, Z16/16S | 64×64 | 16×8 | 16×2 | TBW |
| T8 | 128×64 | 16×16 | 16×4 | TBW / 2 ⚠ |
| T4 | 128×128 | 32×16 | 32×4 | TBW / 2 ⚠ |

- Bloc = 256 octets, page = 32 blocs pour tous les formats ; adresse repliée à 4 Mio.
- Demi-mot 0 = moitié basse d'un mot ; T4 : quartet bas d'abord ⚠ ; T8H = bits 24..31, T4HL = 24..27, T4HH = 28..31 d'un mot CT32 (les autres bits sont conservés).
- **Transferts hôte → local :** tous les formats, flux de bits petit-boutiste (taille de pixel 32, 24, 16, 8 ou 4). **Local → local :** tous les formats, même PSM source et destination (sinon compté `PS2_GSU_PSM`).
- **Lecture PCRTC :** CT32, CT24, CT16, CT16S (composantes 5 bits décalées de 3, bits bas à 0 ⚠).

### CLUT (`ps2_gs.c`)
- **Tampon CLUT :** 512 demi-mots dans l'état du GS. Une entrée CT32 i est rangée en deux moitiés, `clut[i]` et `clut[256 + i]`.
- **Chargement :** à l'écriture de TEX0 (ou de TEX2, qui remplace les champs PSM et CLUT de TEX0) avec un PSM indexé, selon CLD :
  - 0 : rien ; 1 : chargement ; 2/3 : chargement et mémorisation de CBP0/CBP1 ; 4/5 : chargement seulement si CBP diffère de CBP0/CBP1 ;
  - 6/7 (réservés) et CSM2 : comptés (`PS2_GSU_CLD`, `PS2_GSU_CSM2`), CLUT inchangée.
- **Disposition CSM1 ⚠ :** T8 = 16×16 avec les bits 3 et 4 de l'index échangés ; T4 = 8×2 ; lue à CBP avec une largeur de 64 pixels ⚠ ; rangée à partir de l'entrée CSA × 16 (aussi pour T8 ⚠ ; les jeux utilisent CSA = 0 en T8).
- **Vidage :** le chargement vide le renderer seulement si le dessin en attente peut écrire la source de la CLUT (crochet `writes`, DEC-042). Sinon, chaque primitive en attente garde la version de la CLUT qu'elle a vue (`Prim.clut` dans le shader). Sans le crochet, on vide avant chaque chargement, comme avant.

### Échantillonnage (`gs_draw.frag`)
- **Lecture :** le shader lit une copie de la mémoire locale (SSBO de 4 Mio) et des versions de la CLUT, prise au début du vidage. Seules les pages de 8 Kio que les textures en attente peuvent lire sont recopiées (DEC-042). La plage tient compte de REGION_CLAMP/REGION_REPEAT et de la géométrie de page de chaque format. Les fonctions d'adresse GLSL utilisent les mêmes tables, générées depuis `ps2_gs.c`.
- **Couleur :**
  - CT32 tel quel ;
  - CT24 : alpha TA0, ou 0 si AEM = 1 et RGB = 0 ;
  - 16 bits : alpha TA1 si le bit 15 vaut 1, sinon TA0, ou 0 si AEM = 1 et RGB = 0 ;
  - formats indexés : passage par la CLUT (CT32, ou 16 bits étendu de la même façon) ;
  - formats Z lus comme CT32/24/16.
- **Fonction de texture (TFX, TCC) :** MODULATE `Ct·Cf >> 7`, DECAL, HIGHLIGHT et HIGHLIGHT2 (`+ Af`). Résultats saturés à 255 ⚠. Elle s'applique avant le test alpha et le mélange.
- **Coordonnées :**
  - UV (FST = 1) : interpolation linéaire à l'écran ;
  - STQ : S, T et Q interpolés linéairement, puis S/Q et T/Q par pixel (correction de perspective du GS) ;
  - **sprite en UV : calcul entier exact**, `U0 + floor((16·X − X0)(U1 − U0)/(X1 − X0))` en 1/16 de texel. L'interpolation flottante n'est pas exacte (la mutation qui la rétablit est détectée) ;
  - sprite en STQ : S du sommet de cet x, T du sommet de cet y, Q du dernier sommet ⚠.
- **Répétition (CLAMP) :** REPEAT, CLAMP, REGION_CLAMP, REGION_REPEAT `(u & MINU) | MAXU`, sur la coordonnée entière de chaque texel lu.
- **Filtrage :**
  - LOD = K si LCM = 1 ou en UV ⚠, sinon `log2(1/|Q|)·2^L + K` ; MMAG si LOD ≤ 0 ⚠, sinon MMIN ;
  - plus proche : `floor(u)` ;
  - bilinéaire : centres des texels à +0,5, poids sur 4 bits de fraction, somme `>> 8` sans arrondi ⚠ ;
  - mipmaps : niveau 0 seulement, compté `PS2_VKU_MIPMAP` si MXL > 0 avec un filtre mipmap.
- **Rendu vers texture :** si les blocs d'une texture (estimation par lignes de pages entières) recouvrent ceux que les primitives en attente écrivent (frame ou Z), le renderer vide d'abord.

### Tests
- **`ctest -R gs` (372 vérifications) :**
  - bijection de chaque page (8 formats) ;
  - 25 positions calculées à la main depuis les tables (premier mot et bit modifiés) ;
  - champs partiels T8H/4HL/4HH et Z24 ;
  - transfert hôte → local dans les 13 formats, relu par `read_pixel` ;
  - ordre des quartets T4 vérifié à la main ;
  - local → local en T8 entre deux largeurs ; refus de deux PSM différents ;
  - lecture PCRTC en CT16 ;
  - CLUT : permutation T8 (index 8 → (0, 1), 16 → (8, 0)), moitiés CT32, CLD 0/1/2/4/5, CSA en T4/CT16, TEX2, CSM2 et CLD réservé, vidage avant chargement.
- **`ctest -R gs-vulkan` (51 vérifications, identiques sur lavapipe et sur la RTX 5060, 0 message de validation) :** le texel attendu est décodé en C (`read_pixel` et `clut_entry`), indépendamment du code GLSL.
  - **Formats :** 16 combinaisons format/CLUT (CT32, CT24, CT16, CT16S, T8 avec CLUT CT32/CT16/CT16S, T4 avec CSA 3 et 17, T8H, T4HL, T4HH, Z32, Z24, Z16, Z16S), textures de 256×256 sur plusieurs pages, sprite DECAL 1:1 : toutes identiques.
  - **TFX × TCC :** 8 192 pixels, 0 différence. **Répétition :** 4 modes, 9 216 pixels, 0 différence. **Bilinéaire :** agrandissement ×2,5 avec départ fractionnaire, 1 600 pixels, 0 différence.
  - **Triangles UV et STQ (80 triangles aléatoires) :** texture « coordonnées » (le texel (u, v) contient u et v). Aucun texel faux ; quelques pixels décalés d'un texel, et seulement à moins de 1/32 de texel d'une frontière (interpolation flottante).
  - **Sprite STQ exact, CLUT rechargée entre deux primitives, rendu vers texture** (deux vidages, texture à jour).
- **`ctest -R homebrew-selftest`, programme `gs2d_tex.c` :**
  - le programme calcule quatre textures (CT32 32×32 ; T8 16×16 avec CLUT CT32 rangée en CSM1 ; T4 32×16 avec CLUT CT16 ; CT16 16×16), les envoie par transferts IMAGE dans un seul paquet DMA, puis dessine 9 sprites (DECAL, MODULATE ×2, HIGHLIGHT, TCC = 0, les quatre modes de répétition, échelles non entières, alpha TEXA mélangé, mélange additif) ;
  - la référence hôte calcule la scène directement depuis les définitions des textures, sans organisation mémoire ;
  - de -O0 à -O3 : image identique octet pour octet, 0 cas non pris en charge, 0 erreur ni message de validation ; identique aussi sur la RTX 5060 ;
  - une CLUT rangée sans échange des bits 3/4 donne une image différente (contrôle de sensibilité) ;
  - image : `docs/technical/images/gs2d_tex.png` (RTX 5060, ×3).

### Mutations (36/36 détectées, après ajout de tests)
- **Shader et renderer (22), contre `ps2-vk-tests textures` :**
  - tables : entrée de colonne T8, ordre des quartets T4, tables de blocs Z16S et CT16S, pages par ligne en T8 et T4, hauteur de page 16 bits ;
  - couleur : AEM ignoré (16 et 24 bits), TA1 pris pour TA0, CSA ignoré, moitié haute de la CLUT mal placée ;
  - TFX : `>> 8`, alpha HIGHLIGHT, TCC ignoré ;
  - répétition : REGION_REPEAT inversé, REGION_CLAMP traité comme CLAMP ;
  - filtrage : demi-texel bilinéaire absent, bilinéaire jamais utilisé ;
  - coordonnées : STQ sans division, calcul exact des sprites désactivé, coins de sprite STQ inversés ;
  - mémoire : vidage de rendu vers texture absent, copie de la mémoire locale absente.
- **GS (13), contre `ps2-gs-tests` :** permutation T8 absente, CLUT T4 en 16×1, CSA ignoré, CLD 4 toujours, CLD 2 sans mémorisation, vidage absent avant chargement, TEX2 recopié entier, quartet haut d'abord, décalage T8H, table Z32 = CT32, ordre des demi-mots, lecture PCRTC 16 bits sans décalage, refus local → local supprimé.
- **Manquées au premier passage, puis détectées (3) :**
  - pages par ligne en T8, puis en T4 : les textures de test tenaient dans une page ; elles font maintenant 256×256 ;
  - coins de sprite STQ : seul le chemin UV exact était testé ; test de sprite STQ ajouté.

### Limites
- **Règles non vérifiées sur console (⚠, ISSUE-029) :** poids et arrondi bilinéaires, LOD en UV, saturation TFX, CSA en T8, largeur de lecture de la CLUT, TBW impair en T8/T4, Q des sprites STQ.
- **Tests sans valeur sur ce point :** le homebrew envoie et relit avec les mêmes tables ; il ne peut donc pas détecter une erreur de table (ISSUE-022/028). Seuls les tests unitaires, avec leurs valeurs calculées à la main depuis la source citée, les contrôlent.
- **Non modélisés, comptés :** mipmaps (niveaux > 0), CSM2, local → hôte, local → local entre formats différents.
- **Performance (ISSUE-031) :** copie de 4 Mio à chaque vidage qui contient une texture ; vidage à chaque chargement de CLUT.

## Jalon 5.4 — VIF1, VU1, XGKICK
Décrit dans `VU1_PHASE5.md`, avec la décision DEC-017.
- **Ce qui est fait :**
  - les microprogrammes VU1 sont recompilés statiquement en C ;
  - VIF1 (MPG, UNPACK, DIRECT, MSCAL) est décodé comme un flux de données ;
  - le DMA canal 1 et XGKICK vers le GIF sont en place.
- **Résultats :**
  - homebrew 3D `gs3d` identique à sa référence de -O0 à -O3 ;
  - 92 images du jeu recompilées sans refus ;
  - 18/18 mutations détectées.

## Jalon 5.32 — DMA du scratchpad (canaux 8 et 9)

- **Registres** (manuel EE) : canal 8 (scratchpad → RAM) 0x1000d000 CHCR, +0x10 MADR, +0x20 QWC, +0x80 SADR ; canal 9 (RAM → scratchpad) 0x1000d400 CHCR, +0x10 MADR, +0x20 QWC, +0x30 TADR, +0x80 SADR. Masques : MADR et TADR alignés sur 16 octets, QWC sur 16 bits, SADR dans 0..0x3ff0.
- **Usage du jeu** (analyse statique, DEC-047) : file DMA générique `0x14f320`/`0x14f4c0`, enveloppes `0x14f260` (canal 9) et `0x14f2c0` (canal 8), mode normal seulement ; fin attendue par interruption DMAC.
- **Transfert** (`start_spr`, `ps2_hw.c`) : exécuté en entier quand STR est écrit (et D_CTRL.DMAE à 1). Le sens vient du canal, pas de CHCR.DIR. Chaque quadword est contrôlé côté RAM (faute `address`) ; SADR se replie à 16 Kio ⚠. Ensuite MADR et SADR avancent, QWC = 0, STR = 0, CIS8/CIS9 = 1.
- **Refusés (comptés `PS2_HWU_DMA_SPR`, rien n'est copié)** : mode chaîne, mode entrelacé, MADR avec le bit 31.
- **Tests** (`gs`, `spr_dma`) : copie vers le scratchpad avec repli de SADR, copie depuis le scratchpad par KSEG1 avec DIR ignoré, source inchangée, octets voisins intacts, relecture et masques des registres, CHCR sans STR, DMAE à 0, modes refusés, faute hors RAM avec son adresse. Mutations : 31/31 détectées (5 survivants corrigés par des tests : sens de copie, STR, masque SADR, relectures QWC et CHCR).
- **Diagnostic** : ligne `runner: spr dma from_spr=transferts/quadwords to_spr=…`, affichée seulement si un des canaux a servi.
- **Limites** : pas de durée de transfert ⚠ ; chaîne et entrelacé non écrits faute d'usage observé.
- **DEC-187, chaîne du canal 9 :** Budokai 2 et 3 y rassemblent les macroblocs de référence de leurs films (CHCR 0x105). QWC d'abord, puis les étiquettes refe, cnt, next, ref, refs, end, données à la suite dans le scratchpad. Toujours refusés : TTE, call, ret, chaîne du canal 8, entrelacé. Registres d'arrêt du DMAC D_ENABLER et D_ENABLEW : un canal lancé pendant l'arrêt part à sa levée.

## Dépendances du jalon 5.2 (installées le 2026-11-22, Linux)
| Composant | Version | Usage |
|---|---|---|
| SDL3 (`libsdl3-dev`) | 3.4.2 | fenêtre et surface Vulkan |
| Vulkan (en-têtes, chargeur) | 1.4.341 | rendu |
| glslang (`glslangValidator`) | 16.2.0 | GLSL → SPIR-V à la compilation |
| couches de validation Khronos, `vulkaninfo` | 1.4.341 | tests et diagnostic uniquement |

- **Pilotes détectés :** NVIDIA GeForce RTX 5060 (Vulkan 1.4.329) et lavapipe/llvmpipe (Vulkan 1.4.335, logiciel).
- **Vérification :** un programme jetable a compilé un shader de calcul en SPIR-V, l'a exécuté sur lavapipe sans écran avec validation, et l'a lié à SDL3. Résultat : 256/256 valeurs correctes, 0 message de validation.
- **Tests du rendu :** ils utiliseront lavapipe pour être reproductibles sans écran. Le pilote NVIDIA sert à l'affichage réel.
