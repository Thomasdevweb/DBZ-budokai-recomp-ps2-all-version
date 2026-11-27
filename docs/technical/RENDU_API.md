# Étude : choix de l'API de rendu (Vulkan, OpenGL, Direct3D)

Date : 2026-11-27. Statut : **réalisé** (DEC-079 : Vulkan et OpenGL Testé, Direct3D 11 En développement). Demande de l'utilisateur : pouvoir choisir Vulkan ou OpenGL sur toutes les versions, et en plus DirectX sous Windows. Cette étude prolonge DEC-056, qui prévoyait déjà « une troisième API ».

## 1. Ce qui existe

Le moteur dessine à deux endroits, avec deux API différentes.

| Étage | Rôle | Code | API aujourd'hui |
|---|---|---|---|
| Rendu des primitives GS | refait le travail du Graphics Synthesizer : triangles et sprites, textures, Z, alpha, mélange ; écrit le résultat dans la mémoire locale du GS (seule référence) | `graphics/ps2_vk.cpp` (1 707 lignes) + `shaders/gs_draw.{vert,frag}` (470 lignes) ; secours CPU `ps2_gs_sw.c` | Vulkan, ou CPU |
| Présentation | montre l'image finale dans la fenêtre (mise à l'échelle, 4:3/16:9, plein écran) | `platform/ps2_window.c` (`SDL_Renderer`) | choisie par SDL : Direct3D 11 sous Windows, OpenGL sous Linux le plus souvent ⚠ (non vérifié sur nos machines) |

Le rendu GS est la partie difficile. Le fragment shader refait tout le pipeline pixel du GS : test Z, test alpha, mélange, masques, formats 16/24/32 bits. Il lit et écrit lui-même la mémoire du GS (tampons de stockage). Deux primitives qui se recouvrent doivent donc être traitées dans l'ordre. Sur Vulkan, c'est l'extension *fragment shader interlock* (un seul dessin par vidage). Sans elle, on dessine groupe par groupe avec une barrière entre deux groupes, ce qui est plus lent mais correct (chemin testé, `no_interlock`).

Dans `ps2_vk.cpp`, environ 55 % du code ne dépend pas de Vulkan :
- préparation des primitives (`PrimRec`, sommets, regroupement par recouvrement) ;
- packs de textures (DEC-073, DEC-078) ;
- conversion des pages de la mémoire GS (`gather` / `scatter`) ;
- suivi des images agrandies (DEC-064/069/077).

Le reste (environ 800 lignes) parle à Vulkan : tampons, pipeline, descripteurs, commandes, barrières, relecture.

## 2. Ce que chaque API offre pour ce rendu

| Besoin | Vulkan (actuel) | OpenGL | Direct3D 11.3 | Direct3D 12 |
|---|---|---|---|---|
| Tampons lus/écrits par le shader | storage buffer / image | SSBO, image load/store (GL 4.3) | UAV | UAV |
| Ordre des pixels qui se recouvrent | `VK_EXT_fragment_shader_interlock` | `GL_ARB_fragment_shader_interlock` : NVIDIA, Intel ; AMD sous Windows : non ⚠ ; AMD sous Mesa : à vérifier ⚠ | ROV (*rasterizer ordered views*), Windows 10 : NVIDIA, Intel, AMD ⚠ | ROV |
| Sans ordre matériel | barrières entre groupes | `glMemoryBarrier` entre groupes | barrière UAV implicite entre dessins | barrières UAV |
| Langage des shaders | GLSL → SPIR-V (glslang, déjà utilisé) | le même GLSL, quelques `#ifdef` (pas de *push constants* ni de jeux de descripteurs) | HLSL | HLSL (SM 5.1/6) |
| Systèmes | Windows, Linux (macOS via MoltenVK, hors cible) | Windows, Linux (macOS bloqué en 4.1 : insuffisant) | Windows seulement | Windows seulement |
| Test sans carte graphique (CI) | lavapipe (déjà utilisé) | llvmpipe de Mesa (EGL sans fenêtre) ⚠ | WARP (fourni avec Windows) ⚠ | WARP ⚠ |
| Quantité de code d'API | ~800 lignes | ~600 lignes estimées | ~700 lignes estimées | ~1 200 lignes estimées |

Pour le HLSL, deux choix :
- **Traduire le GLSL existant au moment de la compilation** : glslang → SPIR-V → SPIRV-Cross → HLSL. Nouvelle dépendance de construction, mais une seule source de shader. Que SPIRV-Cross traduise l'interlock en ROV reste à vérifier ⚠.
- **Écrire le HLSL à la main** : deux sources à garder identiques au bit près. Risque de dérive : écarté.

## 3. Ce que l'utilisateur y gagne, honnêtement

- **OpenGL :** fonctionne sur des machines sans pilote Vulkan (vieux Intel HD sous Windows, certaines machines virtuelles, bureau à distance). C'est aussi un recours si un pilote Vulkan a un défaut.
- **Direct3D 11 :** même intérêt sous Windows, et c'est l'API la mieux prise en charge par les pilotes Windows.
- **Direct3D 12 :** aucun gain visible par rapport à D3D11 pour ce rendu (un dessin par vidage), pour beaucoup plus de code. Non recommandé.
- **Limites :**
  - l'image doit être identique quelle que soit l'API : on ne gagne ni qualité ni vitesse attendue. Sur la RTX 5060, Vulkan restera probablement le plus rapide ⚠ ;
  - chaque fonction graphique future (résolution de la 3D, packs, effets) devra marcher sur chaque API. C'est le coût principal, d'où l'étape 1 ci-dessous.

## 4. Architecture proposée

```text
Ps2Gs (prim / flush / writes / picture)
        │
  Ps2Renderer  ← interface commune (ps2_render.h) : create, attach, flush,
        │        set_scale, set_texpack, stats, destroy
  ┌─────┴──────────────────────────────┐
  gs_batch (commun, sans API)          rendu CPU (ps2_gs_sw.c, inchangé)
  PrimRec, sommets, groupes, packs,
  pages GS, images agrandies
  ┌──────────┬──────────────┬─────────────┐
  vk (Vulkan) gl (OpenGL 4.3) d3d11 (Windows)   ← seulement tampons, pipeline,
                                                  dessin, relecture
```

- **Choix :** une valeur `renderer = auto | vulkan | opengl | direct3d11 | cpu` dans `display.ini`, réglable dans l'onglet du lanceur et, si possible, dans l'écran グラフィクス du jeu. `auto` garde Vulkan, puis OpenGL, puis Direct3D 11, puis CPU, selon ce qui démarre.
- **Présentation :** elle suit la même API, via l'indication `SDL_HINT_RENDER_DRIVER` (`vulkan`, `opengl`, `direct3d11`). C'est peu de code.
- **Changement pendant le jeu :** possible en principe. Chaque rendu écrit dans la mémoire du GS, qui reste la référence, donc on peut basculer entre deux vidages ; seules les images agrandies sont recalculées. Proposé d'abord « au prochain lancement », puis à chaud si les tests le permettent.
- **Tests :** `tests/gs/test_render.c` est déjà compilé une fois par rendu (`gs-vulkan`, `gs-cpu`). On ajoute `gs-opengl` (llvmpipe en CI Linux) et `gs-d3d11` (WARP en CI Windows), avec la même partie scriptée comparée image par image à Vulkan. L'écart toléré est celui qui sépare déjà deux pilotes Vulkan (DEC-056).

## 5. Étapes et critères

| Étape | Contenu | Critère de réussite |
|---|---|---|
| 0 | Interface `Ps2Renderer`, valeur `renderer` dans `display.ini`, présentation qui suit l'API | les tests passent ; Vulkan et CPU choisis par réglage |
| 1 | Sortir de `ps2_vk.cpp` la partie commune (`gs_batch`), sans changer le comportement | `gs-vulkan` et la partie scriptée de 6 000 VBLANK donnent les mêmes images au bit près |
| 2 | Rendu OpenGL 4.3 (Linux et Windows), interlock si présent, barrières sinon | `gs-opengl` réussi ; partie scriptée identique à Vulkan à la tolérance près ; essai par l'utilisateur |
| 3 | Rendu Direct3D 11.3 (Windows), ROV si présent, shader traduit par SPIRV-Cross | `gs-d3d11` réussi sous WARP en CI ; essai par l'utilisateur sous Windows (aucune machine Windows ici : ISSUE-094) |
| 4 | Ligne de choix dans le lanceur et l'écran グラフィクス | réglage gardé, repli `auto` si l'API choisie ne démarre pas |

## 6. Risques

- **AMD sans interlock en OpenGL sous Windows ⚠ :** chemin à barrières, correct mais plus lent ; le jeu peut ne pas tenir 60 images/s dans les scènes chargées.
- **Direct3D développé sans machine Windows ici :** tests seulement en CI (WARP) et par l'utilisateur.
- **SPIRV-Cross :** nouvelle dépendance de construction (Windows uniquement). L'alternative, deux sources de shader, est jugée plus risquée.
- **Charge de maintenance :** chaque fonction graphique future est à vérifier sur trois API. L'étape 1 limite ce coût à la partie qui parle à l'API.

## 7. Recommandation

Les étapes 0 à 2 d'abord : interface, partie commune, OpenGL. On obtient « Vulkan ou OpenGL sur toutes les versions » avec un seul langage de shader. Direct3D 11 vient ensuite (étape 3), une fois l'interface éprouvée par deux API. Direct3D 12 n'est pas proposé.
