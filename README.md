# PS2 Native Reconstruction Engine

Projet de recherche et développement visant à reconstruire des jeux PlayStation 2 pour une exécution native sur PC, sans émulateur PS2.

## Démarrage

1. Lire intégralement `CLAUDE.md`.
2. Lire `docs/architecture/ARCHITECTURE.md`.
3. Compléter l'étude technique avant de développer le moteur.
4. Définir un prototype minimal et ses critères de validation.

## Principe essentiel

Aucune émulation PS2. Le projet vise la reconstruction du code et des services nécessaires, puis la génération et l'exécution de code natif. La faisabilité doit être démontrée par étapes.

## Compiler et tester (Linux)

```bash
cmake --preset debug-asan && cmake --build --preset debug-asan -j
./build/debug-asan/ps2-tests
PS2_TEST_ISO_SLPS25174="/chemin/vers/jeu.iso" ./build/debug-asan/ps2-tests real-iso
./build/debug-asan/ps2-analyze jeu.iso --sha256 --report rapport.json [--extract dossier]
./build/debug-asan/ps2-disasm jeu.iso --stats stats.json --listing listing.txt
./build/debug-asan/ps2-recomp jeu.iso --select leaf --out module.c --ir module.ir --report recomp.json
./build/debug-asan/ps2-recomp-exec   # exécution du code recompilé contre la spécification
(cd build/debug-asan && PS2_TEST_ISO_SLPS25174="/chemin/vers/jeu.iso" ctest --output-on-failure)
```

Tout lancer et ouvrir le rapport dans une fenêtre du navigateur :

```bash
PS2_TEST_ISO_SLPS25174="/chemin/vers/jeu.iso" python3 tools/run_tests.py
```

Le code généré par `ps2-recomp` est dérivé du jeu : il ne doit être ni versionné ni distribué.

L'ISO est ouverte en lecture seule ; l'extraction refuse un dossier non vide et n'écrase jamais de fichier.

## Jouer (Linux, Steam Deck)
- PC Linux, depuis les sources : `python3 -I scripts/play_game.py --iso "/chemin/jeu.iso"`, ou `build/<dir>/ps2-launcher` après un build CMake.
- Steam Deck : l'archive `DBZ-Budokai-Native-Linux-x86_64.tar.gz` (artefact du job CI « Steam Deck package ») contient le lanceur, le compilateur Zig et un `LISEZMOI.txt`. Au premier lancement, le lanceur demande l'ISO, recompile le jeu pour la machine, puis le lance (DEC-063). Aucun jeu n'est fourni.
