# Plan — DBZ Studio, scanner matériel, mods du launcher Qt, GameCube (DEC-135 et suivantes)

Version 1 — 2026-12-12. Statut global : **En développement**. Ce document est le rapport de la phase 1 (audit) et le plan des phases 2 à 6. Il est mis à jour à la fin de chaque phase.

## 1. Audit : ce qui existe déjà

| Domaine | Existant | Fichiers | État |
|---|---|---|---|
| Détection matérielle | Profil bas / moyen / haut : fils, vitesse d'un cœur mesurée, RAM, type de GPU, mémoire du GPU, interlock (DEC-122) | `engine/platform/ps2_hwprofile.{c,h}` | Testé |
| Budget mémoire des textures | Cache des PNG d'un pack : RAM/4, liste d'usage (DEC-106, DEC-132) ; remplacements sur le GPU (`B_REP`) sans plafond fixe | `engine/graphics/ps2_texcache.cpp`, `ps2_gpu.cpp`, `ps2_gpu_vk.cpp` | Testé |
| DBZ Studio | Qt 6 Widgets, 6 pages : projet, archives AFS, textures (#AMT), agrandissement HD, modèles 3D (structure seulement), mods (éditeur `mod.json`) | `tools/dbz-studio/` | Testé (DEC-102, DEC-103) |
| Modèles 3D | `#AMO` / `#AMB` lus (os, parties, noms). **Géométrie `#AMG` non décodée** (ISSUE-116) | `games/dbz_budokai/assets/dbz_amo.{c,h}` | Bloquant pour le visualiseur et la conversion |
| Mods (moteur) | `mod.json`, état `mods.ini`, textures, fichiers AFS remplacés par une couche virtuelle (l'ISO n'est jamais modifiée), valeurs en mémoire (DEC-101, DEC-104) | `engine/runtime/ps2_mods.{c,h}`, `ps2_runner.c` | Testé |
| Mods (anciens launchers) | Écran Mods du launcher SDL3 : liste, activation, import `.zip` | `launcher/ps2_launcher.c` | Testé |
| Mods (launcher Qt) | **Aucun écran Mods** | `launcher-qt/` | Non commencé |
| Jeux reconnus | 19 versions PS2 (Budokai 1, 2, 3, Infinite World) ; seuls Budokai 1 JP / US / PAL sont jouables | `launcher-qt/resources/games.json` | Testé |
| ADX | Lu seulement par le code du jeu recompilé (bibliothèque CRI du jeu) ; **aucun décodeur ADX autonome** | — | Non commencé |
| SFD | Aucun lecteur. Budokai 1 PS2 n'a pas de SFD ; Budokai 2 PAL : `MOVIE_EU.SFD` ; Budokai 3 PAL : `OPENING.SFD`, `ENDING00.SFD`, `DBZ2OPEU.SFD`, `DBZ2OPUS.SFD` | — | Non commencé |
| GameCube | Aucun code | — | Non commencé |

## 2. Faits techniques vérifiés pendant l'audit

- **SFD** (Budokai 3 PAL, `OPENING.SFD`, 73,6 Mo) : flux MPEG-1 système (paquets 0xBA), vidéo **MPEG-1** 512 × 448 à 29,97 images/s (code de fréquence 5), son **ADX** dans les flux 0xC0. Conséquence : la vidéo peut être copiée sans réencodage dans MKV, AVI ou MP4 (MPEG-1 accepté par les trois) ; seul le son ADX doit être décodé (PCM).
- **GameCube** : ISO disponibles chez l'utilisateur : Budokai 1 **USA (GD7E70)** et **Japon (GZBJB2)**. Pas d'ISO GameCube de Budokai 2 : sa prise en charge ne peut pas être vérifiée. Disque GCM : table de fichiers (FST) en +0x424, 5 512 fichiers séparés (pas d'AFS). Formats : `#ACO` (modèles, équivalent de `#AMO`), `#ACT` (textures, équivalent de `#AMT`), `#ACB` (signature `#AMB`), `.adx` (1 543 fichiers, même format CRI), banques son MusyX (`.pool`, `.proj`, `.samp`, `.sdir`, `.song`), `.tpl` (format Nintendo), `.bnr`. Entiers en **gros-boutiste** (PowerPC), donc pas les mêmes lecteurs que la PS2.
- **Outils absents** de la machine : ffmpeg, LAME, libFLAC.
- **Qt du studio** compilé **sans OpenGL** (DEC-103) : un visualiseur 3D en OpenGL demanderait de recompiler Qt. Choix : rendu logiciel (tampon de profondeur dans une `QImage`), suffisant pour des modèles de quelques milliers de triangles et identique sur toutes les plateformes.

## 3. Décisions de périmètre (prises sans attendre, révisables)

L'utilisateur a demandé de continuer sans s'arrêter. Choix retenus, à confirmer :

1. **GameCube = reconnaissance et ressources**, pas l'exécution du jeu. Exécuter un jeu GameCube demanderait un second recompilateur (PowerPC Gekko) et un runtime GameCube : projet à part entière, non commencé. Le launcher reconnaîtra l'ISO GameCube et l'affichera « non pris en charge » (règle DEC-093) ; DBZ Studio lira ses fichiers.
2. **Formats sans perte écrits par le projet** : WAV, FLAC (encodeur écrit pour le projet), ADX (encodeur et décodeur écrits pour le projet), MKV / AVI / MP4 par copie du MPEG-1 + son PCM. **MP3** (lecture : minimp3, domaine public, fait par DEC-142 ; écriture : programme externe `ffmpeg` ou `lame` détecté s'il est installé, jamais fourni ni téléchargé). **Réencodage vidéo** (upscale, import d'une vidéo dans un SFD) : images décodées par pl_mpeg (DEC-142), agrandies et écrites en PNG + WAV (fait) ; vidéo agrandie en MJPEG (encodeur JPEG de Qt) dans MKV : non fait (fichiers de plusieurs Gio, écriture par morceaux à faire) ; réencodage MPEG-1 pour le SFD : à étudier (phase 3, ⚠).
3. **Plafonds mémoire** 20 % de la RAM disponible et 10 % de la VRAM : appliqués au cache des textures de remplacement (RAM) et aux tampons de remplacement du GPU (VRAM), dans un en-tête de configuration unique. Conséquence connue : avec un pack HD x4 complet, des textures seront chargées plus tard qu'aujourd'hui (apparition différée), jamais dégradées.
4. **Éditeur de menus** : pas de « code source » inventé. Le jeu est recompilé depuis le binaire : le seul code affichable est le C généré (fidèle mais illisible) et l'assembleur MIPS. L'édition portera sur les données réelles : textes, images, positions et couleurs quand leur emplacement est identifié, sous forme de mod (valeurs `patches`, fichiers AFS, textures). Prévisualisation : rendu du jeu réel jusqu'à l'écran visé avec le mod (partie scriptée et capture), pas une imitation. Recherche menu par menu : phase la plus longue.

## 4. Organisation de l'équipe

| Agent | Rôle | Fichiers qu'il possède (seul à les modifier) |
|---|---|---|
| 1 — Architecture (session principale) | Plan, interfaces, intégration, documentation commune, commits | `CMakeLists.txt`, `tools/dbz-studio/studio_window.*`, `tools/dbz-studio/pages/page_registry.*`, `docs/` sauf sections déléguées |
| 2 — Matériel et performances | Scanner, plafonds mémoire, mesures | `engine/platform/ps2_hwconfig.h` (nouveau), `ps2_hwprofile.*`, budgets dans `ps2_texcache.cpp`, `ps2_gpu*.cpp` (budget seulement), `tests/platform/` |
| 3 — Studio médias | ADX, WAV, FLAC, MP3, SFD, upscale vidéo | `tools/dbz-studio/media/`, `tests/tools/test_media*` |
| 3b — Studio 3D | Décodage `#AMG`, visualiseur, conversion OBJ ↔ AMO | `games/dbz_budokai/assets/dbz_amo.*`, `dbz_amg.*` (nouveau), `tools/dbz-studio/model3d/` |
| 4 — Compatibilité | GameCube (GCM, `#ACO`, `#ACT`), versions et régions | `games/dbz_budokai/assets/gc/`, `tools/dbz-studio/gamecube/`, `launcher-qt/core/DiscImage.*`, `games.json` |
| 5 — Launcher Qt et modding | Écran Mods du launcher Qt, créateur de mod HD x4 du studio | `launcher-qt/ui/ModsPage.*`, `launcher-qt/core/ModManager.*`, `tools/dbz-studio/modkit/`, `engine/runtime/ps2_mods.*` (ordre et conflits) |
| 6 — Tests | Compilation, tests, régressions, mesures ; ne modifie pas le code de production | `tests/` (tests seulement), `~/.cache/ps2-bench/team/` |

Règles : verrous `build.lock` / `bench.lock` (création atomique, seul le créateur les retire) ; un dossier de compilation par agent (`build/agent-<nom>`) ; aucune modification d'un fichier d'un autre agent sans passer par l'agent 1 ; les pages du studio s'ajoutent par `DBZ_STUDIO_PAGE` dans leur propre fichier.

## 5. Phases

| Phase | Contenu | Statut |
|---|---|---|
| 1 — Audit | Ce document | Implémenté |
| 2 — Architecture | Registre des pages du studio, dossiers de modules compilés automatiquement (`CMakeLists.txt`), en-tête de configuration matérielle | Implémenté |
| 3 — Implémentation | DEC-135 à DEC-141 (matériel, mods Qt, audio, SFD, GameCube, kit HD x4, visionneuse 3D) ; éditeur de menus non commencé (ISSUE-139) ; DEC-142 : lecture vidéo et MP3, images PNG agrandies (vidéo HD ré-encodée non faite, ISSUE-135) | Testé |
| 4 — Intégration | Pages du studio, launcher Qt, scanner | Testé |
| 5 — Tests | Compilation complète, ctest, tests sur ISO réelles ; mesure de fluidité des plafonds non faite | Testé |
| 6 — Documentation | `docs/GUIDE.md` §3.6 ter et §3.7 bis (numéros de ligne vérifiés), DECISIONS, KNOWN_ISSUES, ROADMAP, COMPATIBILITY | Implémenté |

## 6. Risques

| Risque | Gravité | Réponse |
|---|---|---|
| Géométrie `#AMG` non comprise (ordre des triangles, poids) | Haute | Recherche guidée par le microcode VU1 recompilé et les primitives réellement envoyées au GS ; pas de visualiseur « approximatif » présenté comme exact |
| Encodeurs MP3 / H.264 sous licence GPL / brevets | Moyenne | Programme externe détecté, jamais fourni ; formats sans perte écrits par le projet |
| Budokai 2 / 3 non jouables : un mod pour eux ne peut pas être essayé en jeu | Moyenne | Le créateur de mod les prend en charge pour l'organisation ; signalé « non vérifiable en jeu » |
| Plafond RAM / VRAM plus bas que les besoins d'un pack HD | Moyenne | Plafonds modifiables, conséquence documentée ; mesures avant / après |
| Budokai 2 GameCube sans ISO | Faible | Prise en charge déclarée « non vérifiée » |
| Éditeur de menus : emplacement des données à trouver menu par menu | Haute | Livré menu par menu ; aucun menu déclaré modifiable sans essai en jeu |
