# Étude technique — Phase 0

Statut : **En développement** (présentée à l'utilisateur, en attente de validation des décisions DEC-001 à DEC-008).
Date : 2026-11-22.
Jeu de référence analysé : SLPS-25174 (voir `GAME_SLPS-25174.md`).

Les références à des projets existants proviennent de mes connaissances (date limite mi-2026) et n'ont pas été revérifiées en ligne pendant cette session.

---

## 1. Est-il techniquement possible de reconstruire un jeu PS2 sans émulation ?

**Oui pour un jeu précis, avec un travail manuel important. Non pour « n'importe quelle ISO, automatiquement ».**

Précédents qui démontrent le principe sur d'autres consoles :
- *N64Recomp* (recompilation statique MIPS → C, utilisée pour *Zelda: Majora's Mask Recompiled*).
- *XenonRecomp* (PowerPC Xbox 360 → C++, utilisé pour *Unleashed Recompiled*).
- Côté PS2, des recompilateurs statiques expérimentaux existent (ex. *PS2Recomp*) ; à ma connaissance aucun n'a encore produit un jeu PS2 commercial complet et jouable publiquement.
- Les décompilations « matching » (code C réécrit à la main, ex. projets communautaires sur certains jeux PS2) prennent des années.

Ce que ces succès ont en commun : **le CPU principal est recompilé statiquement**, mais la **couche graphique consomme toujours le flux de commandes produit par le jeu** (display lists N64, commandes GPU Xenos). C'est la partie qui touche à la frontière de la règle « aucune émulation » (voir §5 et DEC-004).

Pourquoi « automatique pour toute ISO » est irréaliste :
- La découverte complète du code dans un binaire sans symboles est un problème indécidable dans le cas général (sauts indirects, pointeurs de fonctions, tables de saut).
- Chaque jeu utilise différemment VU1, le GS, l'IOP et ses formats propriétaires.
- Le comportement dépend souvent du timing matériel (synchronisations DMA/VSync).

La stratégie réaliste est donc : **outillage générique + configuration et corrections par jeu** (fichier de profil : fonctions supplémentaires, tables de saut, remplacements de fonctions).

## 2. Architecture

Pipeline hors-ligne (ISO → code source C généré) puis compilation par un compilateur C standard, lié à un runtime natif :

```text
 ISO ─► [iso] ─► [extractor] ─► projet du jeu (fichiers + rapport JSON)
                      │
                      ▼
             ELF EE ─► [ee-frontend] décodage R5900 + découverte fonctions + CFG
                      │
                      ▼
                    [ir] IR SSA-lite typée, adresses d'origine conservées
                      │
               [optimizer] passes sûres (constantes, registres morts, flags)
                      │
                      ▼
             [backend-c] émission C99/C11 + table adresse→fonction
                      │
            clang / gcc / MSVC  (x86-64, ARM64)
                      │
                      ▼
 exécutable natif ═══ lié à ═══ [runtime]
                                  ├─ mémoire (RDRAM 32 Mo, scratchpad)
                                  ├─ noyau EE HLE (threads, sémaphores, syscalls)
                                  ├─ SIF/IOP HLE (RPC des IRX réimplémentés en C++)
                                  ├─ DMA/VIF/GIF (traitement des flux de données)
                                  ├─ vu-recomp (microprogrammes VU recompilés)
                                  ├─ graphics (Vulkan via SDL3)
                                  ├─ audio (SPU2 HLE, ADX, SDL3)
                                  └─ input, savedata, platform
```

Le launcher (phase ultérieure) pilote ces outils via une API/CLI documentée ; il ne contient aucune logique de compilation.

## 3. Traduire les instructions Emotion Engine vers du code natif

L'EE est un MIPS III/IV modifié (R5900) : registres GPR **128 bits**, ~100 instructions MMI (SIMD entier), FPU simple précision **non IEEE**, COP2 = VU0 en mode macro, instructions `LQ/SQ`, `MULT1/DIV1` (pipeline 1), `HI1/LO1`, `SA`.

Méthode : **recompilation statique vers C** (DEC-002).
1. **Décodeur R5900 propre**, exhaustif dès le départ (décoder ≠ traduire) : chaque instruction connue reçoit un mnémonique, les inconnues sont signalées. Preuve de nécessité : LLVM décode `sq` comme `ext` (cf. rapport de jeu).
2. **Découverte de fonctions** : point d'entrée, cibles de `JAL`, pointeurs dans les données, prologues `addiu sp,sp,-N`, tables de saut (`jr` après `sltiu`+`lw`) ; compléments manuels dans le profil du jeu.
3. **CFG avec slots de délai** : chaque branche est réordonnée (slot exécuté avant/après selon `likely`).
4. **Émission C** : état CPU dans une structure (`uint128` GPR, FPR, ACC, HI/LO/HI1/LO1, SA, VF/VI VU0) ; chaque fonction devient `void f_00123456(Ctx*)`. Les opérations MMI deviennent des intrinsics SSE/NEON ou du C portable vectorisable.
5. **Sauts indirects** (`jr`, `jalr`) : recherche dans une table adresse→fonction générée. Une adresse absente provoque un **arrêt contrôlé avec diagnostic** (adresse, appelant), jamais un repli vers un interpréteur (sinon ce serait de la traduction dynamique/émulation).
6. **FPU non IEEE** : pas de NaN/Inf (saturation à ±MAX), dénormaux à zéro, arrondi vers zéro. Fonctions d'aide `ee_fadd()` etc. ; option « IEEE rapide » par jeu uniquement après validation.
7. **Accès mémoire** : base hôte + masquage d'adresse. Les accès aux registres matériels (`0x1000xxxx`, `0x1200xxxx`) sont identifiés statiquement autant que possible et redirigés vers le runtime.

Le compilateur C fait l'allocation de registres et la génération x86-64/ARM64. Écrire notre propre backend machine n'apporterait rien au stade actuel (DEC-002) ; l'IR reste nôtre, ce qui permet d'ajouter plus tard un backend direct si un besoin mesuré apparaît.

## 4. Reconstruire les Vector Units

- **VU0 macro (COP2 inline dans le code EE)** : traité par le recompilateur EE comme des instructions SIMD float 4×32 (sémantique flottante VU : comme la FPU, non IEEE, plus clamping et drapeaux MAC/status si utilisés).
- **VU0/VU1 micro (microprogrammes)** : envoyés via VIF (`MPG`) depuis les données du jeu. Plan :
  1. Repérer statiquement les blocs de microcode (paquets VIF dans l'ELF / dans les fichiers AFS).
  2. Désassembler (instructions upper/lower par paire de 64 bits).
  3. Recompiler chaque microprogramme en fonction C/C++ native (SIMD hôte), indexée par hash du microcode. Au chargement (`MPG`), le runtime sélectionne la fonction précompilée correspondante ; microcode inconnu = erreur diagnostiquée.
  4. Les sorties `XGKICK` (paquets GIF vers le GS) alimentent le moteur graphique.
- À plus long terme, un microprogramme de transformation de sommets peut être réécrit à la main en shader (vertex/compute) : c'est de la reconstruction, mais manuelle et par jeu.
- Difficultés : délais du pipeline VU (résultats visibles N cycles plus tard, exploités par certains microcodes), drapeaux, branches avec slots, interaction temporelle VIF/VU (double buffering `ITOP/TOPS`).

## 5. Graphics Synthesizer sans émuler son matériel

Le GS ne programme pas : c'est un rastériseur à registres qui reçoit des paquets GIF (primitives, états, transferts de textures). Le jeu les fabrique lui-même (code EE + microcode VU1).

**Point d'honnêteté** : tant que le code du jeu produit des paquets GIF, le moteur graphique doit **interpréter ces paquets de données** et reproduire leur sémantique (formats de pixels PSMCT32/16, PSMT8/4 avec CLUT, swizzling mémoire GS, équation de blending `(A−B)*C+D`, test alpha/destination, Z, FBA, effets utilisant le framebuffer comme texture). Ce n'est pas une interprétation d'instructions CPU ; c'est l'équivalent d'un pilote qui traduit une API vers Vulkan, comme RT64 pour N64Recomp. Cela reproduit néanmoins des comportements du GS. **Je ne le présente pas comme « natif sans aucune notion de GS »** et je demande une décision explicite (DEC-004).

Deux niveaux :
- **Niveau A (court terme)** : traducteur de flux GIF → Vulkan, suffisant pour afficher le jeu.
- **Niveau B (long terme, par jeu)** : remplacer les fonctions de rendu du jeu (une fois décompilées) par des appels directs à notre renderer (meshes, matériaux), supprimant le passage par les paquets GIF là où c'est possible.

Une couche « mémoire GS 4 Mo » reste probablement nécessaire en niveau A pour les transferts de textures et le rendu vers texture.

## 6. Système audio

Aucun code IOP n'est exécuté. Les modules IRX sont remplacés par des **services natifs** qui répondent aux mêmes appels RPC SIF que le jeu effectue :
- `CRI_ADXI.IRX` → streaming et décodage ADX natif (format ADPCM documenté).
- `LIBSD.IRX` (SPU2) → mixeur natif 48 kHz : 48 voix ADPCM PS-X, enveloppes ADSR, réverbération (approximation d'abord, puis fidélité).
- `MODHSYN/MODMIDI/MODSESQ/MODSEIN/AMSOUND` → lecteur natif des banques `IECS` (HD/BD/SQ) et séquences.
- Sortie via SDL3 audio.

Exige d'identifier précisément le protocole RPC (identifiants de service, structures) par analyse du code EE côté client (`sceSifCallRpc`).

## 7. Préserver les ressources originales

- L'ISO n'est jamais modifiée (ouverture en lecture seule, hash SHA-256 enregistré).
- Extraction dans `games/<SERIAL>/extracted/` avec manifeste (chemin, offset, taille, hash) permettant de vérifier la fidélité et de reconstruire l'archive à l'identique.
- Conversions (PNG, WAV, glTF) uniquement comme **vues dérivées** ; le runtime charge les données originales.
- Chaque format propriétaire (`#AMT`, `#AMO`…) reçoit une spécification dans `docs/technical/formats/` avant d'écrire un convertisseur.

## 8. Langages

| Usage | Langage | Raison |
|---|---|---|
| Moteur, recompilateur, runtime | **C++20** | performances, SIMD, Vulkan/SDL natifs, compilateurs GCC/Clang/MSVC disponibles sur toutes les cibles ; outillage déjà installé (GCC 15, CMake 4.2) |
| Code généré | **C11** (+ intrinsics isolés dans un en-tête) | compile partout, compilation rapide sur des fichiers énormes, facile à diffuser par OS |
| Scripts d'analyse ponctuels | Python 3 | prototypage ; jamais dans le chemin de production |
| Launcher (phase 5) | à décider plus tard (Qt 6 ou ImGui) | |

Rust a été envisagé (sûreté mémoire pour le parseur ISO) mais n'est pas installé et doublerait la chaîne d'outils ; la sûreté sera obtenue par lecteurs bornés, sanitizers et fuzzing (DEC-001).

## 9. Bibliothèques

| Besoin | Choix | Note |
|---|---|---|
| Fenêtre, entrées, manettes, audio | SDL3 | une seule dépendance multiplateforme, couvre PS/Xbox/génériques |
| Graphismes | Vulkan (via SDL3), Volk, VMA | Linux et Windows ; Direct3D 12 non prioritaire |
| Shaders | GLSL → SPIR-V (glslang/shaderc) | |
| UI de debug | Dear ImGui | |
| Tests | Catch2 ou GoogleTest ; libFuzzer/AFL++ pour le parseur ISO | |
| Logs/format | fmt / std::format | |
| JSON (rapports) | nlohmann/json | |
| Oracle de désassemblage | llvm-objdump (outil de test seulement) | pour comparer les instructions MIPS standard |

Non retenus : Capstone (pas de MMI/VU), LLVM comme backend (lourd, compilation lente ; envisageable plus tard). SDL3, Vulkan, glslang et les couches de validation sont installés sous Linux depuis le 2026-11-22 (voir DEC-007).

## 10. Organisation compilateur / décompilateur

```text
engine/
  core/          types, erreurs, logs, lecteurs binaires bornés
  iso/           ISO 9660 + UDF (lecture seule)
  extractor/     AFS et autres conteneurs, manifeste
  formats/       ELF, IRX, futurs formats propriétaires
  ee/            décodeur R5900, désassembleur texte, analyse (fonctions, CFG, xrefs)
  vu/            décodeur VU, analyse microcode
  ir/            IR + vérificateur
  optimizer/     passes préservant la sémantique (validées par tests)
  backend_c/     émission C + tables
  runtime/       mémoire, noyau EE HLE, SIF, DMA/VIF/GIF, timing
  graphics/ audio/ input/ platform/
tools/           ps2-analyze, ps2-disasm, ps2-recomp (CLI)
games/<SERIAL>/  profil du jeu (TOML), corrections manuelles, sorties (non versionnées)
tests/           unitaires, golden files, fuzz
```

Le « décompilateur » au sens strict (C lisible avec structures) est un **consommateur de l'IR** pour l'analyse humaine. Le chemin de production est l'IR → C mécanique, plus sûr. Chaque élément reconstruit garde son adresse d'origine (nom `f_00123456`, commentaires `/* 0x00123458 */`, table de correspondance pour le débogueur).

## 11. Principales difficultés (par gravité)

1. **Graphismes GS/VU1** : le plus coûteux ; c'est là que les émulateurs ont passé 20 ans (formats mémoire, blending, effets framebuffer).
2. **Découverte de code complète** : chaque fonction manquée = plantage ; nécessite outils et corrections manuelles.
3. **Exactitude flottante** (FPU/VU non IEEE) : bugs subtils de physique/animation.
4. **Concurrence et timing** : threads EE, callbacks d'interruption (VBlank, DMA), attentes actives sur des registres matériels (`sceGsSyncPath` en est un exemple visible).
5. **Services IOP** : protocole RPC non documenté publiquement pour CRI et les modules son ; à rétro-concevoir.
6. **Formats propriétaires** Dimps (`#AM*`) : rétro-ingénierie manuelle.
7. **Validation sans console** : il faut un oracle de comparaison (DEC-006).
8. **Taille du code généré** (dizaines de milliers de fonctions) : temps de compilation.

## 12. Jeux pour les premiers tests

1. **Programmes de test homebrew** que nous écrivons nous-mêmes (ps2sdk, licence libre) : légalement sans ambiguïté, comportement connu, permettent des tests unitaires par instruction. Indispensable avant tout jeu commercial.
2. **Démos/homebrew 2D** libres (texte, sprites) : GS simple, pas de VU1.
3. **Jeu commercial « mono-ELF », sans overlays, peu de VU1, sans FMV**. SLPS-25174 coche « mono-ELF », « bibliothèques standard » et « pas de Sofdec visible », mais c'est un jeu 3D qui utilise VU0/VU1 : **cible intermédiaire réaliste, pas une première cible**. Atteindre l'écran titre est un jalon raisonnable ; la jouabilité complète est le livrable de la phase 4.

## 13. Compatibilité Windows et Linux

- Code commun sans `#ifdef` d'OS ; tout appel système dans `platform/` (fichiers, mmap/VirtualAlloc, threads, horloge).
- Chemins via `std::filesystem` (UTF-8 partout ; attention aux noms comme `Téléchargements`).
- CMake + presets par plateforme ; CI GitHub Actions (Ubuntu, Windows) dès la phase 1.
- Compilateurs testés : GCC et Clang sous Linux, MSVC et Clang-cl sous Windows (le code généré doit passer les trois).
- ARM64 : le code généré est portable ; seuls les intrinsics SIMD exigent une seconde implémentation (NEON).

## 14. Coût et difficulté réels

Estimations ordre de grandeur, pour un ingénieur expérimenté à temps plein (plus réaliste : multiplier par 2) :

| Jalon | Effort estimé |
|---|---|
| Prototype : ISO + décodeur R5900 + recompilation d'un sous-ensemble entier + tests | 1–2 mois |
| Homebrew 2D recompilé et affiché | +2–3 mois |
| SLPS-25174 jusqu'à l'écran titre avec son | +6–12 mois |
| SLPS-25174 jouable de bout en bout | +6–12 mois |
| Généralisation à d'autres jeux | effort par jeu de plusieurs semaines à plusieurs mois |

Difficulté : comparable à un émulateur haute qualité pour la partie graphique, plus un projet de rétro-ingénierie spécifique par jeu. Un « bouton magique » ISO → exe natif pour toute la ludothèque PS2 n'est pas atteignable ; un outil qui réduit fortement le travail par jeu l'est.

---

# Architecture proposée et plan

Voir `docs/architecture/ARCHITECTURE.md` (architecture), `docs/architecture/ROADMAP.md` (plan) et `docs/decisions/DECISIONS.md` (décisions à valider).

# Premier prototype minimal (P0)

Périmètre volontairement étroit, testable entièrement sur la machine actuelle :

1. `ps2-analyze <iso>` : ISO 9660 en lecture seule, lecteurs bornés, rapport JSON (fichiers, SYSTEM.CNF, ELF, AFS). Tests : SLPS-25174 + ISO synthétiques malformées (offsets hors bornes, boucles de répertoires, noms `../`).
2. `ps2-disasm` : décodeur R5900 **complet en décodage** (EE, MMI, COP0, COP1, COP2 macro), sortie texte. Tests : table d'encodages connus ; comparaison avec llvm-objdump sur les instructions MIPS III communes.
3. Analyse : découverte de fonctions et CFG sur `SLPS_251.74` ; statistiques (fonctions, couverture du segment, sauts indirects non résolus).
4. IR + backend C pour un **sous-ensemble entier** : ALU 64 bits, chargements/stockages (y compris `LQ/SQ`), branches avec slots de délai, `JAL/JR`.
5. Vérification d'exécution : recompiler des fonctions feuilles identifiées dans l'ELF du jeu (ex. `memcpy`, `memset`, `strlen`, `strcmp` de la libc) et quelques séquences écrites à la main assemblées par `llvm-mc` ; exécuter le C généré nativement contre des résultats attendus calculés indépendamment.

Critères de réussite de P0 :
- Le rapport d'analyse retrouve exactement les valeurs du rapport manuel (`GAME_SLPS-25174.md`).
- Aucun crash ni lecture hors bornes sur le corpus d'ISO malformées (ASan/UBSan actifs).
- 100 % des mots du segment de code classés (instruction connue ou « inconnu » explicite), avec liste des inconnus.
- Les fonctions recompilées donnent des résultats identiques aux attentes sur ≥ 1000 entrées aléatoires chacune.
- Tout est reproductible par `ctest`.

Ce prototype ne prouve **pas** qu'un jeu peut tourner : il valide la chaîne ISO → analyse → IR → C → exécution native.
