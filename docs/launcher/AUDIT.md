# Audit — DBZ Launcher (phase 1)

Date : 2026-12-03 · Statut : **accepté par l'utilisateur le 2026-12-03, avec les recommandations du §6** (DEC-093).

Sources examinées :
- **A.** `github.com/Thomasdevweb/DBZ_Launcher_recompiled` (commit `54a86c2`, 4 sept. 2026).
- **B.** `/home/dylan/Bureau/DBZ` (commit `6b4c89d`, v0.0.53).

---

## 1. Dépôt de référence (A)

| Élément | Constat |
|---|---|
| Taille | 1 fichier d'interface `src/launcher.cpp` (≈ 900 lignes), 1 outil `hash_tool.cpp`, 7 images JPG. |
| Technologies | C++17, Qt 6 Widgets, CMake, CPack ZIP, workflows GitHub (Windows/Linux/macOS). |
| Interface | Thème sombre (`#0f1116` / panneaux `#171a20`, coins 12–16 px, accent bleu `#00a9f4`), colonne de logos à gauche, panneau détail (bannière, jaquette, badge région, liste de versions), bloc « vérification SHA-256 » vert/rouge, boutons `LANCER LE JEU` / `SÉLECTIONNER ISO`. |
| Données de jeux | Table codée en dur : Budokai 1/2/3, Infinite World, 19 serials avec région. Un seul SHA-256 renseigné : SLPS-25174 `9ca06c05…c025`, **identique** à celui documenté dans `docs/technical/GAME_SLPS-25174.md`. |
| Reconnaissance | **Uniquement par SHA-256 exact** : pas de lecture du disque (ni ISO 9660, ni `SYSTEM.CNF`). Une ISO légitime mais d'un autre dump est refusée sans explication. |
| État « installé » | Fichier `<AppLocalData>/installed/<jeu>_<serial>_<région>.installed` contenant le chemin de l'ISO. Aucun espace de travail. |
| Lancement | `QProcess::startDetached("pcsx2-qt", {iso})`. |
| Calcul SHA-256 | Dans le thread de l'interface (`QCryptographicHash::addData(&file)`) : fenêtre gelée plusieurs secondes sur une ISO de 4,7 Go. `hash_tool.cpp` a un SHA-256 maison en O(n²) (`vector::erase` à chaque bloc). |
| Jaquettes | Chemins codés en dur relatifs à l'exécutable ; la plupart des fichiers référencés n'existent pas dans `assets/`. |

**À reprendre** : l'esthétique générale (sombre, cartes, jaquette mise en avant, badge région, bloc de vérification coloré), la table serial → jeu/région (comme *données*, pas comme code), l'empreinte SHA-256 connue de SLPS-25174.

**À ne pas reprendre** :
- **Le lancement via PCSX2 est une émulation** : interdit par `CLAUDE.md` §2. Exclu.
- L'acceptation par hash seul, le hash dans le thread UI, la table de jeux compilée dans le code, l'absence de séparation logique/interface, les workflows macOS (hors cible).

---

## 2. Projet existant (B) : inventaire

### 2.1 Chaîne réelle (ce qui fonctionne aujourd'hui)

| Composant | Fichiers | Rôle | État |
|---|---|---|---|
| Lecteur ISO 9660 | `engine/iso/iso9660.*`, `ps2_disc.*` | Lecture seule, validation, recherche de fichiers | Testé |
| `SYSTEM.CNF`, ELF, AFS | `engine/formats/*` | Parse `BOOT2`, ELF EE/IOP, archives AFS (CRI) | Testé |
| Rapport d'analyse | `engine/analyzer/report.*`, `ps2-analyze` | Rapport JSON, SHA-256 de l'image | Testé |
| Extraction | `engine/extractor/extract.*` | Extraction sûre (anti-traversée, jamais d'écrasement), `manifest.json` avec LBA/taille/SHA-256 par fichier | Testé |
| Traduction statique EE | `ps2-recomp` (`engine/ir`, `engine/backends/c`) | MIPS R5900 → IR → C, `--split N`, `--image-out`, rapport | Testé |
| Traduction VU1 | `ps2-vurecomp` (`engine/vu`) | Microprogrammes VU1 → C | Testé |
| Runtime natif | `engine/runtime` (35 fichiers), `engine/graphics` (Vulkan/OpenGL/D3D11/CPU), `engine/platform` (SDL3 : fenêtre, audio, entrées, cartes mémoire) | Remplace noyau, IOP, GS, SPU2, pad… | Testé (D3D11 jamais exécuté, ISSUE-103) |
| Hôte du jeu | `ps2-game` (`engine/host/ps2_runner.c` + `games/dbz_budokai/dbz_graft.c`) | Charge `game.so/.dll`, lance le jeu | Testé |
| Greffes du jeu | `games/dbz_budokai/dbz_graft.c` | Menu グラフィクス, 16:9/16:10, etc., liées aux empreintes du code de **SLPS-25174** | Implémenté (ISSUE-100) |

### 2.2 Lanceur actuel (`launcher/`, C + SDL3, 1 940 lignes)

| Fonctionnalité | Où | Remarque |
|---|---|---|
| Choix de l'ISO : navigateur de fichiers à la manette + boîte de dialogue système | `ps2_launcher.c` `open_folder`, `dialog_cb` | Conçu pour le Steam Deck (manette seule, 1280×800). |
| Vérification : ouverture ISO 9660, `SYSTEM.CNF`, `BOOT2 == SLPS_251.74` | `check_iso`, `lc_boot_name`, `lc_is_supported` | Détection réelle par le contenu (bonne base). Pas de SHA-256. |
| Build : `ps2-recomp` + `ps2-vurecomp` en parallèle → 14 unités C compilées en parallèle (Zig embarqué ou `cc`, `-march=native`) → édition de liens → `ps2-game --check-lib` → renommage atomique `build-new/` → `game/` | `build_start`, `build_tick` | Bonne conception (jamais de bibliothèque à moitié construite). **Les sources C sont supprimées après le build.** |
| Réutilisation du build | `build.stamp` (version, ISO chemin/taille/date, outils, compilateur, CPU) | Pas de hash du contenu. |
| Progression | `build_progress` | **Fige 5 % pendant la traduction** (≈ 40 % du temps), puis proportionnelle aux unités compilées. |
| Lancement | `game_launch` | Variables `PS2_RUNNER_*` (ISO, lib, cartes mémoire, display.ini, manette, pack de textures, export). |
| Onglet Manette, onglet Mods (packs `.zip`, export des textures) | `list_pads`, `import_pack`, `lc_pack_textures` | DEC-072, DEC-073, DEC-085. |
| Migration des anciennes données | `migrate_data` | DEC-092, copie unique, jamais d'écrasement. |
| Modes sans fenêtre | `--build ISO`, `--check-toolchain`, partie scriptée (tests) | Utilisés par les paquets et les tests. |
| Logique pure testée | `launcher_core.c` + `tests/launcher/test_launcher.c` | Fonctions C sans fenêtre. |

Dossier de données (DEC-092) : `~/.local/share/dbz-budokai-recomp/` (Windows `%APPDATA%\dbz-budokai-recomp\`) : `launcher.ini`, `display.ini`, `save/card0.ps2`, `game/`, `mods/`, `textures/`, `build.log`, `game.log`. **Un seul jeu, un seul build.**

### 2.3 Paquets existants

`scripts/package_local.sh` (Podman) et `scripts/package_steamdeck.py`, `package_windows.py` : `.tar.gz`, `.deb`, `.rpm`, `.AppImage` (Linux), `.zip` avec `Lancer.exe` (Windows, compilé par llvm-mingw, **jamais exécuté**, ISSUE-104). Zig embarqué (compile le jeu chez le joueur). Workflow GitHub désactivé (DEC-083). Pas d'installateur Windows, pas de Flatpak, pas de mise à jour automatique.

### 2.4 Environnement de cette machine

Qt **6.10.2** (Core, Gui, Widgets, Network, Concurrent, Sql, Test, Svg absent, **pas de Qt Quick/QML**), OpenSSL **3.5.5**, CMake, GCC, Clang, Podman. Pas de Windows, pas de `flatpak-builder` installé, pas d'Inno Setup.

---

## 3. Problèmes et incompatibilités identifiés

| # | Problème | Gravité | Conséquence pour le projet |
|---|---|---|---|
| P1 | **Un seul jeu est réellement reconstruit : SLPS-25174.** Les autres versions (EU/US, Budokai 2/3, Infinite World) ont un autre exécutable ; le runtime, les greffes et les traductions n'ont jamais été essayés dessus. | Haute | Le launcher peut **détecter** ces jeux mais doit les afficher « Non pris en charge » (état honnête). Leur prise en charge relève du moteur, pas du launcher. |
| P2 | Vocabulaire : ce que le projet sait faire est **analyse + extraction + traduction statique en C** du code (C généré instruction par instruction, pas un code source lisible du jeu). Ce n'est pas une décompilation qui rend le code original. | Moyenne | Le bouton peut s'appeler DÉCOMPILER, mais l'écran et la doc diront ce qui est réellement produit. |
| P3 | **Les fichiers modifiés dans `extracted/` ne sont pas lus par le jeu** : le runtime lit les secteurs de l'ISO (`PS2_RUNNER_ISO`). Modifier une texture extraite n'aurait aucun effet. | Haute | Il faut une couche de reconstruction des données : soit une **superposition** de fichiers dans `ps2_disc` (simple si la taille ne change pas), soit la **reconstruction d'une image ISO** (`build/disc.iso`) avec réallocation des secteurs. Les archives AFS internes posent le même problème un niveau plus bas. Étude nécessaire ; à ne pas annoncer comme fait avant tests réels. |
| P4 | Les sources C sont effacées après build ; le build n'est pas incrémental. | Moyenne | Garder `source/` (C généré, modifiable) et ne recompiler que les unités dont le hash a changé. Faisable avec les outils actuels. |
| P5 | Progression non réelle pendant la traduction (5 % fixe). | ~~Moyenne~~ Faible | **Corrigé après mesure :** la traduction ne dure qu'environ 1 s en Release (27 s sous ASan) ; le temps est dans la compilation (≈ 84 s), dont la progression est réelle (unités terminées, pondérée par durée). `--progress` inutile. |
| P6 | Pas de SHA-256 de l'ISO dans le lanceur ; build réutilisé sur chemin/taille/date. | Moyenne | Identifier les espaces de travail par le hash. Coût : lecture complète de 4,7 Go (≈ 2–5 s sur SSD avec OpenSSL SHA-NI, 30–60 s sur disque dur) — fait une seule fois, en tâche de fond, avec cache (taille + date + inode). |
| P7 | Copier `original.iso` dans chaque espace de travail = **+4,7 Go** par jeu. | Moyenne | Proposition : référencer l'ISO par chemin + SHA-256 (vérifié à chaque lancement), copie **optionnelle** (lien physique / reflink quand c'est le même disque, sinon copie). **Décision utilisateur.** |
| P8 | Steam Deck : le lanceur actuel se pilote entièrement à la manette. Qt 6 n'a plus de module manette. | Haute | Le nouveau lanceur doit garder la navigation manette (SDL3 déjà présent → traduction en navigation de focus Qt). Sinon régression sur Deck. |
| P9 | **Windows + Qt** : le paquet Windows actuel est compilé par llvm-mingw (libc++). Les Qt pour MinGW officiels sont construits avec GCC (libstdc++) : ABI incompatible. | Haute | Options : compiler Qt avec llvm-mingw dans le conteneur Podman (long, une fois), ou passer à MSVC sur un vrai Windows/CI. Aucun test Windows possible ici (ISSUE-104). |
| P10 | **Flathub** : (a) le nom/les images « Dragon Ball Z » sont des marques déposées, Flathub peut refuser l'application ; (b) Flathub interdit l'auto-mise à jour (le Store fait les mises à jour) ; (c) le sandbox n'a pas accès au dossier `~/.local/share/dbz-budokai-recomp` sans permission déclarée. | Haute | Flatpak faisable techniquement (Zig embarqué dans le sandbox, compilation possible). Publication Flathub **non garantie** : prévoir un dépôt Flatpak auto-hébergé en alternative. |
| P11 | Jaquettes officielles : images sous droits d'auteur. | Moyenne | Ne pas les distribuer dans les paquets ; le joueur place ses images (dossier `covers/` documenté) ; une jaquette neutre générée par défaut. |
| P12 | Ancien et nouveau lanceur partageraient le même dossier de données. | Moyenne | Verrou de fichier (`.lock`) : un seul build à la fois ; l'ancien garde `game/`, le nouveau utilise `Games/<id>/build/`. |
| P13 | Raccourci `Ctrl+Shift+Alt+D+B` : deux lettres en même temps + trois modificateurs ; sur certains claviers (rollover) et sous Wayland, ces combinaisons peuvent être interceptées. | Faible | Suivi des touches appuyées dans un filtre d'événements ; séquence configurable ; ignoré si le focus est dans un champ texte. |

---

## 4. Architecture proposée

### 4.1 Principes

- **C++20 + Qt 6 Widgets** (QML absent de la machine et inutile pour ce besoin ; Widgets + feuilles de style + `QPropertyAnimation` suffisent).
- **Le cœur ne dépend pas de l'interface** : bibliothèque `dbzlauncher_core` (Qt Core seulement), testable sans fenêtre, utilisable en ligne de commande (`dbz-launcher --decompile ISO` pour les tests et le headless).
- **Réutilisation** : `ps2engine` (ISO 9660, `SYSTEM.CNF`, ELF, extraction, rapport), `launcher_core.c` (stamp, arguments du compilateur, packs, ini), les outils `ps2-recomp`, `ps2-vurecomp`, `ps2-game`. Aucune réécriture de ces composants ; seule extension prévue : superposition de fichiers (P3, après étude).
- **Opérations lourdes** : `QThreadPool`/`QtConcurrent` + processus externes via `QProcess` (arguments séparés, jamais de shell). Chaque tâche : progression réelle, annulation, journal.
- Aucune émulation : JOUER lance `ps2-game` avec la bibliothèque native compilée.

### 4.2 Modules

```text
launcher/                       (existant, conservé = ancien lanceur, Easter egg)
launcher-qt/
├── core/                       dbzlauncher_core (sans GUI)
│   ├── Logger                  journaux par session et par jeu, rotation
│   ├── SettingsManager         settings.json versionné, écriture atomique
│   ├── PlatformDetector        interface IPlatformProbe ; Ps2Probe actif ;
│   │                           Ps3/Xbox/GameCube : sondes déclarées, désactivées
│   ├── ISOManager              ouverture, validation, SHA-256 (cache), serial, région
│   ├── GameCatalog             data/games.json : serials → jeu, région, jaquette,
│   │                           état de prise en charge (données, pas du code)
│   ├── GameManager             espaces de travail : création, liste, état, verrou
│   ├── AssetManager            jaquettes : covers/ du joueur > défaut généré
│   ├── Pipeline                tâches à étapes (progression, annulation, reprise)
│   │   ├── Decompiler          étapes 1–7 (voir 4.4)
│   │   └── Recompiler          build incrémental (hash par unité)
│   ├── GameRunner              lancement de ps2-game (env PS2_RUNNER_*)
│   ├── UpdateManager           manifeste signé Ed25519, téléchargement, bascule
│   └── InstallationManager     type d'installation (installateur, AppImage,
│                               Flatpak, deb) → ce que l'updater a le droit de faire
├── ui/                         LauncherUI (Qt Widgets)
│   ├── écran principal (jaquette centrale), panneau ISO, progression,
│   ├── bibliothèque des projets, paramètres (5 catégories),
│   ├── navigation manette (SDL3), filtre Easter egg
└── tests/                      QtTest + ctest
packaging/
├── windows/  Inno Setup (.iss)
├── flatpak/  manifeste, .desktop, metainfo.xml, icônes
└── linux/    deb (réutilise package_steamdeck.py)
```

Dépendances : `ui → core → (ps2engine, launcher_core.c, Qt Core/Network, OpenSSL)`. Aucun module du cœur n'inclut Qt Widgets.

### 4.3 Données (proposition)

Conserver le dossier actuel (DEC-092) pour ne rien perdre et ne pas casser l'AppImage, l'ancien lanceur et les sauvegardes :

```text
~/.local/share/dbz-budokai-recomp/        (Windows : %APPDATA%\dbz-budokai-recomp\)
├── launcher.ini, display.ini, save/, game/, mods/   ← existant, ancien lanceur, inchangé
└── Library/                                         ← nouveau lanceur
    ├── library.json                index des projets (écriture atomique)
    ├── Games/
    │   └── SLPS-25174_9ca06c05b30f/    serial + 12 hex du SHA-256 : unique
    │       ├── manifest.json           état des étapes, hash des fichiers (reprise)
    │       ├── metadata.json           nom, plateforme, région, serial, taille, SHA-256, chemin ISO
    │       ├── original.iso            optionnel (P7)
    │       ├── extracted/              fichiers du disque + manifest par fichier
    │       ├── source/                 C généré (modifiable) + rapports
    │       ├── build/                  objets, game.so/.dll, build.stamp
    │       ├── reports/                fichiers non reconnus, avertissements
    │       └── logs/
    ├── covers/                     jaquettes du joueur (<serial>.png|jpg)
    ├── Cache/   Backups/   Temporary/
```

- `~/.local` et `%APPDATA%` sont déjà cachés par le système ; un dossier `.DBZData` en plus n'apporte rien et changerait le chemin documenté. **Décision utilisateur** si tu préfères `.DBZData`.
- Même ISO ajoutée deux fois (même hash) → même projet, signalé. Deux ISO de même nom mais contenu différent → hash différent → dossiers différents.
- Jamais de suppression automatique ; suppression d'un projet = action explicite avec confirmation, vers `Backups/` d'abord.
- Sauvegardes de jeu : par serial ; SLPS-25174 continue d'utiliser `save/` existant (pas de migration destructive).

### 4.4 DÉCOMPILER → JOUER (étapes réelles)

| Étape | Outil existant | Mesure de progression |
|---|---|---|
| 1/7 Vérification de l'ISO (ISO 9660, `SYSTEM.CNF`, SHA-256) | `iso9660`, `system_cnf`, OpenSSL | octets lus |
| 2/7 Analyse du système de fichiers | `analyzer/report` | entrées parcourues |
| 3/7 Extraction des données | `extract_all` (+ reprise par fichier vérifié) | octets / fichiers |
| 4/7 Analyse des exécutables (ELF, modules IOP, AFS) | `formats/*` | fichiers |
| 5/7 Traduction statique EE + VU1 → `source/` | `ps2-recomp`, `ps2-vurecomp` | fonctions traduites (`--progress`, à ajouter) |
| 6/7 Compilation native | Zig/cc, `launcher_core` | unités compilées |
| 7/7 Vérification finale (`--check-lib`, manifeste) | `ps2-game --check-lib` | étapes |

Un format inconnu est conservé tel quel et listé dans `reports/unknown_formats.json` (jamais remplacé par un fichier vide).

JOUER : vérifie le hash de l'ISO (cache), compare le hash de chaque unité de `source/` au manifeste, recompile seulement les unités modifiées, relie, `--check-lib`, puis lance `ps2-game`. Pour les données (`extracted/`) : dépend de l'étude P3.

Reprise : `manifest.json` enregistre chaque étape terminée avec ses empreintes ; au redémarrage, une étape interrompue est revérifiée puis reprise ou refaite.

### 4.5 Mise à jour du launcher

- Manifeste JSON distant (HTTPS) signé **Ed25519** (OpenSSL `EVP_PKEY_ED25519`) ; clé publique compilée dans le launcher, clé privée jamais dans le dépôt (script de signature hors ligne).
- Comportement selon `InstallationManager` :
  - Windows (installateur Inno Setup) : télécharge l'installateur, vérifie SHA-256 + signature, lance l'installation silencieuse, redémarre ; l'ancienne version reste jusqu'au succès.
  - AppImage : télécharge la nouvelle AppImage à côté, vérifie, bascule par renommage atomique, garde la précédente (`.old`) pour revenir en arrière.
  - **Flatpak / deb : pas d'auto-mise à jour** (règle Flathub, gestionnaire de paquets) ; le launcher indique seulement qu'une version existe.
- Ne touche jamais `Library/`, `save/`, ni les ISO.
- Hébergement : GitHub Releases ou serveur statique ; à décider plus tard (l'URL est un paramètre).

### 4.6 Easter egg

L'ancien lanceur reste un exécutable séparé (`ps2-launcher`, SDL3) : aucun conflit de dépendances. Le nouveau le lance via `QProcess` quand la séquence configurée (`Ctrl+Shift+Alt+D+B` par défaut) est détectée par un filtre d'événements, hors champs texte. Le verrou P12 empêche deux builds simultanés.

---

## 5. Plan des phases (révisé)

| Phase | Contenu | Critère de fin |
|---|---|---|
| 2 | `ARCHITECTURE`, `ROADMAP`, décisions (DEC-093…) intégrées aux documents existants (pas de doublon) | Validation utilisateur |
| 3 | Cœur + interface (écran principal, jaquette, ISO, projets, paramètres, manette, Easter egg) | Tests QtTest ; captures |
| 4 | ISOManager, PlatformDetector, GameManager, catalogue | Tests : détection PS2, régions, SHA-256, deux ISO de même nom, plusieurs projets |
| 5 | Décompilation / recompilation incrémentale, `--progress`, étude puis réalisation P3 | Vraie ISO SLPS-25174 : jeu lancé, image identique au build actuel |
| 6 | Inno Setup, Flatpak, deb | Linux testé ici ; Windows : compilé seulement ⚠ |
| 7 | UpdateManager + script de signature | Tests : mise à jour réussie, signature invalide, échec → retour arrière |
| 8 | Tests globaux, doc, commandes | Rapport de tests |

Limites connues dès maintenant : aucun test Windows possible sur cette machine ; publication Flathub non garantie (P10) ; Budokai 2/3/IW et versions EU/US détectées mais non jouables (P1).

---

## 6. Décisions de l'utilisateur (2026-12-03 : recommandations retenues)

1. **ISO dans l'espace de travail** : référence + SHA-256 ; copie (ou lien) seulement en option. ✔
2. **Dossier de données** : `~/.local/share/dbz-budokai-recomp/Library` (Windows `%APPDATA%\dbz-budokai-recomp\Library`). ✔
3. **Windows** : Qt compilé avec llvm-mingw dans Podman, sur cette machine. ✔
4. **Flathub** : tentative, avec dépôt Flatpak auto-hébergé en repli. ✔
