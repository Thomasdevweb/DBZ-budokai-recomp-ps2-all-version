# Audit de performance — 2026-12-05

Statut : **En développement**. Ce document rassemble les mesures de référence. Il sert de base de comparaison pour chaque optimisation : une optimisation n'est retenue que si elle améliore ces chiffres sans changer les images (sommes par image identiques) ni le son.

## 1. Banc de mesure (DEC-117)

- Variables du runner :
  - `PS2_RUNNER_BENCH=1` (ou un fichier qui reçoit chaque écart en µs) écrit à la fin une ligne `runner: bench pictures= seconds= avg_fps= low1_fps= low01_fps= min_fps= frame_ms_avg= p99_ms= max_ms= over25ms= over50ms=`. Le « 1 % low » est la moyenne des 1 % d'écarts les plus longs, convertie en images par seconde ; même calcul pour le « 0,1 % low ».
  - Ligne `runner: process cpu_user_s= cpu_sys_s= max_rss_mib=` (`getrusage` ; pas sous Windows).
  - Toutes les `PS2_RUNNER_STATS_EVERY` VBLANK : `runner: live period … | ms_per_s ee_wait vif_idle gs_idle gpu | sound_gaps=` (DEC-114, DEC-115).
  - Au démarrage, la ligne `ps2_gpu (Vulkan): api … extensions …` indique la version Vulkan et la présence des extensions d'accès ordonné aux pixels.
- Script de référence (hors dépôt) : `~/.cache/ps2-bench/bench.sh NOM RENDU ECHELLE [VBLANK]`.
  - Partie cadencée de 14 400 VBLANK (4 min) : intro, écran titre, menus, puis combat Gohan contre Vegeta à partir d'environ 3 min. Touches scriptées, carte mémoire de test.
  - Son actif ; GPU mesuré par `nvidia-smi` toutes les 0,5 s.
  - `GPU_PRESENT=1` : présentation par le GPU NVIDIA (sans cette variable, le pilote vidéo `offscreen` de SDL présente avec llvmpipe, sur le processeur).
  - `LVP=1` : rendu par lavapipe (Vulkan exécuté par le processeur).
- Machine : Ryzen 5 5600 (6 cœurs / 12 fils), 60 Go, RTX 5060 8 Go (pilote 595.99), Linux (Wayland). Aucun autre GPU matériel n'est présent : AMD, Intel, Adreno et Mali ne sont **pas mesurables ici** ⚠.

## 2. Pièges de mesure constatés

- **Présentation logicielle.** Avec `SDL_VIDEO_DRIVER=offscreen` seul, SDL affiche avec llvmpipe (12 fils à environ 19 % chacun). Vulkan semblait alors consommer 3,6 fois plus de processeur qu'OpenGL et prendre du retard en combat : c'était un effet du banc de test, pas du jeu. Toutes les références ci-dessous utilisent `GPU_PRESENT=1`.
- **Périphérique son factice.** Le pilote `dummy` de SDL consomme 48 200 à 48 500 échantillons/s au lieu de 48 000, d'où environ 2 trous toutes les 10 s. Sur la vraie sortie (PipeWire, silence joué, 3 min) : 47 991 à 48 000 échantillons/s, file stable entre 4 000 et 4 800 échantillons, **0 trou**. Les compteurs `sound_gaps` du banc ne valent donc que comparés entre eux.
- La production de son du jeu est exacte : 48 000 échantillons par seconde PS2 (demi-tampons de 512 échantillons cadencés sur l'horloge EE).

## 3. Références (4 min, fenêtre 1920 × 1080, image 4:3)

| Chemin | Résolution | FPS moy. | 1 % low | 0,1 % low | > 25 ms | CPU (s) | RSS max | VRAM max | GPU moy. |
|---|---|---|---|---|---|---|---|---|---|
| Vulkan + interlock (NVIDIA) | native 1440 × 1080 | 59,89 | 53,07 | 29,91 | 6 | 165 | 405 Mio | 430 Mio | 21 % |
| OpenGL (NVIDIA) | native 1440 × 1080 | 59,89 | 51,60 | 26,04 | 8 | 199 | 384 Mio | 466 Mio | 22 % |
| Vulkan + interlock (NVIDIA) | console | 59,89 | 52,99 | 28,51 | 6 | — ¹ | 426 Mio | 329 Mio | 5 % |
| **Vulkan sans interlock** (chemin des téléphones, NVIDIA) | native 1440 × 1080 | **33,45** | **12,42** | 11,60 | **7 041** | 330 | 422 Mio | 563 Mio | 39 % |
| lavapipe (GPU très faible) | console | 7,61 | 2,15 | 1,88 | 13 201 | 20 846 | 357 Mio | — | — |

¹ Mesure faite avant la correction du banc (présentation llvmpipe).

- VRAM : mémoire totale du GPU, bureau compris (≈ 277 Mio au repos).
- Les 6 images de plus de 50 ms des chemins rapides sont les 6 premières images après le démarrage (création des pipelines et textures du GPU), pas des lectures du disque : pire lecture 2,6 ms (DEC-121).

## 3 bis. Limite d'images (DEC-120)

| Réglage `fps` | Durée | Images/s montrées | 1 % low | VBLANK/s (vitesse du jeu) | CPU |
|---|---|---|---|---|---|
| auto (hors écran : aucune limite) | 4 min | 59,89 | 53,00 | 59,9 | 161 s |
| 45 | 1 min | 44,88 | 25,93 ² | 59,9 | 22,4 s |
| 30 | 1 min | 29,87 | 21,43 ² | 59,9 | 21,3 s |

² La première minute contient les chargements de l'intro (pire 117 ms) ; ces chiffres ne se comparent qu'entre eux.

## 3 ter. Machines faibles (DEC-122, DEC-123)

Processeurs réduits par `taskset` (Ryzen 5 5600, RTX 5060 avec interlock, 4 min) :

| Cœurs / fils | Résolution | FPS moy. | 1 % low | Trous du son | CPU |
|---|---|---|---|---|---|
| 1 / 2 | native 1440 × 1080 | 59,72 | 48,73 | 42 | 190 s |
| 1 / 2 | console | 59,89 | 53,58 | 29 | 172 s |
| 2 / 4 | native | 59,89 | 53,05 | 49 | 171 s |
| 2 / 4 | console | 59,89 | 54,37 | 48 | 153 s |
| 2 / 2 | native | 59,89 | 52,77 | 34 | 143 s |

Sans interlock, résolution de la console (RTX 5060) :

| Version | FPS moy. | 1 % low | > 25 ms | Trous du son | CPU |
|---|---|---|---|---|---|
| avant DEC-123 | 58,02 | 37,46 | 90 | 144 | 205 s |
| DEC-123 première version | 54,02 | 30,59 | — | — | 253 s |
| DEC-123 | **59,89** | **51,38** | 6 | 44 | 187 s |

PC portable Windows 11 réel (Ryzen 3 5300U, 4 cœurs / 8 fils, Radeon intégrée, **sans interlock**), mesure du processeur : cœur 93, tous 652 (bureau : 99 à 112 et 770 à 870). Rendus Vulkan et Direct3D 11 : tests du GS identiques au pixel près (486 vérifications chacun).

| Version, conditions | Résolution | FPS moy. | 1 % low | Trous du son |
|---|---|---|---|---|
| b730a75, hors écran | native 1200 × 900 | 10,18 | 3,98 | 2 124 |
| profil DEC-122, fenêtre | console | 26,35 | 11,31 | — |
| DEC-123 première version, fenêtre | console | 26,23 | 10,04 | 1 307 |
| **DEC-123**, fenêtre | console | **33,92** | **15,23** | 1 052 |

Avec DEC-123, en combat : le fil GS ne s'arrête jamais (`gs_idle` 4 ms/s). Il passe environ 350 ms/s à envoyer au GPU et le reste à traiter les commandes sur le processeur. Le cœur mesuré au démarrage du jeu ne vaut que 56 (93 au repos) : le portable ralentit sous charge. **Cause trouvée le 2026-12-06 : il était sur batterie** (17 %, en décharge, processeur à 1 789 MHz sur 2 600) pendant toutes les mesures ci-dessous.

| Version (DEC-124, DEC-125), conditions | Parcours | FPS moy. | 1 % low | Trous du son |
|---|---|---|---|---|
| couches triées, fenêtre | combat | 39,99 | 20,83 | — |
| + envoi sans attente | combat | 41,77 | 21,86 | — |
| + relectures ciblées | combat | 41,28 | 21,08 | — |
| même version, sans sommes d'image | cinématique 5 400 VBLANK | 56,95 | 26,33 | 45 |
| Direct3D 11 avec ROV | cinématique | 52,39 | 19,28 | 86 |
| envoi par lots de 512 primitives | cinématique | 57,05 | 26,11 | 43 |

Profil de la cinématique (DEC-124, Vulkan) : travail du fil GS = `layer_for` 31 %, `on_prim` 12 %, `ps2_gs_display_field` 11 %, `resolve` 8 %, copies 7 % ; il attend aussi le GPU (`vkWaitForFences`). Le fil EE alloue et libère un tampon GPU à chaque image dans la présentation SDL Vulkan (`SDL_UpdateTexture`, environ 9 % de son travail). Le fil VU est occupé à moitié. Dans les scènes 3D lentes (VBLANK 2 100 à 3 300) : `gs_idle` 150 à 220 ms/s, GPU 230 ms/s. DEC-125 retire la recopie de l'image affichée (non mesuré sur le portable).

DEC-126 (RTX 5060 forcée sans interlock, cinématique sans cadence, empreintes par mots de 64 bits) : couches 13,4 s, tuiles 12,7 s ; échantillons du fil GS 8 628 → 5 396 (`on_prim` 4 220 → 1 091). Portable non mesuré (hors réseau).

## 3 quater. Portable Ryzen 3 5300U sur secteur, sources du 2026-12-10 (DEC-128, DEC-129)

Cinématique d'ouverture, 5 400 VBLANK, plein écran 1600 × 900, VSync, image 4:3, son actif. Rendu Vulkan sans interlock sauf mention.

| Conditions | Résolution | FPS moy. | 1 % low | > 25 ms | Trous du son |
|---|---|---|---|---|---|
| paquet du 6/12 (`pkg10`), le 7/12, batterie probable | console | 58,63 | 31,56 | 26 | 22 |
| présentation Vulkan | console | 59,69 | 38,18 | 6 | 0 |
| présentation Direct3D 11 | console | 59,71 | 40,61 | 6 | 0 |
| présentation Direct3D 11 | x2 (896 lignes) | 41,54 | 14,41 | 1 555 | 161 |
| rendu Direct3D 11 (ROV) | x2 | 45,85 | 16,45 | 1 464 | 168 |
| rendu par tuiles (DEC-126), le 7/12 | console | 53,94 | 21,43 | 581 | 99 |
| adaptatif (DEC-128) | 448 → 512 → 448 | 58,84 | 23,10 | 72 | 8 |
| contours en dessin agrandi (DEC-130) | x2 | 49,44 | 16,08 | 784 | 128 |
| DEC-130 | x3 | 32,70 | 10,98 | 3 609 | 363 |
| DEC-130 | x4 | 21,76 | 7,75 | 5 050 | 180 |
| sans recopie du tampon affiché (DEC-131) | x2 | 51,58 | 16,69 | 513 | 90 |
| image relue avec une image de retard (DEC-132) | console | 59,70 | 40,33 | 6 | 0 |
| DEC-132 | x2 | 52,14 | 17,24 | 470 | 84 |
| DEC-132, conversion vectorisée, second run | x2 | 50,48 | 16,47 | 726 | 110 |
| DEC-132 | x3 | 35,00 | 11,29 | 3 289 | 343 |
| DEC-132 | x4 | 21,38 | 7,74 | 5 038 | 206 |
| passes entrelacées (DEC-133) | x2 | 54,62 | 21,11 | 318 | 72 |
| DEC-133, second run | x2 | 53,99 | 20,30 | 355 | 78 |
| DEC-133 | x3 | 36,61 | 12,89 | 3 084 | 333 |
| deux envois en vol (DEC-136), sans parties | x2 | 55,55 | 20,95 | 202 | 33 |
| DEC-136, parties de 2 500 primitives | console | 59,63 | 36,84 | 6 | 0 |
| DEC-136, parties de 2 500 primitives | x2 | 57,32 | 24,31 | 103 | 24 |
| DEC-136 + DEC-137, second run | x2 | 57,43 | 24,81 | 93 | 25 |
| DEC-136 | x3 | 43,21 | 14,83 | 1 260 | 165 |
| DEC-136 | x4 | 27,15 | 9,23 | 2 847 | 199 |
| comparaisons de pages évitées (DEC-138) | x2 | 57,41 | 23,99 | 101 | 24 |
| DEC-138 | x3 | 44,72 | 15,32 | 1 114 | 155 |
| essai jetable : texture constante (borne haute du gain sur les textures) | x3 | 53,81 | 15,82 | 274 | — |
| textures décodées une fois par lot (DEC-139) | x2 | 58,08 | 25,92 | 63 | 18 |
| DEC-139, même programme, cache éteint (`PS2_GPU_TEXCACHE=0`) | x3 | 45,57 | 15,41 | 1 027 | 147 |
| DEC-139 | x3 | 48,02 | 16,05 | 777 | 126 |
| DEC-139, cache éteint | x4 | 29,20 | 9,42 | 2 672 | 234 |
| DEC-139 | x4 | 31,46 | 10,21 | 2 542 | 254 |

Les lignes « x2 », « x3 », « x4 » ci-dessus sont des échelles forcées pour les tests (`PS2_RUNNER_SCALE`). Le joueur ne les a plus depuis DEC-108 : en NATIVE, le jeu est dessiné à la taille de l'image à l'écran (limitée par le profil matériel, DEC-122 / DEC-128). Les mesures suivantes sont faites dans ce mode réel.

DEC-140 — jeu lu depuis le dossier extrait ou depuis l'ISO (portable, plein écran 1 600 × 900, NATIVE, profil actif : 597 × 448 dessinés ; même programme ; runs alternés) :

| Source | i/s | 1 % low | > 25 ms | trous du son | disque (ms/s, max) | pire lecture | RAM (pic) | CPU (s) |
|---|---|---|---|---|---|---|---|---|
| ISO, 1er run | 59,63 | 35,12 | 7 | 0 | 3,0 | 7,2 ms | 274 Mo | 31,8 |
| dossier, 1er run | 59,63 | 36,59 | 6 | 0 | 1,3 | 5,8 ms | 258 Mo | 31,8 |
| ISO, 2e run | 59,64 | 37,12 | 6 | 0 | 0,9 | 0,6 ms | 258 Mo | 30,4 |
| dossier, 2e run | 59,64 | 36,97 | 6 | 0 | 0,8 | 0,8 ms | 258 Mo | 30,3 |

- Images (3 600) et son (fichier WAV) identiques à l'octet près entre les deux sources.

Même comparaison à la résolution la plus haute de l'écran : NATIVE, plein écran 1 600 × 900, profil coupé (`PS2_RUNNER_PROFILE=off`), soit 1 200 × 900 dessinés. Dossier d'abord, runs alternés :

| Source | i/s | 1 % low | > 25 ms | > 50 ms | pire image | trous du son | disque (ms/s, max) | RAM (pic) | CPU (s) |
|---|---|---|---|---|---|---|---|---|---|
| dossier, 1er run | 57,59 | 24,63 | 120 | 8 | 78,8 ms | 20 | 5,9 | 328 Mo | 47,8 |
| ISO, 1er run | 57,34 | 24,18 | 145 | 8 | 85,7 ms | 23 | 3,7 | 323 Mo | 49,4 |
| dossier, 2e run | 57,73 | 25,34 | 127 | 6 | 88,9 ms | 20 | 0,9 | 328 Mo | 46,0 |
| ISO, 2e run | 57,81 | 25,81 | 111 | 7 | 77,4 ms | 19 | 0,9 | 328 Mo | 44,3 |

- Images identiques entre les deux sources (3 600).
- À cette résolution, il reste des ralentissements et des trous du son, mais autant avec l'ISO qu'avec le dossier : ils viennent de la carte graphique, pas du disque.
- Aucune différence au-delà de la variation d'un run à l'autre : la lecture du disque coûte moins de 1 ms par seconde dans les deux cas. Le premier run de chaque source lit des fichiers absents du cache du système (pires lectures de 6 à 7 ms), sans effet sur les images.

- Sur secteur, la cinématique tient 60 i/s à la résolution de la console avec la version actuelle. Le jeu de l'utilisateur (paquet du 6/12 à 00:34, avant DEC-122 à DEC-126, sur batterie) avait 1 199 images en retard sur 2 388 et 69 trous de son.
- À x2, le fil GS est saturé (`gs_idle` ≈ 0) et passe environ 750 ms/s à attendre le GPU (`ZwWaitForMultipleObjects` sous les barrières Vulkan) : la Radeon intégrée est la limite.
- Le rendu par tuiles est plus lent sur cette Radeon : il reste désactivé.
- Après DEC-131 et DEC-132, en x2, le fil GS attend toujours le GPU environ 600 ms/s dans les scènes 3D (`gpu=` du rapport périodique) : la carte graphique est saturée. Au-dessus de la résolution de la console, ce portable reste limité par le GPU.
- DEC-135 et DEC-136 : les horloges du GPU ont montré qu'en x2 la carte n'était occupée qu'à 55–60 % : processeur et carte travaillaient chacun leur tour. Avec deux envois en vol et des listes envoyées par parties, la carte monte à environ 80 % dans les scènes 3D et la cinématique passe à 57,4 i/s en x2 ; en x3 et x4, la carte reste la limite.

### Part de la mémoire vive (portable, 2026-12-10)

Matériel : Ryzen 3 5300U, Radeon intégrée qui partage la mémoire centrale, **une seule barrette** DDR4-3200 de 8 Go (un canal, 2 emplacements).

| Essai, cinématique en x2, 5 400 VBLANK | FPS moy. | 1 % low | Trous du son |
|---|---|---|---|
| débit mémoire mesuré (`memcpy`, 1 à 4 fils) | 13,9 à 15,4 Go/s (lecture + écriture) | | |
| référence DEC-132 (deux runs) | 50,48 à 52,14 | 16,5 à 17,2 | 84 à 110 |
| essai jetable : image jamais envoyée à la fenêtre | 52,02 | 17,19 | 84 |
| essai jetable : ni envoi ni conversion RGBA | 51,55 | 15,03 | 74 |
| un autre programme consomme 12 Go/s de mémoire pendant le run | 53,56 | 18,45 | 69 |

- Les copies de l'image vers la fenêtre (relecture, conversion, envoi, environ 47 Mo par image en x2) ne freinent pas le jeu : les supprimer ne change rien au-delà de la variation d'un run à l'autre. Elles ne sont donc pas réduites (aucun gain mesurable).
- Le jeu ne ralentit pas quand un autre programme prend une grande partie du débit mémoire : le rendu n'est **pas limité par la mémoire vive**.
- La carte graphique est donc limitée par la synchronisation : de nombreux petits dessins séparés par des barrières (couches du rendu sans interlock, DEC-112), où elle se vide et attend à chaque fois. C'est la piste suivante : moins de barrières.
- Conséquence pratique : une deuxième barrette (double canal) aide en général les cartes graphiques intégrées, mais **ce test ne montre pas de gain à attendre pour ce jeu** sur ce portable.
- Pendant un run en x2, le jeu occupe au plus 284 Mo de mémoire de travail (348 Mo privés) ; il reste au moins 2,0 Go libres sur 7,3 Go, sans pagination. La lecture du disque (ISO) prend au plus 0,9 ms par seconde (pire lecture 0,8 ms) : ni la quantité de RAM ni l'ISO ne freinent le jeu.
- Les mesures varient de plusieurs i/s d'un run à l'autre quand la machine chauffe : comparer des runs faits à la suite.

## 4. Constats

1. **Le chemin sans interlock est le goulot principal sur téléphone.** Confirmé par le journal du Galaxy S24 Ultra (`Adreno (TM) 750 (no pixel interlock)`). Même sur une RTX 5060, il tombe à 20 à 40 images/s dans les menus et en combat. Le fil GS n'est jamais inactif (`gs_idle=0`) et passe 400 à 490 ms par seconde dans les envois au GPU (passes et barrières de DEC-042 / DEC-112). Le reste est le traitement des commandes sur le processeur.
2. **Piste :** `VK_EXT_rasterization_order_attachment_access` (ou sa version ARM) donne un accès ordonné aux pixels par « input attachment », en une seule passe, et elle est faite pour les GPU à tuiles. lavapipe l'a ; la RTX 5060 non. Sa présence sur l'Adreno 750 n'est **pas encore connue** ⚠ : le journal du téléphone l'indiquera (ligne `ps2_gpu (Vulkan): api`).
3. **Chaque image fait un aller-retour GPU → mémoire centrale → GPU** : lecture de l'image (`ps2_gs_display_field`), puis envoi à la fenêtre SDL (`SDL_UpdateTexture`). Coût non chiffré à part ; à mesurer avant de changer.
4. Sur PC, avec interlock, ni Vulkan ni OpenGL ne prennent de retard. Vulkan consomme environ 17 % de processeur de moins qu'OpenGL. Le GPU est utilisé à environ 21 %.
5. Son sur PC : aucun trou sur la vraie sortie tant que les images sont à l'heure. Les trous apparaissent dès que le jeu passe sous 60 VBLANK/s (chemin sans interlock : 356 ; lavapipe : 123).

## 5. Non mesuré ⚠

- Steam Deck (pas d'appareil).
- GPU Intel, Mali, Adreno (hors journal du téléphone) ; AMD : un seul GPU intégré.
- Vraie fenêtre avec VSync sur l'écran : les mesures se font hors écran pour ne pas déranger le bureau.
