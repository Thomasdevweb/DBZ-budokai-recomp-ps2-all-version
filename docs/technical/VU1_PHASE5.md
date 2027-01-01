# Jalon 5.4 — VIF1, microprogrammes VU1 recompilés, XGKICK

Date : 2026-11-22. Plateforme : Linux x86-64. Statut : **Testé** contre les règles documentées (manuels EE/VU, ps2tek), un homebrew 3D auto-vérifié et le recensement du microcode de SLPS-25174. **Rien n'est vérifié sur console**, et le microcode du jeu n'a pas d'oracle (DEC-006) : il est recompilé, compilé et lancé, mais ses résultats ne sont pas vérifiés.

Décision : DEC-017 (recompilation statique par image, exécution synchrone).

## Chaîne
```text
ISO ─► ELF ─► ps2-vurecomp ─► vu1.c (une fonction C par image) ─► compilateur C
EE recompilé ─► DMA canal 1 ─► VIF1 ─┬─ MPG     → micro-mémoire (octets)
                                     ├─ UNPACK  → mémoire de données VU1
                                     ├─ DIRECT  → GIF (PATH2)
                                     └─ MSCAL   → choix de l'image par comparaison d'octets → fonction C
                                                   └─ XGKICK → GIF (PATH1) → GS
```
Aucune instruction VU n'est décodée à l'exécution. Un microprogramme absent des images recompilées est compté (`NO_IMAGE`) et n'est pas exécuté.

## Composants
| Fichier | Rôle |
|---|---|
| `engine/vu/vu_upper.def`, `vu_lower.def` | tables d'encodage (masque, valeur) des instructions hautes et basses |
| `engine/vu/vu_isa.{hpp,cpp}` | décodage d'une paire, champs, immédiats, forme texte |
| `engine/vu/vu_recomp.{hpp,cpp}` | recherche des images dans un exécutable, estimation des blocages, émission du C |
| `tools/ps2-vurecomp/` | outil : `ps2-vurecomp <iso|elf> --out vu1.c [--report r.json] [--list l.txt]` ou `--raw nom:adresse:fichier` |
| `tools/vuasm/vuasm.py` | assembleur des tests (mêmes tables) ; la syntaxe est celle de `--list` |
| `engine/runtime/ps2_vu1.{h,c}` | état VU1, aides en ligne utilisées par le code généré (FMAC, Q, clipping, mémoire), choix de l'image, XGKICK |
| `engine/runtime/ps2_vif.{h,c}` | décodage du flux VIF1 (données) : commandes, UNPACK, MPG, DIRECT, double tampon |
| `engine/runtime/ps2_hw.{h,c}` | DMA canal 1 (modes normal et chaîne, TTE), `cfc2`/`ctc2` vi28/vi29 |
| `engine/ir`, `lift.cpp`, `c_emitter.cpp` | `cfc2`/`ctc2` du code EE, limités à vi28 (FBRST) et vi29 (VPU-STAT) |

## Code généré
- Une fonction par image : une étiquette par paire, et un `switch` sur l'adresse de départ (MSCAL, `jr`, `jalr`).
- Pour chaque paire :
  - le coût est ajouté au compteur de cycles ;
  - l'instruction haute calcule dans un temporaire ;
  - la basse s'exécute ;
  - la haute écrit son résultat.
- Les branchements fixent `ctl`, puis passent par l'instruction de délai.
- Après le délai, le saut est un `goto`, et il décrémente un budget anti-boucle (`RUNAWAY`).
- Bit E : la paire suivante s'exécute, puis la fonction rend la main avec `TPC`. C'est ce que reprend `MSCNT`.
- Bits D/T : arrêt uniquement si DE1/TE1 est actif dans FBRST.

## Sémantique retenue (⚠ = à confirmer)
| Point | Règle | Source |
|---|---|---|
| Latence FMAC | 4 cycles par champ. Le blocage est estimé à la recompilation et repart de zéro à chaque début de bloc ⚠ | ps2tek |
| Q | visible 7 cycles après `div`/`sqrt`, 13 après `rsqrt`. Une lecture anticipée donne l'ancien Q (comptée dans `q_early`). `waitq` attend | ps2tek |
| Drapeaux de clipping | visibles 4 cycles après `clipw` (comptés dans `clip_early`) | ps2tek (drapeaux MAC) ⚠ par analogie |
| Branchement entier | lit la valeur écrite par la paire précédente ⚠ | ps2tek (latence entière 1) |
| Haute et basse sur le même champ | la haute gagne ⚠ | — |
| UNPACK 8 bits | par analogie avec 16 bits ⚠ ; V4-5 compté, données sautées | ps2tek (32/16 bits) |
| UNPACK V2/V3 | les composantes manquantes ne sont pas modifiées ⚠ | — |
| Double tampon | `MSCAL` : TOP = TOPS, puis DBF bascule ; `OFFSET` : DBF = 0, TOPS = BASE ⚠ ordre | manuel VIF |
| Masque, STMOD, CL ≠ WL, bit d'interruption | comptés, non modélisés | — |
| FBRST | écriture gardée `& 0x0f0f`, lecture 0. VPU-STAT : lecture 0 (VU1 toujours au repos, puisque synchrone) | — |

## Tests
### `ctest -R '^vu$'` (`tests/vu/test_vu.c`, 410 vérifications)
- Les programmes `tests/vu/*.vsm` sont assemblés par vuasm puis recompilés par ps2-vurecomp pendant la construction. Ce sont les mêmes outils que pour le jeu.
- Sections testées :
  - arith : FMAC, broadcast, ACC, ABS, FTOI/ITOF, MINI/MAX ;
  - intbr : entiers, branchements, délai, `bal`/`jr` ;
  - mem : LQ/SQ/ILW/ISW, post-incrément, bouclage d'adresse ;
  - latency : Q et clipping ;
  - timing : `rsqrt`, `waitq`, nombre de cycles exact avec blocage FMAC, `ibgez` sur 0x8000 ;
  - ebit : bit E et bit D selon FBRST ;
  - XGKICK et choix de l'image ;
  - UNPACK : formats, signe, TOPS, S diffusé ;
  - commandes VIF : MPG, double tampon, OFFSET, MSCAL/MSCALF/MSCNT, registres, DIRECT ;
  - cas comptés ;
  - DMA canal 1 : chaîne, TTE, `cfc2`/`ctc2`.

### `ctest -R homebrew-selftest` (`tests/homebrew/gs3d.c`, `gs3d.vsm`)
- Scène 3D en perspective : tunnel et boîte, 18 triangles, dont 2 doivent être éliminés.
- Côté EE : une seule chaîne DMA canal 1 avec le microprogramme (MPG), DIRECT, UNPACK et MSCAL.
- Côté VU1, pour chaque sommet :
  - transformation par la matrice ;
  - projection (`div`, `waitq`, `mulq`) ;
  - conversion `ftoi4` ;
  - élimination des triangles hors du volume de vue (`clipw` + `fcand` → bit ADC) ;
  - envoi par `XGKICK`.
- Toutes les valeurs sont des multiples de 1/4 avec w = 2 ou 4, donc tous les calculs VU sont exacts. Une référence hôte écrite d'après les règles du GS projette et rasterise la même scène.
- **Résultat :**
  - image affichée identique à la référence de -O0 à -O3 ;
  - 17 primitives tracées (fond et 16 triangles) ;
  - `images=1 runs=1 kicks=1`, 0 instruction refusée, `vu_unsupported=0 vif_unsupported=0`.

![gs3d](images/gs3d.png)

### `ctest -R vu-game` (ISO, `tests/vu/run_vu_game.py`)
- **Recensement figé :** 92 images, 51 357 instructions, 0 refusée, 6 paires à bit D, 51 mnémoniques, 894 cycles de blocage FMAC estimés.
- **Aller-retour :** les 51 357 instructions sont listées, réassemblées par vuasm, et les octets sont identiques.
- **Compilation :** le C généré compile à -O0 en environ 10 s (44 s à -O1, 78 s à -O2) et s'exécute. Chaque image est choisie par ses octets, puis lancée depuis l'adresse 0 sur une mémoire nulle : les 92 se terminent, aucune n'atteint le budget anti-boucle. **Ce lancement ne vérifie aucun résultat.**
- Les fichiers générés depuis le jeu restent dans un répertoire temporaire, supprimé ensuite.

### Effet sur la recompilation EE de SLPS-25174
- `rejected_unsupported: 0` : les 5 `cfc2`/`ctc2` (vi28/vi29) sont maintenant pris en charge (ISSUE-016 résolu pour le jeu).
- Le test historique `cfc2_vi28_unsupported` du harnais reste valable : sans matériel attaché (pas de crochet `cop2_ctrl`), l'accès fait une faute.

### Mutations (18/18 détectées, après ajout de tests)
Chaque mutation est appliquée au code source ; la construction et `ctest -R '^vu$'` doivent échouer. Mutations testées :
- ordre haute/basse ;
- latence `div` 7 → 6 ;
- latence `rsqrt` 13 → 7 ;
- latence du clipping 4 → 3 ;
- latence FMAC 4 → 3 ;
- `waitq` sans attente ;
- délai sauté ;
- bit E sans délai ;
- borne `ibgez` ;
- lien `bal` pc + 8 ;
- bascule TOPS inversée ;
- `OFFSET` qui garde DBF ;
- bit de signe UNPACK inversé ;
- UNPACK sans extension de signe ;
- UNPACK sans TOPS ;
- S non diffusé ;
- TTE ignoré sur le canal 1 ;
- masque FBRST.

Six mutations survivaient au premier passage : `rsqrt`, FMAC, `waitq`, `ibgez`, `OFFSET` et FBRST. Le programme `timing.vsm` et les vérifications OFFSET/FBRST ont été ajoutés pour elles.

### Limites des tests
- Les règles ⚠ sont testées contre notre propre lecture de la documentation, pas contre le matériel.
- Le microcode du jeu n'est pas vérifié en sortie : il le sera quand le jeu atteindra son rendu, avec ses propres attentes (critères de la phase 7).

## Registres VIF1 et FIFO VIF1 vus par l'EE (jalon 5.7)
Date : 2026-11-22. Statut : **Testé** (test `vu`, section `vif_regs`, et `game-boot`). Rien n'est vérifié sur console.

Le code EE du jeu peut écrire directement dans VIF1 sans passer par le DMA canal 1. `sceGsResetPath` (0x1002d0) le fait. Ces accès sont reçus par `ps2_hw.c` et traités par `ps2_vif1_reg_read` / `ps2_vif1_reg_write` (`ps2_vif.c`), seulement si un VIF1 est attaché.

| Adresse | Registre | Règle (⚠ = à confirmer) |
|---|---|---|
| 0x10003c00 | STAT | lecture : bit 0 = une commande attend encore des données ⚠ (VPS simplifié), bit 7 = DBF, bit 23 = FDR. Écriture 32 bits : seul FDR (sens de la FIFO, 1 = VIF1 → EE) change, gardé côté EE dans `Ps2Hw` (jalon 5.34, DEC-049) ; avec FDR = 1, le canal 1 « vers la mémoire » copie la lecture du GS (jalon 5.35, DEC-050) |
| 0x10003c10 | FBRST | écriture : RST (bit 0) abandonne la commande en cours, ses données attendues, l'état UNPACK et la moitié de quadruple mot en attente dans le FIFO. Les registres (CYCLE, MASK, ROW, BASE…) sont gardés ⚠. FBK/STP (bits 1-2) : comptés dans `PS2_VIFU_FBRST`, non modélisés. Lecture : 0 |
| 0x10003c20 | ERR | 3 bits gardés ; aucune erreur n'est jamais levée |
| 0x10003c30 | MARK | 16 bits gardés |
| 0x10003c40–0x10003ce0 | CYCLE, MODE, NUM, MASK, CODE, ITOPS, BASE, OFST, TOPS, ITOP, TOP | lecture seule ; NUM = mots de données encore attendus ⚠ (unité) |
| 0x10003d00–0x10003d70 | R0–R3, C0–C3 | lecture seule |
| 0x10005000 | FIFO | un quadruple mot écrit par l'EE en deux moitiés de 64 bits (`sq` découpé), basse puis haute ; il est transmis entier à `ps2_vif1_words`. Une moitié haute sans moitié basse est refusée (faute) |

Tout autre accès (registre inconnu, adresse non alignée, taille autre que 32 bits) est refusé et donne une faute d'adresse : rien n'est deviné. Sans VIF1 attaché, ces adresses ne sont pas gérées.

Tests : `vif_regs` vérifie le FIFO par moitiés, la lecture de chaque catégorie de registre, STAT et NUM pendant une commande en attente, l'effet de RST (commande et moitié de FIFO abandonnées, registres gardés), les masques d'ERR et MARK, les écritures refusées, ROW/COL, et le comptage de FBK/STP.

Mutations : 15 erreurs volontaires dans `ps2_vif.c` et `ps2_hw.c` (STAT, lecture de FBRST, masques d'ERR et MARK, NUM, ROW/COL, alignement, effet de RST sur la commande et sur la moitié de FIFO, comptage de FBK/STP, BASE en écriture, moitiés du FIFO, moitié haute seule, accès sans VIF1). **15/15 détectées par `vu`**. Au premier passage, la lecture de FBRST survivait : elle n'était vérifiée qu'après RST, quand CODE vaut 0. Le test la lit maintenant aussi avec CODE non nul.

Effet sur le jeu : SLPS-25174 franchit `sceGsResetPath` (FBRST, ERR, 2 quadruples mots dans le FIFO, 7 codes VIF, puis GIF_CTRL). Il charge ensuite LIBSD.IRX et CRI_ADXI.IRX, puis s'arrête sur la liaison RPC au serveur IOP 0x7d000000 de la bibliothèque audio CRI ADX (voir `SIF_PHASE5.md`).

## File DMA du jeu et +0x80 du canal 1 (jalon 5.14)
Date : 2026-11-23. Décision : DEC-026. Statut : **Testé** (`vu`, `game-boot`). Rien n'est vérifié sur console.

**Ce que fait le jeu** (analyse statique du code EE recompilé) :
- 0x14f320, `Enqueue(file, canal, dir, mode, TADR, MADR, QWC, SADR)` : ajoute une entrée de 0x18 octets dans un anneau de 0x400 entrées par canal (0x4de520 + canal × 0x6000). Le mot CHCR vaut dir | mode << 2 | 0x140 (STR, TTE).
- 0x14f4c0 lance l'entrée suivante sur un canal libre. Elle écrit, à partir de la table des bases de canaux (0x333a30) :
  - +0x10 MADR, +0x20 QWC, +0x30 TADR, **+0x80 SADR**, pour tous les canaux ;
  - puis D_STAT = 1 << canal ;
  - puis CHCR = (CHCR & 0xffff0000) | mot de l'entrée.
- Au démarrage, le jeu met en file deux transferts VIF1 en mode chaîne (TADR 0x2d9eb0, MADR, QWC et SADR à 0). Le premier est une étiquette `end` de 12 quadwords. Son DIRECT envoie 3 quadwords au GS (1 paquet).

**Ce qui est reproduit** :
- +0x80 du canal 1 (0x10009080). SADR n'existe que sur les canaux du scratchpad (8 et 9 ; manuel EE, ps2tek). Rien ne décrit l'effet d'une écriture à cette adresse sur le canal 1 ⚠. Choix retenu :
  - l'écriture est acceptée, sans effet sur le canal ;
  - elle est comptée (`d1_sadr_writes`, dernière valeur `d1_sadr_last`) ;
  - une lecture reste une faute, car la valeur n'est pas connue.

  Le canal 2 +0x80 et les autres canaux restent des fautes tant que le jeu ne les atteint pas.
- **Correction** : avec CHCR.TTE, le quadword d'étiquette traverse le VIF, qui en ignore la moitié basse. Le runtime ne comptait que les deux mots VIF, ce qui décalait de 2 la position du flux. Un DIRECT placé dans le dernier mot d'un quadword de données était alors signalé à tort comme non aligné (`vif_unsupported` = 1 dans le jeu). Les données envoyées étaient déjà justes ; seul le diagnostic était faux.

**Tests** :
- `vu`, section `dma1`, 425 vérifications au total :
  - DIRECT dans la moitié haute d'une étiquette, puis dans le dernier mot d'un quadword : alignés ;
  - DIRECT au mot 1 : non aligné ;
  - écriture à +0x80 acceptée, comptée, registres du canal inchangés ;
  - lecture refusée ; +0x90 et le canal 2 +0x80 refusés.
- `game-boot` : `d1_sadr=2/0`, `vif_cmds=61`, `direct=3`, `vif_unsupported=0`.

**Mutations** : 6 erreurs volontaires dans `ps2_hw.c` :
- écriture refusée, non comptée, dernière valeur non notée, prise pour TADR ;
- moitié d'étiquette non comptée, ou comptée 4 fois.

**6/6 détectées**. « Prise pour TADR » n'était détectée que par `game-boot` ; `vu` vérifie maintenant que les registres du canal sont inchangés.

## Limites (voir KNOWN_ISSUES)
- **ISSUE-032 :** seules les images présentes dans l'exécutable sont recompilées. Un microprogramme chargé depuis un fichier du disque ou construit à l'exécution donne `NO_IMAGE`. Il faudra alors l'extraire et le recompiler (outil `--raw`).
- **ISSUE-033 :** VU1 est synchrone. Le parallélisme EE/VU1, VPU-STAT « occupé » et les durées réelles ne sont pas reproduits.
- **ISSUE-034 :** les règles ⚠ ci-dessus ne sont pas confirmées, et le blocage FMAC est estimé bloc par bloc (un résultat en attente à travers un branchement n'est pas suivi).
- **ISSUE-035 :** les cas VIF comptés ne sont pas modélisés (masque, STMOD, CL ≠ WL, V4-5, interruption), ni les instructions VU non prises en charge (EFU, drapeaux MAC/statut, R).
- **DEC-187 :** drapeaux MAC zéro et signe calculés pour `FMAND` ; débordements non calculés, un masque qui les demande est compté.
