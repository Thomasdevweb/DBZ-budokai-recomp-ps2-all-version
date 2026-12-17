# Audit du projet pour la migration native et le diagnostic

Date : 2026-12-17. Branche `devtest`, commit `5ca3612` (point de restauration local `backup/avant-migration-2026-12-17`). Audit au niveau des modules : rôle, dépendance au « système PS2 », remplacement natif possible. Ce n'est pas une relecture ligne à ligne des 95 000 lignes ; les problèmes connus détaillés restent dans `technical/KNOWN_ISSUES.md`.

## 1. Ce qui fonctionne aujourd'hui (vérifié)

| Fonction | État | Preuve |
|---|---|---|
| ISO → extraction → recompilation statique EE (MIPS → C) → `game.dll` | Testé | décompilation complète par le launcher 459 s (DEC-144) |
| Jeu jouable sur PC Windows (menus, intro, combats) | Testé | `technical/COMPATIBILITY.md` |
| Rendu Vulkan / OpenGL / Direct3D 11, dessin natif des primitives opaques | Testé | DEC-146, tests de rendu sur les 3 API |
| Son (ADX, AMSOUND, effets HSYN) | Testé sur PC | `technical/AMSOUND_PHASE5.md` |
| Launcher Qt (bibliothèque, décompilation, lancement, fermeture au démarrage) | Testé | DEC-143/144 |
| Android arm64 | Partiel : jusqu'au menu sur un Galaxy S24 Ultra, lent (ISSUE-126) | rien de testable sur ce PC (pas de SDK, pas d'appareil) |
| Linux x86-64 | Compilé ; tests du dépôt ; pas de partie complète récente | `technical/COMPATIBILITY.md` |

## 2. Modules

Lignes : C, C++, en-têtes (sans `build/`).

| Module | Lignes | Rôle | Couche PS2 recréée ? | Remplacement natif |
|---|---|---|---|---|
| `engine/iso`, `extractor`, `formats`, `loader`, `analyzer` | ≈ 2 500 | ISO 9660, SYSTEM.CNF, ELF, formats du jeu | non (lecteurs de données) | à garder (règle 7) |
| `engine/ir`, `backends`, `ee`, `tools/` | ≈ 21 000 | désassemblage MIPS/R5900, IR, génération C | non : c'est la recompilation | à garder, à étendre |
| `engine/runtime/ps2_kernel` | — | appels système EE (threads, sémaphores, interruptions) | oui (noyau EE) | fils natifs ; gros chantier, après le reste |
| `engine/runtime/ps2_hw`, `ps2_vif`, `ps2_pipe` | — | DMA, VIF1, fils de travail | oui (bus et DMA) | disparaissent quand les dessins sont natifs |
| `engine/runtime/ps2_vu1`, `ps2_vu0`, `engine/vu` | — | microprogrammes VU recompilés en C | oui (VU) | calcul des sommets en C (`dbz_draw3d`, vérifié) puis shaders |
| `engine/graphics/ps2_gs`, `ps2_gpu*`, `ps2_gs_sw` | ≈ 9 000 | état du GS, rendu GPU (3 API), rendu CPU de référence | oui (GS imité, mémoire locale relue) | DEC-146 fait ; reste : maillages et textures natifs |
| `engine/runtime/ps2_iop*`, `ps2_hsyn`, `ps2_timer` | — | serveurs IOP (son, carte mémoire, manette, disque) | oui (IOP / RPC) | appels natifs au niveau des bibliothèques du jeu (DEC-145) |
| `engine/runtime/ps2_mcard`, `platform/ps2_mcard_store` | — | carte mémoire en image brute de 8 Mo | oui | dossier de sauvegardes (DEC-145, étape 2) |
| `engine/platform` | ≈ 4 100 | fenêtre, son, manettes, fibres, mesures, profileur | non (natif) | base du moteur natif |
| `engine/host/ps2_runner.c` | 2 228 | programme du jeu : assemble tout, variables `PS2_RUNNER_*` | — | à découper quand des modules natifs le remplacent |
| `launcher-qt` | ≈ 11 400 | launcher (bibliothèque, décompilation, lancement) | non | réglage du diagnostic ajouté (§4) |
| `android` | 140 (Java) | activités du lanceur et du jeu (SDL) | non | outil de diagnostic mobile : non commencé |

## 3. Problèmes et limites relevés

- Performances : ISSUE-142 amélioré par DEC-146 ; images en retard ponctuelles restantes. Android lent (ISSUE-126).
- Arrêt : violation d'accès à la fermeture de la build GCC (ISSUE-141), sans effet sur la partie.
- Diagnostic : très complet mais éclaté en variables d'environnement (`PS2_RUNNER_BENCH`, `PS2_RUNNER_GS_SOURCES`, `PS2_RUNNER_FRAME_SUMS`, `PS2_RUNNER_SAMPLE`…) et en lignes sur stderr ; pas de niveaux, pas de fichiers séparés, rien de conservé en cas de plantage, pas de réglage dans le launcher. → §4.
- Android : cycle de vie non traité (ISSUE-144) ; pas d'environnement de test ici.
- Docs : les fichiers demandés `KNOWN_ISSUES.md` et `TECHNICAL_DECISIONS.md` existent déjà (`technical/KNOWN_ISSUES.md`, `decisions/DECISIONS.md`) : les nouveaux fichiers de `docs/` y renvoient sans recopier (CLAUDE.md §19).

## 4. Diagnostic : ce qui est construit

Voir `technical/DEBUG_SYSTEM.md` (DEC-147).
