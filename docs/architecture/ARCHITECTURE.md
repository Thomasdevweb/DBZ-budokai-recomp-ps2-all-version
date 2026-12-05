# Architecture — PS2 Native Reconstruction Engine

## Statut
Proposée (Phase 0, 2026-11-22). Implémentés : core, platform, iso, extractor, formats, loader, ee, ir, backends/c, runtime (sous-ensemble), graphics (chemin de données GS, rendu Vulkan avec textures), platform/ps2_window (SDL3 ; réglages d'affichage, DEC-062). Justification détaillée : `docs/technical/ETUDE_TECHNIQUE.md`. Décisions : `docs/decisions/DECISIONS.md`.

## Principes
- Recompilation **statique** du code EE et du microcode VU vers C, compilé par un compilateur standard.
- Aucun code IOP exécuté : les modules IRX sont remplacés par des services natifs (HLE au niveau RPC).
- Aucun interpréteur ni JIT d'instructions PS2. Code inconnu à l'exécution = arrêt diagnostiqué.
- Ressources originales chargées telles quelles ; conversions = vues dérivées vérifiables.
- Code commun indépendant de l'OS ; tout le spécifique dans `platform/`.
- Chaque module a des tests ; aucune fonctionnalité « Validée » sans tests.

## Chaîne de traitement
```text
ISO ─► iso ─► extractor ─► games/<SERIAL>/ (fichiers, manifeste, rapport)
ELF EE ─► ee (décodage, fonctions, CFG) ─► ir ─► optimizer ─► backend_c ─► *.c
microcode VU ─► vu (vu_recomp, émission C directe) ─► *.c
*.c + runtime + graphics + audio + input + platform ─► exécutable natif
```

## Modules
| Module | Responsabilité | Dépend de |
|---|---|---|
| core | types, erreurs, logs, lecteurs binaires bornés | — |
| platform | fichiers, mémoire virtuelle, threads, horloge (Linux/Windows) ; fibres pour les threads invités (`ps2_fiber` : ucontext sous Linux glibc, API Fibers sous Windows, assembleur arm64 sous Android / musl, DEC-109) | core |
| iso | ISO 9660/UDF lecture seule ; interface C `ps2_disc` pour les services IOP natifs | core, platform |
| extractor | AFS et conteneurs, manifeste, extraction sûre | core, iso |
| formats | ELF, IRX, formats propriétaires documentés ; DEFLATE, PNG et ZIP des packs de textures (`formats/ps2_inflate`, `ps2_png`, `ps2_zip`, C11, sans dépendance, DEC-073 ; .zip lu sur le disque, ZIP64, DEC-104) | core |
| ee | décodeur R5900, désassembleur, analyse | core, formats |
| vu | décodeur microcode VU, recherche des images, recompilation en C (DEC-017) | core |
| ir | représentation intermédiaire + vérificateur | core |
| optimizer | passes préservant la sémantique | ir |
| backend_c | émission C, tables adresse→fonction, correspondances | ir |
| loader | ELF de démarrage depuis ISO (SYSTEM.CNF) ou fichier | iso, formats |
| runtime | état invité et mémoire bornée, FPU EE, VU0 macro, noyau EE natif (threads sur fibres, sémaphores, interruptions INTC/DMAC, VSync, alarmes, horloge invitée ; DEC-018), minuteurs EE calculés à partir de l'horloge invitée (`ps2_timer`, DEC-030) et port série, côté IOP natif de SIF (commandes, RPC, serveurs loadfile/tas/cdvdfsv, dont la lecture de secteurs `sceCdRead` depuis 5.19 ; DEC-019, DEC-031), côté IOP natif du pilote CRI ADX (serveur DTX, SJ, SJX, IOPRNA ; DEC-020 ; sortie PSM sur l'horloge invitée, DEC-041) d'AMSOUND (serveur 0x11, initialisation, carte, réverbération (appliquée par `ps2_hsyn`, DEC-066), banques HD/BD avec mémoire SPU2 native et tic de 240 Hz rejoué à la demande, données de séquences d'effets enregistrées ; DEC-021, DEC-029, DEC-032, DEC-033) de SDRDRV (serveur 0x80000701, aiguillage ; DEC-022), de MCSERV (serveur 0x80000400, initialisation ; DEC-023, `sceMcGetInfo` ; cartes en image brute de 8 Mo dans `ps2_mcard`, fichiers de l'hôte dans `platform/ps2_mcard_store`, DEC-035 ; répertoires DEC-036 ; fichiers et écriture DEC-061, carte confiée à l'hôte par `mcard_changed` après chaque sauvegarde) et de PADMAN (serveurs 0x80000100/0x80000101, version, initialisation, ouverture de port, boucle VBLANK, recherche, interrogation, trames, modes, moteurs, pression ; DEC-024, DEC-025), DMA canaux 1 et 2 / FIFO GIF / registres GS, VIF1 et VU1 (choix de l'image recompilée, XGKICK) (C11, implémentés), puis services des modules IOP (son, manettes, cartes mémoire) | core, platform, graphics |
| graphics | chemin de données GS : flux GIF, registres, primitives, mémoire locale, PCRTC (C11, implémenté) ; rendus des primitives derrière les crochets de `Ps2Gs` et `ps2_render.h` (DEC-056) : GPU avec pipeline pixel GS exact (`ps2_gpu.cpp`, C++20 + GLSL, implémenté, brouillard FGE compris depuis DEC-098 ; trois API derrière `ps2gpu::Dev`, DEC-079 : Vulkan, OpenGL 4.3, Direct3D 11 sous Windows ; résolution interne 1x à 4x par double rendu des tampons affichés (échelle fractionnaire n/d par axe, taille de l'image à l'écran en NATIVE, DEC-108), réservée aux tests depuis DEC-074, la mémoire locale restant la référence, DEC-064 ; tampons affichés relus comme texture à la résolution agrandie, DEC-069, pour les tests seulement depuis DEC-084 ; packs de textures de la communauté, `graphics/ps2_texpack`, DEC-073, décodés sur des threads à part et préchargés avec leurs niveaux réduits, `graphics/ps2_texcache`, DEC-106, textures agrandies x2 à x8 par le moteur, `graphics/ps2_upscale`, DEC-096, sprites nommés par zone lue, DEC-078, noms de fichiers libres, DEC-085) ; sans interlock de pixels (GPU de téléphone), une passe par couche de primitives qui ne se recouvrent pas, DEC-112 ; tampons d'image et de profondeur gardés sur le GPU entre les lots, rendus à la mémoire locale quand elle est lue, DEC-086 (à l'affichage et pour les copies, seul le tampon lu, DEC-094) et CPU sans API graphique (`ps2_gs_sw.c`, C11, implémenté) | platform, Vulkan / OpenGL / Direct3D 11 (rendu GPU seulement) |
| audio | sortie PCM de l'hôte implémentée dans `platform/ps2_audio` (SDL3, DEC-041), alimentée par le mélange PSM natif de CRI ADX (`runtime/ps2_iop_cri`), auquel s'ajoutent les bruitages : chemin des effets de MODHSYN et voix SPU2 réécrits en C (`runtime/ps2_hsyn`, DEC-065), nourris par MODSESQ et MODSEIN natifs, avec la réverbération de chaque cœur (DEC-066) et le port MIDI 15 nourri par MODMIDI natif (banques Prog, `sceSdNote2Pitch` de LIBSD ; DEC-071) | runtime, platform |
| input | description native de la DualShock 2 par son protocole (`ps2_ds2`, DEC-025) ; table de correspondance des entrées de l'hôte, sans SDL (`ps2_input`, DEC-027) ; boutons tactiles à l'écran, sans SDL (`ps2_touch`, DEC-110, dessinés par `platform/ps2_window`) ; lecture SDL3 du clavier et des manettes dans `platform/ps2_host_input` (implémentés ; plusieurs manettes, la dernière utilisée pilote le port 0, base SDL_GameControllerDB et disposition supposée pour les adaptateurs inconnus, DEC-069) ; présentation en direct à chaque VBLANK invité avec cadence dans `platform/ps2_live` (DEC-028, implémentée) | platform |
| debugger / profiler | correspondances d'adresses, traces, mesures | runtime |
| tools | CLI `ps2-analyze`, `ps2-disasm`, `ps2-recomp` | modules ci-dessus |
| host | hôte du jeu `engine/host/ps2_runner.c` (ancien runner des tests) : installe le runtime, les services IOP, le rendu, la fenêtre, l'entrée et le son, puis appelle le code recompilé. Exécutable `ps2-game` (Linux, DEC-063) : le code du jeu est chargé depuis une bibliothèque partagée compilée sur la machine (`PS2_RUNNER_GAMELIB`), le runtime lui est exporté | runtime, graphics, platform, iso |
| games | code natif propre à un jeu (`games/dbz_budokai/dbz_graft.c`, DEC-076) : fonctions du jeu remplacées par `ps2_override_table` du runtime, installées seulement si l'empreinte du code correspond (page グラフィクス, DEC-076/095 ; entrée EXIT de l'écran titre, DEC-097, qui ferme le jeu par le rappel `quit` de l'hôte) ; noms des images des packs désignées par leur place sur le disque (`dbz_texplaces.c`, DEC-107) ; lié à `ps2-game` | runtime |
| launcher | `ps2-launcher` (DEC-063, C11 + SDL3) : choix de l'ISO à la manette, vérification de SYSTEM.CNF, recompilation par les outils en processus séparés, compilation parallèle avec le Zig embarqué ou `cc` (code du jeu compilé pour le processeur de la machine, `-march=native`, processeur noté dans `build.stamp`, DEC-090 ; données dans `~/.local/share/dbz-budokai-recomp/`, DEC-092), lancement de `ps2-game`, onglets Manette (DEC-072) et Mods (mods `mod.json` et packs de textures, DEC-101 ; agrandissement des textures retiré du launcher). Linux (`game.so`) et Windows (`game.dll` liée à `ps2-game.dll.a`, DEC-068). Aucune logique de compilation ni d'exécution du jeu : il pilote les outils par leur ligne de commande. Logique sans fenêtre dans `launcher_core.c` (testée). Paquets : .tar.gz, .deb, .rpm, AppImage (DEC-087) et .zip Windows, faits par `scripts/package_*.py` en local (Podman) ou par le workflow GitHub réduit aux paquets ; guide des fichiers : `docs/GUIDE.md` | tools (CLI), host (processus), iso (`ps2_disc`) |
| android | APK bêta (DEC-109) : `android/AndroidManifest.xml`, `LauncherActivity` (dossiers de l'app, accès aux fichiers, lancement du jeu) et `GameActivity` (processus `:game`) au-dessus des activités SDL3 ; `libps2launcher.so` et `libps2game.so` (même code que `ps2-launcher` et `ps2-game`), recompilateurs et Zig rangés en `lib*.so` ; fabriqué par `scripts/package_android.sh` | launcher, host |
| mods | `runtime/ps2_mods` (DEC-101, C11) : manifeste `mod.json` (analyseur `formats/ps2_json`), valeurs écrites dans la mémoire du jeu à chaque VBLANK, couche disque qui remplace des entrées d'AFS à leur place sans écrire l'ISO ; `platform/ps2_mods_scan` (SDL3) : liste des mods et de leurs textures, partagée par le launcher et `ps2-game`. Un mod ne contient jamais de code | formats, graphics (`ps2_texpack`), platform |
| studio | `tools/dbz-studio` (DEC-102, C++20 + Qt 6 Widgets, facultatif) : outil de mods. Lit l'ISO en lecture seule, formats du jeu par `games/dbz_budokai/assets` (#AMT, #AMO, #AMB), agrandissement par `graphics/ps2_upscale`, mods écrits et vérifiés par `runtime/ps2_mods`. Indépendant du launcher et du jeu : ils partagent seulement le dossier des données | iso, formats, graphics, mods |

Les dépendances sont acycliques. Les modules ne sont créés qu'au moment où une phase en a besoin.

## Données par jeu
`games/<SERIAL>/profile.toml` : fonctions supplémentaires, tables de saut, options (non créé). Les remplacements de fonctions sont du code C dans `games/<jeu>/` (DEC-076). Les sorties (extraction, code généré, binaires) ne sont pas versionnées : elles contiennent du contenu sous droits.
