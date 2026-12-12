# Guide complet du projet (français)

Ce guide explique **ce que fait chaque fichier**, **comment les morceaux s'enchaînent**, **ce qui a été corrigé et pourquoi**, et **où modifier quoi** si vous voulez changer quelque chose vous-même. Les décisions détaillées sont dans [`docs/decisions/DECISIONS.md`](decisions/DECISIONS.md) (numéros DEC-xxx), les problèmes connus dans [`docs/technical/KNOWN_ISSUES.md`](technical/KNOWN_ISSUES.md) (ISSUE-xxx).

> Les numéros de ligne indiqués (`fichier:ligne`) correspondent à l'état du dépôt au moment de la rédaction (décembre 2026). Si une ligne a bougé, cherchez le nom indiqué (`grep -n NOM fichier`).

---

## 1. L'idée en une minute

Le jeu PS2 (ici *Dragon Ball Z Budokai*, SLPS-25174) n'est **pas émulé**. À la place :

1. on **lit l'ISO** que l'utilisateur possède (jamais fournie par le projet) ;
2. on **désassemble** l'exécutable MIPS (R5900) du jeu ;
3. on **traduit chaque fonction en C** (recompilation statique) ;
4. le **compilateur C** (Zig/clang, fourni dans les paquets) en fait une bibliothèque native `game.so` / `game.dll` ;
5. un **runtime natif** remplace les services de la console : noyau, son, cartes mémoire, manettes, affichage (GS → Vulkan / OpenGL / Direct3D 11 / CPU).

```text
 ISO du joueur ──► ps2-analyze (ISO 9660, SYSTEM.CNF, ELF)
                     │
                     ▼
               ps2-disasm (R5900 → fonctions, branches, appels)
                     │
                     ▼
               ps2-recomp (IR → code C)   ps2-vurecomp (microcode VU1 → C)
                     │                           │
                     └──────────► compilateur C (Zig) ──► game.so / game.dll
                                                             │
                                                             ▼
   ps2-launcher ──lance──► ps2-game (= engine/host/ps2_runner.c + runtime)
                                │
         ┌──────────────┬───────┴────────┬────────────────┬──────────────┐
         ▼              ▼                ▼                ▼              ▼
    noyau EE       IOP natif (son,   VIF1/VU1 (fil   GS (fil dédié)   fenêtre SDL3
   ps2_kernel.c    cartes, manettes) dédié)          ps2_gs.c →       ps2_window.c
                   ps2_iop_*.c       ps2_vif/vu1     ps2_gpu*.cpp     ps2_live.c
```

Pourquoi recompiler sur la machine du joueur ? Parce que le code C généré est **dérivé du jeu** : on n'a pas le droit de le distribuer. Le paquet contient donc le lanceur + un compilateur (Zig), et c'est le PC du joueur qui fabrique sa propre version native à partir de son ISO (DEC-063). C'est aussi pour cela que **Zig reste dans les paquets** même si le build GitHub ne compile plus le jeu.

---

## 2. Carte des fichiers : qui fait quoi

### 2.1 Outils en ligne de commande (`tools/`)

| Fichier | Rôle | Exemple |
|---|---|---|
| `tools/ps2-analyze/main.cpp` | Analyse une ISO en lecture seule, rapport JSON, extraction sûre | `ps2-analyze jeu.iso --sha256 --report r.json --extract out/` |
| `tools/ps2-disasm/main.cpp` | Désassemble l'ELF du jeu, trouve les fonctions | `ps2-disasm jeu.iso --listing l.txt` |
| `tools/ps2-recomp/main.cpp` | Traduit les fonctions EE en C | `ps2-recomp jeu.iso --select all --out module.c --image-out image.bin` |
| `tools/ps2-vurecomp/main.cpp` | Traduit les microprogrammes VU1 en C | `ps2-vurecomp jeu.iso --out vu1.c` |
| `tools/run_tests.py` | Lance tous les tests et ouvre un rapport HTML | `python3 -I tools/run_tests.py` |
| `tools/oracle/*.py` | Compare notre désassembleur à `objdump` / `llvm-objdump` | via ctest |
| `tools/vuasm/vuasm.py` | Petit assembleur VU pour les tests | — |

### 2.2 Moteur : analyse et recompilation (`engine/`, en C++20)

| Dossier / fichier | Rôle |
|---|---|
| `engine/core/` | Briques communes : lecture d'octets bornée (`byte_reader.hpp`), erreurs, JSON, SHA-256 |
| `engine/iso/iso9660.cpp`, `ps2_disc.cpp` | Lecture du système de fichiers ISO 9660 ; vérifie chaque offset/taille (ISO traitée comme malformée) |
| `engine/formats/elf.cpp` | Lecture de l'exécutable ELF PS2 |
| `engine/formats/system_cnf.cpp` | `SYSTEM.CNF` : trouve le nom de l'exécutable (`SLPS_251.74`) |
| `engine/formats/afs.cpp` | Archives AFS (données du jeu) |
| `engine/formats/ps2_zip.c`, `ps2_inflate.c`, `ps2_png.c` | Lecture des packs de textures (.zip contenant des .png), sans dépendance externe ; un .zip sur le disque n'est jamais lu en entier (`ps2_zip_open_file`, ZIP64, DEC-104) |
| `engine/extractor/extract.cpp` | Extraction : refuse un dossier non vide, n'écrase jamais, refuse `..` |
| `engine/loader/executable.cpp` | Charge l'exécutable depuis une ISO ou un ELF |
| `engine/ee/ee_decode.cpp`, `ee_isa.hpp`, `ee_ops.def` | Décodage des instructions R5900 (MIPS + MMI + COP1 + VU0) |
| `engine/ee/ee_format.cpp` | Affichage texte des instructions |
| `engine/ee/analysis.cpp` | Découverte des fonctions, branches, appels |
| `engine/ir/ir.cpp`, `lift.cpp` | Représentation intermédiaire (IR) : chaque instruction → opérations simples |
| `engine/ir/idle.cpp` | Détection des boucles d'attente active (sautées sans changer ce que le jeu observe, DEC-039) |
| `engine/backends/c/c_emitter.cpp` | IR → code C |
| `engine/vu/vu_isa.cpp`, `vu_recomp.cpp`, `*.def` | Décodage et traduction en C du microcode VU1 (DEC-017) |
| `engine/analyzer/report.cpp` | Rapport JSON d'analyse |

### 2.3 Moteur : runtime natif (ce qui remplace la console, en C)

| Fichier | Rôle |
|---|---|
| `engine/host/ps2_runner.c` | **Le programme `ps2-game`** : charge `game.so`, crée la fenêtre, lance les fils EE / VU / GS, relie les réglages du menu du jeu (fonctions `graft_get` / `graft_set`) |
| `engine/runtime/ps2_runtime.c` | État du processeur EE invité (registres) utilisé par le code recompilé |
| `engine/runtime/ps2_fpu.c`, `ps2_float.h` | Flottants PS2 (arrondi vers zéro, pas de dénormaux) reproduits exactement |
| `engine/runtime/ps2_vu0.c` | Instructions VU0 en mode macro (COP2) |
| `engine/runtime/ps2_kernel.c` | Noyau EE natif : threads, sémaphores, interruptions (DEC-018) |
| `engine/runtime/ps2_timer.c` | Minuteurs EE calculés depuis l'horloge invitée |
| `engine/runtime/ps2_hw.c` | Registres matériels : DMA, GIF (DEC-014) |
| `engine/runtime/ps2_vif.c`, `ps2_vu1.c` | VIF1 et exécution des microprogrammes VU1 recompilés |
| `engine/runtime/ps2_pipe.c` | Files entre les fils EE → VIF1 → GS (DEC-046) |
| `engine/runtime/ps2_iop.c` | Côté IOP natif, protocole SIF (DEC-019) |
| `engine/runtime/ps2_iop_cri.c` | Pilote son CRI ADX (musiques, voix) |
| `engine/runtime/ps2_iop_am.c`, `ps2_iop_sesq.c`, `ps2_iop_midi.c` | Pilote son AMSOUND et ses séquenceurs (effets, MIDI) |
| `engine/runtime/ps2_hsyn.c` | Synthétiseur des bruitages + voix SPU2 + réverbération (DEC-065, DEC-066) |
| `engine/runtime/ps2_iop_sdr.c` | Pilote SDR (accès à LIBSD) |
| `engine/runtime/ps2_iop_mc.c`, `ps2_mcard.c` | Cartes mémoire (sauvegardes) |
| `engine/runtime/ps2_iop_pad.c` | Pilote manettes PADMAN |
| `engine/graphics/ps2_gs.c` | **Graphics Synthesizer** : flux GIF, registres, transferts mémoire, lecture de l'image (PCRTC) |
| `engine/graphics/ps2_gpu.cpp` | Rendu GPU des primitives GS, indépendant de l'API (DEC-079, DEC-086) |
| `engine/graphics/ps2_gpu_vk.cpp` / `_gl.cpp` / `_d3d11.cpp` | Les trois API : Vulkan 1.3, OpenGL 4.3, Direct3D 11 |
| `engine/graphics/ps2_gs_sw.c` | Rendu CPU (aucun GPU requis), même calcul pixel que le shader |
| `engine/graphics/shaders/gs_draw.frag/.vert` | Le shader : test Z, alpha, mélange, textures, comme le GS |
| `engine/graphics/ps2_texpack.c` | Packs de textures (onglet Mods) |
| `engine/graphics/ps2_texcache.cpp` | Cache des textures d'un pack : PNG décodés sur des threads à part, préchargement, niveaux réduits (DEC-106) |
| `engine/graphics/ps2_upscale.c` | Textures HD : agrandissement x2 à x8, « art numérique » ou « art standard » (DEC-096) |
| `engine/input/ps2_ds2.c`, `ps2_input.c` | DualShock 2 présentée au jeu + correspondance clavier/manette |
| `engine/input/ps2_touch.c` | Commandes tactiles à l'écran (DEC-110) : place des boutons, doigts, état manette ; dessinées par `ps2_window.c` (`touch_draw`) |
| `engine/platform/ps2_window.c` | Fenêtre SDL3, `display.ini`, mise à l'échelle, plein écran, VSync, HDR (DEC-095) |
| `engine/platform/ps2_live.c` | Boucle d'affichage, cadence 60/30 i/s **jamais plus vite que le temps réel** |
| `engine/platform/ps2_audio.c` | Sortie son SDL3 |
| `engine/platform/ps2_host_input.c` | Lecture des manettes de l'hôte (Xbox, PlayStation, Deck…) |
| `engine/platform/ps2_mcard_store.c` | Fichier `save/card0.ps2` sur le disque, écriture protégée |
| `engine/platform/ps2_fiber.c`, `ps2_thread.h`, `file.cpp` | Fibres (dont arm64 Android, DEC-109), fils, fichiers : parties propres à Windows / Linux / Android |

### 2.4 Jeu, lanceur, scripts

| Fichier | Rôle |
|---|---|
| `games/dbz_budokai/dbz_graft.c/.h` | **Greffes natives** propres à DBZ Budokai : page « グラフィクス » ajoutée au menu 画面設定 du jeu (format, 30/60 i/s, plein écran, taille, résolution, filtre, V-sync, HDR, rendu), entrée EXIT de l'écran titre (DEC-097, JAP seulement), caméra 16:9 / 16:10 ; versions US et PAL depuis DEC-129 (table `builds`, libellés latins de `dbz_latin_labels.inc`) |
| `games/dbz_budokai/dbz_texplaces.c/.h` | Noms des images des packs désignées par leur place sur le disque (`DATA_JP/eNNNN_0x…_tNNN.png`) : originaux lus dans `/USR/DATA_JP.AFS` au lancement (DEC-107) |
| `launcher/ps2_launcher.c` | Le lanceur (fenêtre, manette, onglets Jouer / Manette / Mods : activer, importer, retirer des mods) |
| `engine/runtime/ps2_mods.c/.h` | **Mods** (DEC-101) : lecture de `mod.json`, valeurs écrites en mémoire, couche disque des fichiers AFS remplacés |
| `engine/formats/ps2_json.c/.h` | Petit lecteur JSON borné (mods) |
| `engine/platform/ps2_mods_scan.c/.h` | Liste des mods du dossier `mods` (dossiers et .zip) et de leurs textures, pour le lanceur et le jeu |
| `games/dbz_budokai/assets/dbz_amt.c`, `dbz_amo.c` | Formats du jeu (DEC-102) : textures #AMT (décodage, nom de pack), modèles #AMO, paquets #AMB |
| `tools/dbz-studio/` | **DBZ Studio** (Qt 6, DEC-102) : archives AFS, textures en PNG, agrandissement HD en mod, modèles 3D, éditeur de mods |
| `launcher/launcher_core.c` | Logique du lanceur sans fenêtre (chemins, `.ini`, packs) — testée par `tests/launcher/` |
| `scripts/play_game.py` | Recompiler + lancer depuis les sources (développeur) |
| `scripts/package_steamdeck.py` | Fabrique le paquet Linux / Steam Deck (.tar.gz, .deb, .rpm, **AppImage**) |
| `scripts/package_windows.py` | Fabrique le paquet Windows (.zip) |
| `scripts/package_local.sh` | Fabrique les deux paquets sur votre machine avec Podman (sans GitHub) |
| `scripts/package_android.sh` | Fabrique l'**APK bêta Android** (DEC-109) avec Podman : `scripts/package_android.sh ~/.cache/ps2-android-pkg ICONE.png` ; seulement quand on le demande |
| `android/` | Manifeste et activités Java de l'APK (`LauncherActivity`, `GameActivity`) |
| `scripts/package_studio.sh`, `package_studio.py` | Fabrique les paquets de **DBZ Studio** à part (AppImage, .tar.gz, .zip Windows), Qt 6.8.3 compilé depuis ses sources (DEC-103) |
| `scripts/llvm-mingw-x86_64.cmake` | Compilation Windows depuis Linux |
| `.github/workflows/build.yml` | Build GitHub : **paquets joueurs uniquement** (DEC-087) |

### 2.5 Tests (`tests/`)

`ps2-tests` regroupe les tests unitaires (`tests/test_*.cpp`), les tests du GS (`tests/gs/`, comparés pixel par pixel entre Vulkan, OpenGL, CPU), du noyau (`tests/kernel/`), des manettes, du lanceur, du VU et des petits programmes « homebrew » écrits pour le projet. Les tests sur la vraie ISO ne tournent que si `PS2_TEST_ISO_SLPS25174` pointe vers votre ISO (jamais dans le dépôt ni sur GitHub).

---

## 3. Où modifier quoi (avec exemples)

### 3.1 Ajouter une taille de fenêtre

`games/dbz_budokai/dbz_graft.c:100` et `engine/platform/ps2_window.c:319` (`kSizes`) : **les deux listes doivent rester identiques**, triées par surface (24 tailles depuis DEC-095, de 640×480 à 3840×2160).

```c
const int dbz_window_sizes[DBZ_SIZE_COUNT][2] = {
    {640, 480},   {800, 600},   {960, 720},   {1176, 664},  {1024, 768},  ...
```

Exemple : ajouter 3440×1440 → insérez `{3440, 1440}` à sa place (par surface) dans les deux listes **et** augmentez `DBZ_SIZE_COUNT` dans `dbz_graft.h` (de 24 à 25) ; mettez à jour les attentes de `tests/gs/test_window.c`. Le libellé affiché se construit tout seul (`"%dx%d"`, `value_text`, ligne ~701). Les tailles plus grandes que le bureau ne sont pas proposées dans le jeu.

### 3.2 Changer l'élargissement de la caméra en 16:9 / 16:10

`games/dbz_budokai/dbz_graft.c:90-91`

```c
#define CAM_16_9 0x3f400000u  /* 0.75 = (4/3) / (16/9) */
#define CAM_16_10 0x3f555555u /* 0.8333 = (4/3) / (16/10) */
```

Ce sont des flottants IEEE écrits en hexadécimal : le facteur horizontal de la caméra du jeu. 0.75 = image 4:3 étirée à 16:9 sans déformation. Ne changez la valeur que pour un autre format d'écran (ex. 21:9 → (4/3)/(21/9) = 0.5714 = `0x3f124925`), sinon les personnages seraient déformés.

### 3.3 Réglages d'affichage (`display.ini`)

Le fichier est dans `~/.local/share/dbz-budokai-recomp/display.ini` (Linux, Steam Deck) ou `%APPDATA%\dbz-budokai-recomp\display.ini` (Windows) ; avant la v0.0.53 : `~/.local/share/ps2-native/dbz-budokai/` (copié automatiquement, DEC-092). Il est lu par `engine/platform/ps2_window.c:79-158`.

```ini
aspect = 16:9          # 4:3, 16:9, 16:10
fps = 60               # 60 ou 30
window = 1280x800      # taille de la fenêtre
fullscreen = false
vsync = true           # synchronisation verticale
integer_scale = false  # agrandissement par multiples entiers (pixels nets)
internal_scale = auto  # auto (NATIVE : taille de l'image à l'écran, DEC-108) ou off (résolution de la console, DEC-105) ; 1 à 4 d'un ancien fichier : NATIVE dans le jeu
dynamic_scale = 0      # 1 : taille du rendu baissée d'un huitième à la fois (jusqu'à la moitié) tant que la machine ne tient pas 60 images/s (DYNAMIC, DEC-105 / DEC-108) ; 0 : jamais
renderer = auto        # auto, vulkan, opengl, direct3d11, cpu
filter = linear        # nearest, linear (BILINEAR dans le jeu), sharp
hdr = 0                # 1 : HDR si l'écran l'est (DEC-095), sinon SDR
```

Pour ajouter une clé : ajoutez un `else if (!strcmp(key, "maclé"))` dans cette fonction, le champ correspondant dans `Ps2WindowOptions` (`ps2_window.h`), et son écriture côté lanceur (`launcher/launcher_core.c:316`, section « display.ini keys »).

Les noms acceptés sont dans `engine/platform/ps2_window.c:150` (formats) et `:163` (rendus).

### 3.4 Lignes de la page « グラフィクス » du menu du jeu

`games/dbz_budokai/dbz_graft.c` :
- `ROW_Y(r)` (ligne ~665) : position verticale de chaque ligne (`106 + 22 × r` sur la page グラフィクス, 11 lignes depuis DEC-105 : DYNAMIC) ;
- `VALUE_SLOT` (ligne ~669) : numéros des sprites des valeurs (27 + ligne, après les sprites des lignes 5 à 26) ;
- une ligne de plus demande un libellé (`P_*`, glyphes `DL(...)`) et une texture « donneuse » jamais affichée par ce menu ni par 明度調整 / レイアウト変更 (`donor_tex` ; DYNAMIC emprunte la 0, titre « オプション ») ;
- les « donneurs » : les libellés sont **composés à partir des glyphes du jeu lui-même**, déjà en mémoire (aucune image du jeu n'est stockée dans le dépôt). Chercher `donor` dans le fichier.

Exemple : pour espacer davantage les lignes, passez `22.0f` à `23.0f` — vérifiez que 11 lignes tiennent encore au-dessus du cadre de description (106 + 23 × 10 = 336).

### 3.4 bis Entrée EXIT de l'écran titre (DEC-097)

`games/dbz_budokai/dbz_graft.c` : `patches` (ligne ~942) donne le texte, la hauteur des capitales, l'épaisseur du trait et la position (`x` < 0 : texte centré) de « EXIT » et de sa description « EXIT THE GAME » ; `title_setup` (ligne ~1225) ajoute l'entrée, `title_menu` (ligne ~1267) ferme le jeu par le rappel `graft_quit` de `engine/host/ps2_runner.c:593`. Exemple : pour « QUIT », remplacez `"EXIT"` par `"QUIT"` et ajoutez la lettre Q dans `letter_hit` (traits en coordonnées d'une case de 18 lignes).

Quand le jeu affiche lui-même コンティニュー, EXIT devient la 4e entrée : `item4_data` (ligne ~1105) écrit texture et cadres dans le remplissage du fichier de l'écran titre, quelle que soit l'adresse où le jeu l'a lu (`title_ama`, d'après le pointeur 0x5ea454 ; constantes `*_OFF` et `X_*` juste au-dessus : `X_H` = hauteur de la texture, position y 303 de l'entrée et 298 de Puar), `item4_create` (ligne ~1165) crée les deux tâches, `title_moved` (ligne ~1250) place barre, Puar et description, `item4_watch` (ligne ~1212) les retire quand le jeu change d'écran. Essai : `PS2_RUNNER_POKE=005e7c30=1` force le cas コンティニュー (fichier à 0x795000) ; le vrai cas (fichier ailleurs) s'obtient par ロードゲーム, puis croix dans le menu principal.

### 3.4 quater Brouillard du GS (DEC-098)

`engine/graphics/shaders/gs_draw.frag:437` : la formule du brouillard (après la fonction de texture) ; `engine/graphics/ps2_gpu.cpp:991` et `engine/graphics/ps2_gs_sw.c:476` : F interpolé sur un triangle, F du dernier sommet pour un sprite. Exemple : pour ne jamais interpoler F, retirer `F_FOG_INTERP` aux deux endroits, puis `ctest -R gs-` (la série `fog` vérifie l'interpolation). Les grandes images d'une échelle interne sont remplies à partir des tampons GPU recopiés d'abord (`ps2_gpu.cpp:1691`). Pour tester un changement d'échelle en cours de partie : `PS2_RUNNER_SCALE_AT=19010:2` (échelle 2 à la VBLANK 19010).

### 3.4 ter Textures HD (DEC-096)

- `engine/graphics/ps2_upscale.c` : l'algorithme. Dans le style « art numérique », `0.75f / n` (largeur de la transition d'un contour) et le seuil `con - 20.0f` (contraste à partir duquel un contour est rendu net) sont les deux réglages ; vérifier avec `ctest -R upscale` ;
- `engine/graphics/ps2_gpu.cpp:480` : `kRepMaxWords`, 256 Mio de textures de remplacement au plus (128 Mio sur les GPU qui ne lisent pas plus dans un tampon : lavapipe, OpenGL de Mesa, Direct3D 11, DEC-106) ; `ps2_gpu_set_upscale` (ligne ~1873) ;
- lanceur : l'agrandissement automatique n'y est plus proposé (DEC-101) ; le moteur le garde pour les tests (`PS2_RUNNER_TEXTURE_UPSCALE`). Les textures HD se font maintenant avec DBZ Studio, page Agrandissement HD (§3.6 bis), qui écrit un mod.

### 3.5 Touches clavier par défaut

`engine/input/ps2_input.c:44` et suivantes : table `{bouton DualShock, touche clavier, bouton manette hôte, …}`.

```c
{PS2_DS2_CROSS, K_X, PS2_HOST_SOUTH, -1},   // Croix = touche X ou bouton bas (A sur Xbox)
```

Les codes `K_*` sont les codes USB HID listés ligne 10. Le joueur peut aussi tout changer dans l'onglet **Manette** du lanceur, sans recompiler.

### 3.6 Packs de textures

`engine/graphics/ps2_texpack.c` :
- `name_hash` (ligne ~53) : un fichier est reconnu si son nom **commence** par les 16 chiffres hexadécimaux de la texture, suivi éventuellement de `_`, `-`, espace ou `.` et de mots libres. Exemples valides : `0123456789abcdef.png`, `0123456789abcdef_goku_visage.png` ;
- `read_list` (ligne ~66) : un fichier `textures.txt` dans le zip peut associer n'importe quel nom à une texture, il est prioritaire :
  ```text
  0123456789abcdef = goku/visage_hd.png
  ```
- `MAX_LIST` (ligne 14) : taille maximale de `textures.txt` (4 Mo).

### 3.6 bis Mods et DBZ Studio (DEC-101, DEC-102)

- Format de `mod.json` : commentaire en tête de `engine/runtime/ps2_mods.h` ; lecture dans `ps2_mod_parse` (`engine/runtime/ps2_mods.c:96`), limites `PS2_MOD_MAX_*` dans le `.h`.
- Valeurs écrites à chaque VBLANK : `ps2_mods_patch` (`ps2_mods.c:233`), appelé par `runner_vblank` (`engine/host/ps2_runner.c:689`) ; chargement des mods : `mods_load` (`ps2_runner.c:505`).
- Fichiers d'AFS remplacés : `ps2_mod_disc_replace` (`ps2_mods.c:375`). Un fichier doit tenir à la place de l'original (le jeu plante si une entrée est déplacée, ISSUE-117).
- Mémoire des textures de remplacement (256 Mo, libération des non affichées) : `add_rep` / `load_rep` (`engine/graphics/ps2_gpu.cpp:485`, `:521`).
- Images d'un pack nommées par leur place sur le disque (`DATA_JP/eNNNN_0x…_tNNN.png`, DEC-107) : nommées au lancement par `dbz_texplaces_name` (`games/dbz_budokai/dbz_texplaces.c`), dessinées sur leur zone par `pack_area` (`engine/graphics/ps2_gpu.cpp:721`) ; ligne `runner: texture pack: N textures named by their place on the disc`.
- Décodage des PNG d'un pack (DEC-106) : `engine/graphics/ps2_texcache.cpp`, sur des threads à part ; tout le pack est préchargé en mémoire au lancement, dans la limite d'un quart de la RAM (`auto_budget`, ligne ~87 ; `PS2_RUNNER_TEXTURE_CACHE_MB=N` pour une autre limite) ; nombre de threads : `auto_workers` (ligne ~103). Une texture pas encore prête est dessinée avec l'original quelques images. Niveaux réduits (mipmaps) faits par `mip_chain`, lus par `rep_sample` dans `gs_draw.frag` (~ligne 263).
- DBZ Studio : préréglages d'agrandissement `kPresets` (`tools/dbz-studio/studio_window.cpp:70`), côté maximum `kMaxSide` (`:63`), création du mod HD `makeHdMod` (`:858`), remplacement d'une texture `replaceTextureInMod` (`:716`), d'une entrée d'archive `replaceEntryInMod` (`:497`). Lancer : `build/dbz-studio`. Captures sans écran : `DBZ_STUDIO_SCREENSHOTS=<dossier> QT_QPA_PLATFORM=offscreen build/dbz-studio`.
- Nom de pack d'une texture du disque : `dbz_amt_pack_name` (`games/dbz_budokai/assets/dbz_amt.c:92`).

### 3.6 ter DBZ Studio : audio, vidéo, 3D, GameCube, kit HD x4 (DEC-137 à DEC-142)

Chaque page est un fichier qui s'enregistre avec `DBZ_STUDIO_PAGE(ordre, "Nom", fabrique)` (`tools/dbz-studio/pages/page_registry.h`) ; un nouveau fichier `.cpp` dans `media/`, `model3d/`, `gamecube/`, `modkit/` ou `menus/` est compilé sans toucher à `CMakeLists.txt`.

- **Audio ADX** (`tools/dbz-studio/media/audio_page.cpp:658`) : codec ADX `adx_codec.c`, FLAC `flac_codec.c`, WAV `wav_io.c` ; MP3 écrit seulement par `ffmpeg` ou `lame` trouvés dans le PATH (`mp3EncoderPath`, `audio_convert.cpp:199`), lu par minimp3 (`mp3_decode`, `media/mp3_decode.c:11`, DEC-142).
- **Vidéo SFD** (`media/video_page.cpp:1027`, travail par lots `run`, ligne 850 ; lecture `openPlayer` ligne 552 et fil de décodage `PictureFeed` ligne 157 ; images PNG agrandies `exportPictures` ligne 750, DEC-142 ; images par `mpeg_video_open`, `media/mpeg_video.c:41`) : démultiplexage `sfd_demux` (`media/sfd.c:56`), index des images `sfd_video_index` (`sfd.c:149`), conteneurs `build_mkv` / `build_avi` / `build_mp4` (`media/mux.c:154`, `:275`, `:384`). Sortie par défaut : `<données>/textures/video`. Aperçu : copie MKV dans `<données>/cache/video-preview`, ouverte par le lecteur du système.
- **Visionneuse 3D** (`model3d/model_page.cpp:443`) : décodage `dbz_amg_decode` (`games/dbz_budokai/assets/dbz_amg.c:158`), maillage `buildAmoMesh` (`model3d/amo_mesh.cpp:119`, règle des textures ligne 125), rendu `renderMesh` (`model3d/soft_raster.cpp:76`), export `objWrite` (`model3d/obj_io.cpp:22`), réécriture `objApplyToAmo` (`obj_io.cpp:140`) qui s'appuie sur `dbz_amg_set_vertex` (`dbz_amg.c:365`). Un OBJ ne se réécrit que sur le modèle dont il vient, sans ajouter ni retirer de sommet.
- **GameCube** (`gamecube/gamecube_page.cpp:547`) : lecteurs `games/dbz_budokai/assets/gc/` (`gc_disc`, `gc_gx`, `gc_formats`). Captures sans écran avec un disque : `DBZ_STUDIO_GC_ISO=<iso>`.
- **Kit mod HD x4** (`modkit/modkit_page.cpp:387`) : versions visées `hdTargets` (`modkit/hd_check.cpp:8`, à tenir à jour avec `launcher-qt/resources/games.json`), lecture du nom `hdParseName` (`:33`), vérifications `hdCheck` (`:74`). Captures sans écran avec des images : `DBZ_STUDIO_HDKIT_DIR=<dossier>`.
- Launcher Qt, écran Mods (DEC-136) : `launcher-qt/core/ModManager.hpp:81` (analyse des conflits `analyse`, ligne 107), page `launcher-qt/ui/ModsPage.cpp` ; ordre de priorité lu par `ps2_mods_sort` (`engine/platform/ps2_mods_scan.c:65`).

### 3.7 Mémoire GPU réservée aux images de rendu

`engine/graphics/ps2_gpu.cpp:110` — `kTargetsMax = 6` : nombre de tampons (image / Z) gardés sur le GPU, 16 Mo chacun. Plus = moins de relectures, mais plus de mémoire vidéo. Sur le Steam Deck (mémoire partagée), 6 suffit pour le jeu (DEC-086).

### 3.7 bis Analyse du matériel et plafonds mémoire des textures HD (DEC-135)

Statut : **Testé** (Linux x86-64, RTX 5060). Windows x86-64 / ARM64 et Android arm64 : code compilé, jamais exécuté (⚠).

**Fichier à modifier : `engine/platform/ps2_hwconfig.h`** (tout en haut, recompiler le jeu après modification) :

| Ligne | Valeur par défaut | Rôle |
|---|---|---|
| 1 | `// HARDWARE RESOURCE CONFIGURATION` | titre du bloc |
| 2 | `#define HARDWARE_SCANNER_ENABLED true` | `true` : la machine est analysée au lancement ; `false` : aucune analyse, budgets standard |
| 3 | `#define MAX_RAM_USAGE_PERCENT 20` | plafond des textures HD décodées en RAM, en % de la RAM **disponible** au lancement |
| 4 | `#define MAX_VRAM_USAGE_PERCENT 10` | plafond du tampon GPU des textures de remplacement, en % de la mémoire du GPU |
| 8 | `#define STANDARD_TEXTURE_RAM_BUDGET_MB 2048` | budget RAM quand l'analyse est désactivée ou que la RAM est inconnue |
| 9 | `#define STANDARD_TEXTURE_VRAM_BUDGET_MB 256` | budget GPU quand l'analyse est désactivée ou que la mémoire du GPU est inconnue (OpenGL, Direct3D 11) |
| 12 | `#define MIN_TEXTURE_RAM_BUDGET_MB 256` | minimum technique RAM (en dessous, une seule texture HD ne tiendrait pas) |
| 13 | `#define MIN_TEXTURE_VRAM_BUDGET_MB 64` | minimum technique GPU |

Ce sont des **plafonds, jamais des objectifs** : rien n'est alloué pour les atteindre. Sans pack de textures, ils n'ont aucun effet.

**Ce que l'analyse détecte** (`engine/platform/ps2_hwprofile.c`, `ps2_hw_scan_system`) :
- processeur : nom (instruction CPUID sur x86, `/proc/cpuinfo` sur Linux ARM / Android, registre sur Windows ARM64), architecture (x86-64 / ARM64), cœurs physiques, threads de la machine et threads utilisables par le processus ;
- RAM totale et RAM disponible (`/proc/meminfo` `MemAvailable` sous Linux / Android, `GlobalMemoryStatusEx` sous Windows) ;
- GPU (par le moteur de rendu Vulkan) : nom, fabricant (identifiant PCI), pilote, intégré / dédié / logiciel, mémoire du GPU (tas « device-local »), mémoire encore libre si le pilote offre `VK_EXT_memory_budget` ;
- écran principal : résolution en pixels et fréquence (SDL) ;
- système : Windows (10 / 11 et build), Linux (nom de la distribution, `/etc/os-release`), SteamOS, Android ; Steam Deck reconnu par la carte mère (`/sys/class/dmi/id/board_name` = `Jupiter` ou `Galileo`, fabricant `Valve`) ;
- classe d'appareil : PC haut de gamme, milieu de gamme, entrée de gamme, Steam Deck, Android, limité (`ps2_hw_device_class`). Elle est écrite dans le journal ; elle ne change aucun réglage. Le profil DEC-122 (résolution interne en « auto », fils de travail) reste décidé comme avant.

Tout est en lecture seule ; aucune mesure de performance n'est ajoutée (la mesure du cœur DEC-122 est inchangée).

**Calcul des plafonds** (`ps2_hw_budget`, fonction pure testée) :
- RAM : `MAX_RAM_USAGE_PERCENT` % de la RAM disponible (de la RAM totale si la disponible est inconnue). Le cache garde aussi sa propre limite (un quart de la RAM, ou la taille de la liste d'usage DEC-132) : c'est la plus petite des deux qui s'applique.
- GPU : `MAX_VRAM_USAGE_PERCENT` % de la mémoire du GPU, et jamais plus de 256 Mo ni du plus grand tampon lisible par le GPU (limites déjà existantes).
- GPU intégré, Steam Deck, Android, GPU logiciel : la mémoire « vidéo » est de la RAM ; la part GPU est donc **retirée** du plafond RAM (les deux ensemble restent dans `MAX_RAM_USAGE_PERCENT`).
- Chaque plafond vaut au moins son minimum technique (`MIN_*`) ; le journal le signale (« raised to the technical minimum »).

Exemples (fonction testée, `tests/gs/test_hwprofile.c`) : PC Ryzen 5 5600 + RTX 5060 8 Go, 40 Go libres → RAM 8000 Mo, GPU 815 Mo (en pratique 256 Mo, limite existante). Steam Deck, 11 Go libres, 1 Go de mémoire GPU annoncée → GPU 102 Mo, RAM 2098 Mo. Portable Ryzen 3 5300U, 5 Go libres, 512 Mo → GPU 64 Mo (minimum), RAM 949 Mo.

**Où c'est appliqué** :
- cache des PNG décodés : `ps2_gpu_set_texpack` (`engine/graphics/ps2_gpu.cpp`, commentaire « DEC-135: an automatic budget ») ;
- tampon GPU des remplacements (`B_REP`, et sa copie en RAM `rep_data`) : `ps2_gpu_set_texture_budgets` (`ps2_gpu.cpp`) ;
- appel au lancement, avant l'ouverture du pack : `runner_hw_scan` (`engine/host/ps2_runner.c:708`), calcul `ps2_hw_budget` (`engine/platform/ps2_hwprofile.c:326`), analyse `ps2_hw_scan_system` (`ps2_hwprofile.c:426`), application `ps2_gpu_set_texture_budgets` (`engine/graphics/ps2_gpu.cpp:2515`).

**Quand un plafond est atteint** : comme avant, les textures dessinées le moins récemment sont libérées et rechargées quand elles réapparaissent ; en attendant (quelques images) la texture d'origine est dessinée. La qualité n'est jamais réduite. Message unique dans `game.log` : `texture pack: N MiB of replacements reached (GPU budget), the unused ones are dropped`.

**Journal** (`game.log`), une ligne au lancement :
```text
runner: hardware scan class high-end PC; os Linux Ubuntu 26.04.1 LTS; cpu "AMD Ryzen 5 5600 6-Core Processor" x86-64, 6 cores, 12 threads (12 usable); ram 62173 MiB, available 51317 MiB; gpu "NVIDIA GeForce RTX 5060" NVIDIA discrete, driver NVIDIA, vram 8151 MiB, available 7300 MiB; screen 1920x1080 60 Hz; budgets: textures ram 10263 MiB, gpu 815 MiB (20 % of available RAM, 10 % of GPU memory)
```
Analyse désactivée : `runner: hardware scan off (ps2_hwconfig.h): budgets: textures ram 2048 MiB, gpu 256 MiB (scanner off: standard budgets)`.

**Désactiver l'analyse** : ligne 2, `#define HARDWARE_SCANNER_ENABLED false`, puis recompiler. Les budgets deviennent `STANDARD_*` (lignes 8 et 9), sans lire le matériel.

**Conséquences d'un changement** :
- `MAX_RAM_USAGE_PERCENT` plus haut : plus de textures HD gardées décodées, moins de rechargements (moins d'images d'origine affichées brièvement), plus de RAM utilisée par le jeu. Plus bas : moins de RAM, plus de décodages pendant le jeu (processeur plus occupé, textures d'origine visibles un instant plus souvent).
- `MAX_VRAM_USAGE_PERCENT` plus haut : sans effet au-delà de 256 Mo (limite existante). Plus bas : moins de textures HD présentes sur le GPU en même temps ; avec un pack très lourd (4K / 8K), certaines textures d'une même scène peuvent rester à l'original jusqu'à ce que de la place se libère.
- Minimums `MIN_*` : à ne pas baisser (en dessous, une texture HD 4K avec ses niveaux réduits, 85 Mo, ne tient plus).
- `PS2_RUNNER_TEXTURE_CACHE_MB=N` (variable d'environnement, existante) fixe toujours le cache RAM à N Mo exactement, sans plafond (ligne `runner: texture cache N MiB (PS2_RUNNER_TEXTURE_CACHE_MB, over the hardware budget)`).

**Limites connues** :
- mémoire du GPU et nom du pilote lus seulement avec le moteur Vulkan ; OpenGL et Direct3D 11 : budget GPU standard ;
- l'architecture du GPU (génération) n'est pas nommée : seuls le fabricant, le nom et le pilote le sont ;
- la limite mémoire d'un conteneur (cgroups) n'est pas lue ;
- les plafonds sont fixés au lancement ; ils ne suivent pas la mémoire libérée ou prise ensuite par d'autres programmes ;
- la zone de transfert vers le GPU (64 Mo en RAM avec un pack) n'est pas comptée dans les plafonds.

### 3.8 Cadence d'affichage

`engine/platform/ps2_live.c` (vers la ligne 204, `SDL_DelayPrecise`) : attente entre deux images pour ne **jamais** aller plus vite que la console (60 images/s NTSC). Ne pas supprimer cette attente : le jeu tournerait en accéléré.

Rendu NATIVE (AUTO) : `auto_scale` (`ps2_live.c:137`) envoie au rendu la taille de l'image à l'écran (`ps2_window_picture_size`), `native_scale` (`engine/graphics/ps2_gpu.cpp:1821`) en tire l'échelle fractionnaire n/d de chaque axe (DEC-108). La baisse automatique (DEC-070 / DEC-105) est à la ligne ~216 : seulement si `dynamic_scale = 1`, d'un huitième de la taille à la fois jusqu'à la moitié. Exemple : pour la déclencher plus tôt, remplacer `l->win_late * 10u > l->win_frames` (plus de 10 % d'images en retard) par `* 20u` (5 %).

### 3.9 Lanceur

- `launcher/ps2_launcher.c` : écrans, onglets, boutons (`launcher.ini` lu ligne ~1604) ;
- `launcher/launcher_core.c` : fonctions pures (`lc_join`, `lc_ini_get`, `lc_pack_textures`…) testées par `tests/launcher/test_launcher.c`.
- Android (DEC-109) : chemins et chaîne de compilation du téléphone dans `find_paths` / `extract_toolchain`, lancement du jeu par `android_start_game` (appel Java `startGame`), vérification de `game.so` par `android_check_lib` ; options de Zig pour le téléphone dans `lc_compile_args` / `lc_link_args` (`launcher_core.c`) ; toucher et souris : `hit` (lignes cliquables, dans `draw`) et `tap`.

---

## 4. Historique des mises à jour : quoi, pourquoi, comment

Les mises à jour récentes (la liste complète est dans `DECISIONS.md`).

| DEC | Quoi | Pourquoi | Comment |
|---|---|---|---|
| 062 | Réglages d'affichage (`display.ini`) | Choisir taille, plein écran, filtre sans recompiler | Fichier texte lu au démarrage |
| 063 | Lanceur + paquet Steam Deck | Le code généré ne peut pas être distribué | Le PC du joueur recompile le jeu depuis son ISO, avec Zig embarqué |
| 065-066 | Bruitages, voix SPU2, réverbération en C | Sons manquants | Comportement des modules IOP réécrit d'après analyse statique |
| 070 | Images qui sautent, latence, sauvegardes protégées | Jouabilité | Cadence corrigée, écriture atomique de `card0.ps2` |
| 073 | Packs de textures (onglet Mods) | Textures de la communauté | `.zip` de `.png` nommés par empreinte |
| 076-077 | Page « グラフィクス » dans le menu du jeu | Régler sans quitter le jeu | Greffe native qui réutilise les glyphes du jeu |
| 079 | Choix de l'API : Vulkan, OpenGL, Direct3D 11 | Machines sans Vulkan | Cœur commun (`ps2_gpu.cpp`) + un fichier par API |
| 081-083 | Paquets construits localement (Podman) | Quota de minutes GitHub épuisé | `scripts/package_local.sh` |
| 084 | Image stable, x2–x4 sans textures agrandies, 16:10, rendu choisi dans le jeu | Textures « aplaties » et scintillement aux résolutions supérieures | x2–x4 changent seulement la résolution de rendu ; NATIVE = résolution console |
| 085 | Noms libres dans les packs | Ne pas imposer un nom illisible | Préfixe hexadécimal + mots libres, ou `textures.txt` |
| 086 | Performances (voir §5) | Lenteur en x3/x4 et sur Steam Deck | Tampons gardés sur le GPU, transferts groupés |
| 087 | AppImage + build GitHub des paquets seulement | Arch Linux / Steam Deck ; économiser les minutes | Voir §6 |
| 088 | Enveloppe des bruitages (decay / release) | Fins de sons 4 fois trop lentes, calcul hors limites | Règles de psx-spx appliquées telles quelles dans `env_step` (`engine/runtime/ps2_hsyn.c`) |
| 089 | Lignes GS dessinées | Transition « Z » sans ses lignes blanches (lignes ignorées) | Ligne = deux triangles d'un pixel (`ps2_gs_line_triangles`, `engine/graphics/ps2_gs.c`) |
| 090 | Jeu compilé pour votre processeur | Steam Deck pas à 60 i/s constants ; le calcul flottant VU (3D) est le plus lourd en combat | `-march=native` dans `launcher/launcher_core.c` (`lc_compile_args`), variante AVX de `ps2fi_op4` (`engine/runtime/ps2_float.h`), processeur dans `build.stamp` (recompilation automatique une fois) |
| 091 | Cadence dans game.log chaque minute | Le bilan final manquait (SteamOS tue le jeu à la fermeture) | Ligne `live: minute N: …` écrite par `pace` (`engine/platform/ps2_live.c`) |
| 092 | Dossier de données `dbz-budokai-recomp` | Demande de l'utilisateur : recompiler dans `~/.local/share/dbz-budokai-recomp/` | `SDL_GetPrefPath("", "dbz-budokai-recomp")` dans `find_paths` (`launcher/ps2_launcher.c`) ; `migrate_data` copie une fois `save/`, `launcher.ini`, `display.ini`, `mods/`, `gamecontrollerdb.txt` depuis l'ancien dossier, sans rien écraser ni supprimer |
| 094 | Thread GS allégé | Steam Deck : après DEC-090, le thread GS (textures, relecture de l'image) est le deuxième plus chargé | Octets PSMT8 écrits directement dans `trx_fast` (`engine/graphics/ps2_gs.c:251`), lecture rapide de l'image dans `ps2_gs_display_field` (`ps2_gs.c:909`), crochets `flush_blocks` / `copy_dest` (`engine/graphics/ps2_gs.h`) et `on_flush_blocks` (`engine/graphics/ps2_gpu.cpp:1295`) : seul le tampon lu revient du GPU |
| 095 | Affichage : 24 tailles, rendu AUTO, filtre BILINEAR, V-sync, HDR dans la page グラフィクス | Demande de l'utilisateur (tailles de ses captures, HDR, filtres) | Listes `kSizes` / `dbz_window_sizes`, `make_renderer` et `ps2_window_hdr_curve` (`engine/platform/ps2_window.c`), lignes ajoutées dans `dbz_graft.c`. 120 / 240 i/s non faits : le jeu calcule 60 images par seconde (il faudrait interpoler des images) |
| 096 | Textures HD x2 à x8 (onglet Mods) | Demande de l'utilisateur : « mode texture haute définition », art numérique ou standard | `engine/graphics/ps2_upscale.c` (Lanczos-3 sans halo, contours nets à deux tons), thread de travail dans `ps2_gpu.cpp`, variable `PS2_RUNNER_TEXTURE_UPSCALE` |
| 097 | EXIT dans le menu de l'écran titre | Demande de l'utilisateur | La 3ᵉ entrée cachée du jeu (コンティニュー) est réutilisée et redessinée en EXIT ; rond → fermeture propre (`dbz_graft.c`, `graft_quit`) |
| 097 bis | EXIT en 4ᵉ entrée après コンティニュー | Demande de l'utilisateur : EXIT absent quand le jeu affiche コンティニュー | Tâches d'entrée créées par les fonctions du jeu, texture et cadres écrits dans le remplissage du fichier de l'écran titre (`item4_*`, `title_moved` dans `dbz_graft.c`) |
| 098 | Brouillard du GS ; grandes images remplies après recopie du GPU | Signalement de l'utilisateur : trait noir dans l'intro, ciel noir contre Raditz (non reproduits) ; journal : 38 millions de primitives avec brouillard ignorées | Formule du manuel dans `gs_draw.frag` et `ps2_gs_sw.c`, F par sommet dans `Vertex.f` ; `hd_missing` + `resolve` avant de remplir une grande image (`ps2_gpu.cpp`) ; `PS2_RUNNER_SCALE_AT` pour les tests |
| 099 | Rendu AUTO : jamais plus de lignes que l'écran ; NATIVE retiré | Demande de l'utilisateur : console native en 640 × 480, échelle qui ne suit pas la résolution choisie, chutes d'i/s sur le Steam Deck | `ps2_window_auto_scale` (`engine/platform/ps2_window.c:178`) : plus grand N avec N × 448 ≤ hauteur ; `ps2_live_display` (`engine/platform/ps2_live.c:88`) repart de 4x quand la résolution change ; ligne レンダリング : AUTO, x2, x3, x4 (`dbz_graft.c`, `graft_get` / `graft_set` de `ps2_runner.c`) |
| 100 | Réglage mono / stéréo (スピーカー) | Plantage du jeu en changeant l'option son | AMSOUND 0x1c (`engine/runtime/ps2_iop_am.c`, `case 0x1c`) → `ps2_hsyn_set_output_mode` (`engine/runtime/ps2_hsyn.c`) ; en mono `voice_pan` / `midi_pan` centrent la voix |
| 101 | Système de mods | Demande : mods décrits par un JSON (nom, gestion jeu / launcher, comportement), plus d'agrandissement dans le launcher | `mod.json` lu par `engine/runtime/ps2_mods.c` ; valeurs en mémoire, textures, fichiers AFS à leur place ; écran Mods du launcher ; libération des textures de remplacement aussi pour les packs (`ps2_gpu.cpp`) |
| 102 | DBZ Studio et formats du jeu | Demande : outil graphique pour textures, archives, modèles, agrandissement HD et mods | `tools/dbz-studio/` (Qt 6) ; formats #AMT / #AMO / #AMB dans `games/dbz_budokai/assets/` ; conversion des modèles pas encore faite (ISSUE-116) |
| 103 | Paquets de DBZ Studio | Demande : construire et publier l'outil à part | `scripts/package_studio.sh` (Podman, Qt compilé), release `studio-v*` ; version `DBZ_STUDIO_VERSION` dans `CMakeLists.txt` |
| 097 ter | EXIT en 4ᵉ entrée dans le vrai cas コンティニュー | Signalement : pas d'EXIT après un retour du menu principal | Fichier de l'écran titre relu à une autre adresse : adresses de `item4_*` relatives à `title_ama` (`dbz_graft.c`) |
| 104 | .zip lus sur le disque | Demande : pack HD x4 de 4,1 Go activé dans le launcher sans extraire le zip ; place prise par un gros fichier | `ps2_zip_open_file` (répertoire seul en mémoire, ZIP64) dans `engine/formats/ps2_zip.c` ; `ps2_texpack_add_zip`, `ps2_mod_read` ; import du launcher par lien physique (`link_or_copy`, `ps2_launcher.c`) |
| 105 | Résolution gardée, traits en haute résolution, OFF et DYNAMIC | Vidéo de l'utilisateur : rendu qui saute (image pixelisée) dans les cinématiques avec le pack HD, traits sur la boule de cristal et les personnages | `on_prim` (`engine/graphics/ps2_gpu.cpp:830`) garde les triangles plus fins qu'un pixel de la console pour le dessin agrandi ; `auto_scale` et la baisse automatique (`ps2_live.c`) ; `internal_scale = off`, `dynamic_scale` (`ps2_window.c`) ; lignes レンダリング (OFF) et DYNAMIC (`dbz_graft.c`) |
| 106 | Pack de textures sans à-coups | Demande : charger toutes les images du pack HD, garder la fréquence choisie dans les cinématiques et les combats | `engine/graphics/ps2_texcache.cpp` (threads de décodage, préchargement, `mip_chain`) ; `rep_sample` dans `gs_draw.frag` (niveau réduit) ; `texture_rep` (`last_rep`) dans `ps2_gpu.cpp` ; `ps2_gs_read_row` (`ps2_gs.c`) ; DEFLATE par table (`ps2_inflate.c`) |
| 107 | Images de menu des packs | Images du mode histoire, de l'écran titre et des personnages pas remplacées | `games/dbz_budokai/dbz_texplaces.c` (originaux lus sur le disque) ; `ps2_texpack_places` / `ps2_texpack_name_places` (`ps2_texpack.c`) ; `pack_area` (`engine/graphics/ps2_gpu.cpp:721`) |
| 108 | Résolution native | Demande : résolution du jeu = celle de la fenêtre ou du plein écran (1280 × 800 sur le Steam Deck), plus de x2 / x3 / x4 | `struct Scale`, `native_scale`, `on_picture` (`engine/graphics/ps2_gpu.cpp:1336`) ; `den` et `hd_up` dans `gs_draw.vert` / `gs_draw.frag` ; `auto_scale` (`ps2_live.c`) ; `ps2_window_picture_size` (`ps2_window.c`) ; レンダリング NATIVE / OFF (`dbz_graft.c`) |
| 109 | APK bêta Android | Demande : lanceur et jeu recompilé pour Android en APK, icône provisoire fournie | `engine/platform/ps2_fiber.c` (changement de pile arm64) ; `android/` (activités) ; `#if defined(__ANDROID__)` dans `launcher/ps2_launcher.c`, `launcher_core.c`, `engine/host/ps2_runner.c` ; bibliothèques partagées dans `CMakeLists.txt` ; `scripts/package_android.sh` |
| 110 | Boutons tactiles Android, G valide / E annule, pas de baisse automatique par défaut | Demande : boutons transparents à l'écran quand aucune manette n'est branchée (L1 L2, SELECT START, R1 R2, stick gauche, G P K E ; G en bas, E à droite) ; G (croix) valide et E (rond) annule dans les menus, Android seulement ; rendu qui « saute » | Place et taille des boutons : `ps2_touch_layout` (`engine/input/ps2_touch.c:33`, constantes en tête du fichier) ; bouton de chaque commande : `kButton` (`:8`) ; dessin et doigts : `touch_draw` / `touch_event` (`engine/platform/ps2_window.c`) ; masqués si une manette est branchée : `runner_pad_input` (`engine/host/ps2_runner.c`) ; `PS2_RUNNER_TOUCH=1` les montre sur PC ; croix = valider hors combat : `runner_pad_confirm` (`ps2_runner.c`, activé si `__ANDROID__` ou `DBZ_CONFIRM_CROSS=1`), combat reconnu par `fight_input` / `dbz_graft_in_fight` (`games/dbz_budokai/dbz_graft.c`, tâche `0x19c3e0`) |
| 111 | Android : programmes lancés avec posix_spawn | Erreur de l'utilisateur sur son téléphone : « libps2recomp.so: That operation is not supported » | `Proc` / `proc_start` (`launcher/ps2_launcher.c`, partie `PS2_LAUNCHER_SPAWN`) ; essai sur PC : compiler avec `-DPS2_LAUNCHER_SPAWN` |
| 112 | Android : dessins regroupés par couches sans interlock de pixels | Vidéo de l'utilisateur (Galaxy S24 Ultra) : 10 à 14 images/s dans les menus | `layer_for` / `order_layers` (`engine/graphics/ps2_gpu.cpp:325`, `:349`) ; taille des cases : `kLayerShift` (`:111`) ; essai sur PC : `PS2_VK_NO_INTERLOCK=1` (ligne `runner: render … groups=`) |
| 113 | Android : journaux lisibles sur le téléphone | Demande : pas de PC sous la main pour lire `game.log` dans le dossier privé de l'app | `export_logs` (`launcher/ps2_launcher.c:319`, appelée dans la boucle de `run_ui`) ; dossier et noms de fichiers en tête de la fonction ; essai sur PC : compiler avec `-DPS2_LAUNCHER_LOG_EXPORT` |
| 114 | Bilan de vitesse toutes les 10 s dans le journal du jeu | Le jeu Android est tué sans écrire sa ligne finale `runner: live` | `live_report` (`engine/host/ps2_runner.c:652`, appelée dans `runner_vblank`) ; période : `PS2_RUNNER_STATS_EVERY` (600 par défaut sous Android) |
| 115 | Où passe le temps (jeu, fils VIF1/VU1 et GS, GPU) | Savoir ce qui freine sur le téléphone | `ms_per_s` dans `live_report` (même endroit) ; attente du GPU : `Dev::run` (`engine/graphics/ps2_gpu_dev.hpp`) ; attente des fils : `idle_ns` dans `ring_next` (`engine/runtime/ps2_pipe.c`) ; horloge `ps2_now_ns` (`engine/platform/ps2_thread.h`) |
| 116 | Android : le jeu copie son journal dans Download | Le lanceur, en pause pendant la partie, copiait le journal trop tôt | `export_log` (`engine/host/ps2_runner.c:622`), appelée par `live_report`, à l'arrêt et à la fin ; chemin donné par le lanceur (`PS2_ANDROID_LOG_EXPORT`, `launcher/ps2_launcher.c`, fonction de lancement du jeu) |
| 117 | Banc de mesure (1 % low, CPU, RAM, trous du son) | Audit de performance : comparer chaque optimisation à une référence | `ps2_live_bench` (`engine/platform/ps2_live.c:304`) ; `PS2_RUNNER_BENCH` ; résultats et méthode dans `docs/technical/PERFORMANCE_AUDIT.md` |
| 118 | Android : variables en arguments, journal du lanceur | Émulateur Android (traduction ARM64) : le lanceur s'arrêtait sans message | `ps2_android_take_env` (`engine/platform/ps2_android_args.h`) ; `android_log_setup` (`launcher/ps2_launcher.c`, avant `main`) ; `getArguments` des deux activités (`android/java/…`) |
| 119 | Relance de la compilation pour un processeur générique | `-march=native` plante sous un traducteur ARM (émulateur Android) | `lc_use_generic_cpu` (`launcher/launcher_core.c`) ; relance dans `build_tick` (`launcher/ps2_launcher.c`) |
| 120 | Limite d'images par seconde, fréquence de l'écran, V-sync adaptative | Écrans 120 / 144 / 240 Hz et VRR sans image inventée ni jeu accéléré | `ps2_live_pick`, `ps2_live_cap_mhz`, `ps2_live_cadence` (`engine/platform/ps2_live.c`) ; `ps2_window_refresh_mhz`, `set_vsync` (`engine/platform/ps2_window.c`) |
| 121 | Lectures du disque mesurées, aucun cache | Vérifier avant d'ajouter un cache (pire lecture 2,6 ms) | `disc_read` et champs `disc=` du bilan (`engine/host/ps2_runner.c`) |
| 122 | Profil matériel (processeur, GPU, RAM) | Limiter la résolution `auto` sur les machines faibles | `ps2_hw_cpu_speed`, `ps2_hw_pick` (`engine/platform/ps2_hwprofile.c`) ; `ps2_live_set_max_scale` (`engine/platform/ps2_live.c`) |
| 123 | Contours exacts des triangles et sprites sans interlock | Moins de passes sur les GPU sans interlock (AMD, téléphones) | `shape_finish`, `shapes_disjoint`, `layer_for` (`engine/graphics/ps2_gpu.cpp`) |
| 124 | Couches triées, envoi sans attente, relectures ciblées, profileur | PC portable Windows trop lent (sans interlock) | `layer_for`, `run_async` (`engine/graphics/ps2_gpu.cpp`, `ps2_gpu_vk.cpp`) ; `engine/platform/ps2_sampler.c`, `tools/profile/sample_report.py` |
| 125 | Image affichée lue directement sur le GPU | Le fil GS recopiait chaque image dans la mémoire du GS | `native_picture`, `on_picture` (`engine/graphics/ps2_gpu.cpp`) ; `ps2_gs_display_field` (`engine/graphics/ps2_gs.c`) |
| 126 | Rendu par tuiles en compute sans interlock (prototype, `PS2_GPU_TILES=1`) | Le tri en passes saturait le fil GS sans interlock | `main` sous `GS_TILE` (`engine/graphics/shaders/gs_draw.frag`) ; `draw_tiles` (`ps2_gpu_vk.cpp`) ; `tile_tris` (`ps2_gpu.cpp`) |
| 127 | Build GitHub réparé | Liaison pthread manquante sous glibc 2.31 et quota de stockage des artefacts atteint | `CMakeLists.txt` (`ps2hwprofile`, `ps2sampler`) ; `retention-days` dans `.github/workflows/build.yml` |
| 128 | Versions européenne et américaine de Budokai 1, installées côte à côte | Jouer à la version de son disque ; garder les trois | `games.json` (`folder`, `windowTitle`), `core/VersionInstall.cpp`, Paramètres → Jeux (`launcher-qt/`) ; `plausible_start` (`engine/ee/analysis.cpp`) |
| 129 | Page Graphismes du menu Écran en US et PAL, traduite (anglais, français, allemand, italien, espagnol) | Mêmes réglages dans toutes les versions | Table d'adresses par version dans `dbz_graft.c` ; libellés composés avec les lettres du jeu (`tools/dbz_latin_glyphs.py` → `dbz_latin_labels.inc`) ; PAL : 50 / 25 i/s |
| 130 | Budokai 1 PAL en 60 Hz : 88 immédiats « 50 Hz » du PAL remis aux valeurs US par une variante de code recompilée | Même vitesse et même cadence qu'en JAP/US, image PAL conservée | `tools/dbz_pal60.py`, `games/dbz_budokai/dbz_pal60.inc`, `tools/ps2-recomp/variants.hpp`, `engine/ir/lift.cpp`, `engine/runtime/ps2_kernel.c` |
| 131 | Le journal du jeu indique la sortie son réellement utilisée (pilote, périphérique) ; pas de faux périphérique hors des tests | Diagnostiquer un problème de son depuis `game.log` | `engine/platform/ps2_audio.c` (`ps2_audio_describe`), `engine/host/ps2_runner.c` |
| 132 | Textures : remplacements et mémoire PS2 dans la mémoire du GPU (Vulkan), au plus 32 Mio de nouvelles textures par image, préchargement dans l'ordre où le jeu les affiche | Moins d'à-coups avec un pack HD, beaucoup moins de RAM à partir de la 2ᵉ partie | `engine/graphics/ps2_gpu_vk.cpp`, `ps2_gpu.cpp`, `ps2_texcache.cpp`, `texture-usage.txt` |
| 133 | Textures en combat nommées par la zone lue ; image redessinée à chaque image plus nommée | Pack HD : surcoût du combat divisé par ~5 | `engine/graphics/ps2_gpu.cpp` (clé de zone, images en flux), `PS2_RUNNER_TEXTURE_NAMING_LOG` |
| 134 | Rendu sans interlock : couches calculées plus vite ; bilan de vitesse toutes les 10 s dans `game.log` | PC portable, téléphones : moins de travail du fil GS ; journaux exploitables | `engine/graphics/ps2_gpu.cpp`, `PS2_RUNNER_STATS_EVERY` |
| 135 | Analyse du matériel au lancement ; textures HD plafonnées à 20 % de la RAM disponible et 10 % de la mémoire du GPU | Ne jamais prendre trop de mémoire avec un pack HD, réglage simple | `engine/platform/ps2_hwconfig.h` (lignes 1-4), `ps2_hwprofile.c`, `ps2_gpu_set_texture_budgets` |
| 136 | Écran Mods du launcher Qt : import, interrupteurs, priorité, conflits, restauration | Gérer ses mods sans éditer de fichier | `launcher-qt/core/ModManager.*`, `launcher-qt/ui/ModsPage.*`, `engine/platform/ps2_mods_scan.c` (`ps2_mods_sort`) |
| 137 | DBZ Studio : pages Audio ADX et Vidéo SFD (conversion sans perte en MKV / MP4 / AVI) | Écouter, convertir et extraire les sons et cinématiques | `tools/dbz-studio/media/` |
| 138 | Lecteurs des disques GameCube de Budokai | Lire textures, modèles (structure), sons et bannière des versions GameCube | `games/dbz_budokai/assets/gc/` |
| 139 | Disques GameCube reconnus par le launcher (non pris en charge) ; page GameCube du studio | Ne pas présenter un disque GameCube comme jouable, mais lire ses fichiers | `launcher-qt/core/GameCatalog.cpp`, `games.json`, `tools/dbz-studio/gamecube/` |
| 140 | Kit de mod de textures HD x4 par version du jeu | Créer un mod HD vérifié pour une version précise | `tools/dbz-studio/modkit/` |
| 141 | Visionneuse 3D, export OBJ, réécriture d'un OBJ du même modèle | Voir et retoucher les modèles du jeu | `games/dbz_budokai/assets/dbz_amg.c`, `tools/dbz-studio/model3d/` |
| 142 | Lecture des SFD, images agrandies, lecture MP3 (pl_mpeg, minimp3) | Voir et agrandir les cinématiques, lire les MP3 | `tools/dbz-studio/media/mpeg_video.c`, `mp3_decode.c`, `third_party/` |

---

## 5. Performances (DEC-086) : ce qui a été fait, ce qui reste

**Problème.** À chaque fin de lot de dessin, l'image et le Z étaient recopiés du GPU vers la mémoire du GS puis redécoupés en blocs PS2 (« resolve »). En x3/x4, ces copies sont 9 à 16 fois plus grosses : c'est le lag constaté.

**Solution.** Les images de rendu restent sur le GPU (« cibles paresseuses ») et ne sont relues **que** quand le jeu ou une texture en a vraiment besoin. Les transferts d'image (`IMAGE`) arrivent aussi en un seul appel au lieu de 16 octets par 16 octets.

**Mesures** (Ryzen 5 5600 + RTX 5060, 6000 images sans limite de cadence, image identique bit à bit à avant) :

| Rendu | Avant | Après |
|---|---|---|
| Vulkan x1 | 55 s | 48 s |
| OpenGL x1 | 29 s | 23 s |
| Vulkan x3 | 89 s | 83 s |

Pour comparaison, 6000 images = 100 s de jeu réel : tout ce qui est sous 100 s tient les 60 i/s sur cette machine.

**Limites honnêtes.**
- ⚠ Le Steam Deck n'a **pas** été mesuré sur la vraie machine. Conseil : choisir `renderer = opengl` ou Vulkan avec `internal_scale = 1`.
- Une config « équivalente PS2 » (300 MHz) ne peut pas faire tourner une traduction exacte : chaque instruction PS2 devient plusieurs instructions PC, et le GS est reproduit au pixel près. Minimum réaliste : un processeur 4 cœurs de la classe du Steam Deck et Vulkan ou OpenGL 4.3.
- Ce qui coûte encore : la présentation de l'image en x3/x4 (copie de ~10 Mo par image vers SDL), le calcul flottant VU exact, le son.

**DEC-090 : jeu compilé pour votre processeur.** Le lanceur compile le code du jeu sur votre machine ; il le fait maintenant avec `-march=native` (AVX/AVX2 sur le Steam Deck). Le calcul flottant VU exact (`ps2fi_op4`, `engine/runtime/ps2_float.h`) traite alors ses quatre voies d'un coup : −19 % de temps sur le thread VU1, le plus chargé en combat, image identique bit à bit. Le nom du processeur est noté dans `game/build.stamp` : après la mise à jour (ou si vous copiez le dossier sur une autre machine) le jeu est recompilé une fois, automatiquement. Pour revenir à un module « générique », retirez `-march=native` des deux listes `flags` de `lc_compile_args` (`launcher/launcher_core.c`).

**DEC-094 : thread GS allégé.** Les textures 8 bits sont copiées octet par octet sans relire la mémoire, l'image affichée est lue par une table d'adresses, et à chaque image seul le tampon affiché revient du GPU (le tampon de profondeur y reste). Thread GS −21 % en combat sur PC, image identique bit à bit en x1 et en x2. ⚠ Pas encore mesuré sur le Steam Deck.

---

## 6. AppImage et build GitHub (DEC-087)

- **AppImage** : un seul fichier `DBZ-Budokai-Native-Linux-x86_64.AppImage` pour Arch Linux, le Steam Deck (mode Bureau, ou « Ajouter un jeu non-Steam ») et toute distribution récente. Rendez-le exécutable (`chmod +x`) et double-cliquez. Il contient le lanceur, Zig et les bibliothèques ; vos données (sauvegardes, réglages, jeu recompilé) sont dans `~/.local/share/dbz-budokai-recomp/` (DEC-092).
- **Build GitHub** : le workflow ne lance plus la matrice de tests (Linux/Windows, x86/ARM64) ; il produit seulement les paquets joueurs : Linux (.tar.gz, .deb, .rpm, AppImage) et Windows (.zip). **Zig reste dans ces paquets** : c'est lui qui compile le jeu chez le joueur ; le build GitHub, lui, ne compile pas le jeu.
- Les tests restent à lancer localement : `python3 -I tools/run_tests.py`.

---

## 7. Commandes utiles

```bash
# compiler et tester
cmake --preset debug-asan && cmake --build --preset debug-asan -j
./build/debug-asan/ps2-tests

# jouer depuis les sources
python3 -I scripts/play_game.py --iso "/chemin/jeu.iso"

# fabriquer les paquets sur sa machine (Podman)
scripts/package_local.sh ~/.cache/ps2-native-pkg linux windows
scripts/package_studio.sh ~/.cache/dbz-studio-pkg linux windows   # DBZ Studio à part (DEC-103)
```

Paquets de test avec le DBZ Launcher Qt (DEC-128) : `scripts/package_local.sh ~/.cache/ps2-native-pkg` puis `scripts/package_launcher_qt.sh ~/.cache/ps2-native-pkg` (résultat dans `dist/launcher-qt/`).

## 8. Règles du projet à retenir

- Aucune émulation PS2 (voir `CLAUDE.md`).
- Aucune ISO ni donnée du jeu dans le dépôt ou sur GitHub (textures exportées comprises).
- Jamais de simulation plus rapide que le temps réel ; jamais de déformation des proportions.
- Statuts : Non commencé, En développement, Implémenté, Testé, Validé (seulement avec tests), Bloqué.
