# Architecture native — ce qui est déjà natif, ce qui garde une forme PS2

Date : 2026-12-12. Complète `ARCHITECTURE.md` (modules) sans le recopier. Objectif demandé : un portage natif, sans PS2 virtuelle, avec les mécanismes de la console remplacés par des services modernes.

## 1. Inventaire honnête

| Fonction de la console | Remplacement actuel | Forme PS2 conservée ? |
|---|---|---|
| Processeur EE (code du jeu) | traduit une fois en C, compilé pour le processeur de la machine (`ps2-recomp`, DEC-001) ; aucun interpréteur ni JIT | registres et mémoire du jeu gardés dans une structure (`Ps2Ctx`, 32 Mio de RAM du jeu) : le code traduit en a besoin tel quel |
| Microprogrammes VU1 | traduits en C (`ps2-vurecomp`, DEC-017) | appelés par le chemin VIF1 (paquets du jeu) |
| Noyau de la console (fils, sémaphores, interruptions) | réécrit en C, fils du jeu sur fibres (DEC-018, DEC-109) | oui pour l'interface (appels système du jeu) ; ce sont les fonctions que le code traduit appelle |
| IOP (son, manettes, cartes, disque) | **aucun code IOP exécuté** : services réécrits en C au niveau de leurs appels RPC (DEC-019 à DEC-025) | non |
| Carte mémoire | fichier `card0.ps2` dans le dossier de sauvegarde (DEC-035, DEC-061) | image de carte de 8 Mio : le jeu lit et écrit la structure de la carte |
| Disque | ISO lue par secteurs, jamais chargée en entier (136 Mio de pic pour 4,4 Gio, mesuré) | non |
| Manette | SDL3 (manettes modernes, clavier, tactile) traduit en DualShock 2 (DEC-025, DEC-027) | le jeu reçoit des trames DualShock 2 |
| Son | mélangeur PCM natif, sortie SDL3 / WASAPI (DEC-041, DEC-065) | voix SPU2 décrites comme le jeu les programme (formats ADPCM d'origine) |
| DMA / GIF / GS | les paquets produits par le jeu sont lus et dessinés par Vulkan / Direct3D 11 / OpenGL avec le pipeline de pixels du GS reproduit exactement (DEC-004, DEC-056, DEC-079) | **oui** : c'est la partie la plus proche du matériel |
| Fréquence | cadence sur l'horloge de l'hôte, VBLANK 59,94 Hz du jeu (DEC-028, DEC-120) | VBLANK du jeu gardé (sa logique en dépend) |

Rien n'émule le processeur : il n'existe aucun chemin qui lit une instruction MIPS pendant le jeu. La forme PS2 qui reste est dans **les données échangées** (paquets graphiques, trames de manette, structure de carte mémoire), parce que le code traduit du jeu les produit et les attend.

## 2. Pourquoi le chemin GS générique est le vrai problème

Mesure du 2026-12-12 sur le portable de référence (`docs/performance/REFERENCE_LAPTOP.md` §3) : dans les scènes 3D, le fil GS est occupé 100 % du temps et le jeu l'attend 600 ms par seconde. Sans accès ordonné aux pixels sur la Radeon intégrée (comme sur les téléphones Adreno), reproduire exactement le mélange des pixels du GS demande des passes et des barrières par couches de primitives. **Le coût vient de la reproduction générique du GS**, pas du code du jeu.

Le rendu par tuiles en compute (DEC-126, `PS2_GPU_TILES=1`) n'apporte rien de mesurable sur ce portable (49,40 contre 49,45 images/s, `BENCHMARKS.md`) : il réduit le travail du GPU, alors que la limite est le processeur du fil GS.

## 3. Correction durable proposée : dessin natif par fonction du jeu

Même voie qu'OpenGOAL (`OPEN_SOURCE_RESEARCH.md` §1), adaptée à notre recompilation :

1. **Identifier** les fonctions de dessin du jeu (personnages, décors, effets, sprites d'interface) dans le code traduit : adresses, données en entrée (matrices, sommets, textures), paquets produits. Outil : le profileur par échantillons (DEC-124) et les journaux de paquets.
2. **Greffer** (mécanisme existant `games/dbz_budokai/dbz_graft.c`, DEC-076) une version native de chaque fonction : elle prend les mêmes données du jeu et appelle directement un rendu moderne (triangles indexés, textures déjà décodées en cache, mélange exprimé avec les états de mélange du GPU quand c'est exact, passe ordonnée seulement là où le jeu en a besoin).
3. **Vérifier** chaque greffe par les sommes par image et la comparaison image à image avec le chemin GS (référence gardée), comme les autres greffes.
4. Garder le chemin GS pour tout ce qui n'est pas encore remplacé : le jeu reste complet à chaque étape.

Ce travail se fait **fonction par fonction** et ne doit pas être présenté comme fait tant qu'une greffe n'est pas vérifiée. Il n'est pas commencé.

## 3 bis. Mesure : où part le temps du fil graphique (2026-12-12)

`PS2_RUNNER_GS_SOURCES=1` affiche, avec les statistiques périodiques, le temps du fil GS selon l'origine des données. Intro de 90 s sur le portable de référence, build locale GCC, jeu du joueur :

| Origine | Temps | Part | Primitives |
|---|---|---|---|
| Registres et marques d'image (lecture de l'image affichée) | 68,7 s | 85,4 % | — |
| VIF DIRECT | 4,8 s | 6,0 % | 13 021 |
| Microprogramme VU1 `vu1_002c8064` | 3,0 s | 3,7 % | 9,7 M |
| Microprogramme VU1 `vu1_002cee24` | 1,3 s | 1,7 % | 4,2 M |
| 10 autres microprogrammes, chemin EE | < 0,5 s chacun | < 1 % chacun | — |

Lecture, corrigée par une seconde mesure (`runner: gpu period`, même intro) : traiter les primitives coûte peu au processeur ; le fil GS passe l'essentiel de la marque de fin d'image à **attendre le GPU** (`gpu` ≈ 700 ms/s). La relecture elle-même est petite (une par image, 560 Kio). Ce qui occupe le GPU :

| Période de 10 s (VBLANK) | Images/s | Primitives | Appels de dessin (`groups`) | Envois |
|---|---|---|---|---|
| 1 800 (menus) | 59,9 | 41 k | 21 k | 600 |
| 3 000 (scène 3D) | 34,6 | 3,79 M | 651 k | 971 |
| 3 600 (scène 3D) | 36,8 | 3,28 M | 493 k | 822 |

Dans les scènes 3D, le GPU reçoit de l'ordre de 1 000 à 2 000 petits appels de dessin par image, séparés par des barrières : c'est l'ordre des pixels du GS reproduit sans « pixel interlock » (DEC-112/123/124), parce que le mélange des couleurs est refait dans le shader en relisant l'image. Présenter l'image sans relecture (idée de départ) ne réduirait pas ce travail : gain attendu faible, abandonné.

Ordre retenu (DEC-145) : dessiner nativement les modèles 3D du jeu, en commençant par la fonction du jeu qui charge `vu1_002c8064` (la plus grosse source de primitives) : sommets transformés par le GPU, mélange par les états du GPU, quelques gros appels de dessin par image au lieu de centaines de couches ordonnées. Le chemin GS de ces objets est supprimé une fois le dessin natif vérifié.

## 4. Séparation des responsabilités (état et cible)

| Domaine | Où | Indépendant de la plateforme ? |
|---|---|---|
| Logique et gameplay | code traduit (`build/…/source`, généré) + greffes `games/` | oui |
| Rendu | `engine/graphics` (commun) + `ps2gpu::Dev` (Vulkan, D3D11, GL) | commun oui, API isolées |
| Son | `engine/runtime` (mélange) + `platform/ps2_audio` (sortie) | oui / isolé |
| Entrées | `engine/input` + `platform/ps2_host_input` | oui / isolé |
| Ressources, fichiers, mods | `engine/iso`, `formats`, `runtime/ps2_mods` | oui |
| Sauvegardes | `runtime/ps2_mcard` + `platform/ps2_mcard_store` | oui / isolé |
| Mémoire, fils, horloge | `engine/platform` | isolé par OS |
| Configuration | `display.ini`, `mods.ini`, réglages du launcher | oui |
| Launcher | `launcher-qt/core` (sans interface) + `ui/` ; **ne tourne plus pendant le jeu** (DEC-143) | oui |

## 5. Plateformes : ce qui reste propre à chacune

- **Windows (priorité, portable Ryzen 3 5300U)** : chemin sans interlock ; Direct3D 11 avec ROV possible mais plus lent mesuré (PERFORMANCE_AUDIT, cinématique 52,4 contre 57,0 images/s) ; mémoire partagée avec le GPU (plafonds DEC-135).
- **Steam Deck** : Vulkan RADV ; contrôleurs par SDL ; quand le launcher se ferme après le démarrage (DEC-143), le jeu doit rester suivi par Steam : le « reaper » de Steam garde les processus descendants, **non vérifié sur un Deck** ⚠. Le réglage `games/closeLauncherOnPlay` permet de revenir à l'ancien comportement.
- **Android (Galaxy S20)** : processus `:game` séparé (DEC-109) ; GPU sans interlock (Adreno) ; **suspension / reprise non traitées** par le jeu (aucun événement de cycle de vie lu) ⚠ ; limitation thermique non mesurée ⚠ ; contrôles tactiles faits (DEC-110).

Aucune de ces plateformes n'est déclarée compatible par ce document : voir `docs/technical/COMPATIBILITY.md` et `docs/testing/WINDOWS_VALIDATION.md`.
