# Projets open source étudiés — ce que PS2Porter en retient

Date : 2026-12-12. Les descriptions viennent de mes connaissances (limite mi-2026) et **n'ont pas été revérifiées en ligne** pendant cette session, comme `docs/technical/ETUDE_TECHNIQUE.md`. Aucun code de ces projets n'est repris ; seules des pratiques sont retenues, adaptées au projet.

## 1. OpenGOAL (Jak and Daxter, PS2)

**Ce qu'ils font.** Décompilateur du code GOAL vers du GOAL lisible, recompilé par leur propre compilateur x86-64 ; noyau et services IOP (« overlord », son 989snd) réécrits en C++ ; rendu PC par **un moteur natif par « bucket » de rendu** (fonds, objets, personnages, sprites, ombres…), chacun remplaçant le microprogramme VU1 correspondant par du C++ et des shaders GLSL. Les données des niveaux sont converties **une fois, à l'extraction**, en un format prêt pour le GPU (textures regroupées, géométrie déjà décodée) ; le jeu ne refait pas ce travail à chaque image. Outils : menus de débogage ImGui, REPL connecté au jeu, tests hors ligne comparant la sortie du décompilateur à des références.

**Ce qui nous concerne.**
- Même en étant « natif », OpenGOAL lit encore les chaînes DMA que le jeu produit, mais **remplace le dessin générique par des moteurs spécialisés** par type d'objet. C'est la voie réaliste pour sortir du chemin GS générique (`NATIVE_ARCHITECTURE.md` §3) : un remplacement *par fonction de dessin du jeu*, vérifié image par image, pas une réécriture d'un bloc.
- Conversion à l'extraction : nos textures sont décodées au fil du jeu par le fil GS ; un précalcul à l'extraction (formats prêts pour le GPU, comme les packs HD déjà préchargés DEC-106) réduirait le travail par image. À évaluer après le profil du fil GS.
- Tests hors ligne de référence : nous les avons déjà (sommes par image, `PS2_RUNNER_FRAME_SUMS`) ; à garder comme critère de chaque optimisation.

## 2. OpenMW (Morrowind)

**Ce qu'ils font.** Moteur réécrit de zéro qui lit les données d'origine. Code découpé en `components/` (formats, système de fichiers virtuel, réglages) et `apps/openmw/mw*` (rendu, son, entrées, monde, physique). Un **système de fichiers virtuel** cache les archives d'origine (BSA) ; préchargement des cellules voisines sur un fil à part ; physique sur son propre fil ; cache des shaders.

**Ce qui nous concerne.** Notre couche disque des mods (`runtime/ps2_mods`, entrées AFS remplacées à leur place) joue déjà le rôle du VFS. Le découpage `components/` / `apps/` confirme la séparation actuelle `engine/` (sans fenêtre) / `platform/` (SDL) / `launcher-qt/core` (sans Qt Widgets). Préchargement : nos mesures montrent que le disque n'est pas un goulot (pire lecture < 12 ms), il n'y a donc rien à précharger de plus.

## 3. Godot Engine

**Ce qu'ils font.** « Serveurs » (rendu, son, physique) derrière une interface, avec un mode où le rendu tourne sur son propre fil ; dossier `platform/` qui isole chaque OS ; **trois rendus** selon le matériel (Forward+ Vulkan, Mobile Vulkan, Compatibilité OpenGL ES 3) ; importation des ressources vers des formats compressés pour le GPU (ASTC / ETC2 sur mobile, BC sur PC) ; cache de pipelines et « ubershaders » pour éviter les saccades de compilation des shaders.

**Ce qui nous concerne.**
- Rendu par niveau de matériel : nous avons déjà Vulkan / OpenGL / Direct3D 11 derrière `ps2gpu::Dev` (DEC-079) et le choix interlock / sans interlock ; l'idée à retenir est un profil choisi d'après le matériel détecté (déjà amorcé par DEC-122 / DEC-135).
- Saccades de démarrage : nos 6 premières images lentes viennent de la création des pipelines (PERFORMANCE_AUDIT §3). Un cache de pipelines persistant (`VkPipelineCache` écrit sur le disque) est la pratique standard ; **non fait**, à mesurer d'abord sur le portable (premier lancement : pire image 157 ms ; lancements suivants : 57 ms).
- Textures compressées pour le GPU : utile pour le pack HD sur les machines à mémoire partagée (portable, Steam Deck, téléphone) ; sans objet pour les textures d'origine (petites, décodées depuis la mémoire GS).

## 4. SDL 3

**Ce qu'ils font.** Abstraction des fenêtres, entrées, son, manettes (base SDL_GameControllerDB), fichiers, processus, et événements de cycle de vie Android (`SDL_EVENT_WILL_ENTER_BACKGROUND`, `DID_ENTER_FOREGROUND`, mémoire faible).

**Ce qui nous concerne.** Déjà utilisé pour la fenêtre, le son et les manettes. Manques constatés : SDL3 n'a pas de processus sous Android (DEC-111, contourné) ; les événements de mise en arrière-plan Android ne sont pas encore traités par le jeu (suspension et reprise, `NATIVE_ARCHITECTURE.md` §5) ⚠.

## 5. Recompilation statique d'autres consoles

- **N64Recomp + RT64** (Majora's Mask Recompiled) : code MIPS traduit en C ; le rendu RT64 lit les listes d'affichage du jeu et les traduit vers les API modernes, avec des ubershaders pour éviter les saccades. Même frontière que notre GS : la traduction d'un flux de commandes graphiques n'est pas de l'émulation du processeur, mais elle garde une notion du matériel d'origine.
- **XenonRecomp** (Xbox 360, PowerPC → C++), **Ship of Harkinian** (décompilation à la main + bibliothèque libultraship) : la séparation « code du jeu traduit » / « bibliothèque native commune » est la même que la nôtre (`games/` + `engine/`).

## 6. Synthèse pour PS2Porter

| Pratique | État dans le projet | Suite |
|---|---|---|
| Code du jeu recompilé statiquement | fait (EE et VU1 en C) | — |
| Services IOP réécrits nativement | fait pour les modules utilisés | — |
| Dessin natif par type d'objet du jeu (au lieu du GS générique) | non commencé | voie retenue pour sortir du goulot du fil GS sans interlock, `NATIVE_ARCHITECTURE.md` §3 |
| Conversion des ressources à l'extraction | partielle (packs HD préchargés) | après profil du fil GS |
| Cache persistant des pipelines GPU | non fait | mesurer d'abord |
| Rendu choisi d'après le matériel | fait (DEC-122, DEC-135) | — |
| Tests de non-régression d'image | fait (sommes par image) | garder comme critère |
| Cycle de vie Android (suspension / reprise) | non fait ⚠ | avant toute validation Android |
