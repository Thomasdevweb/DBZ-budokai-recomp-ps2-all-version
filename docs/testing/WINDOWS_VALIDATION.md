# Validation Windows — portable de référence

Machine : `docs/performance/REFERENCE_LAPTOP.md`. États selon CLAUDE.md §16. Chaque ligne dit ce qui a **réellement** été exécuté ; ce qui ne l'a pas été est marqué ⚠ et reste à faire.

## Session du 2026-12-12

| Point demandé | Ce qui a été fait | Résultat | État |
|---|---|---|---|
| Analyse de la machine | relevé `Win32_*`, journal du jeu, compteurs mémoire et GPU | `REFERENCE_LAPTOP.md` ; températures non lisibles sans droits administrateur ⚠ | Testé |
| Compiler le projet | `ps2-game`, outils, `ps2-launcher-tests` avec GCC 15 UCRT64 (3 tâches) | réussi ; **launcher Qt non compilé** : Qt 6 absent ⚠ | Partiel |
| Lancer le jeu | build officielle installée, 4 parties de 90 s (intro) ; build locale GCC, 3 parties | images et son présents, aucune erreur pendant le jeu ; build GCC : plantage à l'arrêt (ISSUE-141) | Testé (intro seulement) |
| RAM, processeur, GPU, FPS, frametimes | bilan du runner + compteurs Windows | `BENCHMARKS.md` §1 | Testé |
| Son | sortie WASAPI réelle, compteurs `sound_gaps` / `underruns` | 0 trou à 60 VBLANK/s ; 99 à 108 trous sur 90 s, tous dans les passages ralentis par le fil GS | Testé ; écoute humaine non faite ⚠ |
| Mémoire de la recompilation | mesures unitaires et à 3 en parallèle | `MEMORY_OPTIMIZATION.md` ; correctif testé par `tests/launcher` (179 / 0 échec) | Implémenté ; recompilation complète avec correctif non mesurée ⚠ |
| Fermeture du launcher Qt après démarrage | côté jeu : journal écrit par le jeu, survie au parent | parent terminé → jeu actif 25,6 s après, ligne de démarrage en 1,3 s ; chemin d'accès avec accent vérifié | Implémenté ; **launcher Qt jamais exécuté avec ce code** ⚠ ; tests Qt écrits (`detachedMarkerScan`, `detachedGameFailedStart`, `detachedGameReady`), jamais exécutés ⚠ |
| Rendu par tuiles (DEC-126) sur AMD | 2 paires A/B | aucun gain mesurable | Testé |
| Menus, combats, transitions, sauvegardes, sessions prolongées | — | non faits ⚠ : parties scriptées seulement sur l'intro | Non commencé |
| Stabilité (fuites, sessions longues, températures) | — | non fait ⚠ | Non commencé |

## Pour reproduire

Scripts utilisés (hors dépôt, dossier temporaire de la session) : lancement de `ps2-game.exe` avec les variables du launcher (`PS2_RUNNER_ISO`, `PS2_RUNNER_GAMELIB`, `PS2_RUNNER_MC_DIR` et `PS2_RUNNER_DISPLAY` vers des **copies**), `PS2_RUNNER_VBLANKS=5400`, `PS2_RUNNER_BENCH=1`, `PS2_RUNNER_STATS_EVERY=600` ; échantillonnage de `WorkingSet64`, `PrivateMemorySize64`, `Win32_PerfRawData_PerfOS_Memory.AvailableMBytes`, `Win32_PerfFormattedData_GPUPerformanceCounters_GPUProcessMemory` et `…GPUEngine` (moteur 3D) toutes les 0,5 s.

## Reste à valider sur ce portable

1. Compiler le launcher Qt (Qt 6 à installer, par exemple `mingw-w64-ucrt-x86_64-qt6-base` dans MSYS2), lancer `dbzlauncher-core-tests`, puis JOUER depuis l'interface : fermeture du launcher, mémoire libérée, erreur affichée si le jeu ne démarre pas.
2. Recompilation complète depuis le launcher avec le correctif : RAM disponible minimale et durée.
3. Parcours manuel : menus, combat, sauvegarde, 30 min de jeu.
