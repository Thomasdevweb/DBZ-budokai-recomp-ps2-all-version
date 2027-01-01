<p align="center">
  <img src="docs/images/opendbzdc_logo.gif" alt="OpenDBZDC" width="640">
</p>

# PS2 Native Reconstruction Engine

Projet de recompilation des Jeux de la serie DRAGON BALL Z 	DIMPS

## GAMECUBE

1. DRAGON BALL Z BUDOKAI
2. DRAGON BALL Z BUDOKAI 2 

## PS2

1. DRAGON BALL Z BUDOKAI
2. DRAGON BALL Z BUDOKAI 2
3. DRAGON BALL Z BUDOKAI 3
4. DRAGON BALL Z INFINITE WORLD

## PSP

1. DRAGON BALL Z SHIN BUDOKAI
2. DRAGON BALL Z SHIN BUDOKAI 2

## PS3

1. DRAGON BALL Z BURSTLIMIT
2. DRAGON BALL Z BUDOKAI HD COLLECTION

## XBOX 360

1. DRAGON BALL Z BURSTLIMIT
2. DRAGON BALL Z BUDOKAI HD COLLECTION

## Avance du projet

| GAME | PLATEFORME | VERSION | AVANCE |
|---|---|---|---|
| DRAGON BALL Z BUDOKAI | PS2 | JAP | 90% |  
| DRAGON BALL Z BUDOKAI | PS2 | US | 0% |
| DRAGON BALL Z BUDOKAI | PS2 | EUR | 0% |
| DRAGON BALL Z BUDOKAI | GAMECUBE | JAP | 0% |
| DRAGON BALL Z BUDOKAI | GAMECUBE | US | 0% |
| DRAGON BALL Z BUDOKAI | GAMECUBE | EUR | 0% |
| DRAGON BALL Z BUDOKAI 2 | PS2 | JAP | 0% |
| DRAGON BALL Z BUDOKAI 2 | PS2 | US | 0% |
| DRAGON BALL Z BUDOKAI 2 | PS2 | EUR | 0% |
| DRAGON BALL Z BUDOKAI 2 | GAMECUBE | JAP | 0% |
| DRAGON BALL Z BUDOKAI 2 | GAMECUBE | US | 0% |
| DRAGON BALL Z BUDOKAI 2 | GAMECUBE | EUR | 0% |
| DRAGON BALL Z BUDOKAI 3 | PS2 | JAP | 0% |
| DRAGON BALL Z BUDOKAI 3 | PS2 | US | 0% |
| DRAGON BALL Z BUDOKAI 3 | PS2 | EUR | 0% |


## CAPTURE 
| | | |
|---|---|---|
| <img src="capture-ecrant/Capture_decran_du_2026-12-06_02-19-39.png" width="250px" > | <img src="capture-ecrant/Capture_decran_du_2026-12-06_02-20-42.png" width="250px" > | <img src="capture-ecrant/Capture_decran_du_2026-12-06_02-18-46.png" width="250px" > |


Projet de recherche et développement visant à reconstruire des jeux PlayStation 2 pour une exécution **native** sur PC (Windows, Linux, Steam Deck), **sans émulateur PS2**. Premier jeu : *Dragon Ball Z Budokai* (SLPS-25174).

📖 **Documentation complète en français : [`docs/GUIDE.md`](docs/GUIDE.md)** — rôle de chaque fichier, où modifier quoi (avec exemples), historique des mises à jour et pourquoi.

## Principe

Le code du jeu est désassemblé puis **traduit en C** et compilé en code natif ; les services de la console (noyau, son, cartes mémoire, manettes, Graphics Synthesizer) sont **réécrits en natif**. Aucun jeu ni code dérivé du jeu n'est fourni : le lanceur demande **votre ISO** et recompile le jeu sur **votre** machine (c'est pourquoi le compilateur Zig est inclus dans les paquets).

## Jouer

| Plateforme | Paquet |
|---|---|
| Linux avec Flatpak, Steam Deck (à partir de la version qui suit v0.0.100) | `DBZ-Budokai-Native-Linux-x86_64.flatpak` : `flatpak install --user` puis le nom du fichier |
| Steam Deck, Arch Linux, toute distribution récente | `DBZ-Budokai-Native-Linux-x86_64.AppImage` : `chmod +x` puis double-clic |
| Linux (Debian/Ubuntu, Fedora…) | `.deb`, `.rpm` ou `.tar.gz` (lancer `Lancer.sh`) |
| Windows 10/11 x86-64 | `.zip` : lancer `Lancer.exe` |

Vos données (jeu recompilé, sauvegardes, réglages) : `~/.local/share/dbz-budokai-recomp/` (Linux, Steam Deck) ou `%APPDATA%\dbz-budokai-recomp\` (Windows). Les sauvegardes de l'ancien dossier `ps2-native/dbz-budokai` y sont copiées au premier lancement ; l'ancien dossier n'est pas modifié.

Au premier lancement : choisir l'ISO, attendre la recompilation (quelques minutes), jouer. Les réglages (format 4:3 / 16:9 / 16:10, 30/60 i/s, plein écran, taille, résolution NATIVE / x2–x4, rendu Vulkan / OpenGL / Direct3D 11 / CPU) se font **dans le menu du jeu** : 画面設定 → グラフィクス.

Configuration conseillée : processeur 4 cœurs (classe Steam Deck ou mieux), Vulkan 1.3 ou OpenGL 4.3. ⚠ Les performances sur Steam Deck n'ont pas encore été mesurées sur la machine ; en cas de lenteur, choisir NATIVE et le rendu OpenGL.

## Dernières mises à jour

- **Jeu compilé pour votre processeur (DEC-090)** : le calcul 3D le plus lourd utilise AVX (Steam Deck compris), −19 % sur ce thread, image identique bit à bit. Le jeu est recompilé une fois après la mise à jour.
- **Performances (DEC-086)** : les images de rendu restent sur le GPU au lieu d'être recopiées à chaque lot de dessin ; transferts d'image groupés. Vulkan −13 %, OpenGL −21 %, x3 −7 % de temps de calcul, image identique bit à bit.
- **AppImage (DEC-087)** pour Arch Linux et le Steam Deck.
- **Build GitHub (DEC-087)** : seulement les paquets joueurs (Windows, Linux, Steam Deck). Les tests se lancent localement.
- **Packs de textures (DEC-085)** : noms de fichiers libres (`<empreinte>_mon_nom.png` ou fichier `textures.txt`).
- **Affichage (DEC-084)** : image stable, x2–x4 ne changent que la résolution (plus de textures aplaties), 16:10, choix du rendu dans le jeu.

Détails, raisons et fichiers concernés : [`docs/GUIDE.md`](docs/GUIDE.md) §4–6 et [`docs/decisions/DECISIONS.md`](docs/decisions/DECISIONS.md).

## Compiler et tester (développeurs, Linux)

```bash
cmake --preset debug-asan && cmake --build --preset debug-asan -j
./build/debug-asan/ps2-tests
PS2_TEST_ISO_SLPS25174="/chemin/vers/jeu.iso" ./build/debug-asan/ps2-tests real-iso
./build/debug-asan/ps2-analyze jeu.iso --sha256 --report rapport.json [--extract dossier]
./build/debug-asan/ps2-disasm jeu.iso --stats stats.json --listing listing.txt
./build/debug-asan/ps2-recomp jeu.iso --select leaf --out module.c --ir module.ir --report recomp.json
```

Tout lancer et ouvrir le rapport dans le navigateur :

```bash
PS2_TEST_ISO_SLPS25174="/chemin/vers/jeu.iso" python3 -I tools/run_tests.py
```

Jouer depuis les sources : `python3 -I scripts/play_game.py --iso "/chemin/jeu.iso"`.
Fabriquer les paquets sur sa machine (Podman, sans GitHub) : `scripts/package_local.sh ~/.cache/ps2-native-pkg linux windows`.

## Règles

- Aucune émulation PS2 ([`CLAUDE.md`](CLAUDE.md)).
- Le code généré par `ps2-recomp` est dérivé du jeu : il ne doit être ni versionné ni distribué.
- L'ISO est ouverte en lecture seule ; l'extraction refuse un dossier non vide et n'écrase jamais de fichier.
- Utilisez uniquement des jeux que vous possédez légalement.
