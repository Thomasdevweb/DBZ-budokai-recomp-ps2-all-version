# Mesures sur la machine de référence (portable Ryzen 3 5300U, 8 Go)

Chiffres bruts des essais du 2026-12-12. Machine : `REFERENCE_LAPTOP.md`. Méthode et références plus anciennes (machine de développement, RTX 5060) : `docs/technical/PERFORMANCE_AUDIT.md`. Aucun chiffre ci-dessous n'est estimé, sauf mention ⚠.

## 1. Jeu : intro sans manette, 5 400 VBLANK (90 s du jeu)

Conditions : build officielle installée (paquet Windows, llvm-mingw, `ps2-game.exe` + `game.dll` compilée par le launcher avec Zig `-O2 -march=native`), rendu Vulkan sans interlock, résolution de la console, plein écran 1 600 × 900, VSync désactivée (réglage du joueur), son WASAPI réel, secteur branché. Copies de la sauvegarde et de `display.ini` (fichiers du joueur jamais écrits). Bilan `PS2_RUNNER_BENCH=1`, mémoire et GPU échantillonnés toutes les 0,5 s (compteurs Windows).

| Essai | Mode | FPS moy. | 1 % low | 0,1 % low | Pire image | > 25 ms | > 50 ms | Trous du son | Processeur | Mém. physique | Mém. GPU | GPU 3D moy. |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| base1 (1ᵉʳ lancement) | par couches (défaut) | 47,29 | 17,03 | 11,98 | 157,4 ms | 969 | 93 | 108 | 62,6 s | 258 Mio | — | — |
| tiles1 | tuiles `PS2_GPU_TILES=1` | 49,19 | 18,92 | 16,90 | 67,7 ms | 839 | 45 | 100 | 55,0 s | 258 Mio | 122 + 106 Mio | 62,8 % |
| base2 | par couches (défaut) | 49,40 | 19,22 | 17,70 | 57,6 ms | 844 | 36 | 99 | 55,5 s | 258 Mio | 122 + 106 Mio | 59,6 % |
| tiles2 | tuiles `PS2_GPU_TILES=1` | 49,45 | 19,24 | 17,83 | 56,9 ms | 831 | 40 | 100 | 55,1 s | 259 Mio | 122 + 106 Mio | 59,1 % |

Conclusions :

- Le **premier lancement** est plus lent (pire image 157 ms) : création des pipelines et caches du pilote. Les lancements suivants sont stables (base2 / tiles2 à moins de 0,3 % l'un de l'autre).
- **Le rendu par tuiles n'apporte rien de mesurable sur ce portable** (49,40 contre 49,45). Le mode était bien actif (ligne `ps2_gpu: PS2_GPU_TILES=1: tiled compute rendering on`, ajoutée au journal pour cette mesure). Il reste désactivé par défaut ; DEC-126 est mis à jour.
- La vitesse ne dépend pas du GPU (occupé à 60 %) mais du **fil GS sur le processeur** (`REFERENCE_LAPTOP.md` §3).
- Trous du son : 99 à 108, tous dans les passages sous 60 VBLANK/s ; 0 trou dans les passages à 60.
- Mémoire du jeu : ≈ 490 Mio en tout (processus + GPU). Pas de fuite visible sur 90 s (pic de mémoire physique identique sur les 4 essais). Sessions longues : non faites ⚠.

## 2. Recompilation

| Opération | Avant | Après |
|---|---|---|
| Compilations simultanées en automatique (2,2 Gio disponibles) | 7 (fils − 1) | 3 (mémoire disponible, `lc_jobs_for_memory`) |
| Pic de mémoire physique des compilateurs | ≈ 1,9 à 3 Gio ⚠ extrapolé (7 × 270 à 440 Mio) | 799 Mio mesurés pour 3 en même temps |
| Durée de 3 unités | — | 32 s à 3 en même temps, contre 29 s pour une seule |
| Durée de la compilation des 28 unités | 220 s mesurées par le launcher le 2026-12-12 (7 tâches) | 387 s (1 à 3 tâches selon la mémoire, 6 attentes) |
| Mémoire disponible minimale pendant la décompilation complète | ≈ 500 Mo observés par l'utilisateur | 665 Mio (pendant l'édition de liens ou l'extraction) ; ≥ 1 073 Mio pendant les compilations |

Détail et mesures unitaires : `MEMORY_OPTIMIZATION.md`.

## 3. Launcher

| Mesure | Résultat |
|---|---|
| Jeu qui survit à la fin du processus qui l'a lancé | **oui** : parent terminé, jeu encore actif 25,6 s après, journal écrit par le jeu lui-même (`PS2_RUNNER_LOG`) |
| Délai entre la fin du parent et la ligne `runner: presentation` | 1,3 s |
| Clic sur JOUER dans le vrai launcher Qt (UI Automation) → launcher fermé | 4,8 s (reconstruction sans changement 0,2 s, fenêtre du jeu ouverte en 4,1 s) ; 0 processus Qt restant ; jeu toujours actif |
| Mémoire libérée par la fermeture du launcher Qt | 77 Mio de mémoire physique (70 Mio privés) : le launcher était déjà léger |

## 4. Build locale MSYS2 GCC (outil de mesure seulement)

`ps2-game` compilé avec GCC 15 UCRT64 sur le portable (3 tâches, 45 s) pour vérifier les changements du moteur : il charge la `game.dll` du joueur (4 533 fonctions) mais **plante à l'arrêt** (0xC0000005 après `PS2_RUNNER_VBLANKS`, 4 fois sur 4 hors débogueur, 0 fois sur 2 sous gdb), avec ou sans les changements de cette session. La build officielle (llvm-mingw) s'arrête proprement (4 sur 4). ISSUE-141.
