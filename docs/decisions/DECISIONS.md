# Registre des décisions techniques

Format : Date, Statut (Proposée / Acceptée / Remplacée), Contexte, Options, Décision, Justification, Conséquences, Preuves. Ne pas modifier rétroactivement une décision sans expliquer pourquoi. Détails : `docs/technical/ETUDE_TECHNIQUE.md`.

## DEC-001 — Langage principal : C++20
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Options :** C++20 ; Rust ; C ; mélange.
- **Décision :** C++20 pour moteur/outils/runtime, Python uniquement pour scripts ponctuels.
- **Justification :** Vulkan/SDL/ImGui natifs, SIMD, GCC 15 et CMake déjà installés, MSVC/Clang sous Windows. Rust non installé et doublerait la chaîne d'outils.
- **Conséquences :** sûreté mémoire via lecteurs bornés, ASan/UBSan, fuzzing obligatoires sur les parseurs.

## DEC-002 — Recompilation statique vers C, compilateur C comme backend machine
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Options :** C généré ; LLVM IR ; backend x86-64 maison ; traduction dynamique (rejetée : CLAUDE.md §2).
- **Décision :** frontend, IR et optimiseur maison ; émission C11 ; compilation par GCC/Clang/MSVC.
- **Justification :** portabilité x86-64/ARM64 immédiate, approche éprouvée (N64Recomp, XenonRecomp), effort concentré sur la sémantique PS2.
- **Conséquences :** le projet ne contient pas d'assembleur x86 propre au départ ; l'IR permet d'en ajouter un plus tard si une mesure le justifie.

## DEC-003 — Aucun repli interpréteur pour le code non découvert
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Décision :** une adresse de saut inconnue provoque un arrêt avec diagnostic ; la correction passe par l'analyse ou le profil du jeu.
- **Justification :** un interpréteur de secours serait de l'émulation et masquerait les lacunes.

## DEC-004 — Graphismes : traduction des flux GIF vers Vulkan (niveau A) 
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Contexte :** le code du jeu produit des paquets GIF (données, pas instructions). Les afficher impose de reproduire la sémantique du GS (formats, blending, Z, mémoire 4 Mo).
- **Options :** (A) traducteur GIF → Vulkan ; (B) remplacer d'emblée les fonctions de rendu du jeu par un renderer natif (nécessite la décompilation manuelle du moteur 3D du jeu, beaucoup plus long) ; (A puis B).
- **Décision :** A puis B progressivement.
- **Point d'honnêteté :** A reproduit des comportements du GS ; ce n'est pas un interpréteur de code mais c'est une réimplémentation de la sémantique d'un composant matériel.

## DEC-005 — IOP : aucun code IRX exécuté, services réimplémentés au niveau RPC SIF
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Justification :** évite d'avoir à traiter un second processeur (R3000) ; les services utilisés par SLPS-25174 sont identifiés (ADX, libsd, séquenceurs, pad, memory card).

## DEC-006 — Oracle de validation 
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Contexte :** pour vérifier qu'une fonction recompilée se comporte comme l'original, il faut une référence.
- **Options :** (1) spécifications + résultats calculés indépendamment + homebrew auto-vérifiant (par défaut) ; (2) traces capturées sur une console PS2 réelle (si l'utilisateur en possède une) ; (3) traces produites par un émulateur externe, utilisé uniquement comme outil de test hors du projet, jamais intégré ni distribué.
- **Décision :** option 1. Les options 2 et 3 restent soumises à un nouvel accord explicite.

## DEC-007 — Bibliothèques : SDL3 + Vulkan
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Décision :** SDL3 (fenêtre, entrées, manettes, audio), Vulkan + Volk + VMA, Dear ImGui, Catch2/GoogleTest, nlohmann/json.
- **Conséquences :** paquets de développement installés le 2026-11-22 sous Linux (Ubuntu 26.04) : `libsdl3-dev` 3.4.2, `glslang-tools` 16.2.0 (GLSL → SPIR-V à la compilation), `vulkan-validationlayers` et `vulkan-tools` 1.4.341 (développement et tests uniquement). Volk, VMA et Dear ImGui ne sont pas encore intégrés : ils le seront seulement quand le code en aura besoin. Windows : à faire (ISSUE-010).

## DEC-008 — Jeu de référence et ordre des cibles
- **Date :** 2026-11-22 — **Statut :** Acceptée (validée par l’utilisateur le 2026-11-22)
- **Décision :** homebrew de test d'abord, puis SLPS-25174 (ISO fournie par l'utilisateur) comme premier jeu commercial.
- **Justification :** SLPS-25174 est mono-ELF avec bibliothèques standard, mais 3D avec VU1 : pas une première cible de validation.

## DEC-009 — Aucune dépendance externe pour P0
- **Date :** 2026-11-22 — **Statut :** Acceptée (découle de DEC-001/007, pas de nouvelle option structurante)
- **Contexte :** Catch2, GoogleTest et nlohmann/json ne sont pas installés ; les télécharger n'est pas nécessaire pour P0.
- **Décision :** P0 utilise un mini-framework de test interne (`tests/test.hpp`) et un écrivain JSON interne (sortie seulement). SHA-256 implémenté localement et vérifié par vecteurs de test FIPS 180-4.
- **Conséquences :** remplacement possible par Catch2/nlohmann en phase 4+ si le besoin apparaît (parsing JSON, tests paramétrés).

## DEC-010 — Découverte de code : provenance explicite et heuristiques limitées aux pointeurs
- **Date :** 2026-11-22 — **Statut :** Acceptée (implémentation de DEC-003, aucune option structurante nouvelle)
- **Contexte :** l'ELF de SLPS-25174 n'a pas de symboles ; code et données partagent un même segment.
- **Décision :** chaque fonction porte son origine (`entry`, `call`, `code-pointer`, `data-pointer`). Les cibles d'appels directs sont acceptées sans heuristique ; les candidats issus de pointeurs doivent passer des filtres documentés (`docs/technical/EE_ANALYSIS.md`). Un saut indirect non résolu est signalé, jamais deviné.
- **Preuves :** 0 rejet d'appel direct, 0 saut indirect non résolu sur SLPS-25174 ; 4 faux positifs détectés dans la zone de données puis éliminés par le filtre `$zero`.

## DEC-011 — Runtime de recompilation : état invité borné, sémantique fixée dans des fonctions d'aide C
- **Date :** 2026-11-22 — **Statut :** Acceptée (implémentation de DEC-002/003, aucune option structurante nouvelle)
- **Contexte :** le C généré a besoin d'un état invité (GPR 128 bits, LO/HI, RAM 32 Mio, scratchpad) et de règles pour les cas que MIPS laisse indéfinis.
- **Décision :**
  - L'IR fixe la sémantique et le runtime (`engine/runtime/ps2_runtime.h`, C11) l'implémente sous forme de fonctions d'aide portables, sans conversion dépendante de l'implémentation.
  - Chaque accès mémoire invité est borné aux tampons RAM et scratchpad ; un accès hors de ces tampons provoque une faute.
  - Le code recompilé ne peut donc jamais lire ni écrire la mémoire hôte hors de ces tampons (bac à sable, cf. CLAUDE.md §20).
  - Les jeux d'essai peuvent borner les boucles par un budget de blocs (`PS2_BUDGET`).
  - Les cas non définis (division par zéro, INT_MIN/−1, bits hauts de `lwr`) suivent le comportement EE supposé, documenté dans `docs/technical/RECOMP_PHASE3.md` et marqué « à confirmer ».
  - Retour de fonction = `return` C, ce qui suppose la discipline d'appel standard.
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction n'est décodée ni interprétée à l'exécution ; il n'y a pas de boucle fetch/decode. La carte d'adresses est un modèle mémoire minimal, nécessaire à toute recompilation statique de code qui manipule des adresses brutes ; elle ne reproduit aucun composant matériel.
- **Conséquences :** les registres matériels (GS, DMA, VIF…) ne sont pas mappés. Ils seront remplacés par des services natifs (phases 4+), jamais par un modèle du matériel.

## DEC-012 — Noyau EE et registres matériels : remplacement natif par service, faute sinon
- **Date :** 2026-11-22 — **Statut :** Acceptée (implémentation de DEC-002 et DEC-011, aucune option structurante nouvelle)
- **Contexte :** le homebrew de phase 4 appelle des services du noyau (`SetupThread`, `SetupHeap`, `FlushCache`, `Exit`) et écrit sur le port série de débogage.
- **Décision :**
  - Un `syscall` est routé vers une fonction C (`engine/runtime/ps2_kernel.c`) choisie par le numéro de service, qui implémente le contrat visible du service.
  - Un service non implémenté provoque une faute, jamais un effet supposé.
  - Les écritures vers les registres matériels passent par un crochet `io_store`. Seuls les registres dont la fonction est remplacée nativement y répondent : pour l'instant, l'émission du port série devient la sortie texte de l'hôte. Tout autre accès matériel provoque une faute.
- **Pourquoi ce n'est pas de l'émulation :**
  - Aucun BIOS n'est chargé.
  - Aucun ordonnanceur, contrôleur d'interruptions ou périphérique n'est modélisé.
  - Un registre n'existe dans le runtime que comme point d'entrée d'un service natif. Son état matériel (FIFO, drapeaux, temporisation) n'est pas reproduit.
- **Conséquences :** chaque service ajouté doit être documenté et testé. Les services du jeu seront inventoriés avant d'être implémentés.

## DEC-013 — COP0 : seuls les registres ayant un sens natif sont traduits
- **Date :** 2026-11-22 — **Statut :** Acceptée (prolonge DEC-012, aucune option structurante nouvelle)
- **Contexte :** la libkernel liée au jeu lit Status (bit EIE) autour de `di`/`ei`, lit TagLo après des instructions `cache` et écrit Wired pendant l'initialisation de la TLB.
- **Décision :**
  - `di`/`ei` commandent un drapeau natif de délivrance des interruptions, destiné aux futurs rappels natifs.
  - `mfc0 Status` ne renvoie que ce drapeau (bit 16).
  - TagLo vaut 0, faute de cache natif.
  - Wired est sans effet, faute de TLB.
  - Tout autre accès à COP0 est rejeté à la recompilation et apparaît dans le rapport.
- **Pourquoi ce n'est pas de l'émulation :** aucun registre COP0 n'est modélisé comme matériel. Il n'y a ni TLB, ni cache, ni compteur, ni exceptions : seules les valeurs nécessaires à un service natif existent.
- **Conséquences :** chaque nouveau registre COP0 rencontré demande une justification et un test.

## DEC-014 — DMA et GIF : transfert synchrone, registres matériels par crochets natifs
- **Date :** 2026-11-22 — **Statut :** Acceptée (mise en œuvre de DEC-004 et DEC-012, révisable par jeu)
- **Contexte :** le jeu alimente le GS par le DMA canal 2 (chaînes de DMAtags en RAM) et par les registres privilégiés du GS, qu'il écrit puis relit (STR de CHCR, CSR).
- **Décision :**
  - Les registres matériels utiles sont remplacés par des fonctions natives, appelées par les crochets `io_store`/`io_load` du runtime (`ps2_hw.c`).
  - Un transfert DMA est exécuté entièrement au moment où STR est écrit ; le canal se lit ensuite comme terminé.
  - Les données vont au chemin GS natif (`ps2_gs.c`).
  - Tout registre ou mode non pris en charge provoque une faute, ou est compté et affiché.
- **Pourquoi ce n'est pas de l'émulation :**
  - aucun cycle, bus ni FIFO n'est simulé ;
  - la chaîne de DMAtags est une structure de données lue avec des bornes vérifiées ;
  - aucune instruction invitée n'est interprétée.
- **Risque :** un code qui compte sur un transfert encore en cours, ou sur un ordre précis entre chemins (PATH1/2/3), se comporterait autrement. À traiter au cas par cas, avec un test.

## DEC-015 — Rendu GS : la mémoire locale reste la référence, pipeline pixel dans le shader
- **Date :** 2026-11-22 — **Statut :** Acceptée (mise en œuvre de DEC-004 niveau A, révisable en phase 11 pour les performances)
- **Contexte :** l'affichage, les transferts et, plus tard, les textures lisent la mémoire locale du GS. Le mélange du GS, `((A − B) × C >> 7) + D` avec saturation, et ses tests en entier sur 32 bits ne s'expriment pas exactement avec le mélange fixe ni avec le Z flottant de Vulkan.
- **Options :**
  - (1) cibles Vulkan classiques (couleur UNORM, Z flottant), avec un résultat approché ;
  - (2) images de stockage entières, le pipeline pixel écrit dans le shader, des barrières entre primitives qui se chevauchent, et la mémoire locale resynchronisée à chaque vidage.
- **Décision :** option 2, pour la correction d'abord. Les mesures de performance décideront de l'optimisation (phase 11).
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction n'est interprétée. Le shader applique les règles de dessin du GS aux données reçues ; il reproduit le comportement d'un composant, comme prévu par DEC-004.

## DEC-016 — Textures : lecture d'une copie de la mémoire locale dans le shader
- **Date :** 2026-11-22 — **Statut :** Acceptée (suite de DEC-015, révisable en phase 11)
- **Contexte :** une texture GS est une zone de la mémoire locale, dans l'un des 13 formats ; elle peut être écrite par un transfert ou par un dessin (rendu vers texture), et lue à travers une CLUT chargée au moment de l'écriture de TEX0.
- **Options :**
  - (1) décoder chaque texture sur le CPU vers une image Vulkan RGBA, avec un cache invalidé par les écritures ;
  - (2) donner au shader une copie de toute la mémoire locale et de la CLUT, et décoder le texel (organisation, CLUT, TEXA) dans le shader.
- **Décision :** option 2.
  - **Un seul chemin :** le shader utilise les tables d'adresse de `ps2_gs.c` (générées), donc tous les formats passent par le même code.
  - **Pas de cache à invalider :** la copie est prise à chaque vidage qui contient une texture.
  - **Règles :** la CLUT vit dans l'état du GS, avec un vidage du renderer avant chaque chargement. Un vidage a aussi lieu quand une texture recouvre une zone en cours de dessin. Les sprites en UV sont échantillonnés par un calcul entier exact.
- **Coût :** 4 Mio copiés par vidage texturé (ISSUE-031). Correct d'abord ; la phase 11 gardera la mémoire locale sur le GPU.
- **Pourquoi ce n'est pas de l'émulation :** le shader lit des données (texels, palette) selon les règles du GS ; aucune instruction n'est interprétée (DEC-004).

## DEC-017 — Microprogrammes VU1 : recompilation statique par image, exécution synchrone
- **Date :** 2026-11-22 — **Statut :** Acceptée (jalon 5.4, révisable si un jeu dépend du parallélisme EE/VU1)
- **Contexte :** les microprogrammes VU1 sont des données envoyées par VIF1 (`MPG`) puis lancés par `MSCAL`/`MSCNT`. Dans SLPS-25174, on trouve 92 images distinctes (51 357 instructions, environ 50 mnémoniques) dans les chaînes DMA statiques de l'exécutable. Trois effets de pipeline sont visibles dans ce code : `Q` lu 7 paires après `div` sans `waitq` (85 cas), drapeaux de clipping lus 3 ou 4 paires après `clipw` (232 cas), et `ibne` juste après l'`isubiu` qui modifie son registre (480 cas).
- **Options :**
  - (1) interpréter le microcode au moment de `MSCAL` : interdit (CLAUDE.md §2) ;
  - (2) traduire dynamiquement le microcode chargé : interdit sans accord explicite, et ce ne serait pas une recompilation native ;
  - (3) recompiler statiquement, à la construction, chaque image trouvée dans l'exécutable vers une fonction C, puis la retrouver à l'exécution en comparant les octets de la micro-mémoire.
- **Décision :** option 3.
  - **Unité :** une image = des `MPG` contigus d'une même chaîne DMA. `ps2-vurecomp` les trouve, les décode entièrement, puis émet une fonction C par image. Chaque instruction a une étiquette, pour `MSCAL`, `jr` et `jalr`.
  - **À l'exécution :** `MSCAL`/`MSCALF`/`MSCNT` cherchent l'image dont les octets égalent la micro-mémoire (comparaison mise en cache jusqu'au `MPG` suivant). Un microprogramme inconnu est compté et n'est **jamais** interprété.
  - **Exécution synchrone :** VU1 s'exécute en entier pendant la commande VIF, comme le DMA (DEC-014). `XGKICK` envoie le paquet GIF au moment de l'instruction.
  - **Sémantique d'une paire :** l'instruction haute et la basse lisent l'état d'avant la paire ; la basse écrit d'abord, puis la haute (la haute gagne si elles écrivent le même champ, à confirmer).
  - **Latences modélisées :**
    - Les deux registres sans contrôle d'aléa ont un retard : `Q` (7 cycles après `div`/`sqrt`, 13 après `rsqrt`) et les drapeaux de clipping (4 cycles).
    - Chaque paire a un coût fixé à la recompilation : 1 cycle, plus les blocages FMAC du bloc (latence 4, par champ).
    - Un compteur de cycles et une petite file de résultats en attente donnent la valeur visible.
    - Les branchements entiers lisent la valeur juste écrite (latence entière 1, ps2tek), à confirmer.
  - **Non pris en charge (compté, arrêt du microprogramme) :** EFU, lecture des drapeaux MAC/statut (`fm*`, `fs*`), `R`, `opmula`/`opmsub`. Aucun de ces cas n'est utilisé par le jeu.
- **Pourquoi ce n'est pas de l'émulation :** le microcode est traduit en C avant l'exécution, une fois, comme le code EE. À l'exécution, rien n'est décodé : on choisit seulement une fonction déjà compilée. Le compteur de cycles est un calcul statique du coût de chaque paire, ajouté par le code généré ; il sert à reproduire le résultat des registres sans contrôle d'aléa, pas à simuler le matériel.
- **Limites :**
  - Seul le code présent dans l'exécutable est couvert (ISSUE-032).
  - Le parallélisme EE/VU1 n'est pas reproduit.
  - Les blocages sont estimés bloc par bloc.

## DEC-018 — Noyau EE natif : threads sur piles natives, horloge invitée, interruptions aux points d'événement
- **Date :** 2026-11-22 — **Statut :** Acceptée (jalon 5.5)
- **Contexte :**
  - SLPS-25174 appelle une soixantaine de services du noyau : threads, sémaphores, gestionnaires INTC/DMAC, alarmes, SIF, et un correctif de noyau (TLB) installé par `SetSyscall`.
  - Le code recompilé utilise la pile C : un thread invité qui se bloque au milieu d'une chaîne d'appels doit garder ses cadres natifs.
  - Les interruptions (VBLANK, fin de DMA, alarmes) appellent des fonctions invitées à des moments que le code ne choisit pas.
- **Options :**
  - **Threads :**
    - (a) un seul fil d'exécution, avec les services bloquants refusés : insuffisant pour le jeu ;
    - (b) un thread système par thread invité, avec un verrou global : ordonnancement de l'OS non déterministe, coûts de synchronisation ;
    - (c) une pile native par thread invité (fibre), avec des commutations explicites décidées par le noyau natif. C'est le choix retenu.
  - **Temps :**
    - (a) horloge murale : non déterministe ;
    - (b) horloge invitée estimée à partir du code exécuté, avec un saut à l'événement suivant quand tout attend. C'est le choix retenu.
  - **Délivrance des interruptions :**
    - (a) signal asynchrone de l'hôte : l'état invité n'est pas cohérent à un point arbitraire du C généré ;
    - (b) points d'événement où tout l'état invité est dans `Ps2Ctx`. C'est le choix retenu. Ces points sont le début de chaque bloc (`PS2_BLOCK`), chaque service du noyau et chaque écriture de registre matériel.
- **Décision :**
  - **Fibres :** `engine/platform/ps2_fiber.{h,c}`, avec `ucontext` sous Linux et les annotations ASan. Une pile native de 8 Mio est réservée paresseusement par thread invité. Une seule fibre s'exécute à la fois, sur le thread hôte appelant.
  - **Ordonnancement (règles du noyau EE) :**
    - priorités fixes 0–127, 0 étant la plus haute ;
    - FIFO à priorité égale, sans tranche de temps ;
    - commutation seulement dans un service, ou après des gestionnaires d'interruption (préemption reportée tant qu'un gestionnaire s'exécute).
  - **Horloge :**
    - `PS2_BLOCK(c, pc, n)` ajoute le nombre d'instructions du bloc à `Ps2Ctx.clock` : 1 cycle par instruction, une approximation à confirmer ;
    - quand `clock >= deadline`, `ps2_tick` appelle le noyau ;
    - les VBLANK suivent la période exacte : NTSC 294 912 000 × 1001 / 60000 cycles, PAL / 50 ;
    - les alarmes sont exprimées en lignes ;
    - quand aucun thread ne peut s'exécuter, l'horloge saute à l'événement suivant ;
    - au-delà d'une minute invitée d'inactivité, le noyau signale `PS2_FAULT_DEADLOCK`.
  - **Gestionnaires :** ce sont des fonctions recompilées. Elles sont appelées avec l'état interrompu sauvegardé puis restauré, sur une pile d'interruption en RAM réservée au noyau (0x74ff0), avec le `$gp` de l'appelant d'`AddIntcHandler`.
  - **Correctifs de noyau du programme (`SetSyscall`) :**
    - une adresse utilisateur désigne une fonction recompilée, appelée pour ce service ;
    - une adresse noyau (code copié dans la RAM du noyau, jamais recompilé) impose une implémentation native ;
    - `SetTLBEntry` vérifie que l'entrée correspond à la carte mémoire fixe du runtime.
- **Pourquoi ce n'est pas de l'émulation :**
  - Le noyau est une réimplémentation native des services, comme une bibliothèque de compatibilité. Aucun code du noyau de la console n'est utilisé.
  - L'horloge est un compte d'instructions ajouté statiquement par le code généré ; elle ne simule ni pipeline ni cache.
  - Les fibres sont un mécanisme d'exécution du code natif, pas une machine virtuelle.
- **Limites :**
  - Le coût de 1 cycle par instruction est une approximation : les durées invitées entre deux VBLANK diffèrent de la console.
  - Les règles marquées « à confirmer » dans `ps2_kernel.{h,c}` (ordre des gestionnaires, valeur de retour, durée du VBLANK, priorité du premier thread, réserve de pile) sont documentées dans `docs/technical/KERNEL_PHASE5.md`.
  - L'implémentation Windows des fibres n'est pas écrite.

## DEC-019 — SIF et IOP natifs (jalon 5.6)
- **Date :** 2026-11-22. **Statut :** acceptée (jalon SIF/IOP demandé par l'utilisateur).
- **Contexte :** SLPS-25174 initialise SIF/RPC, redémarre l'IOP avec `IOPRP243.IMG` et charge `SIO2MAN.IRX` avant son initialisation graphique. Il s'arrêtait sur la lecture de D5_CHCR (`game-boot`). Côté EE, la bibliothèque SIF de Sony (recompilée) ne touche le matériel que par les services du noyau `sceSifSetDma` (0x77), `sceSifDmaStat` (0x76), `sceSifSetDChain` (0x78), `sceSifSetReg` (0x79), `sceSifGetReg` (0x7a) et `sceSifStopDma` (0x6b), plus D_STAT et D5_CHCR.
- **Options :**
  - (a) remplacer les fonctions `sceSif*` du jeu par des fonctions natives : il faudrait identifier chaque fonction dans chaque jeu (versions de bibliothèque différentes) ;
  - (b) exécuter les modules IOP (`.IRX`, `IOPRP`) : c'est de l'émulation du processeur IOP, interdite ;
  - (c) garder la bibliothèque SIF du jeu telle quelle (recompilée) et réimplémenter en C le **côté IOP du protocole** : réception des paquets de commande, serveurs RPC natifs, réponses écrites dans la mémoire EE comme le ferait le DMA SIF0. C'est le choix retenu.
- **Décision :**
  - `engine/runtime/ps2_iop.{h,c}` : registres SIF (MSCOM, SMCOM, MSFLG, SMFLG), registres logiciels du noyau, services 0x6b et 0x76–0x7a, mémoire IOP (2 Mio, simple tampon de données : destinations des transferts et tas), protocole de commandes SIF (INIT_CMD, CHANGE_SADDR, SET_SREG, RESET_CMD) et RPC (BIND, CALL, END).
  - Serveurs RPC natifs, ajoutés seulement quand le jeu les atteint, chacun écrit en C à partir du protocole documenté : loadfile (0x80000006), tas IOP (0x80000003), cdvdfsv (0x80000592…), fileio (0x80000001).
  - Charger un module (`LoadModule`) ne charge ni n'exécute aucun code : le runtime vérifie que le fichier existe sur le disque, l'enregistre et active les serveurs natifs qui lui correspondent. Un module sans équivalent natif est accepté mais compté. Le premier appel à l'un de ses services provoque alors une faute explicite.
  - Toute liaison à un serveur sans implémentation native, ou tout appel à une fonction non implémentée, provoque une faute `iop` (adresse = identifiant du serveur, numéro de fonction conservé). Rien n'est deviné.
  - Accès au disque par une interface C (`engine/iso/ps2_disc`) construite sur le lecteur ISO 9660 existant. Le runtime ne voit que des fonctions de rappel.
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction IOP n'est lue ni exécutée. Les services IOP sont réimplémentés comme des bibliothèques natives qui parlent le protocole SIF de la console. La mémoire IOP n'est qu'un espace de données où arrivent les transferts.
- **Limites :** le protocole est tiré du SDK libre ps2sdk (côté EE), utilisé comme documentation. Le comportement du côté IOP (réponses, délais, codes d'erreur) est déduit du code client et reste à confirmer (règles ⚠ de `SIF_PHASE5.md`).

## DEC-020 — Pilote son CRI ADX côté IOP, natif (jalon 5.8)
- **Date :** 2026-11-22. **Statut :** acceptée (jalon CRI ADX demandé par l'utilisateur).
- **Contexte :** après `sceGsResetPath`, SLPS-25174 charge `CRI_ADXI.IRX` (« CRI ADX Driver Ver.7.71 ») et lie son serveur RPC 0x7d000000. Aucune documentation publique de ce protocole n'est connue. Le module contient sa table de symboles (noms de fonctions et de variables).
- **Options :**
  - (a) exécuter le module : émulation du processeur IOP, interdite ;
  - (b) répondre au jeu par des valeurs choisies pour qu'il continue : ce serait un faux système ;
  - (c) établir le protocole par **analyse statique** du module (désassemblage hors ligne de ses fonctions, lu comme données, jamais chargé ni exécuté) et de la bibliothèque EE du jeu, puis le réimplémenter en C, fonction par fonction. C'est le choix retenu.
- **Décision :** `engine/runtime/ps2_iop_cri.{h,c}`. Le module devient « natif » au `LoadModule` (arguments `thpri=`, `spucore=` lus). Sont réimplémentés le serveur DTX, les canaux DTX (échange en ping-pong à chaque VBLANK), les SJ (SJRBF, SJMEM, SJUNI), SJX et IOPRNA, avec les mêmes pools, les mêmes codes de retour et les mêmes erreurs. Les identifiants (uuid) des types de SJ sont recopiés du module : ce sont des constantes d'interface que la bibliothèque EE compare. La sortie son PSM n'est pas encore écrite : son démarrage donne une faute `iop` explicite.
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction IOP n'est exécutée, à l'exécution comme aux tests. Les objets du pilote sont des structures C, et les poignées rendues à l'EE sont des adresses IOP choisies par ce projet. Seules les données que l'EE écrit dans la mémoire IOP (blocs PCM, nœuds SJUNI) y résident, comme sur la console.
- **Limites :** l'analyse porte sur le code tel qu'il est compilé ; les effets de concurrence entre fils IOP (verrous `SJCRS`, `RNACRS`) ne sont pas reproduits, car le pilote natif s'exécute d'un bloc à chaque point d'événement. Le rythme réel du fil principal (`WaitVblankEnd`) est approché par le compteur VBLANK du noyau EE ⚠. Le désassemblage a été fait avec `llvm-objdump`, comme outil d'étude seulement.

## DEC-021 — Pilote son AMSOUND côté IOP, natif, frontière par fonction (jalon 5.9)
- **Date :** 2026-11-22. **Statut :** acceptée (jalon AMSOUND demandé par l'utilisateur).
- **Contexte :** après CRI ADX, SLPS-25174 charge les modules son CSL de Sony (MODHSYN, MODSESQ, MODSEIN, MODMIDI) et son pilote `AMSOUND.IRX`, puis lie le serveur RPC 0x11 de ce dernier. AMSOUND garde sa table de symboles ; les modules de Sony n'en ont pas. Le jeu utilise 25 des 34 fonctions du serveur. Chacune enveloppe un service CSL : banques HD/BD, séquenceurs, synthé.
- **Options :**
  - (a) exécuter les modules : interdit ;
  - (b) répondre à toutes les fonctions par des valeurs choisies : ce serait un faux système, car les statuts de fin de séquence seraient inventés ;
  - (c) réécrire en une fois AMSOUND et les services CSL, synthé compris : c'est un très gros chantier, et l'essentiel ne serait pas exercé par le jeu au démarrage ;
  - (d) réimplémenter le serveur, le démarrage et la répartition du module. Ensuite, réécrire chaque fonction quand le jeu l'atteint, après analyse statique de la fonction et du service CSL qu'elle appelle. Une fonction pas encore écrite donne une faute qui porte son numéro. C'est le choix retenu.
- **Décision :** `engine/runtime/ps2_iop_am.{h,c}`. Le module devient « natif » au `LoadModule`. Sont reproduits la règle de l'entrée 0 vide (« Illegal request », réponse NULL) et `amInitModules` (fonction 1). Un numéro hors de la table, où le module saute à une adresse sans signification, donne une faute. Les autres fonctions donnent la faute « function not implemented yet ».
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction IOP n'est exécutée. L'état du pilote est une structure C.
- **Limites :** le fil à 240 Hz (`amSoundATick`) n'est pas reproduit : il est sans effet visible tant qu'aucune banque ni séquence n'est chargée. Une réponse attendue d'une fonction qui répond NULL donne une faute ⚠. La suite du démarrage passe par SDRDRV (serveur 0x80000701, accès à distance à LIBSD), sans symboles : ce sera un autre jalon.

## DEC-022 — Pilote SDR (accès à distance à LIBSD) côté IOP, natif, frontière par commande (jalon 5.10)
- **Date :** 2026-11-22. **Statut :** acceptée (jalon SDRDRV demandé par l'utilisateur).
- **Contexte :** après `amInitModules`, SLPS-25174 lie le serveur RPC 0x80000701 de `SDRDRV.IRX`. Ce pilote Sony sans symboles donne à l'EE un accès direct à LIBSD (SPU2) par `sceSdRemote`. Pendant le démarrage, le jeu ne lui envoie aucune commande.
- **Options :**
  - (a) exécuter le module : interdit ;
  - (b) écrire tout de suite les 22 services LIBSD : il faudrait un modèle natif du son, que le jeu n'exerce pas encore, et inventer les valeurs que l'EE relit (enveloppes, fins de voix) ;
  - (c) réimplémenter le démarrage, l'aiguillage et les commandes que le module traite lui-même. Chaque service LIBSD donne une faute qui porte le numéro de la commande, comme pour AMSOUND (DEC-021). C'est le choix retenu.
- **Décision :** `engine/runtime/ps2_iop_sdr.{h,c}`. Le module devient « natif » au `LoadModule`, et son argument `thpri=` est lu avec les mêmes règles. Sont reproduits les priorités (0x8f10), les commandes utilisateur (0x9000-0x90f0, aucune enregistrée), le fil de rappel (0xe620), les commandes inconnues et le mot de réponse.
- **Noms des services :** le module n'a pas de symboles. Les numéros d'export de LIBSD qu'il importe sont rattachés aux noms grâce à `AMSOUND.IRX`, qui importe neuf des mêmes exports sous leur nom. Les autres noms viennent de la liste publique des exports de LIBSD ⚠ et ne servent qu'aux messages.
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction IOP n'est exécutée. L'état du pilote est une structure C.
- **Limites :** la taille du tampon du serveur est prise à 0x40 octets, ce qu'envoie la bibliothèque EE ⚠. Les services LIBSD demandent un modèle natif du son (jalon audio), avec AMSOUND et PSM.

## DEC-023 — Serveur de cartes mémoire MCSERV côté IOP, natif, stockage différé (jalon 5.11)
- **Date :** 2026-11-22. **Statut :** acceptée (jalon cartes mémoire demandé par l'utilisateur). Le choix du stockage reste à prendre avec l'utilisateur.
- **Contexte :** SLPS-25174 charge `MCMAN.IRX` et `MCSERV.IRX` (sans symboles) et lie le serveur RPC 0x80000400. Pendant le démarrage, il appelle seulement `sceMcInit` (0xfe) et deux tests de port (0x15).
- **Options :**
  - (a) exécuter les modules, ou reproduire le SIO2 et l'authentification des cartes : c'est de l'émulation, interdit ;
  - (b) réimplémenter tout de suite toutes les fonctions sur un stockage choisi seul : ce choix concerne l'utilisateur (format, emplacement des sauvegardes), et le jeu ne l'exerce pas encore ;
  - (c) réimplémenter l'aiguillage, `sceMcInit` et le test de port, avec les valeurs lues dans les modules. Chaque autre fonction donne une faute qui porte son numéro. Le stockage est décidé avec l'utilisateur quand une fonction d'accès aux cartes sera atteinte. C'est le choix retenu.
- **Décision :** `engine/runtime/ps2_iop_mc.{h,c}`. Le module devient « natif » au `LoadModule` de MCSERV. MCMAN reste chargé sans service propre, car ses fonctions sont servies à travers MCSERV.
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction IOP n'est exécutée, et le bus SIO2 n'est pas reproduit. Le runtime rend directement ce que la chaîne MCSERV → MCMAN → SIO2MAN rend sans multitap.
- **Limites :** les exports 24 et 53 de MCMAN, appelés après chaque fonction, ne sont pas reproduits ⚠. La taille du tampon (0x428) est déduite de la disposition de `.bss` ⚠.

## DEC-024 — Pilote de manettes PADMAN côté IOP, natif, modèle de manette différé (jalon 5.12)
- **Date :** 2026-11-22. **Statut :** acceptée (jalon manettes PADMAN demandé par l'utilisateur). Le modèle de manette présenté au jeu reste à décider avec l'utilisateur.
- **Contexte :** SLPS-25174 charge `PADMAN.IRX` (sans symboles) et lie les serveurs RPC 0x80000100 et 0x80000101. Il lit la version (0x12), appelle `scePadInit` (0x10), puis `scePadPortOpen` (1).
- **Options :**
  - (a) exécuter le module, ou reproduire le bus SIO2 et le dialogue avec une manette physique : c'est de l'émulation, interdit ;
  - (b) choisir seul l'état de la manette que le jeu relit à chaque trame : ce choix concerne l'utilisateur (aucune manette ou une DualShock 2 alimentée par l'hôte), et ce serait inventer des valeurs ;
  - (c) réimplémenter l'aiguillage, la version, `scePadInit`, la commande 0x14, les codes invalides et le serveur « Extend », avec les valeurs lues dans le module. Chaque autre commande donne une faute qui porte son numéro, et `scePadPortOpen` attend la décision sur le modèle de manette. C'est le choix retenu.
- **Décision :** `engine/runtime/ps2_iop_pad.{h,c}`. Le module devient « natif » au `LoadModule` de PADMAN.
- **Pourquoi ce n'est pas de l'émulation :** aucune instruction IOP n'est exécutée, et le SIO2 n'est pas reproduit. Plus tard, l'état de la manette sera produit directement par le runtime à partir des entrées de l'hôte, sous la forme des trames que la bibliothèque EE lit.
- **Limites :** les fils et les gestionnaires VBLANK créés par `scePadInit` ne sont pas reproduits. Sans port ouvert, ils n'ont pas d'effet visible de l'EE ⚠.

## DEC-025 — Une DualShock 2 présentée au jeu, décrite par son protocole, et la logique de PADMAN réécrite en natif (jalon 5.13)
- **Date :** 2026-11-23. **Statut :** acceptée. L'utilisateur a choisi « DualShock 2 » en réponse à la question de DEC-024 / ISSUE-050.
- **Contexte :** les trames que PADMAN envoie à l'EE dépendent de ce que répond la manette, et des étapes que le module franchit pour la reconnaître. Le jeu, lui, attend l'état stable, lit les tables de modes et d'actionneurs, passe la manette en analogique et en mode pression (0x14ff20).
- **Options :**
  - (a) aucune manette : jeu injouable ;
  - (b) fabriquer directement la trame stable d'une DualShock 2 : il faudrait inventer les états intermédiaires, les délais et les réactions aux commandes de mode, que le jeu observe ;
  - (c) réécrire en C la logique de PADMAN (fils, boucle VBLANK, trames) et lui faire dialoguer avec une description native de la DualShock 2. Cette description donne, octet par octet, les réponses du protocole public (psx-spx, CuriousInventor). C'est le choix retenu.
- **Décision :**
  - `engine/input/ps2_ds2.{h,c}` décrit la manette (`Ps2Ds2`, `Ps2Ds2Input` : boutons, sticks, pressions ; moteurs en sortie) ;
  - `engine/runtime/ps2_iop_pad.c` reproduit `scePadPortOpen`, la boucle VBLANK, la recherche, l'interrogation, les fils de commande (6, 7, 8, 0xa) et les trames, avec l'état des emplacements à la disposition du module en mémoire IOP ;
  - le port 0 porte une DualShock 2, le port 1 et les emplacements 1 à 3 sont vides ;
  - la manette démarre en numérique, comme une vraie : le jeu la passe lui-même en analogique.
- **Pourquoi ce n'est pas de l'émulation :**
  - aucune instruction IOP n'est exécutée ;
  - ni les registres SIO2, ni le DMA IOP, ni le minutage du bus ne sont reproduits ;
  - la manette est un périphérique externe à la console, décrit par son protocole documenté. Elle n'est pas un composant de la PS2.
- **Limites :**
  - les entrées de l'hôte ne sont pas encore branchées (ISSUE-052) ;
  - points ⚠ dans `PAD_PHASE5.md` (sticks au repos, octet final de 0x41, commandes non documentées) ;
  - rien n'est vérifié sur une vraie manette ni sur console.

## DEC-026 — Écriture à +0x80 du canal DMA VIF1 acceptée sans effet (jalon 5.14)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « VIF1 DMA » demandé par l'utilisateur).
- **Contexte :** la file DMA générique du jeu (0x14f4c0) écrit MADR, QWC, TADR et +0x80 (SADR) pour chaque canal. Sur le canal 1, l'adresse 0x10009080 n'est pas un registre documenté : SADR n'existe que sur les canaux 8 et 9 (manuel EE, ps2tek). Le jeu y écrit 0.
- **Options :**
  - (a) garder la faute : le jeu ne peut pas aller plus loin ;
  - (b) donner à cette adresse un comportement (registre lisible, effet sur le transfert) : ce serait inventer ;
  - (c) accepter l'écriture sans effet, la compter, et refuser la lecture. C'est le choix retenu.
- **Décision :** `ps2_hw.c`, `PS2_HW_D1_SADR`, compteurs `d1_sadr_writes` et `d1_sadr_last`. La même règle sera étendue canal par canal quand le jeu les atteindra.
- **Pourquoi ce n'est pas de l'émulation :** aucun matériel n'est reproduit. Une écriture que le transfert VIF1 n'utilise pas est seulement tolérée et tracée.
- **Limites :** l'effet réel sur console n'est pas connu ⚠. Si une lecture ou une valeur non nulle apparaît, la question sera rouverte.

## DEC-027 — Entrées de l'hôte vers la DualShock 2 : table sans SDL, lecture SDL3, rappel par VBLANK du pilote (jalon 5.15)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « entrées de l'hôte » demandé par l'utilisateur).
- **Contexte :** la DualShock 2 décrite par DEC-025 lit `Ps2Ds2Input`, qui restait vide (ISSUE-052).
- **Options :**
  - (a) lire SDL directement dans le pilote de manettes : le runtime dépendrait de SDL ;
  - (b) un rappel du runtime, une table de correspondance sans SDL, et une lecture SDL3 dans `platform`. C'est le choix retenu.
- **Décision :**
  - `engine/input/ps2_input.{h,c}` : `Ps2HostState`, `Ps2InputMap`, `ps2_input_apply`, `ps2_input_rumble`. Les codes de touche sont des codes d'usage USB HID, ce que SDL utilise. Les boutons suivent la disposition par position.
  - `engine/platform/ps2_host_input.{h,c}` : clavier, première manette (branchement à chaud, lecture sans focus), vibrations.
  - `Ps2Iop.pad_input` : appelé une fois par VBLANK de PADMAN, avant ses interrogations.
  - Runner : `-DPS2_RUNNER_INPUT`.
  - La correspondance par défaut est un choix, documenté dans `INPUT_PHASE5.md`.
- **Pourquoi ce n'est pas de l'émulation :** il s'agit d'entrées de l'hôte converties en état d'un périphérique externe. Aucun matériel de la console n'est reproduit.
- **Limites :**
  - le clavier exige une fenêtre au premier plan pendant l'exécution (ISSUE-054, fenêtre en direct depuis DEC-028) ;
  - pas de zone morte ⚠ ;
  - le bouton ANALOG, le remappage par fichier et le multijoueur ne sont pas faits.

## DEC-028 — Présentation en direct : image PCRTC à chaque VBLANK invité, cadence sans accélération, arrêt par l'utilisateur (jalon 5.16)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « fenêtre en direct » demandé par l'utilisateur).
- **Contexte :**
  - le runner n'ouvrait sa fenêtre qu'à la fin de l'exécution ;
  - le clavier de l'hôte n'était donc jamais lu (ISSUE-054) ;
  - l'horloge invitée (un cycle par instruction, attentes sautées) n'est pas le temps réel.
- **Options :**
  - (a) un thread de présentation séparé : il faudrait synchroniser la lecture de la mémoire locale du GS ;
  - (b) un rappel côté hôte au début de chaque VBLANK du noyau, dans le thread du programme. C'est le choix retenu, sans verrou ni copie concurrente.
- **Décision :**
  - `Ps2Kernel.vblank_hook` est appelé à la fin de la pose de l'état VBLANK (INTC, CSR, SetVSyncFlag), avant le gestionnaire invité ;
  - `engine/platform/ps2_live.{h,c}` : événements de la fenêtre, lecture PCRTC (noir sans circuit actif), cadence, présentation ;
  - cadence : la trame n n'est pas montrée avant start + n / fréquence (60000/1001 Hz ⚠ ou 50 Hz). En retard de 3 trames ou plus, le calendrier repart de maintenant, sans rattrapage (CLAUDE.md §13). La VSync de la fenêtre est coupée pendant la cadence ;
  - fermeture de la fenêtre : `PS2_FAULT_STOP`, qui donne le statut 5 du runner ;
  - runner : `-DPS2_RUNNER_WINDOW` (fenêtre en direct, puis image finale gardée), `PS2_RUNNER_PACE=0`, `PS2_RUNNER_HOLD=0`.
- **Pourquoi ce n'est pas de l'émulation :** c'est l'affichage de l'image que le programme recompilé a produite, et une attente côté hôte. Aucun circuit de la console n'est reproduit et aucune instruction n'est interprétée.
- **Limites :**
  - pas de présentation synchronisée à l'écran ;
  - fréquence NTSC nominale ⚠ ;
  - focus clavier non vérifié automatiquement (`LIVE_PHASE5.md`).

## DEC-029 — Fonctions 3 et 0x22 d'AMSOUND en état enregistré, `iFlushCache`, début de fonction après « b » (jalon 5.17)
- **Date :** 2026-11-23. **Statut :** acceptée (suite de la frontière du jeu, demandée par l'utilisateur).
- **Contexte :** SLPS-25174 s'arrêtait sur la fonction 3 d'AMSOUND (ISSUE-053), puis, une fois celle-ci écrite, sur la fonction 0x22 et sur un gestionnaire VBLANK non recompilé (`call fault` à 0x1558b0).
- **Décision :**
  - **AMSOUND 3 et 0x22.** Elles sont reproduites d'après le code du module (`AMSOUND_PHASE5.md`). Ce qu'elles demandent à MODHSYN et LIBSD (carte des banques, réverbération, interrupteurs de mixage) est enregistré dans `Ps2IopAm`, pour le futur modèle son. Rien n'est inventé au-delà : aucun son, aucun effet produit.
  - **`iFlushCache` (−0x68).** Il est traité comme `FlushCache` : sans effet, car le code natif n'a pas de cache. Le nom vient de l'ordre des stubs de libkernel ⚠.
  - **Analyse.** Une cible de paire `lui`/`addiu` en code est acceptée comme début de fonction aussi après un « b » inconditionnel (`beq $zero, $zero`). Ce n'est pas le cas pour les mots en données : sur le jeu, cela ajoutait 229 cas de `switch`. Le jeu passe de 4 530 à 4 536 fonctions, vérifiées à la main.
- **Pourquoi ce n'est pas de l'émulation :** il s'agit d'une réécriture en C de services du module IOP, d'un service du noyau et d'une découverte de code statique. Rien n'est interprété.
- **Limites :**
  - le comportement de MODHSYN (sans symboles) n'est pas reproduit ;
  - le nom `SD_P_MMIX` du paramètre 0x800 et le sens de `_am_hsyn_spu_adrs[16]` sont à confirmer ⚠.

## DEC-030 — Minuteurs EE natifs calculés à partir de l'horloge invitée (jalon 5.18)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « minuteurs » demandé par l'utilisateur).
- **Contexte :** SLPS-25174 démarre le minuteur 0 (bus/256) et s'en sert pour mesurer des durées (ISSUE-055).
- **Options :**
  - (a) faire avancer un compteur à chaque bloc ou à chaque événement : c'est coûteux, et cela ressemble à une horloge matérielle reproduite ;
  - (b) calculer la valeur au moment de l'accès, à partir de l'horloge invitée que le noyau tient déjà. C'est le choix retenu.
- **Décision :**
  - `engine/runtime/ps2_timer.{h,c}`, branché dans les accès mémoire du noyau (0x10000000 à 0x10001fff) ;
  - ce que le jeu utilise est implémenté : horloges, activation, remise à zéro sur COMP, COUNT, MODE et COMP sur 32 bits ;
  - ce qui n'est pas utilisé ou pas documenté est refusé avec une faute visible : interruptions, porte, HOLD, autres tailles ;
  - les indicateurs non documentés sont lus à 0, et chaque lecture incertaine est comptée ;
  - le détail est dans `TIMER_PHASE5.md`.
- **Pourquoi ce n'est pas de l'émulation :** aucun circuit n'est reproduit cycle par cycle. Les registres sont un service natif calculé à partir du temps invité. La vitesse de simulation n'est pas changée.
- **Limites :**
  - l'horloge invitée compte un cycle par instruction (DEC-018), donc les durées mesurées par le jeu sont celles de ce modèle, pas celles de la console ⚠ ;
  - la phase des lignes H-BLANK n'est pas alignée sur le VBLANK ⚠.

## DEC-031 — Lecture disque native (`sceCdRead`) sans modèle du lecteur, bloc d'entrée en premier dans le recompilateur (jalon 5.19)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « disque » demandé par l'utilisateur).
- **Contexte :** SLPS-25174 s'arrêtait sur des commandes de cdvdfsv : `sceCdStatus`, puis `sceCdDiskReady` et `sceCdRead` par le serveur N-command (ISSUE-056). Sa recherche de fichier utilise une requête de 0x128 octets.
- **Options pour la lecture :**
  - (a) reproduire le lecteur : vitesse de rotation, positionnement, délais. C'est du matériel reproduit, et le jeu n'en a pas besoin ;
  - (b) lire les secteurs dans l'image au moment de l'appel et les écrire à leur destination EE. C'est le choix retenu.
- **Décision :**
  - `srv_cd` traite la S-command 0x0c, les N-commands 14 et 1, et les deux formats de recherche ;
  - les secteurs vont directement dans le tampon EE ; les tailles de début et de fin du bloc de 0x90 octets valent 0 ;
  - les formats de secteur autres que 2 048 octets et les requêtes invalides sont refusés avec une faute IOP qui donne la raison ;
  - le détail est dans `CDVD_PHASE5.md`.
- **Recompilateur :** le bloc d'entrée d'une fonction est toujours traduit en premier, et `ir::verify` l'exige (ISSUE-057). Les blocs placés sous l'entrée, atteints par un saut terminal, restent dans la fonction.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et le lecteur n'est pas reproduit. Le service est réécrit nativement et lit l'image par `ps2_disc`.
- **Limites :**
  - les lectures sont instantanées en temps invité ⚠ : un jeu qui mesure le temps de lecture verrait une différence ;
  - `sceCdStatus` répond toujours « pause » ⚠ ;
  - le mot +0x14 de la requête n'est pas écrit (le jeu ne le relit pas) ⚠.

## DEC-032 — Banques AMSOUND : mémoire SPU2 native et tic rejoué à la demande (jalon 5.20)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « AMSOUND 0x17 » demandé par l'utilisateur).
- **Contexte :** SLPS-25174 s'arrêtait sur la fonction 0x17 d'AMSOUND (ISSUE-058). Les fonctions 0x17 à 0x1b chargent une banque de sons : la HD (en-têtes) en mémoire IOP, le BD (échantillons) en mémoire SPU2, envoyé par blocs de 0x8000 octets que le thread de 240 Hz du pilote fait passer par deux tampons.
- **Options pour le tic :**
  - (a) un thread IOP natif réveillé toutes les 4 167 µs ;
  - (b) rejouer les tics dus, à partir de l'horloge invitée, au début de chaque appel RPC. C'est le choix retenu : l'EE ne voit l'état du transfert que par ces appels, le résultat est donc le même, sans thread ni ordonnancement IOP.
- **Décision :**
  - les échantillons sont copiés dans une mémoire SPU2 native de 2 Mio, qui servira au futur mélangeur ;
  - la copie est immédiate ; le chargement de la banque par MODHSYN est enregistré et réussit toujours ⚠ ;
  - les numéros de banque ou de tampon hors des tables du module et les copies hors de la mémoire SPU2 donnent une faute IOP ;
  - le détail est dans `AMSOUND_PHASE5.md`.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et aucun matériel n'est reproduit. La logique du module est réécrite en C ; la mémoire SPU2 est un simple tableau d'octets, sans registres ni DMA.
- **Limites :** durée des transferts non modélisée ⚠ ; MODHSYN non reproduit (aucun son) ; placement d'`AllocSysMemory(1, …)` non reproduit ⚠.

## DEC-033 — Séquences d'effets AMSOUND enregistrées, sans séquenceur (jalon 5.21)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « fonction 4 » demandé par l'utilisateur).
- **Contexte :** SLPS-25174 s'arrêtait sur la fonction 4 d'AMSOUND (ISSUE-060). Elle ne fonctionne qu'avec la fonction 5, que le jeu appelle juste après avoir envoyé les données : 4 réserve le bloc IOP, 5 le rattache au groupe et le donne à MODSESQ.
- **Décision :**
  - les fonctions 4 et 5 sont écrites ensemble, sur le modèle des banques (DEC-032) ;
  - les blocs viennent du tas IOP commun et suivent la durée de vie du module : la fonction 4 alloue, la fonction 5 libère le bloc précédent ;
  - `sceSESq_Load` est enregistré ; l'arrêt des séquences (`amSesqStopAll`) n'a rien à faire tant qu'aucune séquence ne peut jouer ;
  - un groupe ≥ 7, qui sort des tables du module, donne une faute IOP.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et MODSESQ n'est pas reproduit. Les données restent en mémoire IOP, pour un futur séquenceur natif.
- **Limites :** aucun son (ISSUE-061) ; taille nulle non documentée ⚠.

## DEC-034 — Volume général d'AMSOUND enregistré (jalon 5.22)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « fonction 0x1d » demandé par l'utilisateur).
- **Décision :** la fonction 0x1d enregistre la valeur de 16 bits pour les deux côtés des deux cœurs SPU2, sans produire de son. Elle répond NULL, comme le module.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et aucun registre SPU2 n'est reproduit. C'est un état natif destiné au futur mélangeur.
- **Limites :** sens exact des paramètres 0x980 / 0xa80 tiré de la numérotation de LIBSD ⚠ ; format du volume (bits de mode) non décodé.

## DEC-035 — Cartes mémoire : image brute de 8 Mo (jalon 5.23)
- **Date :** 2026-11-23. **Statut :** acceptée (choix de l'utilisateur : « Image brute 8 Mo »).
- **Décision :** chaque carte est l'image brute de sa mémoire flash : 16 384 pages de 512 + 16 octets, avec l'ECC de MCMAN.
  - Elle est stockée dans un fichier `card<port>.ps2` d'un répertoire de données de l'utilisateur : `$XDG_DATA_HOME` ou `~/.local/share` + `ps2-native/memcards` sous Linux, `%APPDATA%` sous Windows.
  - Un fichier absent est remplacé par une carte vide formatée ; un fichier de taille fausse est refusé et laissé intact.
  - La logique de la carte (`runtime/ps2_mcard`) est séparée des fichiers de l'hôte (`platform/ps2_mcard_store`).
- **Pourquoi :** c'est le format de la carte elle-même. Il garde tout ce que le jeu peut relire (attributs, dates, espace libre, ECC) et pourra être échangé avec d'autres outils.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté. Le protocole SIO2 et l'authentification de la carte ne sont pas reproduits. Les services de MCMAN sont réimplémentés en C sur l'image (formatage, contrôle, espace libre), comme pour les autres modules.
- **Sources :** le MCMAN du jeu (analyse statique, table ECC comparée) ; les sources de MCMAN de ps2sdk, lues comme documentation (DEC-006, rien n'est copié).
- **Limites :**
  - drapeaux de carte 0x52 ⚠ ;
  - valeur d'un octet effacé 0xff ⚠ ;
  - champs du superbloc après 0x150 ⚠ ;
  - date en JST ⚠ ;
  - blocs de secours non contrôlés ⚠ ;
  - remplacement du fichier non atomique sous Windows ⚠.

## DEC-036 — Lecture des répertoires des cartes mémoire (jalon 5.24)
- **Date :** 2026-11-23. **Statut :** acceptée (jalon « sceMcGetDir » demandé par l'utilisateur).
- **Décision :** les fonctions de MCMAN qui lisent les répertoires sont réimplémentées en C sur l'image de carte (DEC-035), dans `runtime/ps2_mcard` :
  - les chaînes de la FAT ;
  - la résolution des chemins (0x630c, 0x66b0) ;
  - les motifs (0x520) ;
  - la liste d'un répertoire (0x8060).
  L'état de la liste en cours est global au module, comme dans MCMAN. MCSERV 0x0d (0xabc) appelle cette liste entrée par entrée et envoie les entrées à l'EE.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et le matériel de la carte n'est pas reproduit. Le comportement observable de MCMAN (résultats, entrées, cas limites) est réécrit et testé.
- **Sources :** désassemblage du MCMAN et du MCSERV du jeu ; ps2sdk comme documentation pour les noms (DEC-006).
- **Limites :**
  - répertoire courant = racine tant que sceMcChdir n'est pas écrit ⚠ ;
  - composant « .. » non reproduit (faute) ;
  - erreur de lecture de MCMAN inconnue : faute « image illisible » ⚠ ;
  - carte jamais sondée : sondée comme par l'export 21 ⚠.

## DEC-037 — Lecture du PCRTC en mode entrelacé « frame » (jalon 5.25)
- **Date :** 2026-11-23. **Statut :** acceptée (demande de l'utilisateur : « Fix the half screen »).
- **Décision :** avec SMODE2 INT = 1 et FFMD = 1, l'image a DH + 1 lignes, mais chaque trame lit les mêmes lignes du framebuffer. Le framebuffer en contient donc la moitié, et chaque ligne est montrée deux fois (une par trame). Avec FFMD = 0, ou sans entrelacement, toutes les lignes sont lues comme avant.
- **Justification :** la configuration du jeu lui-même :
  - SLPS-25174 écrit DH = 447 ;
  - il dessine dans une zone de 640 × 224 (SCISSOR Y 0-223) ;
  - son second tampon commence 0x46 pages plus loin, soit exactement 640 × 224 × 4 octets. Lire 448 lignes déborderait sur l'autre tampon (la moitié basse unie qu'on voyait).
- **Sources :** ps2tek et la libgraph de ps2sdk ont été consultés comme documentation, mais ne décrivent pas ce point. PCSX2 n'a pas été lu (DEC-006).
- **Limites :**
  - la présentation est progressive : les deux trames d'une image sont montrées ensemble, sans décalage d'une demi-ligne ni scintillement ⚠ ;
  - le mode FFMD = 0 n'a pas encore été vu dans un jeu ⚠.

## DEC-038 — Coupure des notes d'AMSOUND enregistrée (jalon 5.26)
- **Date :** 2026-11-23. **Statut :** acceptée (demande de l'utilisateur : « Yes, amSoundOff »).
- **Décision :** la fonction 0x21 (`amHsynSoundOff`, 0x2ca0) enregistre, port par port, les coupures de notes que le module demande à MODHSYN, et répond NULL comme le module :
  - port −1 : `sceHSyn_SEAllNoteOff` sur les ports 0 à 14, puis `sceHSyn_AllNoteOff` sur le port 15 ;
  - port 0 à 14 : `sceHSyn_SEAllNoteOff` ; port 15 : `sceHSyn_AllNoteOff` ;
  - port ≥ 16 ou < −1 : refusé par MODHSYN (sa recherche de port, 0x1b74, exige 2 × port + 1 < 0x20 en comparaison non signée ; la table de `_am_hsyn_ctx` a 0x20 entrées, deux par port), donc sans effet ; compté à part.
- **Pourquoi ce n'est pas de l'émulation :** ni AMSOUND ni MODHSYN ne sont exécutés. Leurs règles sont lues dans le code (analyse statique) et réécrites en C. Aucune voix SPU2 n'est reproduite.
- **Limites :**
  - aucune voix ne sonne encore (ISSUE-061) : la coupure n'a donc rien à arrêter ; elle est enregistrée pour le futur synthétiseur ;
  - `sceHSyn_SEAllNoteOff` ne fait rien si un bit de mode du port (env +2, bit 0) est à 0. Ce bit n'est pas suivi : la demande est enregistrée quand même ⚠.

## DEC-039 — Attentes actives sautées sans changer ce que le jeu observe ; tampons de relecture Vulkan en mémoire cachée (ISSUE-068)
- **Date :** 2026-11-23. **Statut :** acceptée (tâche « vitesse », ISSUE-068).
- **Mesure (sans perf, interdit ici) :** horloge invitée échantillonnée toutes les ~1 000 cycles dans une copie de travail du noyau. Sur les 1 100 premiers VBLANK de SLPS-25174, 97 % du temps invité est passé dans deux blocs, 0x101f50 et 0x101f60. C'est l'attente VBLANK du jeu : il écrit 4 dans INTC_STAT, puis relit INTC_STAT & 4, ou un drapeau sur sa pile mis par son gestionnaire. Environ 10⁹ tours de 5 instructions, chacun passant par le chemin lent `io_load`. `idle=0` : aucun thread n'était jamais au repos. Les 1,8 million d'appels à `sceSifGetReg` (#122) ne pèsent presque rien.
- **Décision 1, boucles d'attente (`engine/ir/idle.{hpp,cpp}`) :** le recompilateur repère statiquement les boucles « pures ». Dans une telle boucle :
  - il n'y a que des calculs sur registres, des lectures mémoire et des sauts internes. Pas d'écriture mémoire, d'appel, d'appel système, de `ei`/`di`, de COP0, de LO/HI, de FPU, de MMI ni de VU0 ;
  - aucune valeur ne passe d'un tour à l'autre : tout registre écrit dans la boucle est écrit avant d'être lu, sur tous les chemins depuis la tête (`movn`/`movz` lisent leur destination) ;
  - il y a une seule tête, tout cycle passe par elle, et la boucle fait au plus 64 instructions.

  Deux tours d'une telle boucle ne diffèrent donc que si la mémoire ou une valeur de périphérique lue a changé. L'émetteur C marque ses arêtes de retour (`PS2_IDLE`) et ses entrées (`PS2_IDLE_ENTER`). 30 boucles du jeu sont marquées : 0x101f50 (VBLANK), 0x103288 et des `b .` d'arrêt.
- **Décision 2, au runtime (`ps2_idle`) :** l'horloge avance de tours entiers quand deux conditions sont réunies :
  - deux arêtes de retour consécutives de la même boucle sont atteintes ;
  - entre les deux, il n'y a eu ni point d'événement (`ps2_tick`), ni lecture d'un registre de périphérique dont la valeur peut suivre l'horloge (`idle_seq`).

  L'écart d'horloge entre les deux arêtes vaut alors un tour. L'horloge avance des tours qui finissent avant l'échéance (`deadline`, le prochain événement). Le point d'événement suivant est donc atteint dans le même bloc, avec la même horloge que sans saut.

  Une lecture de périphérique est « instable » par défaut. Seul le gestionnaire qui sait que sa valeur ne change qu'à un événement ou par une écriture du programme la déclare stable (`io_stable`) : aujourd'hui INTC_STAT et INTC_MASK. Une boucle sur un minuteur EE n'est jamais sautée. Avec `PS2_BUDGET` (harnais qui comptent les blocs), les marques sont vides.
- **Pourquoi ce n'est pas de l'émulation ni une accélération :** aucune instruction n'est interprétée ; c'est la même règle que le repos du noyau (DEC-018), étendue à une attente prouvée sans effet. La simulation ne va pas plus vite que le temps réel : la fenêtre (DEC-028) cadence toujours à 60000/1001 Hz. Seul le temps de l'hôte passé à refaire des tours identiques disparaît.
- **Décision 3, Vulkan :** les tampons que le CPU relit après le GPU (`fb_stage`, `zb_stage`) sont pris en mémoire `HOST_CACHED` si l'appareil en a. Sur la RTX 5060, le premier type « visible + cohérent » était de la mémoire vidéo non cachée (BAR) : `scatter` y passait 58,6 s sur 65,8 s.

  L'attente à chaque vidage reste. La mémoire locale est la source de vérité (DEC-015) et doit recevoir le résultat avant toute lecture par le CPU. Une variante sans attente pour les 1 093 vidages internes (changement de cible), avec le résultat recopié avant le prochain accès à la mémoire locale, a été écrite et mesurée : 6,04 à 6,18 s contre 6,09 à 6,26 s sur le GPU, 14,88 contre 14,90 s sur llvmpipe. Aucun gain : elle n'a pas été gardée.
- **Mesures (1 100 VBLANK, module du jeu et runtime à -O2, sans fenêtre ; temps réel ≈ 18,4 s) :**

  | Rendu | Avant | Après |
  |---|---|---|
  | Sans rendu des primitives (build sans `PS2_RUNNER_VK` : primitives comptées, pas dessinées) | 54,4 s | 0,42 s |
  | Vulkan, llvmpipe | — | 15,0 s |
  | Vulkan, RTX 5060 | 65,8 s (avec le saut des attentes) | 6,1 s |

  Démarrage complet jusqu'à la frontière actuelle (7 725 VBLANK, temps réel 128,9 s) : 548 s → 92,6 s.
- **Vérification :**
  - même horloge invitée, mêmes compteurs (interruptions, changements de thread, minuteurs, IOP, GS…), même sortie et même image finale, avec et sans saut : sur 7 725 VBLANK jusqu'à la frontière, et aux VBLANK 300, 700 et 1 100 ;
  - Vulkan : images identiques à celles d'avant le changement (GPU et llvmpipe) ;
  - tests `kernel` (scénario I et `ps2_idle` seul, mutations 9/10, 1 équivalente) et `unit` (détection, mutations 5/6, la limite de taille est équivalente) ;
  - `game-boot` inchangé.
- **Limites :**
  - seules INTC_STAT et INTC_MASK sont déclarées stables. Une attente sur un autre registre (GS CSR, D_STAT, SIF) tourne encore tour par tour ;
  - la boucle doit avoir la forme ci-dessus : une attente qui compte ses tours n'est pas sautée ;
  - le rendu Vulkan coûte encore du temps à chaque vidage (copies VRAM ↔ GPU, DEC-015). Il n'existe pas de rasteriseur C : sans Vulkan, les primitives ne sont pas dessinées (suite : DEC-042).

## DEC-040 — Arrêt des séquences MIDI d'AMSOUND (jalon 5.27)
- **Date :** 2026-11-23. **Statut :** acceptée (demande de l'utilisateur : « Yes, amMidiStopSq »). DEC-039 est réservée à la session sur la vitesse (ISSUE-068).
- **Décision :** la fonction 0x14 (`amMidiStopSq`, 0x37a0) reprend la règle du module et répond NULL. La requête est `{id, off}` :
  - id −1 : `amMidiStopAll(0)`, puis buf[0] = 15 (réécrit dans le tampon du serveur IOP) et `amHsynSoundOff` sur le port 15 ;
  - sinon : `amMidiStopAll(id)`, puis `amHsynSoundOff(id)` si off ≠ 0.
  - `amMidiStopAll(id)` lit l'octet signé `_am_midi_sqid_num[id]` (gp − 0x7fb0, gp = 0xc540). S'il n'est pas nul, il appelle `sceMidi_MidiPlaySwitch(ctx, id, 0)` puis remet l'octet à 0. Cet octet est mis par `amMidiPlaySq` (0x13, pas encore écrite) et remis à 0 par `amMidiSetup` et `amMidiCheckSqEnd`.
- **Choix de ce projet :** la table `_am_midi_sqid_num` n'a qu'un octet (une seule séquence MIDI). Un id autre que 0 ou −1 lirait les octets suivants du module : faute « MIDI sequence id ». La coupure des notes est commune avec la fonction 0x21 (`hsyn_sound_off`).
- **Pourquoi ce n'est pas de l'émulation :** ni AMSOUND ni MODMIDI ne sont exécutés. L'arrêt de MODMIDI est enregistré, pas reproduit.
- **Limites :** aucun séquenceur MIDI natif (ISSUE-061) : l'arrêt n'a rien à arrêter tant que 0x13 n'existe pas.

## DEC-041 — Sortie son PSM de CRI ADX, premier son (jalon 5.28)
- **Date :** 2026-11-23. **Statut :** acceptée (demande de l'utilisateur : « Yes, PSM output »).
- **Décision :** la chaîne de sortie PSM du module CRI_ADXI est réécrite en C dans `ps2_iop_cri.c`. Elle reprend les règles lues dans le module : fentes de conversion RCV, mélangeur PSMMIX (`trans_blk2`, volumes, écrêtage) et sortie PSMOUT en demi-tampons de 512 échantillons. Le détail est dans `CRI_ADX_PHASE5.md`, section « Sortie PSM ».
- **Horloge :** chaque demi-tampon tombe toutes les 3 145 728 cycles de l'EE invitée (512 / 48 000 s). Le son suit donc le temps simulé du jeu, jamais le temps de l'hôte. Le jeu ne peut pas aller plus vite que le temps réel à cause du son, et le son ne peut pas le presser.
- **Sortie vers l'hôte :** la moitié jouée est donnée au crochet `audio_out` de l'IOP. `engine/platform/ps2_audio.{h,c}` l'envoie à SDL3 (48 000 Hz, S16 stéréo). Quand la file dépasse 200 ms, les trames en trop sont jetées et comptées ; on ne bloque pas. Le runner peut aussi écrire un WAV (`PS2_RUNNER_WAV`). Chaque envoi qui trouve la file vide, sauf le premier, est compté comme un « underrun » : c'est un trou audible, parce que le jeu a pris du retard sur le temps réel. `play_game.py --vblanks N` lance un test visible de durée fixe et affiche ce compteur à la fin (demande de l'utilisateur : une fenêtre ouverte pendant le test, pour voir les images et les cinématiques et entendre si le son saute). Le périphérique ne joue qu'à partir de 60 ms en file, au départ comme après chaque trou (`PS2_AUDIO_LEAD_MS`). Cela ajoute 60 ms de latence, mais absorbe les écarts de cadence : on est passé de 1 468 à 105 trous en 100 s (ISSUE-071).
- **Volume général :** la moitié jouée est multipliée par le volume du cœur réglé par AMSOUND (fonction 0x1d). On suppose pour le SPU2 la règle de psx-spx (mode fixe : valeur 15 bits signée × 2) ⚠. Le mode balayage n'est pas reproduit ⚠ (plein volume).
- **Correction :** `PSM_Create` crée un SJRBF par canal, et non un seul pour tout l'objet (erreur du jalon 5.8). Pour SLPS-25174, cela fait 24 SJ au lieu de 20.
- **Pourquoi ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et aucun SPU2 n'est reproduit. Pas de voix, de registres ni de DMA SPU2 : le mélange natif produit directement les échantillons PCM, qui partent vers l'API audio du PC.
- **Limites :**
  - seule la conversion RCV à 48 000 Hz est écrite ; toute autre fréquence donne une faute explicite (ISSUE-070) ;
  - le son AMSOUND (séquences et effets via MODHSYN) n'est pas encore produit (ISSUE-061) ;
  - aucune écoute humaine n'a encore validé le résultat, seulement des niveaux (RMS, crête) ⚠.

## DEC-042 — Vitesse de la phase 3D : moins de vidages Vulkan, ordre par interlock, copies plus directes (ISSUE-068, ISSUE-071)
- **Date :** 2026-11-25. **Statut :** acceptée en partie (demande de l'utilisateur : « Speed of the 3D phase ») ; l'objectif du temps réel n'est **pas** atteint (voir Limites).
- **Mesure (sans perf, interdit ici) :** gprof en échantillonnage seul (objets sans `-pg`, édition des liens avec `-pg`), chronomètres dans des copies de travail de `ps2_vk.cpp` et du runner (temps hôte par trame). Ce sont les 6 000 premiers VBLANK de SLPS-25174 (100,1 s de jeu), sans fenêtre, sur la RTX 5060.
  - Avant : 234,9 s avec Vulkan ; 40,5 s sans rendu des primitives.
  - Vulkan : 126 257 vidages, dont 78 % causés par un chargement de CLUT (`clut_load` vidait tout dessin en attente). Il y avait 10,1 millions de groupes, soit une barrière et un `vkCmdBeginRendering` par primitive qui en chevauche une autre en attente. Chaque vidage texturé recopiait aussi les 4 Mio de la mémoire locale.
- **Décisions (chacune vérifiée seule : même image finale, mêmes compteurs du runner à 1 100, 2 600 et 6 000 VBLANK) :**
  1. **CLUT par primitive.** Le renderer garde une version de la CLUT par primitive texturée en attente (`Ps2Vk::cluts`, numéro dans `Prim.clut` du shader). Une nouvelle version est ajoutée quand `Ps2Gs::clut_loads` a changé. Le chargement d'une CLUT ne vide plus que si le dessin en attente peut écrire sa source : nouveau crochet facultatif `Ps2Gs::writes(lo, hi)`. Il répond par les blocs des lignes de pages du tampon de trame et du Z en attente, conservateur, avec le repli à la fin de la mémoire locale. Sans ce crochet, on vide comme avant. Effet : 31 731 → 8 819 vidages à 2 600 VBLANK.
  2. **Ordre par interlock de pixels.** Si l'appareil a `VK_EXT_fragment_shader_interlock` (`fragmentShaderPixelInterlock`), le shader de fragments est compilé avec `PS2_INTERLOCK`. Tout son corps s'exécute alors entre `beginInvocationInterlockARB` et `endInvocationInterlockARB` en mode `pixel_interlock_ordered`. L'appareil exécute les fragments d'un même pixel dans l'ordre des primitives, donc un vidage n'est plus qu'un seul dessin, sans groupes ni barrières. Sans l'extension (certains pilotes AMD ne l'ont pas ⚠), on garde les groupes séparés par des barrières (DEC-015). `Ps2VkOptions.no_interlock` force ce chemin, et le test `gs-vulkan` passe sur les deux. C'est disponible sur la RTX 5060 et sur llvmpipe. Effet : 1,9 million → 8 819 groupes à 2 600 VBLANK.
  3. **Copies VRAM ↔ GPU par table de page.** `gather` et `scatter` calculent l'adresse avec une table des 64×32 positions d'une page, tirée de `ps2_gs_word` lui-même, au lieu d'appeler la fonction générique à chaque pixel. Les adresses sont les mêmes, repli compris.
  4. **Transferts hôte → mémoire locale rapides** (`ps2_gs.c`, PSMCT32, PSMT8, PSMT4). Le chemin rapide utilise la même règle d'adresse que `locate`, par une table de demi-octets d'une page construite avec `locate`. Les autres formats, et un flux qui commence au milieu d'un pixel, gardent le chemin bit à bit. Le jeu envoie 715 Mo d'images PSMT8 en 3 300 VBLANK.
  5. **Envoi au GPU des seules pages lues par les textures.** Au vidage, seules les pages de 8 Kio que les textures en attente peuvent lire sont copiées, et non les 4 Mio. La plage d'une texture tient compte de REGION_CLAMP et REGION_REPEAT, qui peuvent lire jusqu'à MINU/MAXU (1 023) quel que soit TW. Elle tient aussi compte de la géométrie de page du format : T8H, T4HL et T4HH sont rangés comme du 32 bits.
  6. **Cœur flottant en ligne.** `ps2_float.h` regroupe les fonctions d'addition, de multiplication et de comparaison, déplacées sans changement depuis `ps2_fpu.c`. `ps2_vu_arith` est forcée en ligne dans le code VU1 recompilé. Effet : 40,5 → 38,3 s sans rendu.
- **Corrections au passage (défauts antérieurs) :** la détection du rendu vers texture (DEC-016) utilisait une plage fausse pour T8H/T4HL/T4HH et ignorait REGION_* et le repli de fin de mémoire. Elle utilise maintenant la même plage que l'envoi des pages. Sur les 6 000 VBLANK du jeu, cela ne change ni le nombre de vidages ni l'image.
- **Essayé puis retiré :** un chemin rapide de l'addition et de la multiplication flottantes par des `double` de l'hôte (exact : mêmes résultats et mêmes drapeaux que le modèle entier sur 20 millions de paires). Il n'apporte aucun gain mesurable (38,3 à 38,7 s), et forcé en ligne il fait passer la compilation de `vu1.c` de 2 à 5 minutes.
- **Mesures (6 000 VBLANK = 100,1 s de jeu, sans fenêtre) :**

  | Étape | Vulkan, RTX 5060 | Sans rendu |
  |---|---|---|
  | Avant | 234,9 s | 40,5 s |
  | + CLUT par primitive et interlock | 81,2 s | — |
  | + copies par table de page | 56,8 s | 38,3 s (+ VU en ligne) |
  | + transferts rapides | 53,6 s | 36,0 s |
  | + pages de texture seules | 50,0 s | 36,0 s |

  Temps hôte par trame, médiane (le budget est de 16,7 ms) :

  | VBLANK | Vulkan avant | Vulkan après | Sans rendu, après |
  |---|---|---|---|
  | 2 300 à 2 600 | 30,5 ms | 25,8 ms | 20,9 ms |
  | 5 250 à 5 500 | 29,9 ms | 25,5 ms | 18,1 ms |

  ⚠ Sans rendu, le jeu ne suit pas le même chemin qu'avec rendu après les logos : les chiffres « sans rendu » mesurent le coût CPU, pas le jeu tel qu'on le voit. Le critère pertinent est la ligne Vulkan.

  Dans la fenêtre (`play_game.py --vblanks 6000`, 100 s de jeu, son SDL3, sans touche pressée) :

  | Rendu | Avant | Après |
  |---|---|---|
  | Sans rendu (`--no-render`) | 159 resynchronisations, 105 trous de son | 82 resynchronisations, 61 trous |
  | Vulkan (par défaut) | non mesuré (≈ 2,3 fois plus lent que le temps réel sans fenêtre) | 198 resynchronisations, 125 trous |
- **Vérification :**
  - image finale et sortie du runner identiques à celles d'avant aux VBLANK 1 100, 2 600 et 6 000 (Vulkan, RTX 5060), et à 6 000 sans rendu ;
  - `gs-vulkan` (deux passes, interlock puis barrières, sur llvmpipe et sur la RTX) :
    - nouveaux tests : deux CLUT dans un seul vidage, source de CLUT dessinée, 33 couches opaques (la dernière gagne), repli d'un tampon de trame en fin de mémoire, texture REGION_* hors 2^TW modifiée entre deux vidages, texture en fin de mémoire ;
    - mutations : CLUT unique ou crochet `writes` inerte, 2/2 ; adresse Z ou repli dans `gather`/`scatter`, 2/2 ; plages REGION, repli des pages et géométrie T8H, 4/4 ;
    - shader sans interlock dans un seul dessin : course vue sur la RTX ; sur llvmpipe la mutation est équivalente, car le rasteriseur CPU traite les primitives dans l'ordre ;
  - `gs` : 600 transferts aléatoires (CT32, T8, T4 ; positions qui se replient à 2 048, bases en fin de mémoire, largeurs impaires ; mémoire aléatoire ; données par quadword ou d'un bloc) identiques mot pour mot à `ps2_gs_write_pixel`. Mutations : 6/6.
- **Pourquoi ce n'est pas de l'émulation :** rien n'est interprété. Ce sont des choix de rendu sur l'hôte, comme l'interlock, et des chemins plus directs vers les mêmes règles d'adresse et de calcul.
- **Limites (le temps réel n'est pas atteint) :**
  - même sans rendu, les passages lourds coûtent 18 à 21 ms de CPU par trame. Le temps va surtout au cœur flottant VU1 (≈ 25 % des échantillons), à VIF1, aux transferts et à l'analyse GIF ;
  - Vulkan ajoute encore 5 à 8 ms par trame lourde : attente du GPU à chaque vidage, `gather`/`scatter` de la zone dessinée. DEC-015 (la mémoire locale reste côté CPU) en est la cause ;
  - les pistes suivantes changent l'architecture et demandent l'accord de l'utilisateur : mémoire locale résidente sur le GPU (révision de DEC-015), ou VU1 et GS sur un autre fil que l'EE avec synchronisation aux points où le jeu observe le GS.

## DEC-043 — Volume des ports HSYN d'AMSOUND et entrées scriptées (jalon 5.29)
- **Date :** 2026-11-25. **Statut :** acceptée (demande de l'utilisateur : « Yes, 0x1f »). DEC-042 est réservée à la session sur la vitesse de la phase 3D.
- **Décision :** la fonction 0x1f (`amHsynSetVolume`) reprend la règle du module et de MODHSYN (export 10). Le volume de 16 bits de chaque port HSYN accepté est enregistré ; un port refusé est sans effet ; la réponse est NULL. La recherche de port de MODHSYN est reproduite sur 32 bits (`hsyn_port`) et sert aussi à 0x21.
- **Entrées scriptées :** `PS2_RUNNER_PRESS` simule des appuis sur la manette du port 0 à des VBLANK donnés, ajoutés aux entrées de l'hôte. Le chemin que l'utilisateur a ouvert en jouant devient ainsi un test reproductible (`game-boot`, deuxième exécution). Seuls les boutons sont posés, pas les pressions ⚠.
- **Pourquoi ce n'est pas de l'émulation :** ni AMSOUND ni MODHSYN ne sont exécutés ; le volume est enregistré pour le futur synthétiseur natif.
- **Limites :** pas encore de son HSYN (ISSUE-061) ; la fonction 8 (`amSesqStopSq`) est la suivante (ISSUE-073).

## DEC-044 — Arrêt des séquences d'effets d'AMSOUND (jalon 5.30)
- **Date :** 2026-11-25. **Statut :** acceptée (demande de l'utilisateur : « Yes, function 8 »).
- **Décision :** la fonction 8 (`amSesqStopSq`) reprend la règle du module (voir `AMSOUND_PHASE5.md`, jalon 5.30), y compris :
  - l'écriture des ports dans le tampon du serveur ;
  - le masque sur 5 bits des ports déjà coupés.
- **Choix de ce projet :** aucune séquence ne peut jouer tant que la fonction 7 n'est pas écrite. `sceSESq_SeqIsInPlay` vaut donc 0 et l'arrêt d'une séquence est seulement compté. Quand les fonctions 6 et 7 seront écrites, ce point devra être revu.
- **Pourquoi ce n'est pas de l'émulation :** ni AMSOUND ni MODSESQ ne sont exécutés ; l'arrêt est enregistré.
- **Limites :** pas de séquenceur d'effets natif (ISSUE-061).

## DEC-045 — Horloge de la console : date de départ fixe (jalon 5.31)
- **Date :** 2026-11-25. **Statut :** acceptée (choix de l'utilisateur : « Fixed date », contre l'horloge du PC en heure du Japon).
- **Décision :** `sceCdReadClock` (S-command 1 de cdvdfsv) rend une date de départ fixe, à laquelle s'ajoute le temps invité écoulé (`clock / PS2_EE_HZ`). La date de départ par défaut est le 2003-01-01 12:00:00, en heure du Japon comme la console ⚠. C'est un choix de ce projet ; elle peut être changée par `Ps2Iop.clock_epoch`.
- **Pourquoi :** les exécutions restent reproductibles (tests figés, entrées scriptées), sans figer l'heure.
- **Pourquoi ce n'est pas de l'émulation :** cdvdfsv et la puce d'horloge ne sont pas reproduits ; la réponse du service est écrite en C (`CDVD_PHASE5.md`, jalon 5.31).
- **Limites :** la date ne correspond pas au jour réel ; une option pour l'horloge du PC reste possible si l'utilisateur la demande.


## DEC-046 — VIF1/VU1 et GS sur des fils de l'hôte (ISSUE-068, ISSUE-071)
- **Date :** 2026-11-26. **Statut :** acceptée (étude `docs/technical/THREADS_STUDY.md`, réponse de l'utilisateur : « Yes, implement »).
- **Constat :** dans les passages 3D lourds, presque tout le temps hôte d'une trame est passé dans des étages que le jeu ne fait que lancer :
  - VU1 : ≈ 9,5 ms ;
  - VIF1 : ≈ 4 ms ;
  - GS et Vulkan : ≈ 12,5 ms ;
  - le code de l'EE : ≈ 3,8 ms.
- **Décision :** le travail lancé par le DMA s'exécute sur deux fils de l'hôte (`runtime/ps2_pipe.{h,c}`, `platform/ps2_thread.h`), avec deux files à un seul producteur et un seul consommateur :
  - **fil EE :** le parcours des chaînes DMA (étiquettes, MADR/TADR, CHCR, D_STAT) reste sur ce fil, et les données sont copiées dans la file ;
  - **fil VIF1 :** VIF1, MPG, UNPACK, microprogrammes VU1 recompilés. Il relaie tout ce qui va au GS : PATH2/3, registres privilégiés, paquets XGKICK et DIRECT copiés ;
  - **fil GS :** flux GIF, transferts, rendu Vulkan (tous les appels Vulkan se font sur ce seul fil), lecture PCRTC aux marques de VBLANK.
- **Exactitude :** une valeur lue par le jeu est celle du chemin synchrone.
  - **Registres VIF1 :** une lecture attend le fil VIF1.
  - **CSR :** le fil VIF1 repère SIGNAL et FINISH dans les paquets qu'il relaie (`Ps2GifScan.events`, écritures A+D 0x60/0x61, les seules qui les lèvent). Une lecture du CSR attend donc le fil VIF1, mais pas le rendu.
  - **Bits posés par le noyau :** VSINT et FIELD (`Ps2Gs.csr_sys`, `csr_field`) et IMR restent sur le fil EE.
  - **Autres registres privilégiés :** une lecture attend les deux fils.
  - **Fronts d'interruption GS :** un journal des changements de SIGNAL/FINISH, repéré par enregistrement, répond sans attente quand ils sont masqués (`ps2_hw_gs_irq`).
  - Aucune fonction des fils ne fait de `ps2_fault`.
- **Pourquoi ce n'est pas de l'émulation :** les mêmes fonctions natives tournent sur d'autres fils du PC, et le jeu observe leurs effets aux mêmes points qu'en synchrone. Rien n'est interprété, et le parallélisme de la PS2 n'est pas reproduit.
- **Mise en service :** `PS2_RUNNER_THREADS=1`. Le mode synchrone reste la référence et le défaut du runner (tests). `scripts/play_game.py` active les fils par défaut depuis le 2026-11-26, à la demande de l'utilisateur (« Yes, make default ») ; `PS2_RUNNER_THREADS=0` les coupe.
  - La fenêtre montre l'image d'un VBLANK au VBLANK suivant : une image de retard, une seule image d'avance permise.
  - `PS2_RUNNER_FRAME_SUMS=fichier` écrit une somme par VBLANK, pour comparer les deux modes image par image.
- **Validation :**
  - **Test `pipe`** : `ps2_gif_scan` est comparé à `ps2_gs_gif` (fins de paquet et événements). Deux systèmes complets, synchrone et à fils, reçoivent les mêmes 6 000 opérations aléatoires ; lectures, fronts, primitives et état final sont identiques. Le test est propre sous ThreadSanitizer, et 15 mutations sur 16 sont attrapées ; la seizième (pas de remise des données en fin de DMA) ne change que la latence.
  - **SLPS-25174, 6 000 VBLANK :** les sommes des 6 000 images, l'image finale et toutes les lignes du runner sont identiques entre les deux modes. Les tests homebrew passent dans les deux modes.
  - **Vitesse sans fenêtre** (RTX 5060, Vulkan) : 49,9 s → 31,5 s.
  - **Fenêtre, `play_game.py --vblanks 6000`** : 200 → 7 resynchronisations et 127 → 4 trous de son (`underruns`).
- **Limites :**
  - les fils Win32 sont écrits mais pas testés ⚠ ;
  - TSan n'a pas tourné sur le jeu entier (fibres ucontext) ;
  - si un jeu démasque SIGNAL/FINISH dans IMR, chaque point d'événement attend le fil VIF1 (exact, plus lent) ;
  - le temps réel reste juste dans les trames les plus lourdes : les étages VU1 et GS restent à accélérer séparément.

## DEC-047 — DMA du scratchpad, canaux 8 et 9 (jalon 5.32)
- **Date :** 2026-11-25. **Statut :** acceptée (demande de l'utilisateur : « Yes, scratchpad DMA »). DEC-046 est réservée à la session sur la vitesse (fils VIF1/VU1 et GS).
- **Constat (analyse statique) :** le jeu passe par sa file DMA générique (`0x14f320` met en file, `0x14f4c0` lance). Deux enveloppes l'utilisent pour le scratchpad :
  - `0x14f260` : canal 9 (RAM → scratchpad), mode normal ;
  - `0x14f2c0` : canal 8 (scratchpad → RAM), mode normal.
  La routine écrit MADR, QWC, TADR et SADR (+0x80), efface CIS du canal dans D_STAT, puis écrit CHCR = (CHCR & 0xffff0000) | DIR | MOD << 2 | TTE | STR. La fin du transfert est attendue par interruption DMAC (drapeau `gp-0x76d0` remis par le gestionnaire). Exemple d'usage : `0x13d0f0` traite un tampon de 0x8c000 octets par blocs de 4 Kio en double tampon dans le scratchpad.
- **Décision :** les canaux 8 et 9 sont réécrits comme des copies synchrones entre la RAM et le scratchpad de 16 Kio (`start_spr` dans `ps2_hw.c`) :
  - le sens est fixé par le canal (CHCR.DIR est ignoré) ;
  - QWC quadwords copiés ; MADR en RAM physique, contrôlé (faute `address` hors limites) ; SADR est un décalage dans le scratchpad, aligné sur 16 octets, qui se replie à 16 Kio ⚠ (manuel EE) ;
  - à la fin : MADR et SADR avancés, QWC = 0, STR effacé, CIS8 ou CIS9 à 1 dans D_STAT (le noyau natif appelle alors le gestionnaire DMAC du jeu) ;
  - les modes chaîne et entrelacé, et un MADR avec le bit 31 (scratchpad des deux côtés), ne copient rien et sont comptés (`PS2_HWU_DMA_SPR`).
- **Pourquoi ce n'est pas de l'émulation :** il n'y a pas de contrôleur DMA cadencé ; un transfert est une copie mémoire en C au moment où le programme écrit STR, comme pour les canaux 1 et 2 (DEC-011).
- **Limites :** pas de durée de transfert ⚠ (un code qui observerait le canal encore actif se comporterait autrement) ; le mode chaîne du canal 9 et le mode entrelacé ne sont pas écrits, faute d'usage observé ; MFIFO non concerné.

## DEC-048 — Notes d'effet SEIN d'AMSOUND (jalon 5.33)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « oui », pour la fonction 0x0f).
- **Décision :** la fonction 0x0f (`amSeinNoteOn`) reprend la règle d'AMSOUND et de MODSEIN, exports 7 et 8 (voir `AMSOUND_PHASE5.md`, jalon 5.33). Le message 0xA0 et ses 3 octets supplémentaires sont enregistrés par port SEIN, avec l'`id`. Un port ≥ 6 est refusé. La réponse est NULL.
- **Pourquoi ce n'est pas de l'émulation :** ni AMSOUND ni MODSEIN ne sont exécutés ; la note est enregistrée pour le futur synthétiseur natif.
- **Limites :** aucun son (ISSUE-061) ; le remplissage des flux SEIN, vidés par MODHSYN, n'est pas reproduit ⚠.

## DEC-049 — Sens de la FIFO VIF1, VIF1_STAT.FDR (jalon 5.34)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « Oui, VIF1_STAT »).
- **Constat (analyse statique) :** pour lire la mémoire du GS (0x13cb.. à 0x13cd6c), le jeu met FDR à 1 (lecture, OU du bit 23, réécriture), BUSDIR à 1, puis lance le canal 1 « vers la mémoire » avec `w × h × 4 / 16` quadwords. La routine 0x13cda0 termine la lecture : elle attend la file DMA, remet BUSDIR à 0 et efface FDR (ET 0xff7fffff). Elle sert aussi de point de synchronisation sans lecture (0x16e118).
- **Décision :** une écriture 32 bits de VIF1_STAT ne change que FDR (bit 23), le seul bit modifiable d'après le manuel EE ; les autres bits sont ignorés. FDR est rendu à la lecture de STAT. Il est gardé dans `Ps2Hw`, côté EE : il ne passe ni par `Ps2Vif1` ni par la file des fils de DEC-046.
- **Ce qui n'est pas écrit :** la lecture GS → EE elle-même. Le canal 1 « vers la mémoire » reste refusé (`PS2_HWU_DMA_MODE`), TRXDIR = 1 aussi (`PS2_GSU_TRX_DIR`). La mémoire de destination n'est pas remplie (ISSUE-079).
- **Pourquoi ce n'est pas de l'émulation :** un bit d'état est enregistré ; rien n'est interprété.
- **Limites :** FDR est gardé par FBRST.RST ⚠ ; l'effet de FDR = 1 sur les données que l'EE écrirait dans la FIFO n'est pas reproduit (le jeu n'en écrit pas pendant la lecture ⚠).

## DEC-050 — Lecture de la mémoire du GS par l'EE (jalon 5.35)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « GS readback »).
- **Constat (analyse statique) :** la routine 0x13cad0 du jeu lit un rectangle de la mémoire du GS. Elle prend une destination, un mode (2 : tampon de profondeur PSMZ32 à 0x1180, sinon l'image affichée en PSMCT32) et un rectangle (640 × 224 par défaut). Elle envoie FINISH et attend CSR.FINISH, puis envoie BITBLTBUF/TRXPOS/TRXREG/TRXDIR = 1 par le canal 1. Ensuite elle met FDR = 1 et BUSDIR = 1, et lance le canal 1 « vers la mémoire » avec `w × h × 4 / 16` quadwords. Deux appelants :
  - 0x13d0f0 : image entière (0x8c000 octets), traitée ensuite par blocs dans le scratchpad (effet d'écran ⚠) ;
  - 0x16df00 (lu ensuite par 0x16e0d0) : 4 × 8 pixels du tampon de profondeur à la position d'un point 3D projeté. Le premier mot sert de test de visibilité, uniquement si le point est dans l'écran. Quand le point sort à gauche ou en haut, la position est tronquée sur 11 bits et sort de l'espace 2048 × 2048, mais le jeu n'utilise pas ces données (ISSUE-083).
- **Décision :**
  - **Côté GS** (`ps2_gs_trx_read`) : TRXDIR = 1 ouvre une lecture si SPSM est défini et le rectangle non vide. Les pixels sont rendus ligne par ligne depuis (SSAX, SSAY), en flux de bits petit-boutiste comme le transfert hôte → local, et le dernier quadword est complété par des zéros. Tous les formats sont acceptés ; un pixel de 24 bits peut être à cheval sur deux quadwords.
  - **Côté DMA** : le canal 1 en mode normal, sens « vers la mémoire », avec FDR = 1, copie les quadwords du GS à MADR (RAM contrôlée). Si le GS en a moins que QWC, le transfert s'arrête et c'est compté (`PS2_HWU_DMA_READ`). Avec les fils de DEC-046, les deux fils de travail sont d'abord vidés (`ps2_pipe_sync`) : le GS a ainsi vu TRXDIR et tout ce qui a été envoyé avant. Le test `pipe` (`readback`) compare 40 lectures entre l'exécution synchrone et l'exécution avec fils : RAM, données envoyées et compteurs sont identiques. Il est propre sous TSan. Sans `ps2_pipe_sync`, on observe environ 210 échecs et des courses TSan.
  - Avec le rendu Vulkan, l'écriture de TRXDIR vide déjà les dessins en attente vers la mémoire locale (DEC-015).
- **Pourquoi ce n'est pas de l'émulation :** il n'y a pas de FIFO ni de bus simulés ; la lecture est une copie en C de la mémoire locale, faite au moment où le programme lance le canal.
- **Limites :**
  - le mode chaîne vers la mémoire n'est pas écrit ;
  - TRXPOS.DIR ≠ 0 est ignoré pour la lecture ⚠ ;
  - le contenu lu dépend du rendu (sans rendu, la mémoire locale ne contient que les transferts d'images) ;
  - aucune durée.

## DEC-051 — Volume des groupes de séquences d'effets d'AMSOUND (jalon 5.36)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « Oui, 0x0a » ; la fonction 9, appelée juste après, est traitée dans le même jalon).
- **Décision :** les fonctions 0x0a (`amSesqGetVolume`) et 9 (`amSesqSetVolume`) reprennent la règle d'AMSOUND (voir `AMSOUND_PHASE5.md`, jalon 5.36). Le volume est l'octet env +4 du groupe, déjà tenu par la fonction 5. La fonction 9 écrit l'octet bas, pour un groupe ou pour les 7 (−1), et répond NULL. La fonction 0x0a le renvoie dans `_am_sesq_ret`. Un groupe hors de la table est une faute visible (comportement indéfini dans le module).
- **Pourquoi ce n'est pas de l'émulation :** AMSOUND n'est pas exécuté ; la valeur est tenue dans l'état natif du pilote.
- **Limites :** aucun son (ISSUE-061) ; le volume ne sert encore à rien, puisqu'aucune séquence ne joue (fonction 7, ISSUE-081).

## DEC-052 — Séquenceur d'effets MODSESQ natif et fonction 7 d'AMSOUND (jalon 5.37)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « Oui, fonction 7 », puis choix « Native sequencer » parmi : séquenceur natif, ou statut de fin inventé).
- **Décision :** MODSESQ (séquenceur d'effets CSL de Sony, sans symboles) est réécrit en C dans `engine/runtime/ps2_iop_sesq.c` : chargement (`Load`), choix d'un emplacement (`SelectSeq`, 32 emplacements, tourniquet partagé), lecture et arrêt (`SeqPlaySwitch`), statut, et l'interpréteur appelé à chaque tic de 240 Hz (temps, messages 9x/Ax/Bx/Cx/Fx, volume et panoramique, fin par `ff`). Les messages sortent sous la forme exacte des enregistrements du module (`fe 01`, identifiant, message) vers 9 flux de sortie, qui sont comptés. La fonction 7 (`amSesqPlaySq`), la fin des séquences (`amSesqCheckSqEnd`) et l'arrêt d'un groupe (fonctions 4 et 8) passent par ce séquenceur. Le comportement indéfini du module (échelle de temps 0, emplacement ≥ 32, message de plus de 16 octets, groupe hors de la table) est une faute visible.
- **Pourquoi ce n'est pas de l'émulation :** MODSESQ n'est ni chargé ni exécuté. Ses règles ont été établies par analyse statique, puis écrites en C sur un état natif. Le temps vient de l'horloge du runtime (rattrapage des tics dus), sans accélération.
- **Alternative écartée :** répondre « séquence finie » sans interpréter les données. Le jeu lit le statut à chaque tic : un statut inventé changerait la durée des effets et ne prouverait rien.
- **Limites :** aucun son. Les enregistrements devraient aller à MODHSYN (synthé, ISSUE-061), qui n'existe pas encore : les flux sont vidés à la fin de chaque tic ⚠ (MODHSYN les lit dans le même tic, à confirmer). Rien n'est vérifié sur console.

## DEC-053 — Bloc des données MIDI d'AMSOUND (jalon 5.38)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « Oui, fonction 0x11 »).
- **Décision :** la fonction 0x11 (`amMidiReadySq`, 0x32e8) reprend la règle d'AMSOUND. Pendant un transfert BD, elle répond −1 et ne fait rien d'autre. Sinon, elle arrête la séquence MIDI 0, alloue la taille demandée dans le tas IOP et répond l'adresse dans `_am_midi_ret`, un tampon distinct de celui des séquences d'effets. Le bloc précédent n'est pas libéré ici. L'arrêt (`amMidiStopAll`, 0x3b04) devient une fonction commune avec 0x14. Un identifiant autre que 0 lit hors de la table d'un octet du module : faute visible.
- **Pourquoi ce n'est pas de l'émulation :** AMSOUND n'est pas exécuté ; l'allocation passe par le tas IOP natif.
- **Limites :** la fonction 0x12 (`amMidiSetSq`), qui donne ces données à MODMIDI, n'est pas écrite (ISSUE-084). Aucun son.

## DEC-054 — Chemin MIDI de MODMIDI réécrit en C, fonctions 0x12, 0x13, 0x15 et 0x16 d'AMSOUND (jalon 5.39)
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « Tout le chemin MIDI »).
- **Décision :** `engine/runtime/ps2_iop_midi.c` réécrit en C tout le chemin MIDI de MODMIDI, d'après l'analyse statique (`MODMIDI_ANALYSIS.md`) :
  - les exports 4, 5, 6 et 14 à 24 : Init, ATick, Load, SelectMidi, PlaySwitch, SetLocation, les volumes et les cinq fonctions de tempo ;
  - l'interpréteur 0xf88, c'est-à-dire :
    - les statuts 8x à Ex, avec la table Ax du bloc et les contrôleurs mémorisés ;
    - les boucles NRPN (0x63/0x06/0x26, 8 entrées) ;
    - les métas 2f et 51, le SysEx F0 et F7 ;
  - `sendChMsg`, avec le débordement du flux de 0x408 octets ;
  - les « notes off » de fin ;
  - le renvoi de l'état des canaux au lancement.

  AMSOUND reprend ses fonctions :
  - 0x12 `amMidiSetSq` : libération du bloc précédent, chargement, masques vers le flux de la séquence, bloc 0 à l'instant 0 ;
  - 0x13 `amMidiPlaySq` : refus pendant un transfert BD sur un port de la séquence ;
  - 0x15 `amMidiSetVolume` et 0x16 `amMidiSetTempo` ;
  - `amMidiCheckSqEnd` et le tic MIDI, à leur place dans l'ordre du tic de 240 Hz.

  `amMidiStopAll` (fonctions 0x11 et 0x14) appelle maintenant le vrai `PlaySwitch(0)`.
- **Hors périmètre :** la partie « Song » de MODMIDI (exports 7 à 13), qu'AMSOUND n'importe pas, et les quatre rappels d'environnement, toujours à 0 dans AMSOUND.
- **Fautes visibles** à la place des comportements indéfinis du module :
  - une neuvième entrée de boucle (écrite hors de la table) ;
  - une division par zéro : division du bloc, tempo relatif ou BPM nul ;
  - un pas MIDI nul au tic (boucle sans fin) ;
  - plus de 2^24 événements dans un pas ;
  - un identifiant de séquence autre que 0 pour les fonctions 0x12, 0x13 et 0x16 d'AMSOUND (hors des tables d'un octet).
- **Comportements du module conservés,** même s'ils surprennent :
  - un octet de statut consomme aussi l'octet suivant. Pour F0, la longueur est donc lue après cet octet ;
  - 8x n'a qu'un octet de donnée ;
  - les canaux « utilisés » ne sont pas remis à zéro par SelectMidi ;
  - la fonction 0x12 libère le bloc précédent même si c'est le même, puis l'utilise ;
  - l'octet « en lecture » n'est pas remis à zéro par 0x12.
- **Pourquoi ce n'est pas de l'émulation :** MODMIDI n'est ni chargé ni exécuté. Ses règles sont du C natif qui lit les données MIDI du jeu dans la mémoire IOP native.
- **Validation :**
  - scénario J5 de `iop` (données synthétiques couvrant chaque règle, 8 cas de faute) ;
  - mutations 92/96, les 4 restantes équivalentes ;
  - les 119 séquences du disque jouées jusqu'à `ff 2f`, sans faute ni débordement : 5 956 messages de canal, exactement le nombre de statuts du décodage statique.
- **Limites :**
  - aucun son : les messages MIDI vont dans un flux enregistré ; le synthétiseur MODHSYN n'est pas écrit ;
  - le flux est vidé à chaque tic ⚠ ;
  - aucune comparaison avec la console réelle.

## DEC-055 — Build GitHub à chaque push : Linux et Windows, x86-64, x86 et ARM64
- **Date :** 2026-11-26. **Statut :** acceptée (demandes de l'utilisateur : compilation CMake sur GitHub à chaque push, avec Arch Linux, Debian, ARM64, x64 et x86).
- **Décision :** le workflow `.github/workflows/build.yml` compile le moteur (Release, Ninja) à chaque push, sur sept cibles :

  | Cible | Environnement | Compilateur |
  |---|---|---|
  | Arch Linux x86-64 | conteneur `archlinux:latest` | GCC |
  | Debian x86-64 | conteneur `debian:trixie` | GCC |
  | Debian x86 (32 bits) | conteneur `debian:trixie`, multilib `-m32` | GCC |
  | Debian ARM64 | runner ARM64, conteneur `debian:trixie` | GCC |
  | Windows x86-64 | MSYS2 UCRT64 | MinGW-w64 GCC |
  | Windows x86 (32 bits) | MSYS2 MINGW32 | MinGW-w64 GCC |
  | Windows ARM64 | runner `windows-11-arm`, MSYS2 CLANGARM64 | Clang |

  Un job échoue si la compilation échoue. Les tests (`ctest`) sont lancés ensuite **à titre d'information** : leur échec est visible sur l'étape mais ne fait pas échouer le job, comme demandé (« juste la compilation »). Les programmes et bibliothèques compilés sont publiés comme artefacts.
- **Pourquoi MinGW et non MSVC :** le code utilise des extensions GCC/Clang (`__builtin_*`, `__attribute__`). Un portage MSVC reste ouvert (ISSUE-010).
- **Pourquoi `-m32` et non un conteneur i386 :** les actions GitHub (Node.js 64 bits) ne tournent pas dans un conteneur 32 bits. Le x86 Linux est donc compilé en multilib, sans SDL3 ni Vulkan (bibliothèques i386 non installées) : fenêtre, audio et rendu Vulkan n'y sont pas compilés. C'est aussi le cas de Windows x86 (paquets SDL3/Vulkan MINGW32 non garantis par MSYS2).
- **Fibres Windows :** `ps2_fiber.c` a une branche Windows avec l'API Fibers (`CreateFiberEx`, `SwitchToFiber`). Une fibre ne pouvant pas être réarmée sur place, `reset` la détruit puis la recrée. Cette branche n'est compilée et testée que par la CI ⚠.
- **Limites :**
  - pas d'Arch Linux ARM64 ni 32 bits : il n'existe pas d'image Docker officielle ;
  - aucune ISO dans la CI : les tests du jeu y sont « ignorés », et la CI ne prouve pas que le jeu tourne sur ces plateformes ;
  - les runners Windows n'ont pas de pilote Vulkan : `gs-vulkan` y est ignoré et le rendu n'y est que compilé ⚠.
  - Les échecs de `gs-vulkan` et de `homebrew-selftest` vus aux premiers runs (ISSUE-085) venaient d'un bug du moteur. Ce n'était pas un défaut des pilotes. Depuis la correction, toutes les cibles passent leurs tests.

## DEC-056 — Plusieurs rendus des primitives GS : Vulkan, CPU, puis une autre API
- **Date :** 2026-11-26. **Statut :** acceptée pour Vulkan et le CPU (demande de l'utilisateur : « si on peut faire les 3, ça serait nickel ») ; la troisième API reste à choisir.
- **Contexte :** le jeu ne parle à aucune API graphique PC : il envoie ses paquets au GS de la PS2. Le moteur refait le travail du GS ; l'API qui dessine sur le PC est un choix du projet. Vulkan (DEC-004, DEC-007) reste le rendu principal. Sans lui, seules les images transférées s'affichaient.
- **Décision :**
  - `graphics/ps2_render.h` porte ce que tous les rendus partagent : les raisons de primitives non dessinées (`PS2_RU_*`, ex-`PS2_VKU_*`) et les statistiques (`Ps2RenderStats`).
  - Un rendu s'installe dans les crochets `prim` / `flush` / `writes` de `Ps2Gs`. Il écrit son résultat dans la mémoire locale du GS, qui reste la seule référence.
  - Nouveau rendu CPU, `graphics/ps2_gs_sw.c` (C11, sans aucune API graphique, dans `ps2runtime`, donc compilé sur toutes les cibles, 32 bits compris) :
    - transcription en C, ligne par ligne, du shader `gs_draw.frag` : mêmes règles pixel ;
    - couverture par fonctions d'arête entières sur les coordonnées 12.4, règle haut-gauche ;
    - interpolation en double ;
    - chaque primitive est dessinée dès qu'elle est complète, dans l'ordre : rien n'est en attente, donc pas de vidage.
  - Une primitive qui lit comme texture son propre tampon lit une copie des pages prise avant elle, comme le shader Vulkan. Le comportement exact du GS dans ce cas (cache de texture) est à confirmer ⚠.
  - Runner : `PS2_RUNNER_RENDERER=vulkan|cpu|none`. Sans valeur, Vulkan s'il est compilé, sinon aucun rendu. Si Vulkan est absent et non demandé explicitement, le runner bascule sur le CPU.
  - `play_game.py --renderer vulkan|cpu|none` (`--no-render` = `none`).
- **Tests :**
  - `tests/gs/test_vk.c` devient `tests/gs/test_render.c`, compilé une fois par rendu : `gs-vulkan` et `gs-cpu`. Les vérifications de regroupement (groupes, vidages) restent propres à Vulkan.
  - Le test est renforcé : alpha égal à AREF, filtre de réduction (MMIN avec K > 0), sprite texturé en miroir. Les deux rendus le passent : CPU 55/55, Vulkan 63/63 par passe.
  - Mutations du rendu CPU : 33/35, les 2 restantes sont équivalentes (arête de longueur nulle, arrondi au-dessus d'une coordonnée négative coupée à 0).
  - `homebrew-selftest` dessine `gs2d_draw`, `gs2d_tex` et `gs3d` avec les deux rendus, de -O0 à -O3 : 30 images identiques à la référence de l'hôte.
- **SLPS-25174 (6 000 VBLANK, START à 1 300, mêmes 18 424 033 primitives) :**
  - images identiques jusqu'à la trame 1 157 ;
  - ensuite, 2 281 trames diffèrent de quelques pixels sur les bords de textures filtrées (positions sous-texel : float sur GPU, double sur CPU) ;
  - à la trame 3 500 : CPU contre RTX 5060, 7 422 pixels ; RTX contre lavapipe, 7 666 pixels ; CPU contre lavapipe, 816 pixels. L'écart du CPU reste dans celui qui sépare deux pilotes Vulkan ;
  - la dernière image est identique.
- **Limites :**
  - vitesse : 296 s pour 6 000 VBLANK avec le rendu CPU, contre 82 s avec Vulkan sur la RTX, pour 100 s de jeu. Le rendu CPU convient comme secours et comme référence, pas encore pour jouer en temps réel (ISSUE-086) ;
  - les écarts d'arrondi avec le GS réel sont inconnus pour les deux rendus ⚠.
- **Suite :** une troisième API (OpenGL 4.x pour Linux et Windows, ou Direct3D 11 pour Windows), sur la même interface et avec le même test.

## DEC-057 — Image entrelacée : chaque trame décalée d'une ligne dans le PCRTC
- **Date :** 2026-11-26. **Statut :** acceptée.
- **Contexte :** l'utilisateur voyait l'image « sauter pixel par pixel ». SLPS-25174 dessine par trames (SMODE2 INT = FFMD = 1) : il alterne OFY 0x7900 / 0x7908, donc chaque trame est décalée d'une demi-ligne d'image. Le PCRTC affichait les deux trames à la même hauteur : l'image tremblait d'une ligne à chaque VBLANK.
- **Décision :**
  - nouvelle fonction `ps2_gs_display_field(gs, rgba, max, w, h, field)` ; `ps2_gs_display` l'appelle avec `csr_field` ;
  - en mode trame, la trame paire (CSR FIELD = 0) est affichée une ligne d'image plus bas. Le sens a été mesuré sur le jeu (image stable dans ce sens, tremblement dans l'autre) ; le comportement exact d'un téléviseur réel n'est pas vérifié ⚠ ;
  - `ps2_live_capture` et le runner sans fenêtre passent la trame courante.
- **Tests :** `tests/gs/test_gs.c` vérifie les deux trames (0 à 3) et l'égalité `ps2_gs_display` = `ps2_gs_display_field(csr_field)`.

## DEC-058 — Flottants VU : calcul exact en double, quatre voies SSE2
- **Date :** 2026-11-26. **Statut :** acceptée.
- **Contexte :** le modèle entier des flottants PS2 (DEC-02x, `ps2_float.h`) était le premier coût CPU des trames 3D lourdes (VU1 sur son fil), ce qui faisait passer le jeu sous le temps réel et couper le son.
- **Décision :**
  - les modèles entiers restent comme référence (`ps2fi_addsub_ref`, `ps2fi_mul_ref`) ;
  - chemin rapide scalaire : les opérandes sont convertis en double sans perte, l'addition (exposants à moins de 24 d'écart) ou la multiplication est exacte en double, puis le résultat est tronqué vers zéro à 24 bits de mantisse et ramené dans la plage PS2 (drapeaux O/U, pas d'infini ni de NaN) ;
  - chemin SSE2 à quatre voies (`ps2fi_op4`) pour VU1 (`ps2_vu_arith` : add, sub, mul, madd, msub) et VU0 (macro-instructions vectorielles). Toute voie hors du cas simple (exposant 255, écart > 24, dépassement, résultat sous 2^-126) repasse par le chemin scalaire ;
  - sans SSE2 (ARM64, x86 32 bits sans SSE2) seul le chemin scalaire sert ; il n'a pas été mesuré sur ces cibles ⚠.
- **Tests :** `tests/vu/test_vu.c` (`float_fast_path`) : cas limites vérifiés à la main, 4 millions d'opérations aléatoires contre les modèles de référence, 2 millions d'appels à quatre voies, recouvrement des registres. Les sommes d'images de SLPS-25174 (5 600 VBLANK) sont identiques avant et après.
- **Gain :** chemin VU1 environ 3 fois plus rapide.

## DEC-059 — Son sans coupure dans les cinématiques : vidages GS ciblés, DMA par blocs, avance de 80 ms
- **Date :** 2026-11-26. **Statut :** acceptée.
- **Contexte :** l'utilisateur entendait le son sauter pendant les cinématiques d'introduction. Mesure image par image : dans les passages lourds (VBLANK 2 850 à 3 010 et 5 464 à 5 488), le jeu prend du retard sur le temps réel. Quand le retard dépasse l'avance du son (60 ms), le tampon se vide ; une resynchronisation de `ps2_live` perd aussi l'avance pour de bon.
- **Décision :**
  - nouveau crochet `touches(user, bloc_bas, bloc_haut)` dans `Ps2Gs` : un transfert hôte → mémoire locale ne vide le rendu que si les primitives en attente écrivent ou lisent comme texture ces blocs (pages entières de la destination). Vulkan l'implémente (`on_touches`) ; sans crochet, vidage comme avant. Dans 5 464 à 5 488, la trame passe de 24,5 à 18,5 ms ;
  - `ps2_hw` (DMA avec fils actifs) remet au fil VIF1/GIF des suites contiguës de qwords (jusqu'à 1 024) au lieu d'un qword à la fois. Le fil VIF garde le traitement qword par qword (une commande en erreur n'abandonne que la fin de son qword) ;
  - `PS2_AUDIO_LEAD_MS` 60 → 80 ms et `PS2_LIVE_RESYNC` 3 → 5 trames : un retard de moins de 5 trames est rattrapé en affichant les trames suivantes sans attente, ce qui garde la vitesse moyenne du jeu égale au temps réel. La simulation n'est jamais plus rapide que la console sur la durée (CLAUDE.md section 13) ; le rattrapage d'un court retard est la seule exception ;
  - `play_game.py` recompile `module.o` et `vu1.o` quand un en-tête de `engine/runtime` ou `engine/graphics` change.
- **Mesures (fenêtre en direct, 6 000 VBLANK sans START, Vulkan sur RTX 5060) :** 5 trous et 9 resynchronisations au départ ; après DEC-058 et les blocs DMA, 2 à 3 trous et 6 resynchronisations ; avec le crochet `touches`, 0 à 1 trou ; avec 80 ms et 5 trames, 0 trou sur 3 passages, 3 resynchronisations, toutes au démarrage (trames 1, 3, 5). Sommes d'images inchangées.
- **Limites :** l'avance de 80 ms retarde le son de 80 ms par rapport à l'image (peu perceptible, non mesuré auprès de joueurs ⚠). Les trames les plus lourdes restent au-dessus de 16,7 ms ; une machine plus lente que celle du test peut encore couper le son.

## DEC-060 — Première partie jouée : conversion ×2 de CRI ADX, canal DMA 8, appuis scriptés relâchés
- **Date :** 2026-11-26. **Statut :** acceptée.
- **Contexte :** test d'une vraie partie de SLPS-25174 (demande de l'utilisateur : « tester une vraie partie »). Trois obstacles, dans l'ordre :
  1. dans le runner sans fenêtre, un appui scripté ne se relâchait jamais : START restait enfoncé depuis la trame 1 300 et l'écran titre ne voyait plus de nouvel appui (ISSUE-089) ;
  2. START sur l'écran titre lance une voix à 24 000 Hz : `PSM_Start` s'arrêtait (« sampling rate other than 48000 Hz », ISSUE-070) ;
  3. « Nouvelle partie » écrit D8_TADR (0x1000d030) depuis la routine DMA générique du jeu (0x14f598) : faute d'adresse.
- **Décision :**
  - runner : sans entrée de l'hôte, les boutons du port 0 repartent de zéro à chaque VBLANK, puis les appuis scriptés s'ajoutent. Liste d'appuis portée à 1 024 (scripts de partie complète). Nouveau `PS2_RUNNER_SNAP_DIR` / `PS2_RUNNER_SNAP_EVERY` : une image PPM toutes les N VBLANK, pour regarder une longue partie scriptée ;
  - CRI ADX, conversion de fréquence lue dans `CRI_ADXI.IRX` (analyse statique, `llvm-objdump`) :
    - `rcv_conv_init` choisit la méthode : copie (fréquences égales), ×2, ×3, ×4, sur-échantillonnage, sous-échantillonnage, décimation ;
    - `rcv_convert_proc2` : sortie voulue = min(place, données × rapport), entre 0x20 et 0x200 échantillons, entrée = sortie / rapport ; morceau par morceau, la méthode dit ce qu'elle a pris et écrit ;
    - `rcv_twofold` réécrit en C : un échantillon dû est écrit d'abord ; pour chaque entrée s : (préc + s) >> 1 puis s (somme sur 32 bits) ; si la place restante est impaire, une entrée de plus est prise et seul l'échantillon interpolé est écrit, s devient l'échantillon dû. Au démarrage, un échantillon est dû et le précédent vaut 0 si l'objet n'a jamais rien pris (`+0x2c` nul) ;
    - les autres méthodes ne sont pas écrites : faute explicite avec la fréquence demandée (aucun flux de ce genre vu) ;
  - `ps2_hw` : D8_TADR est gardé tel qu'écrit et relu. Le canal 8 n'a pas de mode chaîne source ; l'existence du registre sur la console n'est pas vérifiée ⚠.
- **Tests :** `iop-cri` (662 vérifications) : `rcv_twofold` appelé directement avec des places de 1 à 10 échantillons (paires et impaires), dernier échantillon gardé, entrée vide refusée, extrêmes ; flux mono à 24 kHz à travers PSM identique, à la sortie, à la suite attendue ; 44 100 Hz donne une faute qui cite la fréquence.
- **Partie scriptée (sans fenêtre, Vulkan, 28 000 VBLANK) :** intro, écran titre, menu (carte mémoire vide : « pas de données »), Nouvelle partie, création de la sauvegarde, menu principal, mode Histoire, chanson d'ouverture en 3D avec paroles, cinématiques (Raditz), écran des commandes, combat complet contre Raditz (coups, rayon, barres de vie), « YOU LOSE », « Continue? ». Aucune faute. Son : musique ADX à 48 kHz, voix à 24 kHz (2,5 Mo convertis), 228 séquences d'effets, MIDI joué.
- **Vitesse du mode Histoire :** trois passages de cinématique étaient plus lents que le temps réel (VBLANK 9 600, 11 100 et 13 500 : 17 à 19 ms par image pendant 5 s ; 32 trous de son et 31 resynchronisations en direct sur 22 000 VBLANK). Profil (gprof, différence entre deux arrêts) :
  - fil VIF1/VU1 : décodage VIF mot par mot. Nouveau `ps2_vif1_qwords` : les suites DIRECT, UNPACK V4-32 et MPG passent par blocs entiers ; le reste mot par mot, et une commande inconnue n'abandonne que la fin de son qword, comme avant ;
  - fil GS : transferts hôte → mémoire locale PSMT8 (1,7 Mo par trame dans la chanson d'ouverture). `trx_fast` traite CT32 et T8 par segments de ligne à l'intérieur d'une page (adresse de page calculée une fois par segment) ;
  - résultat sans fenêtre : 17,4 / 19,3 / 16,9 ms → 12,3 / 15,6 / 13,0 ms ; retard cumulé maximal 971 → 48 ms (sous les 80 ms d'avance du son). Sommes d'images de l'attraction (5 600 VBLANK) identiques ;
  - en direct (22 000 VBLANK, jusqu'au combat) : 1 trou de son et 2 resynchronisations, contre 32 et 31 ;
  - tests : `vu` compare `ps2_vif1_qwords` à `ps2_vif1_words` sur 40 flux aléatoires (mémoire VU, code, registres, compteurs, sortie DIRECT ; mutations détectées) ; `gs` garde ses 600 transferts aléatoires comparés à `ps2_gs_write_pixel`.
- **Limites :** le brouillard du GS n'est pas rendu (ISSUE-088). Le combat a été joué par un script, pas par une personne ; la jouabilité réelle (réactivité, ressenti) reste à confirmer par l'utilisateur ⚠.

## DEC-061 — Sauvegardes : écriture sur la carte mémoire réécrite en C, carte dans `save/`
- **Date :** 2026-11-26. **Statut :** acceptée (demande de l'utilisateur : « on doit pouvoir sauvegarder aussi nos parties […] la sauvegarde, ça doit être dans un fichier save »).
- **Contexte :** à la question « créer les données de jeu ? » (après Nouvelle partie), répondre « oui » arrêtait le jeu sur la fonction 2 de MCSERV (ouverture), pas encore écrite. La partie de DEC-060 était passée par « non » (choix par défaut) : elle n'avait rien sauvegardé.
- **Sources :** désassemblage du MCSERV et du MCMAN du jeu (`llvm-objdump`, modules lus comme données, jamais exécutés) ; ps2sdk MCMAN lu comme documentation pour les noms et la structure (DEC-006 ; rien n'est copié). Là où le module du jeu diffère de ps2sdk, le module du jeu fait foi :
  - noms vérifiés (0x440 : ni caractère de contrôle, ni « ? », ni « * ») ;
  - répertoires créés à la racine seulement (0x6d44) ; création refusée au-delà de 20 entrées hors racine (0x6d84) ;
  - l'indicateur 0x10e00 vaut 0 : les entrées cachées ne sont pas trouvées, le bit « caché » est retiré à la création, `sceMcSetFileInfo` ne change le mode que d'un répertoire, sous le masque 0x180f.
- **Décision :**
  - `ps2_mcard.c` : fonctions de fichiers de MCMAN sur l'image (ouverture et création, lecture, écriture, mise à jour de l'entrée à la fermeture, suppression, infos de fichier, répertoire courant, entrées libres, « .. » dans les chemins). Chaque changement est écrit tout de suite dans l'image avec son ECC ; le cache de clusters de MCMAN et ses blocs de secours ne sont pas reproduits (ISSUE-090) ;
  - `ps2_iop_mc.c` : fonctions 2 à 6, 0x0a, 0x0c, 0x0e, 0x0f et 0x12 de MCSERV avec leurs formats de requête. La lecture reproduit le découpage de MCSERV : début et fin de tampon qui ne remplissent pas une ligne de 64 octets envoyés dans le bloc `rdata`, que libmc recopie ; l'écriture prend le début dans le paquet RPC et le reste dans la mémoire EE par morceaux de 0x2000 octets ;
  - dates des entrées : l'horloge de la console (DEC-045, `ps2_iop_clock_now`) ;
  - après chaque requête, une carte modifiée sans fichier ouvert en écriture est passée à l'hôte (`Ps2Iop.mcard_changed`). Le runner réécrit alors `card0.ps2` (fichier temporaire puis renommage) : une sauvegarde ne dépend plus de la fermeture propre de la fenêtre ;
  - `play_game.py` : carte dans `save/card0.ps2` à la racine du projet (dossier ignoré par git), `--save-dir` pour un autre dossier. L'ancienne carte de `~/.local/share/ps2-native/memcards` n'est pas reprise : elle ne pouvait rien contenir, l'écriture n'existait pas.
- **Tests :** `mcard` (639 vérifications) : répertoire créé (racine agrandie d'un cluster), « . » et « .. », fichier écrit sur 3 clusters et relu, bit « fermé » 0x80, lecture seule, deux écrivains refusés, 3 descripteurs au plus, recréation qui libère l'ancienne chaîne, répertoire agrandi par clusters, suppression et réutilisation de l'entrée, répertoire non vide, renommage, attributs, répertoire courant (relatif, « .. », « . »), carte remplie jusqu'à −3 puis libérée, ECC de chaque page et contrôle de la carte à la fin. `iop` scénario L : les mêmes fonctions par RPC, avec début, lignes et fin de la lecture vérifiés octet par octet.
- **Le jeu :** « oui » crée `/BISLPS-25174DBZ` avec `icon.sys` (964 octets), `icon0.ico` (39 714) et `BISLPS-25174DBZ` (864), puis le jeu continue. Au démarrage suivant, le menu propose « ロードゲーム », et la sauvegarde se charge (« ゲームデータをロードしました »). Partie de 24 000 VBLANK avec sauvegarde, jusqu'au combat contre Raditz : aucune faute.
- **Limites :** l'image n'a jamais été relue par une vraie PS2 ni comparée à une vraie carte ⚠ (ISSUE-065, ISSUE-090). Formatage et déformatage (0x10, 0x11) ne sont pas écrits : le jeu ne les a pas appelés.

## DEC-062 — Réglages d'affichage : taille, plein écran, filtres, mise à l'échelle entière
- **Date :** 2026-11-26. **Statut :** acceptée pour les réglages ; le rendu à résolution supérieure reste à décider (ISSUE-091).
- **Contexte :** demande de l'utilisateur : « faire une upscale de toutes les images pour que ce soit en full HD […] et mettre une configuration pour régler la résolution d'écran ».
- **Décision :**
  - `ps2_window` : `Ps2DisplayOptions` (taille de fenêtre, plein écran au format du bureau, filtre, mise à l'échelle entière) et `ps2_display_parse` (fichier `clé = valeur`). L'image reste toujours en 4:3, centrée (CLAUDE.md §11) ;
  - filtres : `nearest` (pixels carrés, l'aspect d'origine), `linear` (bilinéaire), `sharp` (agrandissement par multiples entiers en répétant les pixels, puis bilinéaire pour le reste : net, sans pixels de tailles inégales) ;
  - F11 ou Alt+Entrée passent en plein écran et en reviennent ;
  - `play_game.py` crée `config/display.ini` (ignoré par git) au premier lancement : fenêtre 1440 × 1080, `filter = sharp`. Sans fichier, le runner garde l'affichage d'avant (960 × 720, `nearest`).
- **Ce que cela ne fait pas :** le jeu dessine toujours dans la mémoire locale du GS, environ 640 × 448. Agrandir l'image ne crée pas de détails : les contours en escalier des personnages 3D restent visibles. Pour un vrai rendu en 1080p, il faudrait dessiner les primitives dans des tampons plus grands que la mémoire locale, alors que le jeu relit cette mémoire (copies, effets, textures tirées de l'image). C'est un changement d'architecture du rendu, proposé à l'utilisateur et pas commencé (ISSUE-091).
- **Tests :** `window` (71 vérifications) : lecture du fichier (clés, commentaires, valeurs refusées, lignes appliquées jusqu'à l'erreur), rectangle 4:3 avec mise à l'échelle entière, présentation avec chaque filtre (pilote offscreen). Une image du combat a été rendue en 1440 × 1080 avec les trois filtres et comparée à l'œil.

## DEC-063 — Lanceur et paquet Steam Deck : le jeu est recompilé et compilé sur la machine de l'utilisateur
- **Date :** 2026-11-26. **Statut :** acceptée (choix de l'utilisateur : Zig embarqué, dossier `.tar.gz`).
- **Contexte :** l'utilisateur veut un exécutable pour le Steam Deck qui demande l'emplacement de l'ISO, recompile le jeu et le lance. Le code du jeu vient de l'ISO de l'utilisateur : il ne peut pas être distribué compilé (CLAUDE.md §20). Il faut donc le produire sur le Deck, qui n'a pas de compilateur C (SteamOS en lecture seule).
- **Options comparées :**
  - Zig embarqué (environ 50 Mo, licence MIT, un seul binaire avec clang, lld et ses en-têtes libc) : **choisi** ;
  - clang et lld de LLVM, élagués (environ 150 Mo, en-têtes à fournir) ;
  - recompiler sur un PC puis copier : écarté, le Deck ne demanderait plus l'ISO.
- **Décision :**
  - `ps2-recomp --split N` et `ps2-vurecomp --split N` écrivent le module en N fichiers C compilés en parallèle. Chaque fichier reprend l'en-tête et tous les prototypes ; les corps sont répartis dans l'ordre des adresses, équilibrés par taille ; la partie 0 porte la table. Avec `N = 1`, la sortie est identique à celle d'avant. Les tables sont marquées `PS2_EXPORT` (visibilité par défaut), le reste est compilé en `-fvisibility=hidden` : les appels entre fonctions du jeu restent directs ;
  - `ps2-game` (hôte du jeu, `engine/host/ps2_runner.c`, ancien runner des tests déplacé) charge le jeu depuis `game.so` (`PS2_RUNNER_GAMELIB`, `dlopen` avec `RTLD_NOW`) et exporte tout le runtime (`--whole-archive`, `-rdynamic`). `ps2-game --check-lib` vérifie qu'une bibliothèque se charge, tous symboles résolus ;
  - `ps2-launcher` (C11 + SDL3, logique testable dans `launcher_core.c`) :
    - sélecteur d'ISO à la croix directionnelle (A ouvrir, B parent, Y emplacements dont `/run/media` pour la carte SD), glisser-déposer, fenêtre de fichiers du bureau en option ;
    - vérification du disque par SYSTEM.CNF (BOOT2 = SLPS_251.74) ;
    - recompilation en processus séparés (`SDL_CreateProcess`), compilation avec une tâche par processeur logique, édition de liens, puis `--check-lib`. Le tout se fait dans `build-new`, renommé en `game` seulement si tout a réussi ;
    - réutilisation tant que l'ISO (chemin, taille, date), la version, les outils et le compilateur ne changent pas (`build.stamp`) ;
    - lancement de `ps2-game` (carte dans `save/`, `display.ini` en plein écran 1280 × 800 si `SteamDeck=1`), journaux `build.log` et `game.log` ;
  - les données sont dans le dossier utilisateur de SDL (`~/.local/share/ps2-native/dbz-budokai/`) ;
  - `scripts/package_steamdeck.py` assemble le dossier et l'archive : `Lancer.sh`, `bin/`, `include/runtime/`, SDL3 dans `lib/`, Zig dans `toolchain/zig/`, `LISEZMOI.txt` avec la glibc minimale ;
  - nouveau job CI « Steam Deck package » (Debian trixie) : téléchargement de Zig 0.14.1 depuis ziglang.org, signature vérifiée par minisign avec la clé publique de Zig ⚠ (clé recopiée, non comparée à une seconde source ici ; une clé fausse ferait échouer le job, sans risque d'accepter une archive non signée), paquet, `--check-toolchain` avec Zig, archive publiée en artefact.
- **Ce n'est pas de l'émulation :** le lanceur ne fait que piloter les outils de recompilation statique et le compilateur. Le jeu s'exécute en code natif dans `ps2-game`, comme avec `play_game.py` (DEC-001).
- **Tests :**
  - `unit` : découpage EE et VU ;
  - `launcher` : 99 vérifications (SYSTEM.CNF, empreinte, réglages, rapport, lignes de commande, sélecteur) ;
  - `launcher-toolchain` : bibliothèque d'une fonction qui appelle le runtime, compilée puis chargée par `ps2-game` ;
  - en local avec l'ISO : compilation complète par le lanceur en 60 s (GCC, 12 tâches ; le module seul prenait 3 minutes). `game.so` donne des images et des compteurs identiques à l'exécutable lié statiquement sur 3 000 VBLANK, avec la même vitesse (50,8 s contre 51,1 s), compilé par GCC comme par clang (le compilateur interne de Zig) ;
  - interface menée par un script (`PS2_LAUNCHER_SCRIPT`, captures d'écran) : choix de l'ISO dans le sélecteur, puis Jouer ; le jeu tourne 900 VBLANK dans sa fenêtre, puis le lanceur revient.
- **Limites (ISSUE-092) :**
  - jamais essayé sur un Steam Deck ;
  - la compilation par Zig n'est vérifiée que sur une bibliothèque d'une fonction : l'utilisateur a refusé le téléchargement local de Zig, et la CI n'a pas l'ISO ;
  - la glibc minimale n'est pas comparée à celle de SteamOS ⚠ ;
  - texte du lanceur en ASCII (police intégrée de SDL) ;
  - vitesse du jeu sur le Deck inconnue (ISSUE-068) ;
  - Linux seulement (`dlopen`) : Windows garde `play_game.py`.

## DEC-064 — Résolution interne : double rendu des images affichées et menu en jeu

- **Date :** 2026-11-27. **Statut :** acceptée (demandes de l'utilisateur : « faire une upscale de toutes les images pour que ce soit en full HD », « dans les paramètres dans le jeu, il faut pouvoir changer la résolution. Et ne pas que ça soit étiré »). Commencée avant DEC-065, mise de côté pendant le travail sur le son, reprise le 2026-11-27.
- **Contexte :** ISSUE-091. Le jeu dessine dans la mémoire locale du GS (environ 640 × 448) et la relit (copies, effets). L'agrandir directement changerait ce que le jeu relit.
- **Options :**
  - double rendu : la mémoire locale reste la référence à la résolution du GS ; les tampons affichés par le PCRTC sont dessinés une seconde fois N fois plus grands, et l'image montrée est lue dans cette copie : **choisi** ;
  - agrandir la mémoire locale entière : écarté (le jeu relit ses tampons, adresses et formats du GS changeraient) ;
  - filtre d'agrandissement de l'image finale : déjà fait (DEC-062), sans détail supplémentaire.
- **Décision :**
  - `ps2_vk_set_scale(vk, N)`, N de 1 à 4 (borné par le périphérique). À l'échelle 1, rien ne change : même chemin, même résultat au bit près ;
  - les tampons couleur et Z affichés deviennent des images N fois plus grandes (2N en hauteur pour les tampons de trame entrelacés). Chaque page de 8 Kio garde un miroir. Une page modifiée hors du dessin (transfert, rendu à la résolution du GS) est ré-agrandie depuis la mémoire locale ;
  - mêmes groupes de primitives dans une seconde passe ; le pixel i de l'image N fois plus grande échantillonne le point i / N du GS, comme le GS échantillonne le coin de ses pixels ;
  - textures lues dans la mémoire locale (les effets de rendu vers texture restent à la résolution du GS ⚠) ;
  - `Ps2Gs.picture` : l'image affichée est lue dans la copie agrandie ;
  - menu en jeu (Échap, F1, ou Select + Start / palette arrière à la manette) : résolution interne, filtre, plein écran, reprendre, quitter. Le jeu est en pause pendant le menu et ne rattrape pas ce temps ensuite. Les réglages sont écrits dans `display.ini` (`internal_scale = 1..4`). `PS2_RUNNER_SCALE=N` force l'échelle ;
  - rendu CPU : échelle 1 seulement (le menu l'indique).
- **Ce n'est pas de l'émulation :** le moteur graphique natif dessine les mêmes primitives à une autre taille. Le jeu ne voit aucune différence (la mémoire locale garde le résultat du GS).
- **Tests :**
  - `gs-vulkan` : nouvelle vérification de l'échelle 2, sur llvmpipe et sur la RTX 5060 :
    - taille de l'image, blocs 2 × 2 d'une même couleur sur les aplats, contours plus fins ;
    - mémoire locale inchangée ;
    - transfert repris dans l'image agrandie ;
    - retour à l'échelle 1 identique à la mémoire locale ;
  - `window` : lecture et écriture de `internal_scale` ;
  - partie scriptée de 10 000 VBLANK : à l'échelle 1, les images et le son sont identiques au bit près à ceux d'avant ; à l'échelle 2, l'image fait 1 280 × 896, le son ne change pas, et le temps passe de 52 s à 71 s (toujours plus rapide que le temps réel, 167 s).
- **Erreur trouvée par le nouveau test :** la première version décalait la passe agrandie d'un pixel agrandi (un demi-pixel du GS) vers le bas et la droite, par rapport aux pages ré-agrandies. Corrigé dans le vertex shader et le placage des sprites.
- **Limites :** textures et rendu vers texture à la résolution du GS ; menu sans test automatique d'interaction (fenêtre réelle) ; non testé sur un vrai Steam Deck.

## DEC-065 — Bruitages : MODHSYN (ports d'effets) et voix SPU2 réécrits en C

- **Date :** 2026-11-27. **Statut :** acceptée (demande de l'utilisateur : « Yes, the sound effects »).
- **Note :** DEC-064 (résolution interne) a été écrite après celle-ci.
- **Contexte :** la musique (CRI ADX) jouait, mais aucun bruitage. MODSESQ et MODSEIN produisaient leurs enregistrements, que personne ne lisait. MODHSYN (synthétiseur de Sony, sans symboles) et le SPU2 n'avaient pas de version native.
- **Options :**
  - réécrire en C le chemin des effets de MODHSYN et les voix SPU2 dont il se sert : **choisi** ;
  - exécuter MODHSYN ou reproduire le SPU2 registre par registre : écarté (émulation, CLAUDE.md §2) ;
  - remplacer les sons par d'autres : écarté (ressources originales, §9).
- **Décision :**
  - `engine/runtime/ps2_hsyn.{h,c}` : banques Setb lues dans la mémoire IOP, avec contrôle des bornes ; recherche note → échantillon, hauteur, volume, pan et phase, priorité et vol de voix comme MODHSYN (analyse statique, `AMSOUND_PHASE5.md` jalon 5.40) ;
  - voix SPU2 (ADPCM, boucles, ADSR, hauteur, volumes) réécrites d'après psx-spx, mixées à 48 kHz ;
  - AMSOUND, MODSESQ et MODSEIN alimentent ses files ; le tic de 240 Hz les lit ; la sortie PSM de CRI y ajoute les voix, trame pour trame ;
  - seul ce que les 45 banques d'effets du disque utilisent est écrit. Le reste est compté.
- **Ce n'est pas de l'émulation :** aucun code IOP n'est exécuté et aucun registre SPU2 n'est simulé. Le synthétiseur reçoit des notes et produit des échantillons PCM sur l'hôte, à partir des échantillons originaux du jeu.
- **Tests :**
  - `hsyn` (475 vérifications), mutations 44/46 (2 équivalentes) ;
  - `iop` ;
  - partie scriptée jusqu'au combat contre Raditz : 529 notes jouées sans échec, 13 voix au plus, extrait WAV envoyé à l'utilisateur.
- **Limites (ISSUE-093) :**
  - pas de réverbération ;
  - interpolation linéaire au lieu de gaussienne ;
  - LFO, contrôleurs Bx et voix de bruit absents ;
  - `Note2Pitch` supposé valoir 0x1000 au centre ;
  - cœurs mixés séparément ;
  - MIDI (port 15) muet ;
  - niveau relatif musique / effets non comparé à la console.
- **Écoute :** écoute par l'utilisateur le 2026-11-27 (extrait du combat) : « Yes, it's good ». Ce n'est pas une comparaison avec la console.


## DEC-066 — Réverbération des cœurs SPU2 réécrite en C

- **Date :** 2026-11-27. **Statut :** acceptée (demande de l'utilisateur : « Add the reverb »).
- **Contexte :** depuis DEC-065, les bruitages sonnent, mais sans effet. Le jeu demande pourtant la réverbération « Studio Medium » (mode 3, profondeur 0x50a) sur les deux cœurs, et la plupart de ses entrées envoient leurs voix dans l'effet (mix 0x0f).
- **Options :**
  - réécrire en C ce que font `sceSdSetEffectAttr` de LIBSD (analyse statique) et l'unité de réverbération (formule de psx-spx) : **choisi** ;
  - exécuter LIBSD ou reproduire les registres du SPU2 : écarté (émulation, CLAUDE.md §2) ;
  - une réverbération générique de l'hôte : écartée (son différent de l'original, §9).
- **Décision :**
  - `ps2_hsyn_set_reverb` (appelée par la fonction 0x22 d'AMSOUND) choisit le preset et la taille de zone des tables de LIBSD, efface la zone sur le bit 0x100 et prend la profondeur comme EVOL ;
  - chaque cœur a sa réverbération, à 24 kHz ⚠, nourrie par les voix VMIXEL / VMIXER (bits 2-3 de l'entrée, comme MODHSYN), rééchantillonnée par le filtre de psx-spx ; la sortie s'ajoute au mélange du cœur ;
  - zone de travail privée, pas écrite dans la mémoire SPU2 native ⚠ ; flux PSM (AutoDMA) hors réverbération ⚠ (MMIX non vérifié).
- **Ce n'est pas de l'émulation :** aucun code IOP n'est exécuté, aucun registre SPU2 n'est simulé. L'effet est un traitement PCM de l'hôte qui suit les paramètres du jeu.
- **Tests :** `hsyn` (884 vérifications), mutations 31/32 (1 équivalente) ; partie scriptée jusqu'au combat : déroulement inchangé, réverbération à environ −27 dB du mélange pendant le combat, ce qu'implique EVOL = 0x50a (`AMSOUND_PHASE5.md`, jalon 5.41).
- **Limites (ISSUE-093) :** fréquence de 24 kHz et gain de sortie supposés ; modes 7-8 sans délai ni retour ; MMIX non appliqué ; défaut de vIIR = −0x8000 et ATTR bit 7 non reproduits.
- **Écoute :** écoute par l'utilisateur le 2026-11-27 (extraits du combat, avec et sans) : « Oui, c'est bon ». Ce n'est pas une comparaison avec la console.

## DEC-067 — Paquet Linux pour les distributions plus anciennes, en .tar.gz, .deb et .rpm

- **Date :** 2026-11-27. **Statut :** acceptée (demandes de l'utilisateur : SDL3 doit-il être installé ? Des joueurs ont des systèmes plus anciens, par exemple Ubuntu 21 ; « un build du launcher en .deb, en tout format »).
- **Constat** (paquet DEC-063 de la CI, construit sur Debian 13) :
  - il exigeait glibc 2.38 et libstdc++ GLIBCXX 3.4.31 (GCC 13) : il ne démarrait pas sur Ubuntu 21.04 (glibc 2.33) ni 22.04 (2.35) ;
  - le SDL3 de Debian était lié en dur à pipewire, sndio, libdecor et XScrnSaver : absents de beaucoup de systèmes ;
  - `vkCmdBeginRendering` était lié directement : il fallait un chargeur Vulkan 1.3.
- **SDL3 :** nécessaire (fenêtre, son, manettes, lanceur), mais déjà fourni dans le dossier `lib/` du paquet. Rien n'est à installer par le joueur.
- **Options :**
  - construire sur une base ancienne et tout fournir dans le paquet : **choisi** ;
  - installer SDL3 ou d'autres paquets au lancement : écarté (droits administrateur, SDL3 absent des dépôts des anciennes versions, et la règle du projet : ne rien télécharger ni installer au lancement) ;
  - Flatpak : écarté pour l'instant (dépôt et runtime à maintenir).
- **Décision :**
  - CI : construction dans `ubuntu:20.04` (glibc 2.31) avec GCC 13 (PPA `ubuntu-toolchain-r/test` ; le code demande GCC 11 au moins) ; CMake par pip (version épinglée) ; en-têtes Vulkan 1.3 (`Vulkan-Headers` à une étiquette fixe) ; le chargeur Vulkan reste celui du système ;
  - SDL3 compilé depuis sa source officielle (version et sha256 épinglés), ses bibliothèques X11, Wayland et son ouvertes à l'exécution seulement ;
  - option CMake `PS2_STATIC_CXX_RUNTIME` : libstdc++ et libgcc liées dans les programmes ;
  - commandes Vulkan 1.3 prises sur le périphérique (`vkGetDeviceProcAddr`). Le GPU doit toujours offrir Vulkan 1.3 ; sinon le jeu passe au rendu CPU (plus lent, ISSUE-086) ;
  - `package_steamdeck.py --deb --rpm` : même dossier installé dans `/opt/dbz-budokai-native`, commande `dbz-budokai-native`, entrée de menu. Le .deb dépend de `libc6 (>= 2.31)` et recommande `libvulkan1` ;
  - Zig téléchargé et vérifié (minisign) dans un travail séparé de la CI ;
  - glslang 15.0.0 compilé dans la CI (celui d'Ubuntu 20.04, de 2019, n'a pas `--quiet`).
- **Non couvert :**
  - Windows : traité par DEC-068 ;
  - AppImage et Flatpak : pas faits ; le .tar.gz couvre les autres distributions ;
  - aucun essai sur une vraie Ubuntu 21.04 : seule la version glibc mesurée (≤ 2.31) et l'installation du .deb dans `ubuntu:20.04` sont vérifiées ⚠.

## DEC-068 — Paquet Windows : un seul programme à lancer, avec ses bibliothèques

- **Date :** 2026-11-27. **Statut :** acceptée (demande de l'utilisateur : sous Windows, la CI publiait tous les .exe de test ; il veut un seul lanceur à double-cliquer, qui apporte les bibliothèques nécessaires, recompile le jeu puis le lance, comme sous Linux ; les programmes de test sont réservés aux développeurs).
- **Constat :**
  - le lanceur (DEC-063) et `ps2-game` n'étaient construits que sous Linux ;
  - `ps2-game` charge le jeu par `dlopen`, et `game.so` laisse les fonctions du moteur (56 fonctions, aucune donnée) non résolues jusqu'au chargement ;
  - une DLL Windows ne peut pas laisser de symbole non résolu.
- **Options pour la DLL du jeu :**
  - lier `game.dll` à une bibliothèque d'import de `ps2-game.exe` : **choisi** (le code généré ne change pas) ;
  - passer au jeu une table de pointeurs vers le moteur : écarté (change tout le code généré et chaque appel au moteur).
- **Décision :**
  - `ps2-game.exe` exporte ses symboles (`--export-all-symbols`) et écrit `ps2-game.dll.a`. Le lanceur lie `game.dll` (Zig fourni, `zig cc -shared … ps2-game.dll.a`). `ps2-game` la charge avec `LoadLibraryExW`, chemin UTF-8 converti ;
  - code généré : `PS2_EXPORT` = `__declspec(dllexport)` sous Windows (sans effet sous Linux) ;
  - lanceur :
    - noms `.exe` et `game.dll` ;
    - chemins écrits avec `/` (Win32 les accepte), racines `C:/` ;
    - sélecteur : lecteurs C: à Z: (touche Y / Tab) ;
    - pas de fenêtre console ;
  - manifeste UTF-8 (`activeCodePage`, Windows 10 1903 et plus récent) dans les programmes Windows : argv, `fopen` et `getenv` reçoivent les chemins UTF-8, par exemple un nom d'utilisateur avec accent ;
  - `scripts/package_windows.py` construit le paquet :
    - `Lancer.exe`, avec ses DLL ;
    - `bin/` : `ps2-game.exe`, `ps2-recomp.exe`, `ps2-vurecomp.exe`, `ps2-game.dll.a` et leurs DLL ;
    - les en-têtes ;
    - Zig officiel pour Windows, vérifié par minisign ;
    - le tout en .zip ;
  - DLL fournies :
    - trouvées par `objdump` (récursif) et copiées du préfixe MSYS2 : SDL3, le chargeur Vulkan, l'exécution MinGW ;
    - les DLL du système restent hors du paquet. Le pilote GPU vient du système ; sans Vulkan, le jeu passe au rendu CPU ;
  - CI :
    - travail `windows-package` : il construit seulement les programmes du joueur, puis lance `Lancer.exe --check-toolchain`. L'essai se fait depuis un dossier « Jeux é », avec le seul PATH du système : il échoue s'il manque une DLL ou si la page de code n'est pas 65001 ;
    - les travaux de construction ne publient plus les programmes de test : seuls les deux paquets sont des artefacts.
- **Vérification (CI, 2026-11-27) :** paquet de 92 Mo ; DLL fournies : SDL3, libiconv, libwinpthread, et le chargeur Vulkan dans `bin/` ; `--check-toolchain` réussi depuis « Jeux é » : Zig fourni, page de code 65001, `game.dll` chargée. Paquet Linux : glibc ≤ 2.31, .deb installé dans `ubuntu:20.04`.
- **Non couvert :**
  - pas d'essai du jeu complet sur un vrai PC Windows ⚠ ; (ISSUE-094)
  - x86 32 bits et ARM64 : construits, pas empaquetés ;
  - pas d'installateur (.msi / .exe) : le .zip s'extrait et se lance ;
  - macOS : pas de paquet (pas de Vulkan natif ; il faudrait MoltenVK, non étudié).

## DEC-069 — Résolution du jeu automatique, taille de fenêtre dans le menu, textures agrandies, toutes les manettes

- **Date :** 2026-11-27. **Statut :** acceptée (demandes de l'utilisateur : « si la fenêtre fait 1080p, la résolution du jeu elle-même […] fasse 1080p. En gros, faire un upscale de tout » ; « rajouter une option dans les paramètres qui existent déjà pour […] la résolution du jeu et la résolution […] de la fenêtre », en plein écran aussi ; « la détection de toutes les sortes de manettes […] Xbox, PS2, PS3, PS1, PS4, PS5 avec palette, et Switch […] même les manettes GameCube »).
- **Résolution du jeu automatique :**
  - nouveau réglage `internal_scale = auto` (valeur par défaut ; 1 à 4 restent possibles). Le moteur prend le plus petit N de 1 à 4 tel que N × hauteur de l'image du GS ≥ hauteur de la zone 4:3 de la fenêtre. Exemple : fenêtre ou plein écran 1080p → 3x (1 920 × 1 344, ramené à 1 440 × 1 080) ;
  - recalculé quand la fenêtre change de taille ou passe en plein écran ;
  - quand l'image est plus grande que sa zone, elle est réduite avec un filtre bilinéaire, quel que soit le filtre choisi (le filtre « net » donnerait des lignes manquantes).
- **Menu en jeu (Échap / F1 / Select + Start) :** Résolution du jeu (auto, 1x à 4x), Taille de la fenêtre (640 × 480 … 3 840 × 2 160, limitée à la taille du bureau), Plein écran, Filtre, Reprendre, Quitter. Tout est écrit dans `display.ini`. Une taille de fenêtre changée à la souris est gardée aussi.
- **Textures agrandies (rendu vers texture) :** DEC-064 laissait les textures à la résolution du GS. Les effets qui relisent l'image du jeu (lueurs, flous, traînées autour des personnages) apparaissaient en gros blocs à 3x.
  - Quand une primitive lit comme texture un tampon affiché (CT32 / CT24, même largeur, aligné sur une page, sans REGION_REPEAT), la passe agrandie lit une copie de l'image agrandie au lieu de la mémoire locale ;
  - la texture peut dépasser le tampon : le jeu déclare 1 024 × 256 sur son tampon de 640 pixels (tailles en puissances de 2). Les texels hors du tampon sont lus dans la mémoire locale. La première version exigeait une texture entièrement dans le tampon : le jeu n'en profitait jamais (0 groupe sur 21 000 VBLANK). Le relevé des 102 groupes concernés a montré la cause ;
  - seules les lignes affichées comptent comme le tampon (224 lignes ici). L'image agrandie couvre 512 lignes ; en dessous se trouvent d'autres données : l'autre tampon, le Z, des textures d'effets. Sans cette limite, 3 958 groupes lisaient ces zones, recopiées en basse résolution à chaque fois : 78 183 pages rafraîchies et 467 s au lieu de 268 s, sans vrai détail en plus ;
  - la mémoire locale ne change pas : le jeu voit toujours le résultat du GS ;
  - une seule source agrandie par groupe de primitives (sinon : lecture de la mémoire locale, comme avant) ;
  - **résultat dans le jeu (honnêteté) :** jusqu'au combat contre Raditz, 102 groupes seulement lisent un tampon affiché. Les images 3x relevées toutes les 500 VBLANK sont identiques à celles d'avant. Les flous en blocs autour des personnages et du décor ne viennent donc pas de ce chemin. Le jeu envoie depuis l'EE environ 35 700 qwords d'image par trame (≈ une image 640 × 224 en 32 bits) : l'effet est vraisemblablement fabriqué hors du GS, à la résolution de la console ⚠ (hypothèse, non tracée). L'agrandir demanderait de traiter cet envoi : pas fait.
- **Manettes :**
  - SDL3 reconnaît déjà Xbox 360 / One / Series, DualShock 3 / 4, DualSense (Edge compris), Switch Pro et Joy-Con, et les adaptateurs GameCube (pilotes HIDAPI) ;
  - toutes les manettes branchées sont ouvertes (8 au plus) ; le jeu suit la dernière utilisée (bouton appuyé ou stick poussé franchement), qui reçoit aussi les vibrations ;
  - base SDL_GameControllerDB (licence zlib, commit `01af257a`, sha256 vérifié par la CI) fournie dans les paquets (`bin/gamecontrollerdb.txt`) : manettes USB génériques, adaptateurs PS1 / PS2 vers USB. Le joueur peut ajouter les siennes dans `<données>/gamecontrollerdb.txt` (lu après) ;
  - manette encore inconnue (type « inconnu » ou « manette », au moins 4 boutons) : disposition des adaptateurs PlayStation supposée (boutons 0 à 11 : triangle, rond, croix, carré, L2, R2, L1, R1, Select, Start, L3, R3 ; chapeau = croix directionnelle ; axes par paires). Volants et joysticks de vol sont laissés de côté.
- **Ce n'est pas de l'émulation :** le moteur natif dessine les mêmes primitives plus grandes et lit une manette PC ; rien du matériel PS2 n'est reproduit.
- **Tests :**
  - `window` : valeurs `auto`, calcul de l'échelle automatique, liste des tailles de fenêtre ;
  - `live` : menu piloté par script (changements d'échelle après chaque touche, `display.ini` écrit) ;
  - `gs-vulkan` (llvmpipe et RTX 5060, 0 message de validation) : tampon affiché relu comme texture à 2x, avec une texture plus large que le tampon ; copie du GS identique à la source, copie agrandie identique aux pixels agrandis de la source, texels hors du tampon lus dans la mémoire locale ; mutations 4/4 détectées ;
  - partie scriptée jusqu'au combat contre Raditz (21 000 VBLANK, RTX 5060, sans fenêtre) : à l'échelle 1, images et son identiques au bit près à ceux de da175c0 ; à l'échelle 3, son identique, image 1 920 × 1 344, 255 s (temps réel : 350 s) ;
  - `input` : disposition supposée ; `host-input` : deux manettes virtuelles (la dernière utilisée pilote le jeu et vibre), manette inconnue avec la disposition supposée, fichier de correspondances chargé (mutation détectée).
- **Limites :**
  - textures lues dans un tampon non affiché, envoyées par l'EE, ou dans plusieurs sources par groupe : toujours à la résolution du GS. Les flous du combat restent en blocs à 3x ⚠ ;
  - disposition supposée : juste pour la plupart des adaptateurs PlayStation, pas forcément pour d'autres manettes inconnues ⚠ ; pas d'écran de remappage ;
  - une seule manette pour le port 0 ; deux joueurs (port 1) : pas faits ;
  - aucun essai avec une vraie manette Switch, GameCube ou PS1 / PS2 sur adaptateur ⚠.

## DEC-070 — Jouabilité : images qui sautent, latence, rendu en haute résolution, sauvegardes protégées

- **Date :** 2026-11-27. **Statut :** acceptée (demandes de l'utilisateur : « l'input lag que l'on a avec les manettes », « par moment on voit les images monter et descendre », « la musique qui saute maintenant », « quand on change de launcher ça ne corrompt pas la sauvegarde, et pareil quand on enlève et remet la save », « pas de sous-menu avec Start », « jouable avec n'importe quelle résolution, sans freeze »).
- **Mesures avant (combat contre Raditz, 21 000 VBLANK en temps réel, RTX 5060, fenêtre hors écran) :**
  - 1x : 42 images en retard, 2 resynchronisations, 71 coupures du son ;
  - 3x (choix automatique en 1080p depuis DEC-069) : 4 200 images en retard, 39 resynchronisations (sauts d'image et de musique), 112 coupures. C'est la cause de « la musique qui saute maintenant ».
- **Images qui montent et descendent :**
  - le jeu dessine chaque trame décalée d'une demi-ligne (OFY + 8 une trame sur deux). DEC-057 compensait selon la trame *affichée*. Quand une image sert pour deux trames (jeu en retard, scènes lourdes), elle était montrée à deux hauteurs : saut d'une ligne (3 pixels à 3x) ;
  - désormais, le GS retient pour chaque tampon le décalage avec lequel il a été dessiné (`Ps2Gs.fb_half`), et c'est lui qui décide. Mesure : 20 000 images sur 20 003 sont dessinées pour leur trame ; les 3 autres sautaient.
- **Rendu en haute résolution sans à-coups :**
  - l'image (10 Mo à 3x) change de main sans copie entre le fil GS, le fil du jeu et la fenêtre (échange de tampons au lieu de deux `memcpy`) ; conversion par mots de 32 bits ;
  - l'attente de cadence se fait hors du verrou du fil GS, puis la fenêtre prend l'image la plus récente : quand le GS a fini à temps, l'image de la VBLANK en cours est montrée au lieu de la précédente (une image de latence en moins) ;
  - résolution « auto » adaptative : si plus de 5 % des 120 dernières images ont plus de 2 ms de retard, l'échelle automatique baisse d'un cran (sans remonter seule, pour éviter les oscillations ; un nouveau choix dans le menu ou une autre taille de fenêtre repart de 4x). Le menu affiche « limité pour garder 60 images/s ».
- **Menu :** il ne s'ouvre plus avec Select + Start ni avec les palettes (elles appartiennent au jeu), mais avec le bouton central de la manette (PS / Xbox / Home), Échap ou F1.
- **Sauvegardes :**
  - écriture : fichier temporaire vidé sur le disque (`fsync` / `_commit`), carte précédente gardée en `card0.ps2.bak`, remplacement par `MoveFileEx` sous Windows (avant : suppression puis renommage, une coupure au mauvais moment perdait la carte) ;
  - lecture : sans `card0.ps2`, le `.tmp` complet ou le `.bak` est repris au lieu de créer une carte vide. Un `card0.ps2` abîmé (taille fausse) est mis de côté en `.bad` et le `.bak` est utilisé ;
  - pendant le jeu, `card0.ps2` est surveillé chaque seconde (taille, date, identité du fichier). Retiré : la carte est retirée du port 0. Remis ou remplacé (8 Mo, stable une seconde) : il est inséré comme une nouvelle carte, que le jeu relit comme sur la console. Une sauvegarde du jeu qui écraserait un fichier changé par quelqu'un d'autre va dans `card0-<date>.ps2` : rien n'est perdu ;
  - un seul jeu à la fois par dossier de cartes (`cards.lock`, verrou du système). Un second lancement s'arrête (code 7) et le lanceur affiche « Le jeu est déjà lancé ». Le lanceur ne touche jamais au dossier `save`.
- **Tests :**
  - `gs` : décalage choisi par le dessin, pour les deux trames et les deux décalages ; mutation détectée ;
  - `mcard` : `.bak` gardé, reprise depuis `.tmp` et depuis `.bak`, fichier abîmé mis en `.bad`, empreintes, verrou refusé à un autre processus (`fork`) ; mutations 4/4 détectées ;
  - `live` : échange de tampons sans copie, image gardée sans nouvelle image, noir sans image ;
  - jeu (21 000 VBLANK) : en 1x sans cadence, images et son identiques au bit près à ceux d'avant ;
  - jeu en temps réel, fenêtre 1440 × 1080, échelle auto (reste à 3x) : 271 images en retard au lieu de 4 200, 2 resynchronisations (au démarrage, images 0 à 7, création de la fenêtre) au lieu de 39 ;
  - jeu : `card0.ps2` retiré puis remis pendant la partie → « retirée » puis « insérée comme nouvelle carte » ; second jeu sur le même dossier → refusé (code 7), le premier continue.
- **Son :** les coupures comptées dans ces mesures (70, une toutes les 5 s, aussi en 1x) viennent du pilote audio « dummy » de SDL utilisé pour mesurer, qui consomme 1,6 % trop vite (attente de 21 ms au lieu de 21,33). Le jeu produit 47 981 échantillons par seconde de temps réel (48 000 attendus, 0,04 %). Nouveau compteur `gaps` : coupures alors que le jeu envoyait du son. Pas de mesure avec une vraie carte son ici ⚠.
- **Limites :**
  - mesures avec la fenêtre hors écran de SDL (présentation logicielle) : le PC de l'utilisateur, avec son GPU, doit faire mieux, non vérifié ⚠ ;
  - la latence restante des manettes n'est pas mesurée de bout en bout (pas de capteur) : une image de moins quand le GS suit, l'échantillonnage était déjà fait juste après l'attente ;
  - l'échelle auto ne remonte pas seule pendant une partie ;
  - carte remplacée pendant que le jeu y écrit : la vérification attend que le fichier soit fermé par le jeu.

## DEC-071 — Bruitages des cinématiques : port MIDI de MODHSYN et banques Prog en natif

- **Date :** 2026-11-27. **Statut :** Testé (tests unitaires, mutations 39/39, partie scriptée jusqu'au combat contre Raditz) ; écoute de l'utilisateur à faire.
- **Contexte :** l'utilisateur signale des bruitages absents dans les cinématiques (ISSUE-095). Le jeu les joue en MIDI : 119 séquences et 119 banques d'instruments « Prog » sur le disque. MODMIDI était natif (DEC-054), mais sa sortie n'allait à aucun synthétiseur : le port 15 de MODHSYN n'était pas écrit (ISSUE-093).
- **Décision :** réécrire en C, par analyse statique de MODHSYN.IRX, le chemin MIDI que le jeu utilise vraiment : flux, notes, programmes, pitch bend, contrôleurs 7, 10, 11, 64, 120, 121, 123. Ajouter `sceSdNote2Pitch` de LIBSD, avec ses deux tables lues dans LIBSD.IRX. Aucun module IOP n'est exécuté. Les fonctions inutilisées par le jeu (LFO, portamento, NRPN, suivis, fondus) sont comptées, pas écrites (règle « reconstruire ce que le jeu utilise »). Détails : AMSOUND_PHASE5.md, jalon 5.42.
- **Alternatives écartées :**
  - réécrire tout le synthétiseur MIDI de MODHSYN : plusieurs milliers d'instructions pour des fonctions dont le relevé des 119 banques montre qu'aucune n'est utilisée ;
  - remplacer les bruitages par d'autres sons : interdit (ressources originales).
- **Conséquences :**
  - les cinématiques ont leurs bruitages (16 notes jusqu'au combat contre Raditz) ;
  - le niveau relatif à la musique n'est pas comparé à la console ⚠ ;
  - quelques saturations quand bruitages, musique et voix s'additionnent (0,03 % des échantillons du passage).

## DEC-072 — Onglet Manette du lanceur, ordre des primitives en haute résolution, baisse d'échelle manuelle

- **Date :** 2026-11-27. **Statut :** Implémenté et testé (tests `host-input`, `launcher`, suite complète) ; non vérifié sur le PC de l'utilisateur ⚠.
- **Contexte :** l'utilisateur signale des défauts de textures en 1x, 2x et 3x, du son qui saute en 4x, et demande de choisir la manette dans le lanceur plutôt que dans le jeu, pour que le jeu la reconnaisse dès le départ.
- **Décisions :**
  - **Onglet Manette** du lanceur : liste des manettes branchées (et des joysticks de type inconnu), `[x]` sur celle choisie, « <- bouton » pendant une seconde quand on appuie sur une touche de cette manette (pour reconnaître la sienne). La manette choisie est enregistrée par son GUID SDL (`pad=`, `pad_name=` dans `launcher.ini`) et passée au jeu par `PS2_RUNNER_PAD`. Le jeu l'active dès le départ et ne passe plus à une autre manette quand on en touche une autre. Choisie mais absente : comportement d'avant (la dernière manette utilisée).
  - **Ordre des primitives en haute résolution sans interlock de pixels** (GPU AMD, entre autres) : la passe agrandie échantillonne en x / N. Une primitive couvre donc aussi des échantillons entre `floor(min)` et son premier pixel GS `ceil(min)`. La boîte qui sert à séparer les primitives qui se chevauchent commence désormais à `floor(min)` quand l'échelle dépasse 1. Avant, deux primitives partageant un bord pouvaient être dessinées sans ordre à cet endroit. `PS2_VK_NO_INTERLOCK=1` force ce chemin sur un GPU qui a l'interlock, pour les tests.
  - **Échelle manuelle qui baisse aussi :** si deux fenêtres de 120 images ont plus de 10 % d'images en retard (2 à 50 ms), une échelle choisie à la main (pas seulement « auto ») baisse d'un cran. Le menu affiche « Nx, ramené à Mx pour garder 60 images/s ». C'est la cause probable du son qui saute en 4x : le GPU ne suit pas, le jeu prend du retard, la sortie audio manque d'échantillons.
- **Constat (pas une erreur du moteur) :** le décor des combats est dessiné avec des textures 8 bits de 128 × 512, filtrées en bilinéaire par le jeu, avec des découpes par l'alpha. En haute résolution, leurs bords en escalier et leur flou viennent de ces textures d'origine, pas du rendu. Le remède est un pack de textures (DEC-073).
- **Non résolu ⚠ :** les traînées en bas de l'image pendant un flou et sur l'image de Krillin, vues par l'utilisateur, ne se reproduisent pas dans la partie scriptée (1x : chemins avec et sans interlock identiques). Il faut savoir où elles apparaissent.
- **Limites :** pas de mesure du son en 4x sur une vraie carte son ; la baisse automatique n'a pas été vérifiée en direct sur un GPU qui ne suit pas ⚠.

## DEC-073 — Packs de textures de la communauté (onglet Mods du lanceur)

- **Date :** 2026-11-27. **Statut :** Implémenté et testé (tests `pack-formats`, `texpack`, `launcher`, homebrew Vulkan, partie scriptée avec export puis avec un pack) ; aucun pack réel de la communauté essayé ⚠.
- **Contexte :** l'utilisateur veut garder les images d'origine par défaut et pouvoir charger des textures faites par la communauté, choisies dans un onglet Mods du lanceur (un .zip).
- **Format :**
  - **Nom d'une texture :** 16 chiffres hexadécimaux en minuscules, FNV-1a 64 bits de la texture telle que le GS la lit, décodée en RGBA (CLUT et TEXA appliqués). On hache d'abord la largeur et la hauteur (2^TW, 2^TH, deux entiers 16 bits petit-boutistes), puis les texels ligne par ligne (R G B A, alpha à l'échelle du GS, 0x80 = opaque). La même image a le même nom où que le jeu la place en mémoire ; une autre palette donne une autre texture.
  - **Pack :** un .zip dont chaque entrée `<nom>.png` (dans n'importe quel dossier) remplace la texture de ce nom. Le PNG peut être plus grand que l'original. Son alpha suit l'échelle habituelle 0..255 : l'import fait `(a + 1) / 2`, l'export double l'alpha (0x80 et plus → 255).
  - **Export :** chaque texture utilisée dans au moins 3 images est écrite une fois dans `<données>/textures/<nom>.png`, pour fabriquer des packs. Le seuil de 3 images évite d'écrire une image recopiée dans une texture à chaque image (film) : c'est une heuristique ⚠.
- **Lecture sans bibliothèque externe :** DEFLATE (`formats/ps2_inflate`), PNG (`formats/ps2_png` : profondeur 8, ou 1/2/4 en gris et palette ; tous les types de couleur ; tRNS ; pas d'Adam7 ; 8192 × 8192 au plus ; CRC vérifiés) et ZIP (`formats/ps2_zip` : méthodes 0 et 8, CRC vérifié ; ZIP64, multi-disques et chiffrement refusés). Un pack est un fichier venu d'ailleurs : tout est borné et testé sur des fichiers tronqués et abîmés sous AddressSanitizer. Une entrée illisible garde la texture d'origine (signalée 8 fois au plus). Ajouter zlib et libpng aurait ajouté deux dépendances à construire sous Windows et Linux pour 1 000 lignes.
- **Rendu (Vulkan) :**
  - chaque primitive texturée reçoit le nom de sa texture. Le nom est gardé, par contenu de TEX0 / TEXA / CLUT, tant qu'aucune page de mémoire locale qu'elle lit ne change : transfert depuis l'hôte ou copie locale (nouveau crochet `Ps2Gs.changed`), ou dessin (flush) ;
  - les textures lues dans des pages dessinées par le rendu (cibles de rendu : effets, copies de l'image) changent à chaque image : elles ne sont ni nommées ni remplacées ;
  - un remplacement est chargé une fois, dans un tampon de stockage (liaison 6, 256 Mio au plus). Le shader l'échantillonne avec sa propre taille, en bilinéaire quand il est plus grand que l'original ou que le jeu filtre. Les modes CLAMP sont respectés ; REGION_REPEAT garde l'original ;
  - le remplacement est dessiné aussi à la résolution du GS : la mémoire locale contient l'image remplacée, et les effets qui la relisent la voient ;
  - le rendu CPU garde les originaux.
- **Lanceur :** onglet Mods. On y trouve les textures originales (par défaut), les packs copiés dans `<données>/mods/`, et « Ajouter un pack (.zip)… » (navigateur de fichiers, boîte de dialogue du bureau, ou .zip glissé sur la fenêtre). Le .zip est vérifié avant d'être copié. X retire la copie du lanceur. Une option active l'export. « Jouer » passe `PS2_RUNNER_TEXTURE_PACK` et `PS2_RUNNER_TEXTURE_EXPORT` au jeu.
- **Alternatives écartées :**
  - nom par adresse en mémoire (TBP) : le jeu réutilise les mêmes adresses pour d'autres images ;
  - hachage du contenu brut sans la CLUT : deux palettes donneraient le même nom ;
  - noms compatibles avec ceux d'autres outils : leur calcul n'est pas documenté publiquement, et le lire dans leur code demanderait une autorisation (DEC-006).
- **Limites :**
  - un PNG chargé la première fois peut provoquer un à-coup (lecture et décodage sur le fil du rendu) ;
  - l'export écrit des PNG non compressés (blocs « stored »), donc gros ;
  - les textures en mipmap ne sont remplacées qu'au niveau 0 (comme le rendu actuel).
  - le nom couvre toute la texture 2^TW × 2^TH. Quand le jeu déclare une texture plus grande que la zone qu'il lit (vu : fond de menu 1 024 × 512 dont le bas est une autre partie de la mémoire), le nom dépend aussi de ce qui se trouve à côté. Il peut alors changer d'une scène à l'autre, et la texture ne peut pas être remplacée de façon fiable ⚠. Piste : nommer la zone réellement lue (UV et CLAMP) — fait pour les sprites par DEC-078 ;
  - les textures exportées sont celles du jeu de l'utilisateur : elles restent sur sa machine et ne vont jamais dans le dépôt.
- **Mesure (partie scriptée jusqu'au combat contre Raditz, 18 500 VBLANK, RTX 5060) :**
  - export : 214 textures écrites (visages, tenues, décors, nuages) ;
  - pack fabriqué à partir de cet export (chaque texture doublée et teintée en bleu) : 214 remplacements chargés, 70 millions de primitives dessinées avec eux, décor et personnages remplacés à l'écran ;
  - le HUD et les portraits sont restés d'origine : leurs textures n'ont pas été exportées ou ont changé de nom (voir la limite ci-dessus) ⚠ ;
  - durée : 115 s sans pack. Une première version décodait la texture à chaque nouvel envoi par le jeu (171 679 fois), même inchangée : 230 s. Désormais, les mots de chaque page de mémoire sont hachés une fois par changement de la page, et le nom est retrouvé sans décodage quand le contenu a déjà été vu : 7 375 décodages, 126 s, image identique au bit près.

## DEC-074 — Plus de rendu agrandi pour les joueurs : résolution console, image mise à l'échelle de l'écran

- **Date :** 2026-11-27. **Statut :** Remplacée en partie par DEC-077 (la résolution 3D revient, choisie dans le menu du jeu). Implémenté et testé (tests `live` et `window`, suite complète ; partie avec un ancien `internal_scale = 3` : image de 640 × 448).
- **Contexte :** l'utilisateur ne veut plus du rendu agrandi (DEC-064, DEC-069). Les effets fabriqués à la résolution de la console y sont agrandis et mélangés à la 3D plus fine, ce qui donne des défauts de textures. Il veut le jeu avec ses textures d'origine, sans aucun agrandissement automatique. L'amélioration des textures viendra de packs faits par les joueurs (DEC-073).
- **Décision :**
  - le jeu est toujours dessiné à la résolution de la console ;
  - le menu du moteur n'a plus l'entrée « Résolution du jeu ». « Résolution » y désigne la taille de l'image à l'écran (taille de la fenêtre ; en plein écran, celle de l'écran), avec le filtre choisi ;
  - le réglage `internal_scale` de `display.ini` est ignoré ;
  - le code du rendu agrandi reste, testé (`gs-vulkan`), pour les tests seulement (`PS2_RUNNER_SCALE=N`). Le retirer n'apporterait rien aux joueurs et ferait perdre ses tests.
- **Conséquences :**
  - les défauts propres au rendu agrandi disparaissent (ISSUE-097 pour sa part haute résolution) ;
  - les arêtes 3D ont la finesse de la console ;
  - ISSUE-098 (son qui saute en 4x) devient sans objet.

## DEC-075 — Plus de menu par-dessus l'image : plein écran avec F11

- **Date :** 2026-11-27. **Statut :** Implémenté et testé (test `live` : Échap ne met plus le jeu en pause, F11 passe en plein écran et l'écrit dans `display.ini` ; suite complète).
- **Contexte :** depuis DEC-074, le menu du moteur ne servait plus qu'à la taille de la fenêtre, au plein écran, au filtre et à quitter. L'utilisateur demande de le retirer et de garder le plein écran sur une touche.
- **Décision :**
  - le menu (DEC-064, DEC-070) est retiré, avec ses entrées : Échap, F1 et le bouton central de la manette ne font plus rien ;
  - F11 ou Alt+Entrée basculent le plein écran ;
  - la fenêtre se redimensionne à la souris ;
  - on quitte en fermant la fenêtre ;
  - plein écran et taille de fenêtre sont écrits dans `display.ini` quand ils changent (vérifié toutes les 30 images) ;
  - le filtre se règle dans `display.ini` (par défaut « sharp » depuis le lanceur).
- **Suite prévue :** les réglages graphiques demandés par l'utilisateur (résolution d'affichage, 16:9, FPS) iront dans un sous-menu « Graphismes » du menu Options du jeu, à greffer par analyse de son code (DEC-076).

## DEC-076 — Greffes natives : entrée « グラフィクス » dans le menu 画面設定 du jeu

- **Date :** 2026-11-27. **Statut :** Testé (partie scriptée, hors ligne ; pas encore essayé par l'utilisateur dans une vraie fenêtre). Le menu à quatre lignes et l'écran グラフィクス sont implémentés.
- **Contexte :** l'utilisateur veut ses réglages graphiques (résolution d'affichage, 16:9, FPS) dans le menu Options japonais du jeu. Il a choisi des libellés recomposés avec les glyphes du jeu, complétés par des chiffres dessinés par nous.
- **Constats (analyse statique de SLPS_251.74) :**
  - les libellés et les textes d'aide sont des images : aucune chaîne en mémoire ;
  - les libellés du menu Options sont dans une archive `#AMT` de 70 textures (entrée 1697 de `DATA_JP.AFS`), gardée telle quelle en RAM (pointeur en 0x5e3834) ;
  - chaque texture est son propre transfert GS : 2 quadwords d'en-tête, puis des pixels 4 bits qui sont une couverture de 0 à 15, avec une palette grise ;
  - le sous-menu 画面設定 est la tâche « OPTION MAIN » :
    - préparation en 0x201e90, gestionnaire par image en 0x201fd0 ;
    - curseur en 0x5e3860, trois lignes codées en dur (`slti 3`) ;
    - Rond 0x2000 valide, Croix 0x4000 revient, haut 0x10, bas 0x40 ;
  - chaque ligne utilise :
    - deux sprites (2i+5, 2i+6) du moteur 2D du jeu (0x2077f0) ;
    - l'entrée 0x71+i de la mise en page 0x4d ;
    - la texture 0x11+i de l'archive (EXIT : 0xb).
  - Les textures ne sont envoyées au GS qu'à la création d'un sprite qui les utilise ; changer la RAM ensuite ne change pas l'image.
- **Décision :**
  - **mécanisme générique** `ps2_override_table` (runtime) : copie de la table adresse → fonction, où certaines adresses pointent vers du code C du moteur, plus `ps2_guest_call` pour appeler une fonction du jeu depuis ce code. Ne passe que par les appels via la table (pointeurs de fonctions, ici les fonctions de tâche du jeu) ; un appel direct à l'intérieur du module recompilé n'est pas détourné. C'est de la réimplémentation native, pas de l'émulation : rien n'est interprété ;
  - **code propre au jeu** dans `games/dbz_budokai/dbz_graft.c`, installé par `ps2-game` seulement si dix plages de code du jeu ont exactement l'empreinte FNV-1a mesurée (sinon le jeu tourne sans greffe ; `PS2_RUNNER_NO_GRAFTS=1` la désactive) ;
  - **gestionnaire natif** du sous-menu : quatre lignes, 明度調整, レイアウト変更, グラフィクス et EXIT. Les sons, animations, textes d'aide et changements d'écran sont ceux du jeu, appelés avec les mêmes arguments que son code ;
  - **quatrième ligne** : la mise en page n'en prévoit pas, sa position est fixée par l'appel de position du jeu (0x1f8ed0) à une valeur mesurée sur l'image ⚠ ;
  - **libellé « グラフィクス »** : composé à l'exécution à partir des pixels de l'archive déjà en RAM, sans rien stocker du jeu dans le dépôt :
    - グ = ク (簡易セレクト) + le dakuten de ゲ ;
    - ラ vient de コントローラ設定 ;
    - フ = プ (ゲームオプション) sans son rond ;
    - ィ = イ (レイアウト変更) réduit à 70 % ;
    - ク et ス (スピーカー) sont repris tels quels ;
    - « グラフィック » est impossible : ッ n'existe dans aucune police du jeu ;
  - **texture prêtée** : le libellé est écrit dans les pixels de la texture 15 (ゲームデータセーブ, affichée seulement par l'écran セーブ・ロード) avant la création du sprite, puis les pixels d'origine sont remis à la sortie du sous-menu (vérifié : l'écran セーブ・ロード affiche son libellé d'origine) ;
  - **pas de texte d'aide** pour la ligne グラフィクス : le cadre du bas reste vide.
- **Tests :** test unitaire de `ps2_override_table` / `ps2_guest_call` (suite `kernel`). Partie scriptée :
  - les quatre lignes avec surbrillance, défilement circulaire dans les deux sens et textes d'aide ;
  - 明度調整 ouvert puis refermé (les quatre lignes reviennent) ;
  - EXIT vers la liste Options ;
  - écran セーブ・ロード intact.
- **Écran グラフィクス (ajout du même jour) :**
  - Rond sur グラフィクス : les lignes s'effacent avec les animations du jeu, puis une page de quatre lignes apparaît sur le même écran (le titre 画面設定 reste) : 画面タイプ (4:3 / 16:9), フレームレート (60 / 30), 画面サイズ (640×480, 960×720, 1280×720, 1920×1080) et EXIT ; Croix ou EXIT ramène à la liste ;
  - haut / bas déplacent le curseur, gauche / droite changent la valeur, appliquée tout de suite à la fenêtre et écrite dans `display.ini` (`aspect`, `fps`, `window`) comme F11 ;
  - libellés recomposés : 画面 (画面設定) + タ (ゲームデータロード) + イ + プ ; フ + レ + ー + ム + レ + ー + ト ; 画面 + サ (サウンド設定) + イ + ズ (ス + dakuten de ゲ) ;
  - valeurs en police verte du jeu (0, 3, 4, 5, 6, 9 de ses textures 30 / 45 / 60 / 99) ; 1, 2, 7, 8, « × » et « : » sont dessinés par notre code (traits arrondis, même épaisseur, suréchantillonnage 4 × 4) ;
  - textures prêtées : 15, 12, 13, 14 (libellés gris) et 24 à 31 (valeurs vertes, avec la palette claire de 24), jamais affichées par ce sous-menu ; pixels et palettes remis à la sortie ;
  - les valeurs utilisent les sprites 13 à 15 ⚠ (libres sur cet écran d'après les essais, pas d'après l'analyse) ; positions mesurées sur l'image ⚠ ;
  - 0x208300(4) fait sortir le titre de l'écran (ce n'est pas un son) : il n'est appelé qu'en quittant vers la liste Options ou vers un sous-écran du jeu ;
  - **16:9** : l'image est présentée au rapport 16:9 et, à chaque VBLANK, le champ horizontal de la caméra 3D (ax = 1,0 → 0,75) est écrit dans ses deux blocs (0x4d9ac0 et sa source 0x5730a0, vérifiés avant écriture) ; les combats montrent alors un champ plus large (vérifié sur une capture). Les menus et le HUD sont des images 2D : ils sont étirés en 16:9 ⚠ (ISSUE-099) ;
  - **30 images/s** : une VBLANK sur deux est présentée ; le jeu reste cadencé à 60 (jamais plus rapide ni plus lent) ;
  - pas de texte d'aide pour ces lignes (le cadre du bas reste vide) ; une taille de fenêtre réglée à la souris s'affiche comme la taille proposée la plus proche ;
  - l'option « upscale auto » demandée au départ n'est pas proposée : le dessin reste à la résolution de la console (DEC-074).
- **Lignes ajoutées ensuite (même jour, à la demande de l'utilisateur) :** フルスクリーン (オン / オフ) au-dessus de 画面サイズ, et レンダリング (×1 à ×4, DEC-077) ; la page a six lignes, 28 pixels d'écart à partir de y = 128 ⚠. « ル » n'existe dans aucune police du jeu : il est composé du trait gauche de バ (バイブレーション) et de レ resserré de 18 à 12 colonnes. Textures prêtées en plus : 21 et 23 (libellés), 32, 33, 39, 40, 52, 53 (valeurs) ; 53 sert aussi de source pour ル, donc toutes les images sont composées une seule fois, avant le premier prêt. Valeurs sur les sprites 17 à 21 ⚠.
- **Tests de l'écran :** suite `window` (lecture / écriture de `aspect` et `fps`, cadrage 16:9) ; partie scriptée : ouverture, changement des trois valeurs, retour à la liste, 明度調整 ensuite ; combat contre Raditz en 16:9 comparé au 4:3 (champ plus large).

## DEC-077 — Résolution de la 3D choisie dans le menu du jeu (レンダリング)

- **Date :** 2026-11-27. **Statut :** Testé (suites `live` et `window` ; partie scriptée : ×1 → ×3 pendant le jeu, image de 640 × 448 puis 1920 × 1344).
- **Contexte :** l'utilisateur précise sa demande : changer la résolution doit affiner les modèles 3D, pas les textures. C'est exactement le rendu agrandi de DEC-064 (les tampons affichés sont dessinés N fois plus grands ; les textures restent celles de la mémoire du GS, à leur résolution d'origine), retiré pour les joueurs par DEC-074.
- **Décision :**
  - ligne レンダリング de l'écran グラフィクス (DEC-076) : ×1 à ×4, appliquée tout de suite (`ps2_live_display` appelle `ps2_vk_set_scale`, utilisable depuis n'importe quel fil) ;
  - enregistrée dans `display.ini` (`internal_scale`), relue au lancement par `ps2-game` ; l'ancienne valeur `auto` (DEC-069) donne ×1 ;
  - la baisse automatique quand la machine ne suit pas (DEC-072) reste active ; elle repart du choix à chaque changement ;
  - `PS2_RUNNER_SCALE` garde la priorité pour les tests.
- **Limites connues :** les défauts vus avec le rendu agrandi (ISSUE-097 : effets dessinés à la résolution de la console puis agrandis à côté d'une 3D plus fine) peuvent revenir en ×2 à ×4 ⚠ ; ×1 reste le réglage par défaut.

## DEC-078 — Export et packs : les sprites nomment la zone qu'ils lisent

- **Date :** 2026-11-27. **Statut :** Testé (suite `gs-vulkan` : sprite qui lit 2 × 2 texels d'une texture 4 × 4 remplacé par une image 4 × 4, texture entière gardée ; partie scriptée jusqu'au menu 画面設定 avec export puis avec un pack fabriqué à partir de l'export).
- **Contexte :** l'utilisateur veut que l'export sorte aussi les images des menus. Avec le nom de DEC-073 (toute la texture 2^TW × 2^TH), un menu qui déclare une grande texture et n'en lit qu'un coin donnait un nom différent à chaque changement du reste de la mémoire : 299 fichiers et 226 Mo pour le seul trajet titre → 画面設定, surtout des quasi-doublons, et des noms qu'un pack ne pouvait pas viser de façon fiable. Choix de l'utilisateur : « Nommer par zone ».
- **Décision :**
  - un **sprite** (primitive 6) est nommé d'après les texels qu'il lit : rectangle entre ses deux coordonnées de texture (UV, ou S/Q et T/Q × taille), arrondi vers l'extérieur, borné par CLAMP / REGION_CLAMP. Le nom est le même FNV-1a que DEC-073, calculé sur la zone découpée (largeur et hauteur de la zone, puis ses texels) ;
  - quand la zone est toute la texture, le nom est exactement celui de DEC-073 ;
  - les **triangles** gardent le nom de la texture entière : un modèle 3D lit sa texture partout, un fichier par triangle n'aurait pas de sens ; un sprite qui déborde de la texture en mode REPEAT aussi ;
  - le shader reçoit la zone (`rep_zo`, `rep_zs`, struct `Prim` portée à 116 octets) et place le remplacement sur elle seule, bloqué à ses bords ;
  - le seuil d'export « vue dans 3 images » compte désormais par nom : un menu renvoie la même image à chaque image, avec une nouvelle entrée à chaque fois ;
  - la texture entière décodée est gardée tant que ses pages ne changent pas : les sprites d'un même atlas ne la décodent qu'une fois.
- **Mesure (titre → menu principal → Options → 画面設定, 4 800 VBLANK) :** 138 fichiers, 24 Mo (contre 299 et 226 Mo). Titres, logos, boutons, personnages et fonds de menu sortent un par un. Pack de test (chaque export inversé et doublé) : 138 remplacements chargés, écran titre, menus et logos remplacés à leur place sur les captures.
- **Conséquence :** les noms changent pour les sprites qui lisent une partie de leur texture. Aucun pack réel n'existait encore.
- **Limites :**
  - une même image dessinée avec des bornes UV qui diffèrent d'un texel (animation d'Oolong : 152 × 176, 152 × 175, 151 × 176) donne plusieurs noms (ISSUE-102) ⚠ ;
  - les menus dessinés avec des triangles restent nommés par texture entière ;
  - en bilinéaire, l'original mélange le bord de la zone avec le texel voisin ; le remplacement s'arrête au bord de la zone.


## DEC-079 — Choix de l'API de rendu : Vulkan, OpenGL, Direct3D 11

- **Date :** 2026-11-27. **Statut :** Acceptée (« Tout d'un coup », 2026-11-27). Vulkan et OpenGL : Testé. Direct3D 11 : En développement (compilé, jamais exécuté ; CI Windows WARP en attente).
- **Contexte :** l'utilisateur veut choisir Vulkan ou OpenGL sur toutes les versions, et DirectX en plus sous Windows. DEC-056 prévoyait déjà une troisième API.
- **Proposition :** étude complète dans `docs/technical/RENDU_API.md`. En résumé :
  - une interface commune `Ps2Renderer` ;
  - une partie commune sans API, sortie de `ps2_vk.cpp` ;
  - un rendu OpenGL 4.3 qui reprend les shaders GLSL, puis un rendu Direct3D 11.3 (ROV) dont le shader est traduit par SPIRV-Cross ;
  - la présentation suit la même API ;
  - le choix est fait dans `display.ini`, avec un repli automatique.
  - Direct3D 12 n'est pas proposé : pas de gain pour ce rendu, beaucoup plus de code.
- **Réalisation (2026-11-27) :**
  - `graphics/ps2_gpu.cpp` garde toute la logique GS (primitives, groupes, packs, résolution interne) ; un rendu implémente `ps2gpu::Dev` (`ps2_gpu_dev.hpp`) : `ps2_gpu_vk.cpp`, `ps2_gpu_gl.cpp` (OpenGL 4.3 core, images R32UI, FBO sans attache), `ps2_gpu_d3d11.cpp` (UAV, ROV si `ROVsSupported`, sinon barrières entre groupes). `ps2_vk.cpp` / `ps2_vk.h` supprimés.
  - Un seul source GLSL : Vulkan via glslang, OpenGL en `#version 430 core` au lancement, HLSL produit par SPIRV-Cross au build (Windows seulement), compilé par `d3dcompiler_47.dll`.
  - Choix : `renderer = auto|vulkan|opengl|direct3d11|cpu` dans `display.ini`, ligne « Rendu » du lanceur, ou `PS2_RUNNER_RENDERER` (strict : code 77 si l'API manque). Ordre auto : Vulkan → OpenGL → Direct3D 11 → CPU. La présentation SDL reçoit la même API (`SDL_HINT_RENDER_DRIVER`, repli sans indice).
  - Vérifié : `gs-vulkan` et `gs-opengl` passent sur lavapipe / llvmpipe et sur RTX 5060 ; 6 000 VBLANK scriptés de SLPS-25174 donnent des images identiques au bit près entre l'ancien rendu Vulkan, le nouveau et OpenGL.
  - Non fait : pas de ligne dans l'écran グラフィクス du jeu, la police des valeurs du jeu n'ayant ni lettres latines ni nom d'API ; dessiner « Vulkan » serait inventer des glyphes (ISSUE-103).

## DEC-080 — CI allégée : quota de minutes GitHub

- **Date :** 2026-11-27. **Statut :** Implémentée, non encore exécutée par GitHub (quota du mois épuisé).
- **Contexte :** le dépôt est privé ; le plan gratuit donne un quota mensuel de minutes, et les minutes Windows comptent double. Un push coûtait environ 66 minutes facturées (10 jobs, run 46069400368), et 33 des 45 commits de novembre ne touchaient que la documentation. Le run 46073775560 (DEC-079) n'a pas démarré : « spending limit » atteinte.
- **Décision :**
  - push et pull request : rien si seuls `docs/**` ou des `*.md` changent ; sinon Debian x86-64 (rendus Vulkan, OpenGL, CPU) et Windows x86-64 MinGW (Direct3D 11 avec WARP), soit environ 11 minutes facturées ;
  - exécution complète (les 7 cibles, le compilateur Zig et les deux paquets) : chaque lundi à 03 h UTC, à la main (`workflow_dispatch`) ou avec le marqueur de commit `[ci full]` dans le message du commit ;
  - étape de diagnostic gdb du test Vulkan retirée (ISSUE-085 résolu) ; `timeout-minutes: 40` par job contre les blocages.
- **Conséquence :** une régression propre à Arch, au 32 bits, à ARM64 ou aux paquets peut n'être vue qu'au lundi suivant. Matrice construite par `fromJSON(format(...))`, vérifiée en local (analyse YAML, deux listes de jobs) ; évaluation réelle par GitHub ⚠ non vue.

## DEC-081 — Compilation Windows x86-64 depuis Linux (llvm-mingw)

- **Date :** 2026-11-27. **Statut :** Implémentée, Testé pour la compilation seulement (aucune exécution).
- **Contexte :** quota de la CI épuisé (DEC-080) ; le rendu Direct3D 11 (DEC-079) n'avait été vérifié que par une analyse de syntaxe.
- **Décision :** fichier de chaîne `scripts/llvm-mingw-x86_64.cmake`, qui lit `LLVM_MINGW` (llvm-mingw UCRT, https://github.com/mstorsjo/llvm-mingw) et `SDL3_MINGW` (paquet SDL3-devel MinGW). Les programmes de l'hôte (glslangValidator, spirv-cross) viennent de Linux. Vulkan n'est pas cherché (pas de chargeur Windows) : OpenGL et Direct3D 11 sont compilés. Rien n'est téléchargé par le build ni ajouté au dépôt ; l'outil reste hors du dépôt.
- **Vérifié (llvm-mingw 20261117, clang 23.1.6, SDL 3.2.26) :** `ps2-d3d11-tests.exe`, `ps2-gl-tests.exe`, `ps2-game.exe`, `ps2-launcher.exe` et les autres tests se compilent et se lient ; les deux exécutables du rendu importent `d3d11.dll` (d3dcompiler_47 chargée à l'exécution) ; HLSL produit par SPIRV-Cross. Trois avertissements de signe de clang corrigés dans `ps2_gpu.cpp` et `ps2_gpu_d3d11.cpp`.
- **Limites :** rien n'est exécuté (ni Windows ni Wine ici, et Wine aurait testé sa propre traduction de Direct3D) ; le shader HLSL n'est compilé qu'à l'exécution, donc non vérifié ; les cibles `ps2-vu-tests` et `ps2-recomp-exec` échouent en compilation croisée (elles lancent un programme Windows pendant le build) ; avertissements `-Wsign-conversion` anciens de clang dans `idle.cpp`, `iso9660.cpp`, `json_writer.cpp`, `dbz_graft.c`, `ps2_runner.c` (absents avec GCC).

## DEC-082 — Paquet Linux construit sur la machine (Podman)

- **Date :** 2026-11-27. **Statut :** Implémentée, Testé.
- **Contexte :** quota de la CI épuisé (DEC-080). L'utilisateur a installé Podman et autorisé le téléchargement de Zig dans un conteneur, vérifié par sa clé minisign.
- **Décision :** `scripts/package_linux_local.sh WORKDIR` refait le job « Linux package » de la CI avec Podman sans droits root : Ubuntu 20.04 (glibc 2.31), GCC 13, Vulkan-Headers, glslang et SDL3 aux versions et sha256 lus dans `build.yml` (une seule source), Zig et la base des manettes vérifiés dans un conteneur Ubuntu 24.04. Le paquet est fait à partir de `git archive HEAD` (les changements non commités n'y sont pas), dans un dossier hors du dépôt ; rien n'est supprimé. Docker n'est pas utilisé (son groupe donne l'équivalent de root).
- **Vérifié (HEAD 8d40c41, version 0.0.47+git8d40c41) :** les mêmes contrôles que la CI passent : glibc la plus haute demandée 2.29, pas de libstdc++, `--check-toolchain` du .tar.gz et du .deb installé (Zig compile et charge une bibliothèque), `rpm -qip`, tests `unit` et `launcher`. `ps2-game` contient Vulkan et OpenGL. `--check-toolchain` passe aussi sur l'hôte (Ubuntu, glibc 2.43). Durée : environ 6 minutes avec la construction de l'image.
- **Limites :** le paquet Windows n'a pas d'équivalent local complet (DEC-081 : pas de Vulkan, rien d'exécuté). La publication en release GitHub reste une action manuelle, avec l'accord de l'utilisateur.
- **Release v0.0.47 (2026-11-27) :** paquet Linux de 8d40c41 publié en pré-version GitHub (.tar.gz, .deb, .rpm, SHA256SUMS.txt), avec l'accord de l'utilisateur. Sa création de tag a lancé une exécution complète de la CI (aucun job démarré, quota épuisé, rien de facturé) : depuis, un tag ne lance plus la CI (`push: branches`), DEC-080 modifiée.

## DEC-083 — Paquet Windows construit sur la machine, workflow GitHub coupé

- **Date :** 2026-11-27. **Statut :** Implémentée ; paquet Windows Implémenté (jamais lancé sous Windows), paquet Linux Testé.
- **Demande de l'utilisateur :** construire en local Linux et Windows, puis publier une release ; couper le workflow GitHub, relancé à chaque push.
- **Workflow :** `gh workflow disable build` (état `disabled_manually`) : aucun push ni tag ne lance la CI. Le réactiver : `gh workflow enable build`. DEC-080 reste valable pour quand il sera réactivé.
- **Script :** `scripts/package_local.sh WORKDIR [linux] [windows]` (remplace `package_linux_local.sh`). Windows dans une image Ubuntu 24.04 : llvm-mingw 20261117 (sha256 fixé), paquet SDL3 MinGW (sha256 fixé), CMake 3.31.6 (la 3.28 d'Ubuntu refuse la ligne de liaison `WHOLE_ARCHIVE` de `ps2-game`), SPIRV-Cross `vulkan-sdk-1.3.296.0`, Vulkan-Headers et Vulkan-Loader v1.3.296 compilés depuis les sources Khronos avec `scripts/llvm-mingw-x86_64.cmake` (variable `VULKAN_MINGW`). `package_windows.py --cross` ajoute dans LISEZMOI.txt que le paquet n'a pas été lancé sous Windows. WORKDIR sur disque (`~/.cache/ps2-native-pkg`) : `/tmp` est un tmpfs presque plein (le lien a échoué par manque de place, « Bus error »).
- **Vérifié (c16da56, 0.0.51) :** paquet Windows : Lancer.exe, ps2-game.exe, ps2-recomp.exe, ps2-vurecomp.exe ; DLL fournies SDL3.dll et vulkan-1.dll, libc++ liée en statique ; ps2-game.exe importe d3d11.dll et vulkan-1.dll. Zig (archive Linux, cible `x86_64-windows-gnu`, dans un conteneur) compile la bibliothèque de test de `--check-toolchain` et la lie contre `ps2-game.dll.a` : `game.dll` importe `ps2_fault` de `ps2-game.exe`, qui l'exporte.
- **Release :** pré-version GitHub v0.0.51 (Linux .tar.gz/.deb/.rpm, Windows .zip, SHA256SUMS.txt), avec l'accord de l'utilisateur.
- **Limites :** rien n'est exécuté sous Windows (`--check-toolchain`, page de code UTF-8, partie) ; compilateur différent de la CI (clang au lieu de GCC MSYS2) ; chargeur Vulkan sans les fonctions « inconnues » (pas d'assembleur MASM) : seules les extensions que le chargeur connaît passent, suffisant pour le rendu (Vulkan 1.3 cœur) ⚠ ; le test `ps2-launcher-tests.exe` est compilé mais pas lancé.

## DEC-084 — Image stable, x2–x4 sans textures agrandies, 16:10, choix du rendu dans le jeu

- **Date :** 2026-12-02. **Statut :** Implémentée, Testé (suite `ctest` complète, partie scriptée jusqu'à l'écran グラフィクス) ; VSync non vérifiée sur un vrai écran ⚠.
- **Demande de l'utilisateur :** « x1 » renommé « NATIVE » ; x2, x3, x4 ne changent que la résolution, sans toucher aux textures (textures mélangées dans les cinématiques) ; image qui monte et descend (fatigue des yeux) : la stabiliser, avec la VSync ; 16:10 pour le Steam Deck ; choix OpenGL / Vulkan dans le menu du jeu, plus dans le lanceur.
- **Image qui saute d'une ligne :**
  - en mode trame (SMODE2 = 3), le jeu alterne OFY 0x7900 / 0x7908 d'une image à l'autre. DEC-057 / 070 décalaient d'une ligne la trame paire ; les sprites 2D ne suivent pas cette demi-ligne. L'écran titre fixe montait et descendait d'une ligne à chaque image (mesuré en NATIVE ; x2 stable) ;
  - décision : le bit 3 de OFY est ignoré en mode trame, et la trame n'est plus décalée à l'affichage. Le comportement de la console reste disponible pour les tests (`Ps2Gs.keep_field_offset = 1`, tests de DEC-057 / 070 conservés) ;
  - mesuré sur l'écran titre (`bob.py`) : décalage 0 en NATIVE et en x2.
- **VSync :** `ps2_live_create` la coupait quand le moteur cadence lui-même les images. Elle est maintenant active par défaut, avec la nouvelle clé `vsync = 0|1` de `display.ini`.
- **x2 à x4 :** la relecture des tampons affichés en haute résolution comme textures (DEC-069) cause le mélange de textures vu en cinématique. Elle est désactivée pour les joueurs (`Ps2GpuOptions.hd_textures = 0`) : la 3D est dessinée plus fine, toutes les textures viennent de la mémoire locale, à la résolution de la console. L'option reste activée par le test `gs-vulkan` de DEC-069.
- **16:10 :** `aspect = 16:10` dans `display.ini` (`PS2_ASPECT_16_10`). Le champ de la caméra est élargi à 0,8333 (= (4/3) / (16/10), 0x3f555555), au lieu de 0,75 pour le 16:9. Nouvelle taille de fenêtre 1280 × 800, l'écran du Steam Deck.
- **Écran グラフィクス (DEC-076) :**
  - sept lignes : 画面タイプ (4:3, 16:9, 16:10), フレームレート, フルスクリーン, 画面サイズ (5 tailles), レンダリング (NATIVE, x2, x3, x4), nouvelle ligne レンダラー (AUTO, VULKAN, OPENGL, D3D11 sous Windows seulement, CPU), EXIT ;
  - lettres latines A C D E G I K L N O P T U V dessinées par le moteur, avec le trait des chiffres déjà ajoutés. Elles ne viennent d'aucune police : le jeu n'en a pas ;
  - chaque ligne de valeur a deux textures empruntées, redessinées à tour de rôle à chaque changement ; une texture n'arrive au GS qu'à la création de son sprite. Le libellé レンダラー est dans la texture 28, avec la palette grise de la texture 12 ;
  - sprites des valeurs : 19 à 24 (lignes : 5 à 18). Ils sont supposés libres ⚠, et rien d'anormal n'est vu dans la partie scriptée ;
  - le rendu choisi est écrit dans `display.ini` et pris au lancement suivant (vérifié : OPENGL choisi dans le menu, puis `render opengl` au démarrage suivant).
- **Lanceur :** la ligne « Rendu » est retirée de l'accueil (6 entrées). `lc_renderer_next` et `lc_renderer_label` sont retirées avec leurs tests ; `lc_ini_get` et `lc_ini_set` restent (testées, sans appelant pour l'instant).
- **Limites :**
  - x3 / x4 restent plus lents que le temps réel sur la RTX 5060 (6 000 VBLANK sans cadence : 121 s et 181 s pour 100 s de jeu). Cause supposée : relecture de l'image agrandie par le processeur à chaque image ⚠ ;
  - menus, HUD, écrans 2D et cinématiques restent étirés en 16:9 / 16:10 (ISSUE-099).

## DEC-085 — Packs de textures : noms de fichiers libres

- **Date :** 2026-12-02. **Statut :** Implémentée, Testé (`texpack`, aussi sous AddressSanitizer) ; aucun pack réel essayé ⚠.
- **Demande de l'utilisateur :** ne pas devoir garder les mêmes noms de fichiers dans un pack.
- **Décision :** le nom (empreinte de 16 chiffres, DEC-073) reste la clé, car c'est lui qui relie un fichier à une texture du jeu. Deux façons de nommer librement :
  - `<nom><séparateur><mots libres>.png`, le séparateur étant `_`, `-`, espace ou `.`. Exemple : `0123456789abcdef_visage goku.png` ;
  - un fichier `textures.txt` à la racine du pack, avec une ligne `<nom> = <chemin dans le pack>.png` par texture (`#` : commentaire). N'importe quel nom de fichier est alors possible, et un même fichier peut servir à plusieurs textures (utile pour ISSUE-102). Le fichier gagne sur les noms de fichiers ; une ligne fausse est signalée puis ignorée.
- **Lanceur :** son contrôle des .zip (`lc_pack_textures`) suit la même règle et compte les lignes de `textures.txt` (copie de la règle, pas de lien avec `ps2texpack` qui dépend du runtime).
- **Taille et proportions :** le PNG peut avoir n'importe quelle taille, sans lien avec la résolution de l'écran. Il recouvre le rectangle de la texture d'origine : un PNG de proportions différentes y est étiré. Pour ne rien aplatir, il faut garder les proportions de l'original (x2, x4… comme le fait Upscayl). L'étirement des écrans 2D en 16:9 / 16:10 vient de l'affichage (ISSUE-099), pas du pack.

## DEC-086 — Performances : tampons gardés sur le GPU, transferts d'image par paquets

- **Date :** 2026-12-02. **Statut :** Implémentée, Testé (suite `ctest` complète ; parties de 6 000 VBLANK en Vulkan et 4 000 en OpenGL, image identique au bit près à celle d'avant sur chaque VBLANK, `PS2_RUNNER_FRAME_SUMS`) ; jamais mesuré sur un Steam Deck ⚠.
- **Demande de l'utilisateur :** le jeu tourne mal sur Steam Deck (ni 60 ni 30 images/s) ; il doit tourner sur une petite configuration comme sur une grosse ; corriger le lag en x3 / x4.
- **Mesure (profileur par échantillonnage chargé dans le jeu, Ryzen 5 5600 + RTX 5060, 6 000 VBLANK sans cadence, NATIVE) :**
  - le thread du GS passait 36 % de son temps à recopier les tampons d'image et de profondeur entre la mémoire locale et le GPU, à chaque lot de dessins (environ 5 par image) : envoi avant de dessiner, relecture après ;
  - 24 % à écrire les textures envoyées par le jeu, appelé 16 octets par 16 octets ;
  - les trois threads (EE, VU1, GS) se suivent plus qu'ils ne se chevauchent : environ 7,5 ms par image ici, soit la somme de leurs temps.
- **Décisions :**
  - **tampons gardés sur le GPU** (`Target` dans `ps2_gpu.cpp`) : jusqu'à 6 tampons (image ou profondeur) restent sur le GPU entre deux lots. La mémoire locale ne les reçoit que lorsque quelque chose la lit : affichage, texture lue dans une zone dessinée, transfert, chargement de CLUT, `ps2_gpu_flush`. Un transfert vers la mémoire locale fait oublier les copies GPU de la zone. Deux tampons qui partagent de la mémoire locale : l'ancien revient d'abord en mémoire locale. Les images agrandies (DEC-064) se resynchronisent au même moment ;
  - **transferts IMAGE par paquets** : tous les quadwords présents d'un paquet IMAGE sont écrits en un appel (`ps2_gs.c`). Les compteurs de données ignorées restent les mêmes ;
  - `ps2_gpu_forget` : pour les tests qui écrivent directement dans la mémoire locale.
- **Résultats (même partie, temps total) :** Vulkan NATIVE 55 s → 48 s ; OpenGL 29 s → 23 s (deux mesures) ; Vulkan x3 89 s → 83 s. Thread GS : 31 s → 20 s de calcul.
- **Essayés puis retirés, sans gain mesuré :**
  - envoi au GPU sans attente (Vulkan) ;
  - écriture de l'image dans la texture verrouillée de SDL au lieu de `SDL_UpdateTexture`.
- **Limites et suite :**
  - x3 / x4 restent lents. L'image agrandie est relue par le processeur (10 Mo par image en x3) puis renvoyée à SDL sur le thread du jeu, et SDL alloue un tampon de cette taille à chaque fois. La fenêtre hors écran des tests ne mesure pas ce coût comme un vrai écran ⚠. Pistes : réduire l'image sur le GPU à la taille de la fenêtre avant de la relire, ou présenter depuis un autre thread ;
  - le thread VU1 passe 44 % de son temps dans les opérations flottantes exactes (`ps2fi_op4`, déjà en SSE2) ;
  - la configuration minimale réaliste est un processeur 4 cœurs récent (classe Steam Deck) avec Vulkan ou OpenGL 4.3. Un PC « équivalent PS2 » ne peut pas faire tourner une traduction exacte du jeu : chaque opération de la console demande plusieurs opérations au PC ;
  - le profileur (`LD_PRELOAD`, `SIGPROF`) n'est pas dans le dépôt.

## DEC-087 — AppImage pour Arch Linux et le Steam Deck ; build GitHub limité aux paquets joueurs ; guide en français

- **Date :** 2026-12-02. **Statut :** Implémenté, Testé en partie (AppImage construite par `scripts/package_local.sh` dans Podman ; `--check-toolchain` réussi dans le conteneur Ubuntu 20.04 et sur le PC Linux de développement, monté par FUSE) ; jamais lancée sur Arch Linux ni sur un Steam Deck ⚠ ; workflow GitHub modifié mais pas encore exécuté ⚠.
- **Demande de l'utilisateur :** « faire aussi un AppImage pour Arch Linux et Steam Deck » ; « repasser en build sur GitHub, mais pas besoin de Zig, compiler, etc. : on a juste besoin du launcher Win / Linux / Steam Deck » ; README à jour et documentation complète en français, commentaires du code aussi en français.
- **Décisions :**
  - **AppImage** (`scripts/package_steamdeck.py --appimage RUNTIME`) : le dossier du paquet Linux + `AppRun` + un `.desktop` + une icône originale dessinée par le script (aucune image du jeu), compressés en squashfs zstd et précédés du runtime officiel AppImage type 2 (release `20251108`, empreinte SHA-256 vérifiée, fixée dans `build.yml` et relue par `package_local.sh`). Mêmes bibliothèques et même glibc minimale (2.29) que le .tar.gz : construit sur Ubuntu 20.04, donc utilisable sur Arch et SteamOS. Données du joueur toujours dans `~/.local/share/ps2-native/` (rien n'est écrit dans l'AppImage) ;
  - **workflow GitHub** : la matrice de tests (Linux, Windows ; x86-64, x86, ARM64) est retirée ; il reste les téléchargements vérifiés (Zig, base des manettes, runtime AppImage), le paquet Linux (.tar.gz, .deb, .rpm, AppImage, avec essai `--check-toolchain` de chacun) et le paquet Windows (.zip). Déclenché par un push sur `main` hors documentation, ou à la main ; plus de lancement planifié ;
  - **Zig reste dans les paquets** : le build GitHub ne compile pas le jeu, mais le lanceur en a besoin sur le PC du joueur pour compiler le code C produit depuis son ISO (DEC-063, ce code ne peut pas être distribué). Le retirer rendrait les paquets inutilisables ;
  - les tests se lancent en local (`ctest`, `tools/run_tests.py`) ;
  - **documentation** : `docs/GUIDE.md` (rôle de chaque fichier, flux de données, « où modifier quoi » avec exemples et numéros de ligne, historique et raisons des changements) et README réécrit. Une ligne `FR :` résumant le rôle du fichier en français est ajoutée en tête de 76 fichiers source ; les nouveaux commentaires sont bilingues.
- **Correction trouvée en vérifiant :** `ps2_vif.c` accumulait les mots reçus après le dernier vecteur d'un UNPACK, jusqu'à un décalage de 64 bits (comportement indéfini signalé par UBSan, test `vu`). Ces mots n'étant jamais lus, ils ne sont plus accumulés : comportement inchangé (image identique au bit près sur 6 000 VBLANK).
- **Limites :** AppImage jamais lancée sur Arch ni sur Steam Deck ⚠ (ISSUE-107) ; sur le Steam Deck en mode Jeu, il faut l'ajouter comme « jeu non-Steam » ; le test `hsyn` échoue sous UBSan (ISSUE-108, antérieur, non corrigé ici).

## DEC-088 — Enveloppe ADSR des voix natives selon psx-spx (decay et release)

- **Date :** 2026-12-02. **Statut :** Validé (test `hsyn` 1 061 vérifications, aussi sous UBSan ; suite `ctest` complète ; extraits avant / après écoutés et approuvés par l'utilisateur le 2026-12-02).
- **Problème (ISSUE-108) :** `env_step` (`ps2_hsyn.c`) multipliait par 4 les champs de décalage du decay et du release. Ces notes s'éteignaient beaucoup trop lentement, et un décalage au-delà de 31 bits (comportement indéfini) donnait sur x86 une durée arbitraire. Les tests avaient été écrits avec la même hypothèse.
- **Référence :** psx-spx, « SPU Volume and ADSR Generator » et « Envelope Operation depending on Shift/Step/Mode/Direction » (documentation du matériel, même registre ADSR sur le SPU2). Le decay (bits 7-4 d'ADSR1) et le release (bits 4-0 d'ADSR2) sont des décalages utilisés tels quels, avec un pas de −8.
- **Décision :** `env_step` suit le pseudo-code de psx-spx :
  - compteur 16 bits : incrément `0x8000 >> max(0, décalage − 11)`, un pas quand le bit 15 est à 1, puis remise à zéro ;
  - pas `(7 − champ)` (inversé par NOT en descente) `<< max(0, 11 − décalage)` ;
  - montée exponentielle au-dessus de 0x6000 : pas / 4 si décalage < 10, pas et incrément / 2 si 10, incrément / 4 si ≥ 11 (avant : attente × 4 dans tous les cas) ;
  - descente exponentielle : pas × niveau >> 15 ;
  - incrément au moins 1, sauf décalage 31 et pas 3 (aucun pas).
  `env_wait` devient `env_counter`.
- **Mesure dans le jeu (partie scriptée jusqu'au combat contre Raditz, 22 000 VBLANK) :** mêmes 529 notes, 521 voix terminées au lieu de 514. Son identique à quelques unités près sauf vers 196 s, 203 s et 241 s (cinématique) : un son s'éteint plus vite. Extraits : `build/enveloppe_avant.wav`, `build/enveloppe_apres.wav` (hors dépôt).
- **Limites ⚠ :** non comparé à une vraie console ; moment du passage decay → sustain vérifié seulement après un pas (comme avant) ; division par 0x8000 faite par décalage (arrondi vers −∞).

## DEC-089 — Lignes GS dessinées (transition « Z » des fins de cinématiques)

- **Date :** 2026-12-03. **Statut :** Testé (test `lines` sur les rendus CPU, Vulkan et OpenGL ; suite `ctest` complète ; transition comparée image par image à la vidéo PS2 de l'utilisateur ; 6 000 VBLANK sans ligne identiques au bit près).
- **Problème (signalé par l'utilisateur avec deux vidéos de la version PS2) :** à la fin d'une cinématique (avant « スキルゲット! »), la PS2 trace d'abord pendant environ 0,7 s de fines lignes blanches qui partent des bords (ligne du haut depuis la gauche, ligne du bas depuis la droite, diagonale depuis les deux bouts) et qui foncent, puis les bandes noires du « Z ». Chez nous, les bandes noires arrivaient directement : les primitives LINE du GS étaient ignorées par les deux rendus (19 280 lignes comptées « non prises en charge » dans une partie jusqu'au combat contre Raditz).
- **Décision :** `ps2_gs_line_triangles` (`ps2_gs.c`) transforme une ligne en deux triangles formant un parallélogramme d'un pixel d'épaisseur dans l'axe secondaire. Les règles de couverture des triangles donnent alors un pixel par pas de l'axe principal, le point d'arrivée exclu, la rangée (ou colonne) dont l'échantillon est à moins d'un demi-pixel de la ligne. Couleur plate du sommet de fin, Gouraud si IIP. Les rendus GPU (`ps2_gpu.cpp`) et CPU (`ps2_gs_sw.c`) dessinent ces deux triangles ; compteur `lines` dans les statistiques du rendu.
- **Limites ⚠ :** règle exacte du GS pour les lignes (point final, arrondi) non vérifiée sur la console ; l'antialiasing (AA1) des lignes reste ignoré ; dans la vidéo PS2, l'image entre les bandes noires semble floue / traînante pendant le « Z », effet non vu chez nous (non analysé).

## DEC-090 — Module du jeu compilé pour le processeur du joueur (calcul flottant VU en AVX)

- **Date :** 2026-12-03. **Statut :** Testé (test `float-avx` : 12 millions d'opérations sur quatre voies comparées au modèle entier de référence, 0 différence ; suite `ctest` complète, 30 tests, aussi sous ASan/UBSan ; partie scriptée jusqu'au combat contre Raditz, 22 000 VBLANK : image identique au bit près avec les trois modules mesurés).
- **Problème (ISSUE-106, Steam Deck pas à 60 i/s constants) :** profil par thread d'une partie jusqu'au combat contre Raditz : le thread VU1 (microprogrammes 3D) est le plus chargé ; près de la moitié de son temps est dans `ps2fi_op4`, le calcul flottant PS2 exact sur quatre voies (DEC-058). Le module du jeu était compilé pour le x86-64 de base (SSE2) : chaque opération convertit ses quatre voies en double en deux moitiés, et la fonction n'était pas intégrée au code des microprogrammes.
- **Décision :**
  - le lanceur compile le code du jeu avec `-march=native -ffp-contract=off` (`lc_compile_args`, `launcher_core.c`). Le module est toujours compilé sur la machine qui le lance (DEC-063), il peut donc utiliser AVX/AVX2 (le Steam Deck les a). `-ffp-contract=off` interdit les multiplications-additions fusionnées, qui changeraient les résultats flottants ;
  - le processeur (nom CPUID et bits de fonctions) entre dans `build.stamp` (`lc_host_cpu`, clé `cpu`) : si le dossier du jeu passe sur une autre machine, le module est recompilé au lieu de planter sur une instruction inconnue. Les anciens tampons n'ont pas cette clé : le jeu est recompilé une fois après la mise à jour ;
  - `ps2fi_op4_sse2` (`ps2_float.h`) a une variante AVX : les quatre voies dans un seul registre double de 256 bits, mêmes opérations et mêmes cas de repli. Le chemin rapide est toujours intégré (`always_inline`), le cas rare (drapeaux, exposant 255, exposants trop éloignés) reste dans une fonction à part (`ps2fi_op4_slow`).
- **Mesures (Ryzen 5 5600, trois parties scriptées en parallèle sans limite de cadence, 22 000 VBLANK, échantillons du thread VU1) :** module actuel 98 400 ; intégration seule (x86-64 de base) 101 800, aucun gain ; `-march=native` sans intégration 86 600 (−12 %) ; `-march=native` + intégration 79 800 (−19 %) ; durée totale 232 s → 218 s. Images identiques au bit près dans les quatre cas.
- **Rejeté :** arrondi vers zéro du processeur (MXCSR) pour calculer directement en simple précision : l'addition PS2 ne correspond pas à l'arrondi IEEE quand les exposants sont éloignés, et le mode s'appliquerait à tout le thread.
- **Limites ⚠ :** non mesuré sur le Steam Deck ; le thread GS (`trx_host_data`, `resolve`, `on_prim`) est presque aussi chargé que le thread VU1 et n'est pas touché ici ; `ps2-game` lui-même (rendu, son) reste compilé pour le x86-64 de base dans les paquets ; `zig cc -march=native` vérifié dans un conteneur (Linux et Windows) sur un fichier, pas sur le jeu entier.

## DEC-091 — Une ligne de cadence par minute dans game.log

- **Date :** 2026-12-03. **Statut :** Testé (partie à vitesse réelle, 7 300 VBLANK, threads de travail comme le lanceur : deux lignes écrites ; suite `ctest` complète).
- **Problème :** le `game.log` envoyé depuis le Steam Deck n'a pas la ligne `runner: live frames=… late=…`. Elle n'est écrite qu'à la fermeture normale ; sous SteamOS (Gamescope), le processus est tué juste après « stopped by the user » (même la ligne `runner: pipe` manque). Le journal dit seulement : Vulkan RADV VANGOGH, plein écran 1280x800, **échelle interne x2**, swapchain Gamescope de 5 images à 16,67 ms.
- **Décision :** `pace` (`ps2_live.c`) écrit toutes les 3 600 images (une minute) : `live: minute N: frames= late_2_50ms= stalls= worst_ms= waited_ms= scale=`, puis vide le tampon de stderr. `late_2_50ms` : images en retard de 2 à 50 ms (saccades) ; `stalls` : plus de 50 ms (chargements) ; `waited_ms` : temps d'avance perdu à attendre (0 = machine à la limite).
- **Mesure de référence (Ryzen 5 5600 + RTX 5060, x1, intro et menu) :** minute 1 : 7 images en retard, 4 arrêts (chargement) ; minute 2 : 0.
- **Limites :** rien n'est mesuré dans une minute incomplète ; aucune donnée du Deck pour l'instant.

## DEC-092 — Dossier de données `dbz-budokai-recomp`

- **Date :** 2026-12-03. **Statut :** Testé (copie depuis un ancien dossier factice : fichiers et sous-dossiers copiés, `game/` ignoré, ancien dossier intact, fichier déjà présent jamais écrasé ; recompilation complète du jeu par l'AppImage avec un `HOME` de test).
- **Demande de l'utilisateur (avant la v0.0.53) :** la recompilation lancée depuis l'AppImage doit se faire dans `/home/<utilisateur>/.local/share/dbz-budokai-recomp/`.
- **Décision :**
  - `find_paths` (`launcher/ps2_launcher.c`) prend `SDL_GetPrefPath("", "dbz-budokai-recomp")` : `$XDG_DATA_HOME/dbz-budokai-recomp/` (par défaut `~/.local/share/dbz-budokai-recomp/`, Steam Deck compris) et `%APPDATA%\dbz-budokai-recomp\` sous Windows. Tout y va : `game/` (jeu recompilé), `save/`, `display.ini`, `launcher.ini`, `mods/`, journaux ;
  - `migrate_data` : si l'ancien dossier `<même parent>/ps2-native/dbz-budokai/` existe, `save/`, `launcher.ini`, `display.ini`, `mods/` et `gamecontrollerdb.txt` sont **copiés** dans le nouveau quand ils n'y sont pas encore. Rien n'est déplacé, écrasé ni supprimé : l'ancien dossier reste une sauvegarde. `game/` n'est pas copié : le jeu est recompilé (DEC-090 l'impose de toute façon) ;
  - textes des paquets (`package_steamdeck.py`, `package_windows.py`) et guide mis à jour ;
  - **correction trouvée en essayant l'AppImage :** `build.stamp` notait le chemin complet du Zig fourni. Une AppImage est montée à un nouveau chemin `/tmp/.mount_XXXXXX` à chaque lancement : le tampon ne correspondait jamais et le jeu était recompilé à chaque démarrage. Le compilateur fourni est maintenant noté relativement au paquet (`<paquet>/toolchain/zig/zig cc`).
- **Essai réel :** AppImage, `HOME` de test sans `XDG_DATA_HOME`, copie de la carte mémoire et des réglages de l'utilisateur dans l'ancien dossier : recompilation complète par le Zig fourni en 95 s dans `$HOME/.local/share/dbz-budokai-recomp/game/`, carte copiée identique, module AVX ; 6 000 VBLANK identiques au bit près à la référence.
- **Limites ⚠ :** Windows non essayé (chemin `%APPDATA%` déduit de la documentation de SDL) ; une sauvegarde faite plus tard dans l'ancienne version n'est plus recopiée (le fichier existe déjà dans le nouveau dossier) ; l'ancien dossier, et son `game/` d'environ 30 Mo, n'est jamais supprimé par le lanceur.

## DEC-093 — Nouveau lanceur Qt 6 (« DBZ Launcher ») à côté de l'ancien

- **Date :** 2026-12-03. **Statut :** Accepté par l'utilisateur (architecture et recommandations de l'audit `docs/launcher/AUDIT.md`) ; réalisation En développement.
- **Demande :** lanceur professionnel en C++ (Qt 6), plusieurs ISO avec un espace de travail chacune, détection de plateforme extensible (PS2 seule active), DÉCOMPILER puis JOUER avec progression réelle et reprise, compilation incrémentale, paramètres, installateur Windows, Flatpak/deb, mises à jour signées, ancien lanceur gardé derrière une combinaison de touches.
- **Décision :**
  - nouveau dossier `launcher-qt/` : bibliothèque `dbzlauncher_core` (C++20, Qt Core/Network seulement, testable sans fenêtre) et interface Qt Widgets ; réutilise `ps2engine` (ISO 9660, `SYSTEM.CNF`, ELF, extraction, rapport), `launcher_core.c` et les outils `ps2-recomp`, `ps2-vurecomp`, `ps2-game` ; aucun émulateur (le dépôt de référence lançait PCSX2 : exclu) ;
  - l'ancien lanceur `ps2-launcher` (SDL3) reste un programme séparé, inchangé, ouvert par la combinaison configurable `Ctrl+Shift+Alt+D+B` ; verrou de fichier contre deux compilations simultanées ;
  - **ISO référencée** par chemin + SHA-256 (vérifiée avant usage), copie dans l'espace de travail seulement en option (4,7 Go par jeu sinon) ;
  - **données** sous le dossier existant (DEC-092) : `<données>/Library/` (`library.json`, `Games/<serial>_<12 hex du SHA-256>/`, `covers/`, `Cache/`, `Backups/`, `Temporary/`) ; `save/`, `display.ini`, `game/` de l'ancien lanceur ne sont pas déplacés ;
  - catalogue des jeux en **données** (`games.json`, serial → titre, région, prise en charge), jamais d'identification par l'extension ; seul SLPS-25174 est déclaré jouable (les autres versions sont reconnues, marquées non prises en charge) ;
  - **Windows** : Qt compilé avec llvm-mingw dans le conteneur Podman de `package_local.sh` (même ABI libc++ que le reste du paquet), installateur Inno Setup ; rien n'est exécutable sous Windows ici (comme ISSUE-104) ;
  - **Flathub** : tentative acceptée malgré le risque de refus (marque « Dragon Ball Z », auto-mise à jour interdite) ; repli : dépôt Flatpak auto-hébergé. Les installations Flatpak et deb ne se mettent pas à jour elles-mêmes ;
  - mises à jour : manifeste distant signé Ed25519 (OpenSSL), clé privée hors dépôt.
- **Réalisé (2026-12-03), cœur sans interface `launcher-qt/core` :** `DataLayout`, `JsonFile` (écriture atomique `QSaveFile`), `Logger`, `SettingsManager` (5 catégories, types vérifiés, clés inconnues conservées, fichier abîmé jamais écrasé), `GameCatalog` (`resources/games.json` ; seuls SLPS-25174 et son SHA-256 sont vérifiés sur disque, les autres serials viennent du dépôt de référence ⚠), `DiscImage` (ISO 2048 et BIN brut 2352 reconnus par leur contenu), `PlatformDetector` (PS2 active ; PS1, PS3, GameCube/Wii, Xbox détectés seulement ; signatures GameCube/Wii/Xbox/PS3 essayées sur des images synthétiques, jamais sur de vrais disques ⚠), `FileHasher` (OpenSSL), `IsoManager` (9 vérifications, cache du SHA-256 par chemin/taille/date), `GameManager` (espaces de travail, index reconstructible, retrait = déplacement vers `Backups/`). **Testé** : `dbzlauncher-core-tests` 29 cas sous ASan/UBSan, dont la vraie ISO SLPS-25174 (SHA-256 identique à la référence, 4,7 Go en 5,0 s fichier en cache disque, puis 0 ms par le cache). Paquets (Inno Setup, Flatpak, deb) et mises à jour : Non commencés.
- **Réalisé (2026-12-03), chaîne DÉCOMPILER / JOUER (`DecompilePipeline`, `ProcessRunner`, `GameRunner`, `Toolchain`, `AssetManager`, `dbz-launcher-cli`) :** 7 étapes avec reprise par `manifest.json`, compilation par unité avec clé de contenu, ordonnancement « plus longue d'abord » (découpage 16/12 mesuré : 86 s contre 92 s pour l'ancien lanceur). **Testé** sur la vraie ISO : extraction identique octet par octet à `ps2-analyze --extract`, `image.bin` et point d'entrée identiques, sommes d'images sur 3000 VBLANK identiques entre le `game.so` de l'ancien et du nouveau lanceur ; reconstruction incrémentale 1 unité en 11,5 s, rien à faire en 0,04 s.
- **Réalisé (2026-12-03), interface `launcher-qt/ui` (`dbz-launcher`) :** accueil reprenant la disposition du dépôt de référence (colonne « JEUX » avec logos grisés sans ISO, panneau de détail : jaquette cliquable vers le menu du jeu, badge région, bloc de vérification vert/orange/rouge, bouton bleu JOUER / DÉCOMPILER, SÉLECTIONNER ISO) ; pages vérification ISO, progression (7 étapes, annulation confirmée), Mes jeux (retrait vers `Backups/` après confirmation), Paramètres (5 catégories, effets réels ; « mises à jour » affiché indisponible) ; travaux dans des threads, verrou `QLockFile` ; combinaison secrète (ignorée dans les champs texte) vers `ps2-launcher` ; navigation manette SDL3 (focus directionnel, A/B/LB/RB), suspendue pendant le jeu.
  - **Style en QSS** (le CSS de Qt Widgets) dans `ui/style/launcher.qss`, couleurs en variables façon SCSS (`$nom: valeur;`) dans `palette-dark.qss` / `palette-light.qss`, charte de la référence (`#0f1116`, `#171a20`, bleu `#00a9f4`, sélection `#ff8b24`). Pas de vrai SCSS : Qt n'a pas de compilateur SCSS et en ajouter un (Node/dart-sass) au build n'apporterait que l'imbrication. Feuille personnelle optionnelle `<données>/Library/theme/user.qss`.
  - **Images** : recherche `covers/` du joueur puis `launcher-qt/assets/` (ou `assets/` à côté de l'exécutable) ; noms `<jeu>_<région>` (SLPS-25174 → `budokai1_jp.jpg`), `<serial>`, `<jeu>`, `banner_<jeu>`, `logo_<jeu>`, `launcher_icon`. Les 7 images du dépôt de référence sont **versionnées dans `launcher-qt/assets/` à la demande de l'utilisateur** (provenance dans `assets/README.md`) ; le dépôt de référence ne déclare pas de licence et il s'agit d'illustrations de la licence Dragon Ball : redistribution sous la responsabilité de l'utilisateur ⚠.
  - **Testé** : `dbzlauncher-ui-tests` (plateforme offscreen) 10 cas : enchaînement des pages, aucun texte coupé ni défilement horizontal à 800×560, 1280×800 et 1920×1080 en thème sombre et clair, combinaison secrète, focus manette, variables du thème, choix de la jaquette par région ; parcours réel ISO → projet existant reconnu → JOUER → `ps2-game` lancé hors écran (428 images rendues). Jamais essayé à la main sur un écran ni sur Steam Deck ⚠.
- **Limites connues ⚠ :** fichiers extraits modifiés sans effet sur le jeu tant que le runtime lit l'ISO (étude « superposition ou reconstruction d'image » à faire, AUDIT P3) ; manette : navigation SDL3 testée par simulation seulement ; `copyIsoIntoWorkspace` non réalisé (réglage caché).

## DEC-094 — Thread GS allégé : octets PSMT8, lecture rapide de l'image, recopies limitées au tampon lu

- **Date :** 2026-12-03. **Statut :** Testé (test `gs` : 517 vérifications dont deux nouvelles séries, `narrow_flush` et `display_fast` (300 cas aléatoires contre `ps2_gs_read_pixel`) ; suite `ctest` complète sauf `vu-game` et `game-boot`, hors délai comme sur la v0.0.53 (ISSUE-111) ; partie scriptée jusqu'au combat contre Raditz, 22 000 VBLANK : images identiques au bit près à l'échelle x1 et, contre la v0.0.53, à l'échelle x2).
- **Numéro :** DEC-093 est pris par le lanceur Qt de la branche `launcher-custom`, qui n'est pas sur `main`.
- **Problème (ISSUE-106, Steam Deck) :** après DEC-090, le thread GS est le deuxième plus chargé. Profil d'un combat (x1, Vulkan) : `trx_host_data` (transferts de textures, presque tous en PSMT8), `resolve` (recopie des tampons du GPU vers la mémoire locale), `ps2_gs_display_field` (lecture de l'image affichée, pixel par pixel par le calcul d'adresse générique) et `on_prim`.
- **Décision :**
  - **PSMT8 :** dans le chemin rapide des transferts (`trx_fast`, `ps2_gs.c`), un pixel 8 bits est un octet entier de la mémoire locale : il est écrit directement (hôtes petit-boutistes) au lieu d'une lecture-modification-écriture du mot de 32 bits. Mêmes octets ;
  - **lecture de l'image (PSMCT32/24) :** `ps2_gs_display_field` passe par la table d'adresses d'une page déjà utilisée par les transferts (`trx_table`) ; en mode « halve » (chaque ligne du tampon affichée deux fois), la deuxième ligne est recopiée de la précédente ;
  - **recopies GPU → mémoire locale limitées :** nouveau crochet facultatif `flush_blocks(lo, hi)` (`Ps2Gs`) : les primitives en attente sont dessinées, mais seuls les tampons GPU qui recouvrent les blocs demandés sont recopiés. Utilisé par la lecture de l'image (blocs du tampon affiché : en mode « halve », les (h + 1) / 2 lignes réellement lues) et par les transferts mémoire → hôte et mémoire → mémoire (blocs de la source, `trx_src_blocks`). Le tampon de profondeur (Z) reste sur le GPU tant que rien ne le lit (DEC-086). Nouveau crochet facultatif `copy_dest(lo, hi)` : une copie mémoire → mémoire n'oublie que les tampons GPU sous sa destination (avant : toute la mémoire), les pages de textures restent marquées comme avant. Sans ces crochets (rendu CPU, tests), le comportement est inchangé.
- **Mesures (Ryzen 5 5600 + RTX 5060, partie scriptée de 22 000 VBLANK, échantillons du thread GS hors `frame_mark`, coût propre à la mesure) :** 57 679 → 45 528 (−21 %) ; `trx_host_data` −30 %, `ps2_gs_display_field` −64 %, `resolve` −14 %, `on_prim` inchangé. Échelle x2, deux parties en parallèle : 304,6 s (v0.0.53) → 286,9 s.
- **Limites ⚠ :** non mesuré sur le Steam Deck ; le tampon Z est encore recopié à d'autres moments (chevauchements prudents par rangées entières de pages) ; `on_prim` et la remontée de l'image agrandie (x2) ne sont pas touchés ; hôtes gros-boutistes : ancien chemin PSMT8 (non essayé, aucune cible actuelle).

## DEC-095 — Affichage : 24 tailles, rendu AUTO, filtre au choix, V-sync et HDR dans la page « グラフィクス »

- **Date :** 2026-12-03. **Statut :** Testé (test `window` : 225 vérifications ; test `live` ; parties scriptées jusqu'à la page グラフィクス : 10 lignes affichées, chaque changement écrit dans `display.ini` et appliqué). ⚠ Non vérifié : sortie sur un vrai écran HDR, plein écran exclusif sur un vrai écran, Windows, Steam Deck.
- **Demande de l'utilisateur :** mise à l'échelle des graphismes selon la résolution choisie, nouvelles résolutions (liste de ses captures d'écran), HDR activable, V-sync, filtre bilinéaire et choix du filtre dans le menu du jeu, 120 et 240 i/s.
- **Décision :**
  - **tailles :** 24 tailles triées par surface dans `kSizes` (`engine/platform/ps2_window.c`) et `dbz_window_sizes` (`games/dbz_budokai/dbz_graft.c`) : celles des captures (800×600 … 2560×1440) plus 640×480, 960×720 et 3840×2160. Les tailles plus grandes que le bureau ne sont pas proposées dans le jeu. En plein écran, le mode exact de l'écran est demandé (`SDL_GetClosestFullscreenDisplayMode`, correspondance exacte seulement) ; sinon plein écran fenêtré à la taille du bureau ;
  - **rendu AUTO** (nouvelle valeur par défaut de la ligne レンダリング, `internal_scale = auto`) : le plus petit facteur N tel que N × 448 ≥ hauteur de l'image affichée (`ps2_window_auto_scale`), avec la limite adaptative de DEC-070. NATIVE, x2, x3, x4 restent proposés ;
  - **filtre :** nouvelle ligne フィルター : NEAREST, BILINEAR, SHARP (`filter = nearest | linear | sharp`) ;
  - **V-sync :** ligne VSYNC ON/OFF (`vsync`) ;
  - **HDR :** ligne HDR ON/OFF (`hdr = 0|1`). Le rendu SDL est créé avec l'espace de couleurs `SDL_COLORSPACE_SRGB_LINEAR` et n'est gardé que si SDL indique un affichage HDR (`SDL_PROP_RENDERER_HDR_ENABLED_BOOLEAN`) ; sinon retour en SDR sans erreur. L'image (8 bits sRGB du jeu) est convertie en demi-flottants linéaires par une table de 256 valeurs (`ps2_window_hdr_curve`) : identique au SDR jusqu'à 0,5 en linéaire, puis l + (pic − 1) · t² au-dessus (pic = marge HDR de l'écran, au plus 4). Les couleurs de la console ne sont pas remplacées : seuls les hauts tons sont étendus, et OFF rend l'image d'origine ;
  - libellés latins (VSYNC, HDR, BILINEAR…) dessinés par traits dans la police du jeu (lettres B, H, R, S, Y ajoutées), libellés empruntés à des textures de l'archive des options comme en DEC-076.
- **120 et 240 i/s : non faits.** Le jeu calcule 60 images par seconde. Afficher chaque image deux ou quatre fois ne donne pas plus d'images (c'est déjà ce que fait la V-sync sur un écran à 120 Hz) et accélérer la simulation est interdit (CLAUDE.md §13). De vraies 120/240 i/s demanderaient une interpolation d'images (images intermédiaires calculées) : à étudier séparément, avec l'accord de l'utilisateur.
- **Limites ⚠ :** pic HDR choisi sans écran HDR (ISSUE-112) ; pas d'étalonnage HDR dans le jeu.

## DEC-096 — Textures haute définition : agrandissement x2 à x8 par le moteur, styles « art numérique » et « art standard »

- **Date :** 2026-12-03. **Statut :** Testé (test `upscale` : 74 vérifications ; test `launcher` : 166 ; partie scriptée jusqu'au menu en x4 et rendu x2 : 200 textures agrandies, texte plus net en style numérique). ⚠ Coût sur le Steam Deck non mesuré.
- **Demande de l'utilisateur :** dans le lanceur, agrandir les textures du jeu en 2x à 8x, rendu « art numérique » ou « art standard », c'est-à-dire un mode « textures haute définition ».
- **Décision :**
  - **algorithme écrit ici** (`engine/graphics/ps2_upscale.c`, sans réseau de neurones ni code tiers) : Lanczos-3 séparable, en alpha prémultiplié (la couleur des texels transparents ne bave pas), chaque valeur bornée par les 2 × 2 texels sources voisins (pas de halo). **Art standard** = ce résultat, doux. **Art numérique** = là où les 2 × 2 texels voisins ont deux tons nettement différents (un trait dessiné), le pixel prend l'un des deux tons, avec une transition anti-crénelée d'environ un pixel qui suit le contour interpolé : aplats et contours nets sans marches d'escalier ;
  - **intégration :** même chemin que les packs de textures (DEC-073) : la texture du jeu en mémoire n'est jamais modifiée, le rendu GPU échantillonne une copie agrandie. Une texture vue dans 3 images est envoyée à un thread de travail (`up_worker`, `ps2_gpu.cpp`) ; le résultat est pris à l'image suivante. Côté le plus long limité à 2048 (facteur abaissé). 256 Mio de remplacements au total ; quand c'est plein, les copies non utilisées depuis 120 images sont libérées (`compact_reps`) ;
  - **lanceur, onglet Mods :** « Textures haute definition : non / x2 … x8 » et « Rendu des textures HD : art numerique / art standard » (`launcher.ini` : `upscale=N`, `upscale_style=digital|standard`), passés au jeu par `PS2_RUNNER_TEXTURE_UPSCALE=N,style`. Un pack de textures garde la priorité.
- **Limites ⚠ :** pas de réseau de neurones : les détails absents de la texture d'origine ne sont pas inventés ; partie scriptée sans cadence : 32 → 54 s en x4 (travail sur un cœur de plus), coût réel en jeu non mesuré ; x2 et plus utiles surtout avec un rendu x2 ou plus.

## DEC-097 — EXIT dans le menu de l'écran titre

- **Date :** 2026-12-03. **Statut :** Testé (parties scriptées : EXIT affiché sous ニューゲーム / ロードゲーム avec sa description, curseur et barre du jeu ; rond sur EXIT → fin du jeu avec le statut 0 ; croix puis retour à l'écran titre : EXIT de nouveau présent ; jeu forcé dans son propre cas コンティニュー : inchangé ; partie jusqu'au combat contre Raditz, 22 000 VBLANK : seules les images 2019 à 2622 (menu titre) diffèrent de la v0.0.54).
- **Demande de l'utilisateur :** un bouton EXIT dans le menu de l'écran d'accueil, avec Nouvelle partie et Chargement.
- **Analyse (statique, code en mémoire) :** la tâche « # TITLE # » (fonction 0x220480) a un nombre d'entrées (tâche + 0x40) fixé à 2 en 0x21fdc4, ou à 3 en 0x21fd58 quand le jeu revient à l'écran titre depuis une partie : la troisième entrée est alors コンティニュー (texture 2 de l'archive d'entrées 0x5ea464 ; description : texture 2 de l'archive 0x5ea46c). La tâche de mise en place (0x21fe90) crée les sprites des entrées selon ce nombre.
- **Décision :** greffe native (`games/dbz_budokai/dbz_graft.c`, empreintes du code vérifiées comme en DEC-076) :
  - remplacement de 0x21fe90 : quand le nombre vaut 2, il passe à 3 juste avant la création des sprites, et les pixels des deux textures 2 sont redessinés en « EXIT » et « EXIT THE GAME » (lettres par traits, comme DEC-095). Les pixels d'origine sont gardés et remis dès que le jeu affiche sa vraie entrée コンティニュー ;
  - remplacement de 0x220480 : rond sur l'entrée 3 → rappel `quit` de l'hôte (`DbzHost`), qui arrête le jeu comme la croix de la fenêtre ; `ps2-game` sort avec le statut 0 (« EXIT chosen on the game's title menu ») sans garder la dernière image. La carte mémoire est écrite par le jeu au moment où il sauvegarde : rien n'est en attente.
- **Complément (2026-12-03, demande de l'utilisateur : EXIT en 4e entrée après コンティニュー) :** quand le jeu affiche lui-même trois entrées, la mise en place d'origine s'exécute, puis la greffe crée une 4e entrée EXIT avec les fonctions du jeu (création de tâche 0x1535d0, appelée comme la boucle de 0x21fe90 : tâches « # DISP # » 0x222040 et « # CTRL # » 0x221e20). Ses données sont écrites dans le remplissage nul du fichier de l'écran titre (0x814060–0x814800, vérifié à zéro ou déjà à nous) : texture 144 × 20 « EXIT » (en-tête VIF DIRECT + GIFtag IMAGE recopié et ajusté, l'#AMT pointant sur cet en-tête), entrée 11 de l'archive de textures, entrée d'image (copie de l'entrée 3, y = 303) et cadre de Puar (copie de l'entrée 15, y = 298). Remplacement de la fin de déplacement du curseur (0x221470) : sur l'entrée 4, barre et Puar placés sur EXIT, description « EXIT THE GAME ». Rond sur l'entrée 4 → `quit`. Les tâches ajoutées sont surveillées à chaque VBLANK et tuées (champ + 0x1c = −1, comme 0x153720) quand le jeu remplace les entrées. Testé : jeu forcé dans son cas コンティニュー (`PS2_RUNNER_POKE=005e7c30=1`) : 4 entrées, barre, Puar, description, bouclage du curseur, rond → statut 0 ; croix puis retour à l'écran titre : EXIT de nouveau présent ; cas à 2 entrées inchangé (EXIT en 3e). ISSUE-113 résolu.
- **Correctif (2026-12-04, signalement de l'utilisateur : pas d'EXIT sous コンティニュー après un retour du menu principal) :** dans ce vrai cas, le jeu relit le fichier de l'écran titre à une autre adresse (0x962940 vu, au lieu de 0x795000 après le démarrage) ; la greffe vérifiait des adresses fixes et renonçait. Toutes les adresses de la 4e entrée sont maintenant prises par rapport à la place du fichier (pointeur du jeu 0x5ea454 : !AMA au début, #AMT à + 0x2840, remplissage de + 0x7f060 à + 0x7f800). Testé (partie scriptée avec une copie de la carte mémoire de l'utilisateur : ロードゲーム, menu principal, croix → écran titre avec 4 entrées, curseur sur EXIT avec barre, Puar et « EXIT THE GAME », bouclage du curseur, rond → statut 0 ; cas à 3 entrées après le démarrage et cas forcé à 0x795000 inchangés).
- **Centrage (2026-12-04, demande de l'utilisateur) :** « EXIT » et « EXIT THE GAME » centrés dans leur texture (largeur du texte calculée dans `write_text`), donc au milieu du cercle et du cadre de description ; les entrées du jeu restent alignées à gauche. Vérifié sur les captures des menus à 3 et 4 entrées.
- **Limites ⚠ :** description en anglais (le jeu n'a pas le mot 終了) ; la fin du tampon (+ 0x7f800) n'a été mesurée qu'à l'adresse 0x795000 (données non nulles juste après) : à l'autre adresse, seul le remplissage nul est vérifié à chaque fois.

## DEC-098 — Brouillard du GS (FGE) dessiné ; grandes images recréées à partir des tampons gardés sur le GPU

- **Date :** 2026-12-03. **Statut :** Testé (tests `gs-cpu`, `gs-vulkan`, `gs-opengl` : nouvelle série `fog` (sprites F = 0 à 255, registre FOG, triangle à F interpolé : écart ≤ 1 au calcul exact) et `hd_scale_change` (échoue sans le correctif, passe avec) ; suite `ctest` complète sauf `vu-game` et `game-boot` (ISSUE-111) ; partie scriptée jusqu'au combat contre Raditz, 22 000 VBLANK en x1 : les images ne diffèrent de la v0.0.54 que dans les scènes 3D qui utilisent le brouillard et au menu titre (DEC-097)). ⚠ Direct3D 11 non essayé (pas de Windows ici) ; non comparé à une vraie console.
- **Signalement de l'utilisateur :** trait noir pendant la cinématique d'intro ; ciel bleu au début du combat contre Raditz (épisode 1) qui devient noir (ISSUE-114).
- **Analyse :**
  - journal du jeu de l'utilisateur : 38 684 022 primitives avec brouillard (PRIM.FGE) ignorées (`render unsupported by reason: 3`), seule fonction graphique non rendue. Mesure dans le combat contre Raditz : environ 20 % de ces primitives ont un facteur F < 255 (surtout 128 à 255), couleur FOGCOL gris-bleu (0xafa5bd) : une brume de distance sur le décor ;
  - rendu à une échelle interne (DEC-064) : une grande image créée ou recréée (changement d'échelle, adaptatif DEC-070 ou ligne レンダリング, rendu AUTO de DEC-095, première utilisation, plus ancienne libérée) est remplie à partir de la mémoire locale. Or depuis DEC-086 / DEC-094, le tampon de profondeur reste sur le GPU tant que rien ne le lit : la mémoire locale garde d'anciennes profondeurs, la nouvelle grande image Z les reçoit, et des primitives sont rejetées à tort par le test Z (parties de l'image non dessinées). Reproduit par le test `hd_scale_change` ;
  - non reproduit en partie scriptée : ni trait noir (intro sans touche, 9 000 VBLANK, x1 et x3, recherche automatique de lignes sombres), ni ciel noir (combat en 4:3 et 16:9, x1, x2, x3, changements d'échelle forcés x2 → x1 et x3 → x2 en plein combat, export de textures actif).
- **Décision :**
  - **brouillard** (`ps2_gpu.cpp`, `gs_draw.vert/.frag`, `ps2_gs_sw.c`) : formule du manuel du GS, après la fonction de texture : C = (F · C + (255 − F) · FOGCOL) >> 8 sur R, G, B, alpha inchangé. F de chaque sommet (registre FOG ou XYZF2/XYZF3) dans `Vertex.f` (attribut 4 élargi à 4 composantes dans Vulkan, OpenGL et Direct3D 11), interpolé sur un triangle ; pour un sprite, F du dernier sommet (`PrimRec.fog` = FOGCOL | F << 24, drapeaux `F_FOG`, `F_FOG_INTERP`). La raison 3 n'est plus comptée ;
  - **grandes images** (`ps2_gpu.cpp`) : avant de remplir une grande image qui n'a pas encore une page de la zone dessinée, le tampon GPU correspondant (image ou Z) est d'abord recopié dans la mémoire locale (`hd_missing`, `resolve`) ; `mirror_pages` ne marque plus comme à jour une page que la grande image n'a jamais reçue ;
  - **outil de test** : `PS2_RUNNER_SCALE_AT=V:N,...` change l'échelle interne à la VBLANK V (comme l'échelle adaptative), avec les threads de travail.
- **Limites ⚠ :** interpolation de F sur un triangle sans ombrage de Gouraud (IIP = 0) et F du dernier sommet pour un sprite : choix non confirmés sur console ; avec F = 255 la formule assombrit d'un niveau (255 · C >> 8), comme le manuel l'écrit ; les deux défauts signalés ne sont pas reproduits ici : l'un des deux correctifs peut les expliquer (brouillard absent, profondeurs périmées après un changement d'échelle), sans preuve (ISSUE-114).

## DEC-099 — Rendu AUTO : jamais plus de lignes que l'écran ; NATIVE retiré du menu

- **Date :** 2026-12-03. **Statut :** Testé (test `window` : nouvelles valeurs de `ps2_window_auto_scale` ; test `live` : fenêtre 960 × 720 → x1, puis 1280 × 960 → x2 ; suite `ctest` complète sauf `vu-game` et `game-boot` (ISSUE-111) ; parties scriptées : 640 × 480 → x1, 1280 × 800 → x1, 1920 × 1080 → x2, ligne レンダリング AUTO → x2 → x3 → x4 → AUTO appliquée aussitôt, ancien `internal_scale = 1` lu comme AUTO). ⚠ Cadence sur le Steam Deck non mesurée ici.
- **Demande de l'utilisateur :** la mise à l'échelle des graphismes ne suit pas la résolution choisie ; retirer NATIVE, la résolution native de la PS2 s'appliquant en 640 × 480 ; encore des chutes d'images par seconde pendant les combats sur le Steam Deck.
- **Analyse :**
  - AUTO (DEC-095) prenait le plus petit N avec N × 448 ≥ hauteur de l'image : x2 dès 449 lignes (640 × 480, 1280 × 720, Steam Deck 1280 × 800), x3 en 1080p. Sur le Steam Deck, le jeu était donc dessiné en x2 (896 lignes pour un écran de 800), puis réduit ;
  - après une baisse de l'échelle adaptative (DEC-070), la limite restait en place même quand la résolution changeait dans le menu (le commentaire de DEC-070 disait le contraire) : un passage en plus grand écran gardait l'ancienne échelle.
- **Décision :**
  - `ps2_window_auto_scale` (`engine/platform/ps2_window.c`) : le plus grand N (1 à 4) avec N × hauteur de la console ≤ hauteur de l'image à l'écran. Jamais plus de lignes dessinées que montrées : x1 jusqu'à 895 lignes (640 × 480, 1280 × 720, Steam Deck), x2 en 1080p, x3 en 1440p, x4 en 2160p ;
  - `ps2_live_display` (`engine/platform/ps2_live.c`) : un changement de taille ou de plein écran remet la limite adaptative à 4x ;
  - ligne レンダリング du jeu : AUTO, x2, x3, x4 (NATIVE retiré : c'est AUTO aux petites résolutions). `internal_scale = 1` écrit avant dans `display.ini` est lu comme AUTO par le jeu ; la valeur reste acceptée par le moteur (tests, `PS2_RUNNER_SCALE`).
- **Limites ⚠ :** en 1080p, x2 (896 lignes) est agrandi par le filtre de présentation au lieu de x3 réduit : image un peu moins fine, moitié moins de pixels à dessiner ; x3 reste au choix dans le menu. Les chutes d'i/s sur le Steam Deck viennent peut-être aussi d'autre chose (ISSUE-106) : à mesurer avec le `game.log` du Steam Deck.

## DEC-100 — Réglage スピーカー (mono / stéréo) du menu サウンド設定 : fonction son 0x1c native

- **Date :** 2026-12-04. **Statut :** Testé (test `hsyn` : nouvelle série `output_mode` + mono dans le chemin MIDI, 1 087 vérifications, mutations 4/4 ; partie scriptée : オプション → サウンド設定 → スピーカー モノラル → ステレオ → モノラル, plus d'arrêt, la valeur affichée change). ⚠ Non écouté par l'utilisateur.
- **Signalement de l'utilisateur :** le jeu plante quand on change l'option son mono / stéréo dans les options.
- **Analyse :** reproduit en partie scriptée : `iop fault: AMSOUND: function not implemented yet (function 28)`. La fonction 0x1c d'AMSOUND (`amHsynSetOutputMode`, 0x2a30) lit un mot du tampon et appelle `sceHSyn_SetOutputMode` (export 18 de MODHSYN, 0x2044) : mode 0 → octet 0xf0c0 = 1 (mono), mode 1 → 0 (stéréo, valeur à l'initialisation), autre → −1 sans changement. L'octet n'est lu que lors du calcul du panoramique d'une voix (0x4b14, 0xa960) : en mono, les deux côtés valent 0x80 (voix centrée, phase normale posée en 0x5c00).
- **Décision :** `ps2_hsyn_set_output_mode` (`engine/runtime/ps2_hsyn.c`) et champ `Ps2Hsyn.mono` ; `voice_pan` (effets) et `midi_pan` (MIDI) centrent la voix en mono ; AMSOUND 0x1c (`engine/runtime/ps2_iop_am.c`) répond NULL comme 0x1d. Ligne du runner `runner: hsyn output_mode sets= mono=`.
- **Complément (2026-12-04) :** le test `iop` prenait la fonction 0x1c comme exemple de fonction non écrite : depuis cette décision il plantait (pointeur nul). Il prend maintenant 0x1e (7 093 vérifications).
- **Limites ⚠ :** les voix qui sonnent déjà gardent leur panoramique (comme le module). La musique ADX passe par CRI (DEC-041) : le jeu n'envoie aucun autre appel à l'IOP pour ce réglage ; si la musique reste en stéréo en mode mono, c'est le choix du code du jeu (recompilé tel quel).

## DEC-101 — Système de mods : manifeste `mod.json`, valeurs en mémoire, textures, fichiers AFS remplacés

- **Date :** 2026-12-04. **Statut :** Testé (tests `mods` 102 vérifications, `mods-scan` 11, `launcher` 159, `dbz-studio` 31 ; partie scriptée de 4 000 VBLANK avec un mod d'essai : 108 textures du mod chargées et 121 472 primitives dessinées avec elles, 2 valeurs écrites (une fois et à chaque image), 48 entrées de `DATA_JP.AFS` remplacées (40 identiques, 8 rallongées dans leur place), un fichier trop grand refusé avec un message, aucune erreur ; même partie avec un pack x4 de 2 392 textures (654 Mo) : seuil de 256 Mo atteint, 70 textures libérées puis rechargées). ⚠ Activation depuis les options du jeu non faite (ISSUE-118).
- **Demande de l'utilisateur :** un système de mods dans le code recompilé, décrit par un fichier JSON : nom du mod, gestion dans les options du jeu ou seulement dans le launcher (ex. textures HD), comportement du mod dans le jeu (ex. « lignes de code » ajoutées quand le mod est activé avant le démarrage). Abandonner l'agrandissement des textures dans le launcher.
- **Analyse :**
  - le jeu est recompilé en code natif : écrire des instructions MIPS en mémoire ne change rien, et exécuter du code venu d'un mod irait contre CLAUDE.md §20. Le « comportement » d'un mod est donc fait de **données** : valeurs écrites dans la mémoire du jeu (EE RAM) à chaque VBLANK, éventuellement sous condition, textures de remplacement (packs DEC-073 / DEC-078), fichiers des archives AFS du disque remplacés ;
  - essai en partie scriptée : une entrée d'AFS déplacée après la fin du disque (table modifiée, mêmes octets) fait planter le jeu (erreur d'adresse au chargement), alors que la même entrée remplacée à sa place fonctionne. Le chargeur d'archives du jeu (bibliothèque CRI) ⚠ semble retrouver ses fichiers par la disposition de l'archive, pas seulement par la table : cause exacte non identifiée.
- **Décision :**
  - **format** (`engine/runtime/ps2_mods.h`) : un mod est un dossier ou un `.zip` de `<données>/mods` avec `mod.json` : `format` 1, `id` (a-z 0-9 . _ -, 64 au plus), `name`, `version`, `author`, `description`, `game` (SLPS-25174), `scope` `launcher` ou `game`, `enabled_by_default`, `textures` (dossier), `files` (archive, entrée, fichier) et `patches` (adresse, type u8 / u16 / u32 / f32, valeur, `when` always / once, condition `if` facultative, commentaire). Analyseur JSON borné écrit pour le projet (`engine/formats/ps2_json.c` : profondeur 32, 16 Mo, UTF-8 vérifié, clés en double refusées). Chemins du mod sans `..` ni chemin absolu ; 64 mods, 256 valeurs et 64 fichiers par mod. Un `.zip` sans `mod.json` (ancien pack de textures) devient un mod « pack-<nom> » de textures, désactivé par défaut ;
  - **état** : `<données>/mods.ini` (`id=1` / `id=0`), écrit par le launcher (écran Mods) et par DBZ Studio ;
  - **jeu** (`engine/host/ps2_runner.c`, `PS2_RUNNER_MODS`) : le launcher passe `PS2_RUNNER_MODS_DIR`, `PS2_RUNNER_MODS_STATE` et `PS2_RUNNER_GAME_ID` ; les mods d'un autre jeu sont ignorés ; les textures des mods actifs s'ajoutent au pack (sources multiples dans `ps2_texpack.c`, la première ajoutée gagne) ; les fichiers remplacés passent par une couche disque (`ps2_mod_disc_*`) qui sert les secteurs remplacés et la table modifiée sans écrire l'ISO ; les valeurs sont écrites après chaque VBLANK. Ligne finale `runner: mods found= values_written= files_replaced= disc_reads_from_mods=` ;
  - **taille des fichiers** : un fichier doit tenir à la place de l'original (jusqu'à l'entrée suivante, secteurs de 2 048 octets) ; plus grand, il est refusé avec un message (launcher, jeu et DBZ Studio) ;
  - **textures de remplacement** (`engine/graphics/ps2_gpu.cpp`) : quand les 256 Mo de remplacements sont pleins, les textures non dessinées depuis 2 secondes sont libérées aussi pour les packs et les mods (avant : seulement pour l'agrandissement automatique), et rechargées quand elles reviennent ;
  - **launcher** : l'agrandissement automatique des textures est retiré de l'écran Mods (les anciennes lignes de `launcher.ini` sont lues, plus écrites) ; l'écran liste les mods, les active, importe un `.zip` (mod ou pack), et migre une fois l'ancien pack choisi.
- **Limites ⚠ :** `scope: "game"` est enregistré mais le jeu ne propose pas encore de page pour activer un mod depuis ses options (ISSUE-118) ; fichier plus grand que l'original non pris en charge (ISSUE-117) ; les adresses des valeurs sont celles de la mémoire de la PS2 : un mod mal écrit peut fausser le jeu (jamais d'exécution de code).

## DEC-102 — Formats du jeu (#AMT, #AMO, #AMB) et outil DBZ Studio

- **Date :** 2026-12-04. **Statut :** Testé (test `dbz-assets` 38 vérifications, dont le disque réel : 8 472 textures dans `DATA_JP.AFS`, 4 165 avec un nom de pack, 398 modèles #AMO sur 399, 158 paquets #AMB ; test `dbz-studio` 31 vérifications : mod écrit, relu et validé par l'analyseur du jeu, catalogue du disque réel, texture décodée puis relue par le pack du moteur sous son nom ; 188 noms identiques aux textures exportées par le jeu de l'utilisateur ; interface vérifiée par captures de ses 6 pages). ⚠ Interface non essayée par l'utilisateur ; Windows non essayé.
- **Demande de l'utilisateur :** un outil à interface graphique moderne pour extraire et afficher les textures du fichier AFS, un bouton d'extraction de toutes les images, l'exploration et l'extraction des modèles 3D, la conversion des images en PNG, la conversion de plusieurs types de fichiers en modèles 3D du jeu, l'agrandissement des textures (HD, Full HD, 4K à 8K), et la création de mods dans l'outil.
- **Analyse (lecture des fichiers du disque) :**
  - **#AMT** (archives de textures) : en-tête, nombre de textures en +0x10, table des en-têtes de 0x30 octets en +0x20 ; PSM (PSMT8, PSMT4, PSMCT32), TW / TH, largeur et hauteur, pixels et palette précédés chacun de 0x20 octets (VIF + GIFtag) ; palettes 256 couleurs dans l'ordre CSM1 du GS. 939 archives seules et 756 incluses dans d'autres fichiers ;
  - **nom de pack** : le moteur nomme une texture par FNV-1a 64 de sa taille et de ses texels RGBA avec l'alpha du GS (DEC-073). Il se calcule depuis le disque quand la texture fait exactement 2^TW × 2^TH ; les sprites 2D nommés par zone (DEC-078) demandent le dossier exporté par le jeu ;
  - **#AMO** (modèles) : os, table des os, parties `#AMG`, noms (32 octets) ; **#AMB** (paquets) : table de fichiers {position, taille, type, index}. Les blocs `#AMG` (un enregistrement de 0x50 octets par os, listes de sommets en flottants par poids d'os) ne sont **pas décodés** : ordre des triangles et poids non établis.
- **Décision :**
  - lecteurs bornés `games/dbz_budokai/assets/dbz_amt.c` et `dbz_amo.c` (chaque position et taille vérifiée) ;
  - **DBZ Studio** (`tools/dbz-studio/`, Qt 6 Widgets, construit si Qt 6 est trouvé, option `PS2_BUILD_STUDIO`) : ISO ouverte en lecture seule (celle du launcher par défaut), lectures sous verrou (le fichier partagé n'est pas sûr entre threads), catalogue en tâche de fond. Pages : Projet ; Archives AFS (entrées, aperçu hexadécimal, extraction, remplacement d'une entrée dans un mod) ; Textures (galerie du disque ou du dossier exporté par le jeu, zoom, PNG un par un ou toutes, remplacement par une image de n'importe quel format reconnu par Qt avec refus des proportions différentes, conversion d'images en PNG) ; Agrandissement HD (HD x2, Full HD x3, 4K x5, 8K x8, styles standard / art numérique de `ps2_upscale.c`, côté limité à 4 096 pixels, résultat écrit en mod) ; Modèles 3D (liste, os, parties, noms, extraction brute `.amo`) ; Mods (liste, activation, éditeur de `mod.json` validé par `ps2_mod_parse` avant écriture). Thème sombre ;
  - mode `DBZ_STUDIO_SCREENSHOTS=<dossier>` : une capture de chaque page puis sortie (documentation et vérification sans écran).
- **Limites ⚠ :** conversion de modèles (export OBJ / glTF, import OBJ / glTF / FBX vers #AMO) **non faite** : boutons désactivés avec l'explication tant que la géométrie `#AMG` n'est pas décodée et vérifiée (ISSUE-116) ; textures sans nom calculable (sprites 2D, tailles non puissances de 2) : à prendre dans le dossier exporté par le jeu ; facteurs « 4K » et « 8K » rapportés à l'image de la PS2, pas aux pixels de l'écran ; un pack 8K complet dépasse vite 256 Mo : le jeu libère alors les textures non affichées (DEC-101).

## DEC-103 — Paquets de DBZ Studio à part (Qt 6.8.3 compilé depuis ses sources)

- **Date :** 2026-12-04. **Statut :** Testé sous Linux (dans le conteneur Ubuntu 22.04 : test `dbz-studio` puis le programme empaqueté et l'AppImage en mode sans écran, une image par page ; dans une Ubuntu 24.04 vierge avec seulement fontconfig et les bibliothèques X de base : toutes les bibliothèques trouvées, 6 pages ; sur cette machine : AppImage avec l'ISO réelle, catalogue et modèles affichés). ⚠ Paquet Windows jamais lancé sous Windows ; pas essayé sur un Steam Deck.
- **Demande de l'utilisateur :** construire et publier DBZ Studio à part du jeu.
- **Décision :**
  - `scripts/package_studio.sh WORKDIR [linux] [windows]` (Podman, comme `package_local.sh`) et `scripts/package_studio.py` (assemblage) ; release séparée, étiquettes `studio-v*` ; version dans `CMakeLists.txt` (`DBZ_STUDIO_VERSION`, 0.1.0), affichée dans le titre de la fenêtre ;
  - **Qt 6.8.3** (LTS ; qtbase + qtimageformats pour TGA, WebP, TIFF), archives de download.qt.io vérifiées par sha256, compilé sans OpenGL, D-Bus, ICU ni OpenSSL, avec ses propres zlib, libpng, libjpeg, HarfBuzz et PCRE2 : peu de bibliothèques système nécessaires. LGPL v3 : bibliothèques partagées remplaçables, licence et origine des sources dans le paquet ;
  - **Linux** : Ubuntu 22.04 (glibc 2.35, GCC 11 ; libstdc++ prise du système), SDL3 de la version épinglée ; bibliothèques copiées sauf celles de tout bureau Linux (glibc, libstdc++, X11 / xcb de base, fontconfig, freetype...) ; xcb-cursor et autres extensions xcb incluses ; `dbz-studio.sh` (et `AppRun`) règle `LD_LIBRARY_PATH`, `bin/qt.conf` désigne `plugins/`. AppImage = runtime type 2 du workflow + squashfs zstd ; 13 Mo ;
  - **Windows** : sur l'image llvm-mingw de `package_local.sh` : Qt hôte (moc, rcc) puis Qt pour Windows (`win32-clang-g++`, libc++, UCRT) ; `scripts/llvm-mingw-x86_64.cmake` lit `QT6_MINGW` ; DLL trouvées en lisant les tables d'import (Qt, SDL3, `libc++.dll`, `libunwind.dll`) ; 14 Mo.
- **Limites ⚠ :** Windows non lancé (pas de Windows ni de Wine ici) ; Wayland natif non inclus (XWayland utilisé) ; glibc 2.35 au minimum (Ubuntu 20.04 exclue).

## DEC-104 — Mods et packs de textures lus directement dans le .zip, sur le disque (ZIP64, lien physique à l'import)

- **Date :** 2026-12-04. **Statut :** Testé (test `pack-formats` : archive lue depuis un fichier = mêmes entrées et mêmes octets qu'en mémoire, fichier tronqué ou abîmé octet par octet sans lecture hors limites, fichier changé après l'ouverture ; archive ZIP64 fabriquée par le test, en mémoire et sur disque, avec mutation vérifiée (compte faussé → échec) ; test `launcher` : vérification d'un pack sur disque ; tests `gs-vulkan` / `gs-opengl` (packs) ; partie scriptée SLPS-25174 en 1080p (rendu AUTO = x2, 1280 × 896) avec le pack de l'utilisateur de 4,13 Go : mod lu, 4165 noms, 2159 textures, 26 chargées et 5 448 359 primitives remplacées jusqu'à la scène de Raditz, images différentes de la partie sans mod dès que des textures nommées sont affichées, mémoire du processus 807 Mo).
- **Demande de l'utilisateur :** un pack de textures agrandies x4 (zip de 4,1 Go, dossier `DATA_JP`, noms donnés par DBZ Studio) activé par la case du menu Mods du launcher, les PNG lus dans le zip sans l'extraire, testé en 1080p ; et savoir si un fichier de 10 Go ajouté prend de la place.
- **Analyse :** le jeu lisait tout le .zip en mémoire (`ps2_texpack_add_zip`, limite 2 Gio ; `ps2_mod_read` limite 1 Gio) : un pack de 4,1 Go était refusé. Le launcher chargeait aussi le fichier entier pour le vérifier (`SDL_LoadFile`) puis le copiait dans `mods/` (4 Go de plus sur le disque). Un `mod.json` ajouté par Python au-delà de 2 Gio est écrit en ZIP64 (champ supplémentaire 0x0001), que le lecteur refusait.
- **Décision :**
  - `engine/formats/ps2_zip.c` : `ps2_zip_open_file` ne garde que le répertoire de l'archive (≈ 1 Mo pour 8 474 entrées) ; chaque PNG est lu dans le fichier au moment où le jeu en a besoin (fichier ouvert à chaque lecture : sûr entre threads). Positions 64 bits (`_fseeki64` sous Windows), chemins UTF-8 (`_wfopen`). Lecture des enregistrements ZIP64 (fin de répertoire et champ 0x0001) : archives de plus de 4 Gio ; chaque fichier de l'archive reste sous 4 Gio (un PNG en fait au plus 256 Mio) ;
  - `ps2_texpack_add_zip` et `ps2_mod_read` (mod.json, fichiers AFS d'un mod zippé) passent par cette lecture ; le .zip doit donc rester en place pendant la partie ;
  - launcher, import d'un .zip : vérification par le seul répertoire (`lc_pack_textures_file`), puis **lien physique** dans `mods/` (même fichier, aucune place en plus sur le même disque ; supprimer l'un des deux noms laisse l'autre) ; copie seulement si le lien est impossible (autre disque, système de fichiers sans liens).
- **Mod de l'utilisateur :** copie de son zip avec un `mod.json` à la racine (`id` `textures-hd-x4-data-jp`, `textures` : `DATA_JP`, `scope` : `launcher`) : `~/DBZ Textures HD x4 DATA_JP.zip`, son fichier d'origine non modifié.
- **Limites ⚠ :** 4 307 des 8 472 PNG n'ont pas d'empreinte (textures dont la largeur n'est pas 2^TW, nom `eNNNN_0x…_tNNN.png`) : le jeu ne peut pas les reconnaître, elles ne sont pas remplacées (ISSUE-119) ; import par le launcher (lien physique) non essayé dans sa fenêtre, seulement par ses fonctions ; ZIP64 essayé sur une petite archive fabriquée et sur le `mod.json` du pack réel, pas sur une archive réelle de plus de 4 Gio ; Windows non essayé.

## DEC-105 — Rendu qui garde la résolution choisie, traits des triangles fins en haute résolution, OFF et DYNAMIC

- **Date :** 2026-12-04. **Statut :** Testé (tests `gs-vulkan` / `gs-opengl` : triangle plus fin qu'un pixel de la console dessiné en x2 et absent de la mémoire locale, échec vérifié sans le correctif ; `window` : `internal_scale = off`, `dynamic_scale`, relecture ; `live` : OFF gardé quelle que soit la taille de la fenêtre, AUTO qui ne saute plus sur une image dessinée à l'ancienne échelle ; parties scriptées SLPS-25174 : reflet de la boule de cristal en x2, page グラフィクス avec OFF et DYNAMIC, display.ini réécrit ; parties en temps réel 1080p avec le pack HD x4 de l'utilisateur : 3 100 images jusqu'à la boule de cristal, rendu x2 du début à la fin, `scale_changes=1`, `scale_downs=0`, 7 arrêts de plus de 50 ms au chargement des textures ; avec `dynamic_scale = 1` le même passage n'a pas non plus atteint le seuil de baisse : la baisse elle-même, code inchangé depuis DEC-072, n'a pas été redéclenchée dans cet essai). ⚠ Traits sur les personnages non revus scène par scène ; Windows non essayé.
- **Demande de l'utilisateur (vidéo du 2026-12-04) :** 1. garder la résolution choisie, sans saut ni image pixelisée (cinématique en 1920 × 1080) ; 2. trouver et corriger les traits sur la boule de cristal et les personnages ; 3. pouvoir désactiver le rendu AUTO, dans display.ini et dans le menu du jeu. Réponse à la question posée : « Les deux » (un réglage qui empêche la baisse automatique, et une valeur OFF de la résolution interne).
- **Analyse :**
  - **sauts** : avec le pack HD, chaque PNG est décodé à la première apparition de sa texture (ISSUE-120) ; les images en retard de 2 à 50 ms faisaient baisser l'échelle (DEC-070 en AUTO, DEC-072 en manuel), sans remontée : x2 → x1, image pixelisée (partie en temps réel avec le mod : `scale_downs=1`, fin en x1). Et AUTO calculait l'échelle avec la hauteur de l'image affichée divisée par l'échelle courante : juste après un changement, l'image encore dessinée à l'ancienne échelle donnait une mauvaise valeur pendant quelques images ;
  - **traits** : le reflet de la boule est un éventail de triangles (centre blanc, bord transparent) dont deux triangles, à hauteur du centre, mesurent moins d'un pixel de haut (Y 107,06 à 107,94). Ils ne couvrent aucun pixel de la console, et `on_prim` les jetait (`box.empty()`) avant les deux passes ; le dessin agrandi, lui, a des points d'échantillonnage dans cette bande : une rangée restait sans reflet (trait foncé) en x2, x3, x4, jamais en x1. Une première piste (échantillonnage des sprites réduits, dans le shader) a été essayée puis retirée : elle ne changeait pas le trait.
- **Décision :**
  - `engine/graphics/ps2_gpu.cpp`, `on_prim` : quand l'échelle dépasse 1, une primitive qui ne couvre aucun pixel de la console est gardée si elle couvre des points du dessin agrandi (pixel k : points entre k − 1/2 et k + 1/2 ; bornes prises pour 2 × l'échelle, les images de trame doublant Y ; largeur du tampon au plus) ; la passe de la console n'en dessine rien ;
  - `engine/platform/ps2_live.c` : AUTO à partir de la hauteur nominale de la console (448 lignes, 512 en PAL), plus de l'image affichée ; la baisse automatique (DEC-070 / DEC-072) seulement si `dynamic_scale = 1` ;
  - `display.ini` : `internal_scale = off` (résolution de la console, gardée, distincte de `1` qui reste lu comme AUTO depuis DEC-099) et `dynamic_scale = 0|1` (0 par défaut) ;
  - page グラフィクス : valeur **OFF** à la fin de レンダリング (AUTO, x2, x3, x4, OFF ; lettre F dessinée) et ligne **DYNAMIC** (オン / オフ) sous レンダリング ; onze lignes, 22 points d'écart (EXIT à 326, au-dessus du cadre de description) ; libellé dessiné dans la texture du titre « オプション » (jamais affichée par ce menu ni par 明度調整 / レイアウト変更, vérifié par captures).
- **Limites ⚠ :** les à-coups du décodage des PNG restent (ISSUE-120), seule la baisse de résolution qu'ils causaient est supprimée ; un jeu de 480 lignes aurait l'échelle AUTO de 448 ; les traits sur les personnages vus dans la vidéo sont probablement la même cause (triangles fins) mais n'ont pas été comparés scène par scène ; la longue traînée de l'écran principal semble être l'effet de traînée du nuage Kinto-un du jeu ⚠ non vérifié.

## DEC-106 — Pack de textures sans à-coups : PNG décodés sur des threads à part, pack préchargé en mémoire, niveaux réduits

- **Date :** 2026-12-04. **Statut :** Testé (tests `texcache` : niveaux réduits pondérés par l'alpha, préchargement de tout un pack, budget mémoire, texture demandée avant d'être prête, entrée illisible, six threads qui demandent en même temps, sans alerte ThreadSanitizer ; `pack-formats` : flux DEFLATE à blocs mêlés, octets lus d'avance rendus, toutes les troncatures, sous AddressSanitizer ; `gs-vulkan` / `gs-opengl` : l'original dessiné tant que le remplacement n'est pas prêt, puis le remplacement, et un remplacement dessiné plus petit que sa taille lu dans ses niveaux réduits ; ces deux contrôles échouent bien quand on remet le chargement bloquant ou qu'on retire les niveaux réduits ; nouveau décodeur : mêmes pixels que l'ancien sur 600 textures du pack de l'utilisateur ; `gs` : lecture d'une ligne de texels identique à la lecture pixel par pixel ; parties en temps réel 1080p x2 avec le pack HD x4 de l'utilisateur, 4 minutes jusqu'au combat Gohan contre Vegeta : images en retard 6 991 → 442 (181 sans pack), dont combat 1 457 → 72 (8 sans pack), plus long arrêt 749 → 123 ms, le même qu'au démarrage sans pack ; captures avant / après semblables). ⚠ Steam Deck et Windows non mesurés.
- **Demande de l'utilisateur :** charger toutes les images du pack HD (le jeu d'origine pour celles qui manquent), et corriger les baisses d'images par seconde dans les cinématiques et les combats pour garder la fréquence choisie dans les options.
- **Analyse :**
  - **à-coups (ISSUE-120)** : chaque PNG était décodé au premier affichage de sa texture, sur le thread du rendu : 35 ms en moyenne par texture du pack x4, jusqu'à 160 ms (moitié dans la lecture bit par bit des codes de Huffman, un cinquième dans les filtres PNG). Partie de 90 s jusqu'à la boule de cristal et au combat contre Vegeta, au rythme réel : arrêt de 769 ms au début de la cinématique ;
  - **lenteur continue** : une fois les textures chargées, le GPU mettait 12,6 ms par image dans la cinématique avec le pack, contre 1,35 ms sans (mesure du temps de chaque envoi). Le shader lit les remplacements dans un tampon, texel par texel ; une texture de 2048 × 2048 affichée sur un petit personnage fait des lectures très éloignées les unes des autres (presque toutes hors du cache du GPU). Sur 5 400 images : 1 227 en retard avec le pack, 24 sans ;
  - **combat** : une fois les niveaux réduits en place, il restait ~3 ms de CPU par image pour nommer les textures : ~3 textures par image sont envoyées à nouveau par le jeu à une autre adresse, et donc décodées pixel par pixel (fonction générique) puis passées à l'empreinte FNV-1a (qui ne peut pas changer : elle donne les noms des fichiers des packs) ;
  - **taille du tampon** : 256 Mio de remplacements dépassent la limite de lecture de certains GPU (128 Mio pour lavapipe, l'OpenGL de Mesa et Direct3D 11), trouvé par la validation Vulkan des tests.
- **Décision :**
  - `engine/graphics/ps2_texcache.cpp` (nouveau) : des threads de priorité basse (nice 10 sous Linux, BELOW_NORMAL sous Windows ; nombre : moitié des threads de la machine moins 2, entre 1 et 4) décodent **tout le pack** en mémoire dès le lancement, dans la limite d'un quart de la RAM (`PS2_RUNNER_TEXTURE_CACHE_MB` pour une autre limite). Une texture que le jeu affiche avant d'être prête passe en tête de file ; l'original est dessiné en attendant (quelques images). Budget plein : les textures affichées le moins récemment font de la place. Une texture demandée pendant que le préchargement la décode est gardée comme une demande, même au-delà du budget (sinon le résultat était jeté et la demande perdue : course trouvée par les tests `gs-vulkan` / `gs-opengl`, qui échouaient de temps en temps). Le thread du rendu ne décode plus jamais de PNG ;
  - les textures absentes du pack restent celles du jeu (lues sur le disque comme toujours) : rien à faire de plus ;
  - **niveaux réduits** : chaque remplacement est suivi de ses versions réduites de moitié en moitié jusqu'à 1 × 1 (moyenne 2 × 2 pondérée par l'alpha, pour ne pas assombrir les bords transparents), faites par les mêmes threads ; le shader choisit le niveau le plus proche du nombre de texels par pixel (dérivées prises au début de `main`) et le lit en bilinéaire (mélanger deux niveaux coûtait 50 % de temps GPU de plus en combat, 5 au lieu de 3,3 ms par image). Un remplacement affiché à sa taille ou plus grand est lu comme avant (même formule) ;
  - DEFLATE lu par table (codes de 9 bits au plus en une lecture, tampon de 64 bits) et filtres PNG en une boucle par type : 42 → 22 ms par texture ; CRC-32 par table constante ;
  - nommage : la réponse de la dernière recherche resservie tant qu'aucune page n'a changé dans la même image (98,5 % des appels en combat) ; textures à nommer lues ligne par ligne par les tables des transferts rapides (`ps2_gs_read_row`, PSMCT32 / PSMT8 / PSMT4) ;
  - tampon des remplacements créé une fois à sa taille finale (il grandissait par doublements, chaque fois recopié en entier) et limité à ce que le GPU sait lire (`Dev::max_storage`) ;
  - runner : `PS2_RUNNER_TEXTURE_WAIT=1` attend la fin du préchargement avant de démarrer le jeu (parties scriptées reproductibles) ; ligne `runner: texture cache …` en fin de partie.
- **Limites ⚠ :** le pack x4 de l'utilisateur occupe 8,8 Gio en mémoire une fois décodé avec ses niveaux réduits ; sur une machine de 16 Gio (Steam Deck), la limite d'un quart de la RAM en garde 4 Gio, le reste est décodé à la demande (l'original quelques images à la place). Le préchargement prend environ une minute au lancement et occupe des cœurs pendant ce temps (priorité basse). Le remplacement d'un sprite plus petit que sa taille est un peu plus doux qu'avant (moyenne des texels, voulu) ; un passage d'un niveau au suivant peut se voir sur une surface qui s'éloigne (pas de mélange) ; le filtrage ne suit pas l'anisotropie. En combat, il reste quelques arrêts de 50 à 65 ms avec le pack (aucun sans pack) : non analysés.

## DEC-107 — Packs de textures : images nommées par leur place sur le disque, et images d'une texture entière pour les sprites

- **Date :** 2026-12-05. **Statut :** Testé (`gs-vulkan` / `gs-opengl` : une image du pack nommée par sa place couvre la zone stockée en haut à gauche de la texture, même quand le sprite n'en lit qu'une partie ; une image de la texture entière remplace un sprite qui n'en lit qu'une partie ; ces contrôles échouent bien sans le nouveau repli ; partie réelle avec le pack HD x4 de l'utilisateur : 4 307 images sur 4 307 nommées depuis le disque, écran « PRESS START BUTTON » et menu principal (ストーリー, 対戦, 天下一武道会) en HD : 3 → 30 puis 9 → 54 textures remplacées). ⚠ Le module qui lit les originaux sur le disque (`dbz_texplaces.c`) n'a pas de test unitaire (il lui faudrait une image disque) ; il est vérifié par la partie réelle.
- **Demande de l'utilisateur :** les images de menu du pack (mode histoire, écran « press start », personnages du championnat du monde) ne sont pas remplacées.
- **Analyse :**
  - la moitié du pack (4 307 PNG sur 8 472) est nommée `DATA_JP/eNNNN_0x…_tNNN.png` par DBZ Studio (DEC-102) : textures dont la taille stockée n'est pas celle annoncée au GS (2^TW × 2^TH). Leur nom par empreinte ne peut pas être connu sans le jeu (le reste de la texture est la mémoire qui suit). Le jeu les ignorait (ISSUE-119) ;
  - les PNG nommés par empreinte viennent aussi du disque : l'empreinte couvre toute la texture. Un sprite qui n'en lit qu'une partie (DEC-078) a le nom de cette zone : il ne trouvait pas l'image non plus.
- **Décision :**
  - `ps2_texpack` lit ces noms de place (`ps2_texpack_places`) ; un fichier à la racine d'un mod prend le nom du dossier `textures` du mod (`DATA_JP`) ;
  - `games/dbz_budokai/dbz_texplaces.c` (côté jeu, au lancement) lit chaque original dans `/USR/DATA_JP.AFS` (archive #AMT, lecture seule, chaque entrée une fois, tailles et décalages vérifiés), le décode et le nomme par l'empreinte de ses w × h pixels stockés (`ps2_texpack_hash_rect`), puis les rend au pack (`ps2_texpack_name_places`) avec la zone qu'ils couvrent ;
  - rendu (`pack_area` dans `ps2_gpu.cpp`) : quand le nom de la zone lue n'est pas dans le pack, la texture entière, puis les zones stockées connues de même taille GS (la zone lue doit être dedans) ; l'image trouvée est dessinée sur sa zone. Le résultat est gardé avec les noms déjà vus (une fois par contenu). L'export garde le nom de la zone lue.
- **Limites ⚠ :** la zone stockée est supposée en haut à gauche de la texture (vrai pour les écrans vus) ; le pack décodé passe de 8,8 à 14,7 Gio en mémoire avec ces images (au-delà du quart de la RAM, le reste se charge quand le jeu l'affiche) ; écran du championnat du monde (portraits) pas atteint par la partie scriptée.

## DEC-108 — Résolution native : le jeu dessiné à la taille de l'image à l'écran, fin des x2 / x3 / x4

- **Date :** 2026-12-05. **Statut :** Testé (test `gs-vulkan` / `gs-opengl` `hd_native` : une image 64 × 32 dessinée en 100 × 50, bords des triangles aux pixels attendus (49/50, 24/25), texels lus en `x × 16 / 25`, retour à 64 × 32 avec l'échelle 1 ; test `live` : tailles envoyées au rendu pour une fenêtre 1280 × 720 (960 × 720 en 4:3), 1280 × 800 en 4:3 (1066 × 800) et en 16:10 (1280 × 800) ; partie réelle 1280 × 800 : captures exactement de 1280 × 800, menus 2D nets, combat en 3D correct, cadrage identique à l'ancienne version). ⚠ Steam Deck non mesuré ; Windows (Direct3D 11) non essayé.
- **Demande de l'utilisateur :** que la résolution du jeu soit celle de la fenêtre ou du plein écran (1280 × 720 → 1280 × 720, Steam Deck 1280 × 800 → 1280 × 800), plus de x2 / x3 / x4 ; baisses d'images par seconde sur le Steam Deck liées à la résolution.
- **Analyse :** l'échelle était un entier (x1 à x4) choisi d'après la hauteur de la fenêtre. Sur le Steam Deck (800 lignes) AUTO donnait x1 (448 lignes agrandies à 800, flou) ; x2 dessinait 1280 × 896 puis réduisait (plus de pixels que l'écran). Une échelle fractionnaire par axe donne exactement les pixels de l'écran.
- **Décision :**
  - `ps2_gpu.cpp` : échelle `n/d` par axe (`Scale`) ; le pixel i de l'image lit le pixel GS `i × d / n` ; `d = 1` refait exactement l'ancien calcul entier. `ps2_gpu_set_native(w, h)` donne la taille voulue ; à chaque image, `native_scale` calcule `n = max(taille à l'écran, taille de la console)`, `d = taille de la console` (fraction réduite ; image par trame : hauteur doublée), réduite d'un huitième tant que la mémoire du rendu ne suffit pas ;
  - shaders : `den` dans les constantes ; sommets, ciseaux, sprites, textures HD et remplacements des packs suivent `n/d` (calcul entier gardé quand `d = 1`) ;
  - `ps2_live.c` : en AUTO, la taille de l'image à l'écran (`ps2_window_picture_size`, même calcul que l'affichage : proportions gardées, 4:3 ou 16:9/16:10) est envoyée au rendu quand elle change. DYNAMIC (désactivé par défaut) baisse cette taille d'un huitième à la fois, jusqu'à la moitié ;
  - page グラフィクス : レンダリング = NATIVE ou OFF (résolution de la console) ; un `internal_scale = 2..4` d'un ancien display.ini donne NATIVE ;
  - journal : `native=LxH` sur les lignes `live: minute`.
- **Mesures (ce PC, RTX 5060, pack HD x4, 4 minutes en temps réel jusqu'au combat, fenêtre 1280 × 800) :** NATIVE 1280 × 800 : 372 images en retard sur 14 400 (2,6 %), 117 pendant la minute du combat ; ancienne version (x1 : 640 × 448 agrandi) : 186 (1,3 %), 48. NATIVE dessine 3,6 fois plus de pixels ; temps d'attente restant 110 s contre 140 s sur 240 s.
- **Limites ⚠ :** sur le Steam Deck, 1280 × 800 dessine 3,6 fois plus de pixels que l'ancien x1 que donnait AUTO : non mesuré ; DYNAMIC est le recours (jusqu'à 640 × 400). Une échelle non entière rend certains bords de sprites 2D un peu irréguliers (pixels de la console de 1 ou 2 pixels d'écran) ; les textures et les packs ne changent pas.

## DEC-109 — Version bêta Android : APK avec le lanceur et le jeu recompilé sur le téléphone

- **Date :** 2026-12-05. **Statut :** Implémenté ; jamais lancé sur un téléphone ni un émulateur Android ⚠ (aucun appareil ici ; télécharger un émulateur demande l'accord de l'utilisateur). Testé hors appareil : test `fiber` (changement de pile arm64 en assembleur, exécuté par qemu-aarch64 en O0 et O2 ; il échoue bien quand on retire la restauration de d8/d9 ou de x21/x22) ; moteur + jeu compilés pour arm64 (musl, Zig) et lancés sans fenêtre par qemu-aarch64 : 3 000 VBLANK avec START pressé, images identiques au bit près à la même version x86-64, mêmes compteurs (son, disque, GS, VU1) ; puis 14 400 VBLANK (4 min) avec 9 appuis scriptés : 14 400 images identiques au bit près, mêmes compteurs (menus et chargements ; arrivée jusqu'au combat non vérifiée ⚠) ; module du jeu compilé avec les options du lanceur Android et lié à `libps2game.so` : ses 50 symboles y sont tous ; APK construit, signé et vérifié par `apksigner` (build du commit 355592f, avec DEC-110 : 58 Mio, arm64-v8a, `targetSdkVersion` 35, SHA-256 `923ee635…fe87401` ; la version publiée sera reconstruite avec son numéro).
- **Demande de l'utilisateur :** une version bêta du lanceur et du jeu recompilé pour Android en APK, construite pour la prochaine version seulement (les suivantes ne la construisent que sur demande), icône provisoire : l'image fournie par l'utilisateur.
- **Analyse :**
  - une app Android ne peut exécuter des programmes que depuis son dossier de bibliothèques natives (règle W^X d'Android 10) ; elle peut charger (dlopen) une bibliothèque écrite dans son propre stockage ;
  - bionic (et musl) n'ont pas `getcontext` / `makecontext` / `swapcontext` utilisés par les fibres des threads du jeu (DEC-018) ;
  - le jeu recompilé n'appelle aucune fonction de la bibliothèque C (seulement le runtime `ps2_*`) : il peut être lié sans bibliothèque C ;
  - le rendu demande Vulkan 1.3 (rendu dynamique, écritures depuis le shader de pixels) : Adreno 6xx/7xx et Mali récents avec un pilote à jour.
- **Décision :**
  - `engine/platform/ps2_fiber.c` : sur arm64 sans glibc (Android, musl), changement de pile en assembleur (x19-x30 et d8-d15 sauvegardés sur la pile, AAPCS64) ;
  - CMake (Android) : `libps2game.so` (le runner, son `main` devient `SDL_main`) et `libps2launcher.so` ; les recompilateurs restent des programmes ;
  - `android/` : `LauncherActivity` donne au code natif les dossiers (`PS2_ANDROID_LIBDIR`, `PS2_ANDROID_APK`, `PS2_ANDROID_STORAGE`), demande l'accès à tous les fichiers (l'ISO et les packs restent où le joueur les a mis) et lance `GameActivity` (processus `:game`, une partie par processus) avec les arguments et les variables `PS2_*` du lanceur ;
  - lanceur (Android) : programmes rangés comme `lib*.so` (`libps2recomp.so`, `libps2vurecomp.so`, `libzig.so`) ; en-têtes du moteur et bibliothèque de Zig réduite (39 Mio : std, compiler_rt, en-têtes musl arm64) copiés de l'APK vers `<données>/toolchain` une fois par APK (noms vérifiés) ; compilation `zig cc -target aarch64-linux-musl -march=native`, liaison `-nostdlib` avec `libps2game.so` (nécessaire par son nom) ; vérification de `game.so` dans le processus du lanceur (`--check-lib` de `libps2game.so`, aucun code du jeu exécuté) ; journal du jeu écrit par le jeu (`PS2_ANDROID_LOG`) ; `display.ini` par défaut : plein écran, DYNAMIC désactivé (DEC-110) ;
  - lanceur (toutes plateformes) : souris et écran tactile (toucher une ligne la choisit, la toucher encore l'ouvre ; glisser ou molette pour défiler ; retour Android = B), essayé par le script de test du lanceur (étape `tap@X:Y` : clic envoyé par la file d'évènements de SDL ; premier clic sur « Mods » : ligne choisie, second : écran des mods ouvert) ; un pack .zip qui n'a que des images nommées par leur place sur le disque (DEC-107) n'est plus refusé à l'import (test `launcher`) ;
  - `scripts/package_android.sh WORKDIR ICONE` : NDK r27d, build-tools 35, plateforme 35 (SHA-1 de l'index de Google), SDL3 et Zig vérifiés comme pour les autres paquets ; Android 10 (API 29) et plus, arm64-v8a, pages de 16 Kio acceptées ; clé de signature créée une fois dans WORKDIR (hors dépôt) ; l'icône est donnée à la construction et n'est pas dans le dépôt (image d'un personnage protégée : provisoire, choisie par l'utilisateur) ;
  - les builds suivants ne fabriquent pas l'APK (script lancé à la main, pas dans `package_local.sh` ni la CI).
- **Limites ⚠ :** jamais lancé sur un appareil : démarrage de Zig sous Android (filtre seccomp des apps), exécution des programmes depuis le dossier des bibliothèques, accès aux fichiers et pilotes Vulkan non vérifiés ; commandes tactiles du jeu : DEC-110 ; la compilation du jeu sur le téléphone prend plusieurs minutes et environ 1 Gio de stockage ; à la taille native de l'écran d'un téléphone, le GPU peut ne pas tenir 60 images/s (DYNAMIC baisse la taille jusqu'à la moitié).

## DEC-110 — Android : boutons tactiles à l'écran sans manette, pas de baisse automatique de la résolution par défaut

- **Date :** 2026-12-05. **Statut :** Implémenté ; testé sur PC (tests `touch` et `window`, capture hors écran) ; jamais essayé sur un téléphone ⚠.
- **Demande de l'utilisateur :** pour la version Android, des boutons tactiles transparents quand aucune manette n'est branchée (câble ou Bluetooth) : en haut L1 L2 à gauche, SELECT START au milieu, R1 R2 à droite ; le stick analogique gauche à gauche ; quatre boutons avec les lettres G P K E du jeu, G = confirmer dans les menus (rond), E = annuler (croix). Aussi : regarder pourquoi la résolution « saute » (« j'ai l'impression qu'il y a un timer »).
- **Cause des sauts de résolution :** le `game.log` de l'utilisateur (4 décembre, paquet v0.0.57, avant DEC-105) montre `scale_downs=2 scale_changes=5` : l'échelle passe de 2 à 1 à la 2e minute puis revient. C'est l'ancienne baisse automatique (DEC-070) : la machine est jugée par fenêtres de 120 images (2 s), et l'échelle baisse après deux fenêtres trop lentes — d'où l'impression d'un minuteur. Depuis DEC-105 (v0.0.58) elle est désactivée par défaut, et depuis DEC-108 elle ne fait que réduire la taille native d'un huitième (option DYNAMIC). Le `display.ini` par défaut d'Android l'activait (DEC-109) : il la désactive désormais, comme sur PC. Le mouvement inverse (retour à la taille d'avant) venait d'un changement de réglage, pas d'une minuterie.
- **Choix (boutons) :**
  - `engine/input/ps2_touch.c` (sans SDL, testé seul) : place des commandes d'après le petit côté de l'écran, suivi de 10 doigts, état en 64 bits passé du fil de la fenêtre à celui de la manette (atomique) ; un doigt posé sur le stick le garde jusqu'à ce qu'il soit levé ; un doigt sur un bouton peut glisser vers un autre ;
  - correspondance par la table habituelle (`ps2_input`), comme une manette positionnelle, aux places des lettres du jeu (écran « 操作方法を覚えろ ») : G (garde) = sud (croix), E (Ki) = est (rond), P (poing) = ouest (carré), K (pied) = nord (triangle) ; L2 / R2 = gâchettes enfoncées à fond ; SELECT / START ; stick = stick gauche (pleine course au bord du cercle) ;
  - placement : losange **en bas à droite** : K en haut, P à gauche, E à droite, G en bas (première version : G à droite et E en bas, corrigée à la demande de l'utilisateur) ;
  - dessin par la fenêtre (`ps2_window_present`, au-dessus de l'image) : disques et cases blancs translucides, plus opaques quand ils sont appuyés ; lettres avec la police intégrée de SDL (aucune image du jeu) ;
  - masqués et relâchés dès qu'une manette est branchée (`ps2_host_input_count`), une manette en cours d'utilisation l'emporte toujours ;
  - activés par défaut sur Android ; `PS2_RUNNER_TOUCH=1` les montre sur PC (écrans tactiles, tests), `=0` les cache.
- **Complément (demande de l'utilisateur : G confirme et E annule dans les menus, changé dans le jeu, Android seulement pour le moment) :**
  - la version japonaise valide au rond et annule à la croix ; il faut donc la croix (G) pour valider et le rond (E) pour annuler dans les menus, sans toucher aux combats (G = garde, E = Ki) ;
  - analyse : un module de trace (hors dépôt) a noté chaque lecture des blocs manette du jeu (`0x4ea560 + port × 0xb8` : +0xc tenu, +0xe appuyé, +0x10 relâché, +0x12 / +0x72 répétition, +0x6c… stick droit en boutons ; remplis par `0x150450`) pendant une partie scriptée jusqu'au combat contre Raditz. Les menus lisent « appuyé » et « répétition » à des adresses fixes, dans plus de 140 fonctions ; le combat lit les mêmes champs par `0x194a00` et `0x1945b0` (appelées par `0x193850`, elle-même appelée par `0x19c3e0`, la tâche de mise à jour du combat, une fois par image de combat, jamais dans les menus) ;
  - choix (piste PADMAN proposée par l'utilisateur) : la manette présentée au jeu a rond et croix échangés (boutons et pressions, `ps2_input_swap_confirm`), sauf pendant les images où `0x19c3e0` tourne (greffe `fight_input` de `dbz_graft.c`, `dbz_graft_in_fight`). Modifier les 140 fonctions des menus a été écarté (trop de cas, risque d'en oublier) ; échanger les bits dans les blocs du jeu aussi (le combat lit les mêmes champs) ;
  - activé par défaut sur Android, désactivé sur PC (`DBZ_CONFIRM_CROSS=1` / `0` force l'un ou l'autre) ; les menus de la greffe (グラフィクス, EXIT) suivent, ils lisent les mêmes champs.
- **Tests (complément) :** `input` : échange rond / croix avec les pressions, deux fois = inchangé. Parties scriptées avec `DBZ_CONFIRM_CROSS=1` : en appuyant sur la croix, le jeu va de l'écran titre au combat contre Raditz (19 500 VBLANK ; 2 411 images de combat sans échange, 17 081 avec) ; en appuyant sur rond, il revient à l'écran titre (annulation). Version PC par défaut inchangée (tests existants au rond, 38/38).
- **Tests :** `touch` : chaque commande à sa place sur 2400 × 1080, 1280 × 720 et en portrait, bouton DualShock 2 obtenu (G croix, E rond, P carré, K triangle, L2 / R2 pression 0xff), stick (centre, pleine course, au-delà du bord), plusieurs doigts, glissement de G vers E, doigt du stick qui passe sur START sans l'appuyer, manette prioritaire, plus de doigts que suivis. `window` : doigt posé sur G par un événement SDL → croix appuyée ; manette branchée → masqué et relâché. Capture hors écran (pilote logiciel) vérifiée à l'œil. APK reconstruit avec ces boutons (`libps2game.so` les contient), signature vérifiée.
- **Limites ⚠ :** tailles choisies sans téléphone (stick 16 % du petit côté, boutons 6,8 %) ; échange rond / croix : la première image d'un combat est encore échangée (décision prise sur les 2 dernières VBLANK) ; menu pause et écrans pendant un combat non vérifiés (si la tâche du combat y tourne, ils gardent rond = valider) ; ki au rond en combat non vérifié à l'image près (vérifié par le compteur d'images sans échange) ; non vérifié que les menus du jeu réagissent au stick (pas de croix directionnelle à l'écran, demande de l'utilisateur) ; pas de retour haptique ; les boutons recouvrent l'image sur un écran 4:3.

## DEC-111 — Android : le lanceur démarre ses programmes avec posix_spawn

- **Date :** 2026-12-05. **Statut :** Testé sur PC (même code activé par `PS2_LAUNCHER_SPAWN`) ; correction pas encore essayée sur le téléphone ⚠.
- **Problème (signalé par l'utilisateur, v0.0.60 sur son téléphone) :** avant toute recompilation, le lanceur affiche `…/lib/arm64/libps2recomp.so: That operation is not supported`. C'est le message de `SDL_Unsupported()` : SDL3 n'a pas de gestion des processus sous Android (`src/process` n'est compilé que `if(NOT ANDROID)` dans son CMakeLists ; Android reçoit la version vide). Les essais hors appareil de DEC-109 n'avaient pas lancé le lanceur Android lui-même : ce cas n'était pas couvert.
- **Décision :** sous Android, `Proc` (lancement, sortie vers `build.log`, attente, arrêt) utilise directement `posix_spawn` / `posix_spawnp` (bionic, API 28 et plus ; l'APK demande l'API 29), un tube non bloquant pour la sortie, `waitpid(WNOHANG)` et `kill(SIGKILL)`. L'environnement vient de `SDL_GetEnvironmentVariables`. Ailleurs, rien ne change (`SDL_CreateProcess`). `PS2_LAUNCHER_SPAWN` choisit le même code sur Linux pour le tester.
- **Tests :** lanceur Linux compilé avec `PS2_LAUNCHER_SPAWN` : `--check-toolchain` OK ; `--build` de l'ISO complet : 18 programmes lancés (recompilateurs EE et VU1, 14 compilations en parallèle, édition de liens, `--check-lib`), `game.so` prêt en 92 s, journal complet. Le lanceur normal passe toujours `--check-toolchain`. APK reconstruit.
- **Limites ⚠ :** l'arrêt d'une compilation en cours (`proc_kill`) n'a pas été essayé ; exécution de `libzig.so` depuis le dossier des bibliothèques sur un vrai téléphone toujours non vérifiée (ISSUE-122).


## DEC-112 — Rendu sans interlock de pixels (téléphones) : dessins regroupés par couches

- **Date :** 2026-12-05. **Statut :** Testé sur PC (chemin sans interlock forcé, images identiques au bit près) ; gain sur le téléphone non mesuré ⚠.
- **Problème (vidéo de l'utilisateur, Galaxy S24 Ultra, Snapdragon, v0.0.61) :** le jeu tourne mais lentement. Images enregistrées par seconde dans la vidéo (l'enregistreur d'écran n'enregistre une image que si l'écran change) : logos ≈ 45, boule de cristal et écran titre ≈ 13, menus 9 à 12, menu principal 20 à 30.
- **Cause probable :** sans l'interlock de pixels ordonné (`VK_EXT_fragment_shader_interlock`, absent des GPU de téléphone ⚠ à confirmer par la ligne `runner: renderer vulkan … (no pixel interlock)` du `game.log`), le rendu découpait chaque lot de primitives en suites de primitives qui ne se recouvrent pas (DEC-042) : une passe de dessin et une barrière par suite. Sur PC, en forçant ce chemin (`PS2_VK_NO_INTERLOCK=1`, RTX 5060, échelle 2, 3 000 VBLANK depuis le démarrage avec START) : 2 172 817 passes au lieu de 11 987 (≈ 720 par image au lieu de 4), 56 s au lieu de 19 s. Sur un GPU à tuiles, chaque barrière vide le travail en cours : bien plus coûteux encore.
- **Décision :** chaque primitive va dans la première **couche** après toutes les primitives en attente dont la boîte recouvre la sienne ; une passe par couche, dans l'ordre des couches (`layer_for` / `order_layers`, `engine/graphics/ps2_gpu.cpp`). Deux primitives d'une couche ne partagent aucun pixel, et de deux primitives qui en partagent, la première est dans une couche plus basse : le résultat est celui de l'ancien découpage. Il n'y a jamais plus de couches que d'anciennes suites (par récurrence : une primitive de la suite g ne recouvre que des primitives de suites plus basses). Les boîtes sont rangées dans des cases de 64 × 64 pixels du GS pour ne comparer que les voisines. Rien ne change avec l'interlock (un seul dessin par lot) ; le code commun sert Vulkan, OpenGL et Direct3D 11.
- **Tests :** `gs-vulkan` et `gs-opengl` (les deux chemins, lavapipe et RTX 5060) : nouveau cas de deux piles de trois sprites opaques éloignées : 3 passes au lieu de 5, la dernière de chaque pile visible. Partie sur PC sans interlock, échelle 2, avec START : 6 000 VBLANK (2 965 images différentes, scènes 3D comprises) identiques au bit près avant / après (sommes par image) ; 3 000 VBLANK identiques aussi au chemin avec interlock. Passes : 18 844 118 → 2 510 046 sur 6 000 VBLANK (÷ 7,5) ; temps 420 → 174 s (mesure bruitée : deux parties en parallèle). 38/38 ctest.
- **Limites ⚠ :** gain sur le téléphone non mesuré ; il reste ≈ 400 passes par image dans les scènes 3D (les triangles voisins d'un modèle ont des boîtes qui se recouvrent) ; chaque lot attend toujours la fin du GPU (DEC-015) ; à la taille native de l'écran, le jeu est dessiné deux fois (taille de la console et taille native).

## DEC-113 — Android : journaux copiés dans Download/DBZ-Budokai

- **Date :** 2026-12-05. **Statut :** Testé sur PC (même code activé par `PS2_LAUNCHER_LOG_EXPORT`) ; pas encore essayé sur le téléphone ⚠.
- **Problème (utilisateur) :** `build.log` et `game.log` sont dans le dossier privé de l'application (`/data/data/org.ps2native.dbzbudokai/files/…`) ; sans ordinateur (et sans root), impossible de les lire ou de les envoyer depuis le téléphone. Ils sont nécessaires pour mesurer la vitesse (ISSUE-126 : lignes `runner: renderer` et `runner: live frames= late=`).
- **Décision :** le lanceur Android copie chaque journal modifié dans le stockage partagé, `Download/DBZ-Budokai/build-log.txt` et `game-log.txt` (extension `.txt` : un gestionnaire de fichiers les ouvre et peut les partager). Vérification au plus toutes les 2 s, tant que le lanceur tourne : pendant la partie il est en pause, la copie se fait au retour au lanceur (ou au prochain démarrage de l'app). Il utilise l'accès à tous les fichiers déjà demandé pour l'ISO ; sans cet accès, la copie échoue sans gêner et est retentée. Le message « La compilation a échoué » d'Android indique ce chemin. Sur PC rien ne change ; `PS2_LAUNCHER_LOG_EXPORT` active le même code pour les tests (sous `$HOME/Download`).
- **Tests :** lanceur de test sur PC avec `HOME` et `XDG_DATA_HOME` de test : les deux journaux copiés en 0,4 s au démarrage, à l'octet près ; une ligne ajoutée à `game.log` pendant que le lanceur tourne est dans la copie moins de 4 s après. Test `launcher` du lanceur normal toujours OK.
- **Limites ⚠ :** non essayé sur le téléphone (droits d'écriture dans Download avec l'accès à tous les fichiers à confirmer) ; si l'app est fermée de force juste après la partie, la copie attend le prochain démarrage du lanceur ; le dossier privé garde l'original.

## DEC-114 — Bilan de vitesse périodique dans le journal du jeu

- **Date :** 2026-12-05. **Statut :** Testé sur PC ; pas encore vu sur le téléphone ⚠.
- **Problème :** le `game-log.txt` envoyé par l'utilisateur (v0.0.62, Galaxy S24 Ultra) confirme `runner: renderer vulkan Adreno (TM) 750 (no pixel interlock)` (la cause supposée par DEC-112), mais n'a pas la ligne `runner: live frames=` : elle n'est écrite qu'à la fin normale du jeu, et Android arrête le processus du jeu sans passer par là.
- **Décision :** toutes les `PS2_RUNNER_STATS_EVERY` VBLANK (600, soit environ 10 s, par défaut sous Android ; rien par défaut sur PC), le runner écrit `runner: live period vblank= seconds= vblanks_per_s= fps= late= stalls= black= scale=` pour la période écoulée : `vblanks_per_s` est la vitesse du jeu (59,9 = pleine vitesse en NTSC), `fps` les images montrées par seconde. Horloge : `ps2_live_now_ns` (SDL). Les compteurs du rendu GPU ne sont pas inclus (ils changent dans le fil du GS : lecture non synchronisée).
- **Tests :** partie cadencée sur PC avec `PS2_RUNNER_STATS_EVERY=300`, 1 300 VBLANK : une ligne toutes les 5,0 s, `vblanks_per_s=59.9 fps=59.9`.
- **Limites ⚠ :** les lignes n'arrivent dans `Download/DBZ-Budokai/game-log.txt` qu'au retour au lanceur (DEC-113).

## DEC-115 — Où passe le temps : attente du GPU et des fils de travail dans le bilan

- **Date :** 2026-12-05. **Statut :** Testé sur PC ; pas encore vu sur le téléphone ⚠.
- **Problème :** deuxième journal du téléphone (Galaxy S24 Ultra, Adreno 750 sans interlock, échelle 1, 640 × 480) : première minute `frames=3600 late_2_50ms=738 stalls=2155 worst_ms=219.0`, donc 60 % des images ont plus de 50 ms de retard. Le code du jeu passe l'essentiel de son temps à attendre (`idle_skipped` ≈ 96 % de `kernel clock`, l'horloge EE comptée par le runtime) : le frein est sans doute du côté graphique, mais rien ne dit si c'est le GPU, le fil GS (traitement des commandes sur le processeur) ou le fil VIF1/VU1. Les lignes `live period` de DEC-114 n'apparaissent pas dans ce journal (probablement encore la v0.0.62 ⚠ à confirmer). Sur PC sans interlock, échelle 1, titre et menus : ≈ 19 passes et 6,9 envois au GPU par VBLANK.
- **Décision :** la ligne `runner: live period` (DEC-114) ajoute `| ms_per_s ee_wait= vif_idle= gs_idle= gpu=`, en millisecondes par seconde : `ee_wait` = fil du jeu qui attend le fil GS (il n'a jamais plus d'une image d'avance), `vif_idle` / `gs_idle` = fils de travail sans rien à faire, `gpu` = temps passé à envoyer le travail au GPU et à l'attendre (`Dev::run`, autour de `submit()`, compté dans le temps occupé du fil GS). Horloge : `ps2_now_ns` (`timespec_get` du C11 : horloge murale, un changement d'heure fausse une mesure ⚠).
- **Lecture :** `gs_idle` proche de 0 et `ee_wait` élevé → le fil GS freine ; si `gpu` en prend l'essentiel, c'est le GPU (passes, attentes), sinon le traitement des commandes sur le processeur. `vif_idle` proche de 0 → c'est le fil VIF1/VU1.
- **Tests :** partie cadencée sur PC (RTX 5060, échelle 2, avec interlock) : `ee_wait=0 vif_idle=999 gs_idle≈910 gpu≈50` ; ctest 36/36 (hors vu-game / game-boot, trop longs : ISSUE-111).

## DEC-116 — Android : le jeu copie lui-même son journal dans Download

- **Date :** 2026-12-05. **Statut :** Testé sur PC ; pas encore vu sur le téléphone ⚠.
- **Problème :** troisième envoi de l'utilisateur (v0.0.64) : `game-log.txt` ne contient que les deux premières lignes. Le lanceur (DEC-113) l'a copié au tout début de la partie, puis s'est mis en pause ; la copie suivante n'a jamais eu lieu (retour au lanceur sans nouvelle vérification ou application fermée entre-temps ⚠ cause exacte non vue).
- **Décision :** le lanceur Android passe au jeu `PS2_ANDROID_LOG_EXPORT` = `Download/DBZ-Budokai/game-log.txt` (dossier créé d'avance) ; le runner recopie tout son journal à cet endroit à chaque bilan périodique (toutes les 10 s, DEC-114), à l'arrêt demandé par le joueur (avant la fermeture, qu'Android peut interrompre) et à la fin normale. La copie du lanceur (DEC-113) reste pour `build-log.txt` et en secours.
- **Tests :** partie cadencée sur PC avec `PS2_ANDROID_LOG` = le fichier d'erreurs de la partie : copie identique à l'original à la fin, lignes `live period` comprises ; tests `launcher` et `homebrew-selftest` OK.
- **Limites ⚠ :** droit d'écriture du processus du jeu (`:game`) dans Download non vérifié sur le téléphone (même application, même accès à tous les fichiers) ; si le jeu est tué, la copie a jusqu'à 10 s de retard.

## DEC-117 — Banc de mesure reproductible et références de performance

- **Date :** 2026-12-05. **Statut :** Implémenté et testé (mesures sur PC) ; références dans `docs/technical/PERFORMANCE_AUDIT.md`.
- **Problème :** l'audit de performance demandé par l'utilisateur exige de comparer chaque optimisation à une référence enregistrée avant tout changement, avec la régularité des images (1 % low, temps par image) et pas seulement la moyenne.
- **Décision :**
  - `PS2_RUNNER_BENCH` : écarts entre images montrées, enregistrés dans `show` (`engine/platform/ps2_live.c`), résumés par `ps2_live_bench` (moyenne, 1 % low, 0,1 % low, pire image, images de plus de 25 / 50 ms), avec les valeurs brutes dans un fichier au besoin ;
  - temps processeur et mémoire maximale du processus (`getrusage`, hors Windows) ;
  - trous du son par période dans la ligne `live period` ;
  - extensions Vulkan d'accès ordonné aux pixels écrites dans le journal.
  Le script de partie cadencée (4 min, combat compris) reste hors dépôt (`~/.cache/ps2-bench/bench.sh`, décrit dans l'audit).
- **Tests :** 4 chemins mesurés (Vulkan avec et sans interlock, OpenGL, lavapipe). Deux pièges du banc ont été trouvés et écartés : présentation llvmpipe sous le pilote `offscreen`, périphérique son `dummy` trop rapide (vérifié par un programme de test : 48 200 à 48 500 échantillons/s, contre 47 991 à 48 000 et 0 trou sur PipeWire). ctest 36/36 (hors vu-game / game-boot).
- **Limites ⚠ :** pas de GPU autre que NVIDIA sur la machine de mesure ; pas de Windows ni de Steam Deck ; mesures hors écran (pas de vraie VSync).

## DEC-118 — Android : journal du lanceur et variables passées en arguments (émulateur Android)

- **Date :** 2026-12-05. **Statut :** Testé dans l'émulateur Android (le lanceur s'ouvre) ; recompilation et jeu dans l'émulateur non essayés (ISO absente de la machine) ⚠.
- **Contexte :** l'utilisateur a autorisé le téléchargement de l'émulateur Android (dépôt officiel `dl.google.com`) : émulateur 37.3.10, platform-tools r37.0.3, image Android 14 « Google APIs » x86_64 avec traduction ARM64 (`libndk_translation`). Tout est hors dépôt, dans `~/.cache/ps2-android/sdk` ; l'appareil virtuel (8 Go, 6 cœurs, 1080 × 2340, Vulkan relayé vers la RTX 5060) est dans `~/.cache/ps2-android/avd` ; le script de démarrage est `~/.cache/ps2-android/emu.sh`.
- **Problèmes :**
  1. L'APK s'arrêtait 20 ms après son ouverture, sans aucun message : sous Android, la sortie d'erreur d'une application ne va nulle part.
  2. Une fois les messages visibles : « dossiers de l'application inconnus ». Sous un traducteur ARM, le code arm64 a sa propre bibliothèque C et ne voit pas les variables posées par Java avec `Os.setenv`. Le lanceur et le jeu en dépendent (`PS2_ANDROID_*`, `PS2_RUNNER_*`).
- **Décision :**
  - Les deux activités passent aussi leurs variables en arguments `--env=NOM=VALEUR`. `ps2_android_take_env` (`engine/platform/ps2_android_args.h`) les pose et les retire, au début du `main` du lanceur et du runner. Cela marche sur tous les appareils, traduits ou non.
  - Les messages du lanceur Android vont dans logcat (`__android_log_write`, étiquette `ps2-launcher`) et dans `Download/DBZ-Budokai/launcher-log.txt`. Il ne faut pas passer par `SDL_Log` : il réécrit dans stderr, ce qui ferait une boucle.
- **Tests :** dans l'émulateur, le lanceur s'ouvre et s'affiche (capture), et son journal est écrit. Le build PC est inchangé (le code est réservé à Android).
- **Limites ⚠ :**
  - L'émulateur exécute le code arm64 par traduction, sur la RTX 5060 : ses performances ne représentent pas un téléphone (Adreno, Mali).
  - Le jeu n'y a pas été lancé, faute d'ISO.
  - Le texte du lanceur est minuscule en portrait sur un écran de téléphone (ISSUE-128).

## DEC-119 — Lanceur : nouvel essai pour un processeur générique si -march=native échoue

- **Date :** 2026-12-05. **Statut :** Implémenté et testé (test `launcher`, 169 vérifications) ; dans l'émulateur, la relance a bien lieu mais ne suffit pas (voir les limites).
- **Problème :** dans l'émulateur Android, la première compilation par Zig s'arrête sur SIGILL (code 132). Sous la traduction ARM64, la détection du processeur (`-march=native`, même `zig targets`) exécute des instructions que le traducteur refuse.
- **Décision :** si une compilation échoue alors que `-march=native` est utilisé, toutes les parties sont relancées une fois avec un processeur générique (`-mcpu=generic` sur ARM, `-march=x86-64` sur PC). La relance est notée dans `build.log` et dans le journal du lanceur. Sur un appareil où `-march=native` marche, rien ne change.
- **Résultat dans l'émulateur :** la relance a lieu, mais Zig plante encore (SIGSEGV, reproduit à la main avec `-mcpu=generic`). Le traducteur ARM de Google ne sait pas exécuter le compilateur. Ce n'est pas un défaut de l'application : la même recompilation passe sur le Galaxy S24 Ultra de l'utilisateur.
- **Limites ⚠ :** recompilation et jeu toujours non essayés dans l'émulateur. Piste : un APK x86_64 pour l'émulateur, avec Zig, le lanceur et le jeu natifs, sans traduction ; il resterait non représentatif des performances d'un téléphone.

## DEC-120 — Écrans rapides : limite d'images réglable, fréquence de l'écran, V-sync adaptative, sans image inventée

- **Date :** 2026-12-05. **Statut :** Testé (tests `live` et `window`, parties de 1 et 4 min hors écran) ; jamais vu sur un écran à haute fréquence ni avec VRR ⚠.
- **Choix de l'utilisateur :** dépasser 60 Hz par l'affichage, sans interpolation. Le jeu calcule toujours une image par VBLANK (59,94 par seconde en NTSC, 50 en PAL) et sa vitesse ne change jamais (CLAUDE.md §13).
- **Décision :**
  - `display.ini` `fps = auto | max | 10..300` (l'ancien `fps = 30 / 60` reste lu). C'est une **limite d'images montrées par seconde**, pas une vitesse :
    - `auto` (par défaut) : avec V-sync, la fréquence de l'écran. Sur un écran de 60 Hz ou plus, toutes les images du jeu sont montrées. Sur un écran plus lent (50 Hz), une partie est sautée, sinon l'attente de la V-sync ralentirait le jeu lui-même (la présentation se fait sur le fil du jeu) ⚠ jamais essayé sur un écran de 50 Hz ;
    - de 10 à 300 : au-dessus de 59,94, rien ne change, puisqu'aucune image n'est inventée. En dessous, les images montrées sont réparties régulièrement : une sur k quand la limite divise la cadence du jeu (30, 20, 25 en PAL…), sinon par un reste cumulé (45 : 3 sur 4) ;
    - `max` : aucune limite.
  - `vsync = 0 | 1 | adaptive` : en adaptative, une image en retard est montrée tout de suite (déchirure possible) au lieu d'attendre le rafraîchissement suivant. Si le pilote ne la propose pas, la V-sync normale reste active.
  - Fréquence de l'écran lue par SDL (écran de la fenêtre, relue toutes les 2 s). Une ligne `live: screen … Hz, game … pictures/s, vsync …, limit …: …` dit comment les images tombent sur l'écran :
    - **régulier** si l'écran est un multiple de la cadence du jeu à 0,5 % près (60, 120, 240 Hz). Écart des horloges : sur un écran de 60,000 Hz, une image reste un rafraîchissement de plus environ toutes les 16 s (59,94 contre 60) ; c'est inévitable sans accélérer le jeu ;
    - **irrégulier sans VRR** sur 144 ou 165 Hz : les images restent alternativement 2 et 3 rafraîchissements. Seul un écran FreeSync / G-Sync (VRR) actif, ou une fréquence multiple (120, 240 Hz), les rend régulières.
  - VRR : SDL ne permet ni de l'activer ni de le détecter. Le VRR est activé par le pilote et le bureau (souvent en plein écran). Le moteur présente déjà chaque image à son heure exacte (DEC-028) : avec VRR actif, l'écran suit ces 59,94 Hz.
  - Bilan périodique : `fps=` compte maintenant les images réellement montrées ; nouveau champ `refresh=`.
  - Page グラフィクス du jeu : la ligne 30/60 règle 30 ou `auto`. Une autre limite de `display.ini` (45, max…) est gardée tant que la ligne n'est pas changée. Même chose pour la V-sync adaptative tant que la ligne reste sur ON.
- **Mesures** (RTX 5060, hors écran, `PERFORMANCE_AUDIT.md`) :
  - `auto`, 4 min : 59,89 images/s, 1 % low 53,00, 6 images de plus de 25 ms, 161 s de processeur. La référence était 59,89 / 53,07 / 6 / 165 s : pas de régression.
  - Limite 30 : 29,87 images/s ; limite 45 : 44,88. Dans les deux cas, le jeu garde 59,9 VBLANK/s.
  - Les écrans du poste (Wayland) sont bien lus à 60,000 Hz ; hors écran, SDL ne connaît pas la fréquence (`refresh unknown`, aucune limite).
- **Limites ⚠ :** aucun écran de 120, 144 Hz ni VRR ici ; Windows, Android et Steam Deck non essayés. La page グラフィクス ne propose pas encore les valeurs auto, max ou personnalisées : elles passent par `display.ini`.

## DEC-121 — Lectures du disque mesurées ; aucun cache ajouté

- **Date :** 2026-12-05. **Statut :** Testé (partie scriptée de 4 min, RTX 5060).
- **Demande :** « mets en cache si il le faut pour mieux charger ». Avant d'ajouter un cache, mesurer.
- **Décision :** `disc_read` (`engine/host/ps2_runner.c`) est chronométré. Le bilan donne `disc=` (ms de lecture par seconde), `disc_worst_ms=` et `disc_mib=`. Pas de cache : la pire lecture à froid prend 2,6 ms, loin d'une image (16,7 ms).
- **Correction :** les 6 images de plus de 50 ms des parties de référence ne viennent pas des chargements de l'intro, mais des 6 premières images après le démarrage (création des pipelines et des textures du GPU).
- **Limites ⚠ :** disque NVMe ici ; disque dur, carte SD et stockage de téléphone non mesurés.

## DEC-122 — Profil matériel : processeur, GPU et RAM mesurés au démarrage

- **Date :** 2026-12-05. **Statut :** Testé (test `hwprofile`, 16 vérifications ; parties sur 1 à 2 cœurs simulés avec `taskset` ; PC portable Windows réel).
- **Demande de l'utilisateur :** « plus il y a de fils mieux ça doit tourner, sinon tu bloques la résolution » ; « ne te base pas que sur le GPU ».
- **Décision :** module `engine/platform/ps2_hwprofile.{c,h}` :
  - fils utilisables (affinité du processus), RAM, vitesse d'un cœur et de tous les cœurs ensemble. La mesure est un petit travail entier fixe (chaîne dépendante, sans branche), avec un échauffement puis le meilleur de 5 essais. 100 = un cœur de Ryzen 5 5600. GCC et Clang donnent le même score à 10 % près ;
  - type de GPU (logiciel, intégré, dédié) et sa mémoire, lus par Vulkan (`deviceType`, tas DEVICE_LOCAL) ; OpenGL reconnaît llvmpipe, softpipe et SwiftShader ;
  - `ps2_hw_pick` choisit le profil :
    - **bas** (résolution de la console) : GPU logiciel, GPU sans interlock ou cœur < 50 ;
    - **moyen** (au plus 2 fois les lignes de la console) : GPU intégré, 2 fils ou moins, ou cœur < 75 ;
    - **haut** : sans limite.
  - Le profil ne limite que la résolution laissée sur `auto` (`ps2_live_set_max_scale`), jamais un réglage choisi par le joueur, ni la vitesse du jeu. Avec un seul fil, les fils VIF / GS ne sont pas lancés. `PS2_RUNNER_PROFILE=off` désactive le profil. Ligne de journal : `runner: hardware profile low|medium|high: …`.
- **Mesures** (`PERFORMANCE_AUDIT.md` §3 ter) : bureau Ryzen 5 5600 : cœur 99 à 112, tous 770 à 870 ; PC portable Ryzen 3 5300U : 93 et 652. Profil réel du portable : bas (Radeon intégrée sans interlock).
- **Limites ⚠ :** seuils tirés de deux machines et de simulations ; Steam Deck et téléphones non mesurés.

## DEC-123 — GPU sans interlock : contours exacts des triangles et sprites pour les couches

- **Date :** 2026-12-06. **Statut :** Testé (tests `gs-vulkan` ; images identiques au chemin avec interlock sur 14 400 images, sommes par image).
- **Problème :** sans interlock (AMD, Adreno, Mali), les primitives qui se recouvrent doivent aller dans des passes séparées (DEC-112). Le test par boîtes englobantes voyait des recouvrements qui n'existent pas, par exemple deux triangles d'un même quadrilatère.
- **Décision :** à la résolution de la console (`!hd_on()`), les triangles (type 3) et sprites (type 6) ont leur contour exact. Le test de recouvrement utilise les axes séparateurs sur les coordonnées entières en 1/16 de pixel. Se toucher le long d'un bord n'est pas un recouvrement, grâce à la règle haut-gauche. Les équations des bords sont calculées une fois par primitive, et les entrées d'une tuile sont parcourues de la plus récente à la plus ancienne.
- **Mesures** (RTX 5060 forcée sans interlock, résolution de la console, 4 min) :
  - avant : 58,02 images/s, 1 % low 37,5, 90 images > 25 ms, 144 trous du son, 205 s de processeur ;
  - après : **59,89, 1 % low 51,4, 6 images > 25 ms, 44 trous, 187 s** ;
  - groupes envoyés : 4 977 587 → 1 010 040.
  - Une première version, sans équations précalculées, coûtait plus de processeur qu'elle n'en faisait gagner (54,0 images/s).
- **Limites ⚠ :** en résolution plus haute, les boîtes restent utilisées (arrondis des coordonnées agrandies non prouvés) ; gain sur le PC portable AMD dans `PERFORMANCE_AUDIT.md`.

## DEC-124 — Sans interlock : couches triées, envoi sans attente, relectures ciblées, profileur

- **Date :** 2026-12-06. **Statut :** Testé (suite `ctest` complète ; images identiques avec et sans interlock ; PC portable Windows réel).
- **Problème :** sur le PC portable AMD (sans interlock), `layer_for` prenait 40 % du fil GS ; le fil GS attendait le GPU après chaque envoi ; chaque transfert relisait toutes les images du GPU ; la couche de validation Vulkan, installée sur le portable, coûtait 6 % du fil GS.
- **Décision :**
  - entrées de chaque tuile (16 × 16 pixels) triées par couche croissante, parcourues depuis la plus haute avec arrêt exact ; un contour n'est testé qu'une fois par requête (`shape_seen`) ;
  - envoi au GPU sans attente (`submit_async` / `run_async`) ; l'attente a lieu avant la réutilisation des tampons ;
  - un transfert hôte → mémoire locale ne relit que les tampons qui recouvrent sa destination ; changement de cible ou de texture : dessin seulement, les tampons restent sur le GPU ;
  - validation Vulkan seulement avec `PS2_RUNNER_VALIDATE=1` ;
  - profileur par échantillons `engine/platform/ps2_sampler.c` (`PS2_RUNNER_SAMPLE=fichier` ; Linux / Android : minuteries de temps processeur par fil ; Windows : suspension du fil, seuil de 100 000 cycles) et rapport `tools/profile/sample_report.py`.
- **Mesures** (portable Windows, combat, fenêtre, résolution de la console) : 33,92 → 39,99 (tri) → 41,77 (envoi sans attente) → 41,28 images/s (relectures ciblées) ; relectures sur la RTX 5060 sans interlock : 64 771 → 21 769 (27,2 → 11,9 Gio).
- **Limites ⚠ :** toutes les mesures du portable ont été faites **sur batterie** (découvert après coup, processeur bridé à 1,8 GHz) ; le profileur Windows sous-échantillonne (environ 300 échantillons/s par fil occupé) : proportions seulement.

## DEC-125 — Image affichée lue directement sur le GPU à la résolution de la console

- **Date :** 2026-12-06. **Statut :** Testé (suite `ctest` complète ; cinématique d'ouverture, 5 400 VBLANK : sommes par image identiques à la référence, à la résolution de la console sans interlock et en x2 avec interlock).
- **Problème :** profil du portable pendant la cinématique : à chaque image, le fil GS relisait le tampon affiché, l'écrivait dans la mémoire locale du GS (`scatter`, `resolve`), puis le relisait pixel par pixel (`ps2_gs_display_field`) : environ 19 % de son travail.
- **Décision :**
  - `ps2_gs_display_field` demande d'abord l'image au rendu (`picture`), qui dessine lui-même ce qui est en attente ;
  - à la résolution de la console, si la copie GPU du tampon affiché couvre toute l'image, elle est lue directement (`native_picture`) : la mémoire locale n'est ni écrite ni relue, le tampon reste sur le GPU jusqu'à ce qu'autre chose le lise (DEC-086) ; sinon, chemin d'avant ;
  - en résolution plus haute, même travail qu'avant, fait dans `on_picture` ;
  - compteur `direct_pictures=` dans la ligne `runner: render`.
- **Mesure** (RTX 5060 sans interlock, cinématique sans cadence) : relectures 5 393 → 3, 19,2 → 16,7 s.
- **Essais écartés :**
  - **envoi par lots** (`PS2_GPU_BATCH=n`, désactivé par défaut, gardé pour les mesures) : images identiques, mais sur le portable 56,95 → 57,05 images/s : le GPU n'est pas le goulot ;
  - **Direct3D 11 avec ROV** sur le portable (la Radeon Vega les accepte, contrairement à Vulkan) : 52,39 images/s contre 56,95 en Vulkan, GPU 2,5 fois plus chargé. Vulkan reste le choix automatique.
- **Limites ⚠ :** gain sur le portable Windows non mesuré (batterie à 17 %, mesure à refaire sur secteur) ; le présentateur SDL Vulkan alloue un tampon GPU à chaque image (`SDL_UpdateTexture`), coût vu dans le profil, non traité.

## DEC-126 — Sans interlock : rendu par tuiles en compute (prototype, désactivé par défaut)

- **Date :** 2026-12-06. **Statut :** Testé (suite `ctest` complète, 41 tests, dont la nouvelle variante `gs-vulkan-tiles` sur llvmpipe ; cinématique d'ouverture sur la RTX 5060 forcée sans interlock). Activé seulement avec `PS2_GPU_TILES=1` ; essai sur le portable AMD en attente (portable hors réseau, batterie vide ⚠).
- **Sources :** article de R. Copetti sur l'architecture de la PS2 (le GS applique ses étages pixel par pixel, dans l'ordre : rastérisation, texture, tests, mélange) et l'article de blog de Themaister « PlayStation 2 GS emulation – the final frontier of Vulkan compute emulation », cité par Copetti : rangement des primitives par tuile, chaque tuile parcourue dans l'ordre en compute, sans interlock. Seul l'article de blog a été lu, aucun code source d'émulateur (DEC-006). Le moteur reste un rendu natif des commandes du GS, sans émulation de la console.
- **Problème :** sans interlock (Radeon intégrée, téléphones), le processeur rangeait chaque primitive dans des couches qui ne se recouvrent pas (`layer_for`, DEC-112, DEC-123), puis le GPU faisait une passe par couche, avec une barrière entre chaque passe. C'était le premier coût du fil GS sur le portable (31 % de son travail).
- **Décision :**
  - à la résolution de la console, chaque triangle (un sprite en donne deux) est ajouté à la liste des tuiles de 16 × 16 pixels que touche sa boîte ;
  - un seul lancement de compute par lot : un groupe de 16 × 16 invocations par tuile, chaque invocation possède un pixel et parcourt les triangles de sa tuile dans l'ordre ; l'ordre par pixel est donc exact, sans interlock ni barrière ;
  - couverture : la règle entière haut-gauche du rendu CPU (`ps2_gs_sw.c`), en 64 bits par `imulExtended` ; poids et attributs en flottant, dérivées des coordonnées de texture calculées exactement (paquets de textures) ;
  - les étages pixel sont ceux du shader existant : `gs_draw.frag` est compilé une seconde fois en compute (`-S comp -DGS_TILE`), sans copie de code ;
  - Vulkan seulement ; OpenGL et Direct3D 11 gardent les couches ; la résolution agrandie aussi ;
  - l'empreinte des images de test (`PS2_RUNNER_FRAME_SUMS`) est calculée par mots de 64 bits : elle prenait la majorité du fil GS pendant les mesures (anciennes empreintes incompatibles).
- **Vérifié :**
  - tests du GS : couverture de 300 triangles identique à la référence entière, mélanges, textures, brouillard, bilinéaire identiques ; dégradé de Gouraud exact (écart 0, contre 1 avec le rasteriseur du GPU) ;
  - cinématique, 5 400 images (RTX 5060 sans interlock) : les 1 155 premières identiques au bit près ; ensuite au plus 62 pixels différents par image, presque tous de 1 à 2 niveaux, deux pixels de bord à l'image 2 100 (même ordre que l'écart NVIDIA / AMD) ;
  - fil GS : 8 628 → 5 396 échantillons sur la cinématique (−37 %), `on_prim` 4 220 → 1 091 ; il n'est plus le fil le plus chargé (EE et VU le sont).
- **Limites ⚠ :** non mesuré sur la Radeon du portable ni sur un téléphone ; Z interpolé en flottant comme avant (égalités de profondeur possibles aux bords) ; liste par tuile limitée par la mémoire (un sprite plein écran touche environ 1 100 tuiles) ; pas encore le choix par défaut.

## DEC-127 — Build GitHub : liaison pthread / rt sous glibc 2.31 et durée de conservation des paquets

- **Date :** 2026-12-06. **Statut :** Testé (paquet Ubuntu 20.04 reconstruit localement avec Podman, tests `hwprofile` et `sampler` passés ; build GitHub 47646155685 réussi : téléchargements, paquet Linux et paquet Windows, dépôt des paquets compris).
- **Problème :** le build GitHub échouait à chaque envoi depuis DEC-119 environ, pour deux causes :
  - Linux (Ubuntu 20.04, glibc 2.31) : `ps2-hwprofile-tests` ne se liait pas (`undefined reference to pthread_join`, « DSO missing from command line ») : `ps2hwprofile` (DEC-122) utilise les fils de `ps2_thread.h` sans se lier à `Threads::Threads`. Sur la machine de développement (glibc ≥ 2.34) pthread est dans la libc, d'où l'absence d'erreur locale. Même risque pour `timer_create` de `ps2sampler` (DEC-124), dans librt avant glibc 2.34 ;
  - les deux paquets : « Artifact storage quota has been hit ». Chaque envoi déposait ≈ 360 Mo de paquets gardés 90 jours (≈ 11,7 Go en place).
- **Décision :** `ps2hwprofile` se lie à `Threads::Threads` ; `ps2sampler` se lie à `rt` sous Linux ; les paquets déposés par la CI sont gardés 3 jours (`retention-days: 3`) ; les versions publiées restent dans les Releases.
- **Limites ⚠ :** le quota n'est recalculé que toutes les 6 à 12 heures ; les anciens paquets déjà déposés occupent la place jusqu'à leur expiration, sauf suppression manuelle.

## DEC-128 — Versions européenne (SLES-51233) et américaine (SLUS-20591) de Budokai 1, installées côte à côte

- **Date :** 2026-12-11. **Statut :** Testé (tests `launcher-qt-core`, `launcher-qt-ui`, `ps2-tests` ; parties scriptées hors écran des deux nouvelles versions, voir ci-dessous) ; jamais essayé par l'utilisateur ⚠. Branche `devtest`.
- **Demande :** décompiler aussi les versions PAL et US en gardant tout ce qui marche pour la version japonaise ; pouvoir installer les trois en même temps, chacune dans son dossier, avec ses sauvegardes et ses réglages, et changer de version dans les paramètres du DBZ Launcher (Qt, DEC-093).
- **Constat :** les trois disques ont le même moteur et les mêmes 12 modules IOP (CRI ADX, AMSOUND, MCSERV, PADMAN natifs). Sans changement du moteur, les deux nouvelles versions se recompilent sans instruction refusée (US : 4 515 fonctions ; PAL : 4 557) ; le mode PAL 50 Hz (512 lignes) était déjà pris en charge.
- **Décision :**
  - catalogue (`launcher-qt/resources/games.json`) : SLES-51233 et SLUS-20591 passent de « reconnu » à « jouable ». Chaque version jouable a un `folder` et un `windowTitle` :
    - JAP : `DBZ1/JAP`, « ドラゴンボールZ PC RECOMP » ;
    - EUR : `DBZ1/EUR`, « DRAGON BALL Z BUDOKAI PC RECOMP » ;
    - USA : `DBZ1/USA`, même titre ;
  - le dossier est vérifié au chargement (lettres, chiffres, `_`, `-`, 4 niveaux au plus, jamais `..` ni chemin absolu, jamais partagé entre deux versions) ;
  - JOUER installe la version (`core/VersionInstall.cpp`) : bibliothèque du jeu, `image.bin` et `recomp.json` copiés de l'espace de travail vers `<données>/<folder>` (copie dans un `.part` puis renommage ; seulement les fichiers changés ; `version.json` décrit l'installation) ;
  - sauvegardes dans `<données>/save/<folder>`, réglages d'affichage dans `<données>/config/<folder>/display.ini` ;
  - la version japonaise (`legacyData`) reprend une seule fois les cartes mémoire de `save/` et `display.ini` d'avant DEC-128 ; les originaux sont gardés (l'ancien lanceur SDL3 s'en sert encore) ;
  - Paramètres → Jeux : liste « Version de Dragon Ball Z: Budokai » ; elle choisit la version que JOUER lance (même choix que la liste de l'accueil).
- **Correction du recompilateur trouvée en route :** la version PAL s'arrêtait après 10 916 VBLANK (« call fault at pc=001b32a8 addr=00156850 »). Un mot de données valait `0x0015684c`, le delay slot d'un `jr $ra` ; l'analyse l'avait pris pour un début de fonction. Le vrai début `0x156850`, juste après, passait alors pour du code déjà connu et n'était jamais traduit. Désormais un delay slot n'est jamais un début de fonction déduit d'un pointeur (`plausible_start`, `engine/ee/analysis.cpp`, test « a delay slot is never a pointer-derived function start », qui échoue sans la correction). Effet : JAP perd 3 faux débuts (`0x10163c`, `0x101e3c`, `0x151100`, tous des delay slots), US 3, PAL 4 ; PAL gagne les vraies fonctions `0x156850` et `0x232060`.
- **Essais (hors écran, Vulkan, appuis scriptés) :**
  - US : intro 3D, menu New Game / Load Game, puis mode histoire (scène de la Kame House) à 16 500 VBLANK, sans faute ; carte mémoire : 128 appels ;
  - PAL : choix de la langue, titre, démo, puis (après la correction) menu principal en français « Nv Partie / Charger », lecture de la carte mémoire (« Pas de données… »), le jeu répond aux appuis jusqu'à 18 500 VBLANK sans faute ; mode histoire pas encore atteint par le script ⚠ ;
  - JAP : intro identique après la correction (3 000 VBLANK, sans faute).
- **Limites ⚠ :**
  - les greffes de `games/dbz_budokai/dbz_graft.c` (écran グラフィクス, échange ○/×, DEC-076, DEC-110) sont vérifiées par empreinte sur le code japonais ; elles restent éteintes en US et PAL ;
  - combats, sons et sauvegardes US/PAL vérifiés seulement par ces parties scriptées ; aucun combat complet joué ;
  - l'ancien lanceur SDL3 lance toujours une seule version avec `save/` et `display.ini` communs ;
  - Windows, paquets et Steam Deck non essayés avec les nouvelles versions.
- **Paquets de test (2026-12-11) :** `scripts/package_launcher_qt.sh` ajoute le DBZ Launcher (Qt 6.8.3 des images de `package_studio.sh`, OpenSSL : `libssl-dev` d'Ubuntu 22.04 pour Linux, 3.5.5 compilé avec llvm-mingw pour Windows) aux paquets joueur de `package_local.sh` : `DBZ-Launcher.sh` / `DBZ-Launcher.exe` à la racine, à côté de l'ancien lanceur. Linux : tests du lanceur passés dans le conteneur, démarrage vérifié sur une Ubuntu 22.04 propre (moteur, en-têtes et Zig trouvés) ; glibc 2.35 au moins (pas Ubuntu 20.04 ⚠). Windows : compilé seulement, jamais lancé ⚠. Pas de .deb, .rpm ni AppImage pour le lanceur Qt. Les jaquettes de `launcher-qt/assets/` (sans licence déclarée) sont dans ces paquets : à décider avant toute diffusion publique ⚠. Le lanceur Qt reconnaît aussi `Lancer.exe` comme ancien lanceur (combinaison secrète sous Windows).

## DEC-129 — Page « Graphismes » du menu Écran en US et PAL, traduite dans les cinq langues PAL

- **Date :** 2026-12-11. **Statut :** Testé (parties scriptées hors écran, Linux).
- **Demande :** les mêmes réglages graphiques qu'en japonais dans le menu Options → Écran des versions US et PAL ; en PAL, le menu traduit.
- **Constat :** les fonctions du menu 画面設定 (DEC-076), des sprites, des sons, des textes d'aide et la mise à jour des combats (DEC-110) ont les mêmes instructions dans les trois versions (comparaison masquée des adresses) ; seules diffèrent les adresses et les boutons du menu : US/PAL valident avec croix (0x4000) et reviennent avec triangle (0x1000), JAP rond / croix. Les fonctions de l'entrée EXIT de l'écran titre (DEC-097) n'ont pas d'équivalent trouvé en US/PAL.
- **Décision :**
  - `dbz_graft.c` décrit les trois versions dans une table (`Build` : adresses, boutons, plages de code vérifiées par empreinte FNV) ; l'installation choisit la version dont le code correspond, sinon rien n'est greffé ;
  - US/PAL : écran Graphismes et caméra 16:9 / 16:10 ; pas d'EXIT sur l'écran titre ; l'échange ○/× (DEC-110) reste réservé au japonais (`dbz_graft_region()`) ;
  - libellés latins composés à l'exécution avec les lettres des étiquettes du jeu lui-même (archive d'options, entrée 1697 de `DATA_US/EN/FR/GE/IT/SP.AFS`, mêmes 70 textures dans chaque langue) : `tools/dbz_latin_glyphs.py` lit les ISO (sans les modifier) et écrit `games/dbz_budokai/dbz_latin_labels.inc` (seulement des coordonnées : texture, colonnes, ligne de départ, espace) ; la langue est reconnue par l'empreinte de la texture 17 ; une langue inconnue laisse le menu du jeu tel quel ;
  - libellés : EN Graphics, Screen type, Frame rate, Full screen, Video mode, HD rendering, Dynamic HD, Filter, VSync, Driver ; FR Vidéo, Format écran, Images/s, Ecran entier, Taille fenêtre, Rendu, Dynamique, Filtre, Sync. V, Moteur ; DE Darstellung, Seitenverh., Bildrate, Ohne Fenster, Fenstergr., HD-Modus, Auto-HD, Filter, Schnittst. ; IT Video, Proporzioni, Fotogrammi/s, Schermo int., Dim. finestra, Alta def., Def. dinamica, Filtro, Motore ; ES Gráficos, Proporción, Imágenes/s, Pant. completa, Resolución, Alta definición, Def. dinámica, Filtro, Sincro V, Motor. HDR (et VSYNC en DE/IT, faute de lettres) en majuscules dessinées comme en japonais ; Oui/Non, An/Aus, Sì/No… repris des textures 39/40 de la langue ; valeurs techniques (NATIVE, SHARP, AUTO…) inchangées ;
  - les mots sont abrégés pour tenir dans 200 colonnes (160 pour la ligne du moteur) ;
  - PAL : le jeu affiche 50 images/s, la ligne « images/s » propose 50 / 25 (limite 25 écrite dans `display.ini`) au lieu de 60 / 30.
- **Tests :** parties hors écran avec appuis scriptés jusqu'à la page et une valeur changée : US, PAL en anglais, français, allemand, italien, espagnol, JAP (non-régression) ; tests `kernel`, `window`, `live`.
- **Limites :** jamais essayé à la manette réelle, sous Windows ni sur Steam Deck ⚠ ; textes d'aide du bas vides sur la page (comme en JAP) ; un autre pressage du disque (autre empreinte) garde le menu du jeu.
- **60 Hz en PAL :** le jeu PAL n'a qu'un mode 50 Hz (`sceGsResetGraph(0, 1, 3, 1)` fixe, aucun choix au démarrage) et son code est compensé pour 50 Hz (≈ 18 constantes 60 → 50 et ≈ 17 facteurs 1,2 de plus que la version US). Forcer 60 VBLANK/s l'accélérerait de 20 % (CLAUDE.md §13) : non fait, décision de l'utilisateur en attente.


## DEC-130 — Budokai 1 PAL en 60 Hz : variante de code recompilée (immédiats US)

- **Contexte :** l'utilisateur veut que la cadence suive l'écran (60 Hz) en PAL comme en JAP/US. Le PAL ne connaît que le 50 Hz et son code est compensé (DEC-129). Forcer 60 Hz sans rien changer accélérerait le jeu de 20 % (interdit, §13).
- **Analyse :** comparaison fonction par fonction des exécutables US (SLUS-20591) et PAL (SLES-51233) : 4 478 fonctions sur 4 514 appariées. Les écarts d'immédiats sont de trois sortes : hauteur d'écran (448 → 512, gardée PAL), numéros de textes/fichiers et mise en page (gardés PAL), et compensations 50 Hz : interpolations sur 50 images au lieu de 60, décomptes de 1,2 au lieu de 1,0 par image, durées 12 au lieu de 15, pas de 1/16 au lieu de 1/20, plus 3 produits par 1,2 propres au PAL. Les données du disque (animations `#AMM`, scripts `#SPX`) ne sont pas compensées (scripts identiques au JAP hors textes) ; les constantes flottantes des données sont les mêmes en US et PAL.
- **Décision :**
  - `tools/dbz_pal60.py` produit `games/dbz_budokai/dbz_pal60.inc` : 88 mots (adresse PAL, mot PAL, mot de remplacement à l'immédiat US) selon des règles écrites dans l'outil ;
  - `ps2-recomp` (`tools/ps2-recomp/variants.hpp`) applique une table connue seulement si **tous** ses mots correspondent à l'exécutable ; l'IR porte un immédiat alternatif (`Value.alt`), le C émis lit `c->variant` ; le module exporte `ps2_module_code_variants` et le rapport liste `code_variants` ;
  - le runner active la variante si le module la contient (`PS2_RUNNER_PAL50=1` garde le 50 Hz d'origine pour les comparaisons) : `Ps2Ctx.variant`, VBLANK du noyau à 59,94 Hz en mode PAL (`Ps2Kernel.pal60`, image PAL 512 lignes inchangée), cadence d'affichage idem (`ps2_live_set_pal60`) ; la ligne « Images/s » repasse à 60 / 30.
  - Ce n'est pas de l'émulation : le code reste recompilé statiquement ; seuls des immédiats ont deux valeurs.
- **Tests :** `ctest` 43/43 ; PAL 60 Hz hors écran : démarrage, choix de langue, logos (fondu Bandai sur 90 images, Dimps 330 images après : identique à l'US, alors qu'en 50 Hz le PAL est plus lent en temps réel), intro, écran titre, démo de combat de l'écran titre sans faute.
- **Limites :** ⚠ vitesse des combats jamais comparée à l'US (la démo PAL n'est pas la même que l'US) ; ⚠ jamais joué à la manette ; la page Graphismes en PAL 60 Hz (affichage 60 / 30) non revue en image ; une installation PAL existante du lanceur Qt doit relancer DÉCOMPILER pour obtenir la variante (sinon elle reste en 50 Hz, sans risque de vitesse fausse) ; 3 insertions PAL « x − 0,5 » de nature inconnue laissées telles quelles.

## DEC-131 — Sortie son : analyse du « faux périphérique » et ligne de diagnostic

- **Contexte :** l'utilisateur a lu dans un compte rendu de test des « trous dus au faux périphérique audio » et demande d'en corriger la cause.
- **Analyse :** le jeu (`engine/platform/ps2_audio.c`) ouvre toujours `SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK`, la sortie par défaut du système ; aucun lanceur ni paquet ne fixe `SDL_AUDIO_DRIVER`. Le pilote factice `dummy` de SDL n'est utilisé que par les tests (`ps2-audio-tests`, `launcher-qt/tests/test_ui.cpp`) et par les scripts de parties hors écran de l'assistant, volontairement, pour ne pas jouer de son pendant les tests. Vérifié sur la machine de développement : SDL du système (3.4.2) → `pipewire`, SDL du paquet Linux (3.2.26) → `pulseaudio` ; les deux listent les vraies sorties (casque USB, HDMI). Le paquet Windows utilise la SDL officielle (WASAPI). Aucune correction de sélection n'est donc nécessaire.
- **Décision :** le journal du jeu écrit la sortie réellement ouverte : `runner: audio output driver=… device="…" device_rate=… channels=… buffer_frames=…` (`ps2_audio_describe`), pour diagnostiquer un problème de son à partir de `game.log`.
- **Constat :** sur la machine de l'utilisateur, la sortie par défaut du système était la sortie HDMI de la carte graphique, pas le casque : le jeu y joue le son, comme toute application qui suit le réglage du système.
- **Tests :** `ctest -R "audio|kernel|window|live"` ; partie réelle de 5 s avec le pilote du système : ligne écrite, 0 trou.

## DEC-132 — Textures : mémoire du GPU, chargements étalés, préchargement dans l'ordre d'usage

- **Date :** 2026-12-11. **Statut :** Testé (mesures du testeur sur 4 min, sommes d'images, ctest) ; RTX 5060 seulement.
- **Demande de l'utilisateur :** audit complet du traitement des textures (latence, micro-arrêts, trous du son), optimisation sans baisse de qualité, mesures avant / après ; travail en équipe de trois agents (coordinateur, testeur qui ne touche pas au code, correcteur), rapports dans `~/.cache/ps2-bench/team/` (hors dépôt).
- **Mesures de départ** (4 min, Vulkan, RTX 5060, 1440 × 1080) : sans pack 1 % low 50,6, pire image 55 ms ; avec le pack HD x4 de l'utilisateur 1 % low 37,9, 0,1 % low 13,0, pire image 159 ms, 35 images > 25 ms, RSS 16,2 Gio, CPU 232 s.
- **Analyse (profil par échantillons, PS2_RUNNER_SAMPLE) :**
  - Vulkan plaçait **tous** les tampons lus par les shaders en mémoire de l'hôte : chaque texel des remplacements (jusqu'à 256 Mio) et de la mémoire locale PS2 traversait le bus PCIe ;
  - les gros arrêts avec le pack (159, 138, 114 ms) venaient des chargements de nouveaux remplacements : `rep_data` agrandi par doublements (recopies), puis tout envoyé dans la même image ; la première texture créait en plus le tampon de 256 Mio ;
  - en combat, le fil GS passe ~200 ms/s de plus avec le pack, à 93 % pour **nommer** des textures dont le contenu est nouveau (décodage + empreinte FNV octet par octet, qui ne peut pas changer : elle donne les noms des fichiers) ;
  - le préchargement décodait tout le pack (14,7 Gio, ~75 s de CPU) alors que 159 textures sur 5 421 ont servi pendant les 4 min ; un budget plus petit seul laisse ~3 s de textures d'origine (l'ordre du pack n'est pas celui du jeu) ;
  - le préchargement n'est pas à l'origine des arrêts (fini en ~21 s) ; les trous du son suivent les images en retard (3,5 par période lente contre 1,8), pas les textures directement.
- **Décision :**
  1. `ps2_gpu_vk.cpp` : B_VRAM et B_REP en mémoire du GPU quand elle existe à part ; envois par un tampon intermédiaire (4 Mio sans pack, 64 Mio avec), copies enregistrées au début du travail suivant ; GPU intégré : mémoire partagée écrite directement comme avant ; repli en mémoire de l'hôte si la carte est pleine. Test `gs-vulkan-staged` (`PS2_VK_STAGED_UPLOADS=1`).
  2. `ps2_gpu.cpp` : place des remplacements réservée une fois et tampon B_REP créé quand le pack est mis ; compaction sur place (`memmove`, seule la partie déplacée renvoyée) ; **au plus 32 Mio de nouveaux remplacements par image**, le reste à l'image suivante (l'original une ou deux images de plus, comme une texture pas encore décodée). Clé de nommage sans adresse pour une texture alignée sur une page. Compteurs `rep_pic_max_kib=`, `rep_deferred=`, `content_hits=`.
  3. `ps2_texcache.cpp` : liste d'usage par version du jeu (`PS2_RUNNER_TEXTURE_USAGE`, `texture-usage.txt` à côté de `display.ini`, passée par les deux lanceurs) : textures dans l'ordre de leur premier affichage, préchargées en premier à la partie suivante, budget = liste + 50 % + 512 Mio (entre 1 Gio et un quart de la RAM). Sans liste : comportement d'avant (et la liste est écrite). Fichier strict et borné, sinon ignoré ; écriture atomique. Fils de décodage en plus (priorité basse) tant que le jeu attend une texture.
- **Tests :** ctest 44/44 (nouveaux : `gs-vulkan-staged`, `texture_pack_limit`, `texture_pack_moved`, `usage_file`, `usage_order`, fil de décodage en plus ; tests GS chacun dans son dossier, une course entre eux corrigée). Sommes d'images sur 14 400 VBLANK : sans pack, identiques à l'état de départ ; avec le pack, 3 images diffèrent (remplacement montré une image plus tard au chargement, voulu).
- **Résultats (pack HD, 4 min) :** 1 % low 37,9 → 46,6 à 47,2 ; 0,1 % low 13,0 → 22,8 à 23,4 ; pire image 159 → 63 ms ; images > 50 ms 12 → 6 (5 au démarrage) ; temps GPU en combat −20 à −30 %. Sans pack : 0,1 % low 23,6 → 29,6, images > 25 ms 12 → 6 (toutes au démarrage), RSS 449 → 388 Mio. Étape 3 (pack HD, 4 min) : 1ʳᵉ partie comme avant (8 images d'origine pendant l'intro, 15,6 Gio) et liste de 154 textures (562 Mio) écrite ; parties suivantes : **0 image d'origine**, RSS 15,6 → 2,2 Gio, préchargement fini en ~3 s au lieu de ~19 s, CPU 245 → 181 s. Liste coupée de moitié : 142 images d'origine (textures pas listées), liste réparée à la fin de la partie.
- **Limites ⚠ :** le nommage en combat reste coûteux (fil GS ~450 ms/s contre ~300 sans pack ; le cache par contenu n'aide pas : contenus nouveaux) ; arrêts restants au début du combat (63 ms) et aux images 1438 (41 ms) et 1847 (47 ms) ; 256 Mio de mémoire du GPU pris dès qu'un pack est actif ; AMD, Intel, Steam Deck et Windows non mesurés ; première partie avec un pack : comme avant (14,7 Gio) ; les fils de décodage en plus ne démarrent pas quand une liste est incomplète (à corriger) ; 5 textures chargées absentes de la liste (154 au lieu de 159).

## DEC-133 — Textures en combat : nommage par la zone lue, images qui changent à chaque image non nommées

- **Date :** 2026-12-11. **Statut :** Testé (mesures du testeur sur 4 min, sommes d'images, ctest) ; RTX 5060 seulement.
- **Contexte :** après DEC-132, le pack HD coûtait encore ~190 ms/s de fil GS en combat (nommage de ~181 textures par seconde). Un journal de développement (`PS2_RUNNER_TEXTURE_NAMING_LOG=fichier`, une ligne par texture nommée) a montré :
  - une image 32 bits de 640 × 224 réécrite à chaque image dès le début du combat, jamais présente dans le pack (~0,6 ms de décodage + FNV par image, plus les essais de zones) ;
  - des textures 8 bits du HUD (128 × 128, zone lue 128 × 72) au contenu inchangé, nommées ~100 fois par seconde parce que leurs pages partagent des blocs avec l'image ci-dessus.
  Le cache par contenu de DEC-132 (empreinte de toute la texture) n'aidait pas : retiré.
- **Décision (`engine/graphics/ps2_gpu.cpp`) :**
  - **clé de zone exacte** : quand la clé par pages manque, une deuxième clé est faite de ce dont le nom dépend vraiment : TEX0 sans adresse, palette, TEXA, zone et valeurs stockées des texels de la zone (empreinte de 128 bits) → (nom, zone du pack). N'est gardée que si le nom ne dépend que de la zone ;
  - **images en flux** (heuristique, comme la règle d'export de DEC-073) : une texture dont la zone a changé à chacune de ses 8 dernières images et qui n'a jamais été trouvée dans le pack n'est plus nommée tant qu'elle change à chaque image ; elle est nommée une fois dès qu'elle reste stable. Un remplacement d'une image changée à chaque image clignoterait de toute façon ;
  - compteurs `zone_hits=`, `streamed_skips=`, `moved_hits=` (ligne `runner: textures`) et `demand_peak=` (ligne `runner: texture cache`) ;
  - le déclenchement des fils de décodage en plus compte aussi les demandes en file ; test de rafale rendu déterministe (`TexCache::hold_decoding`, tests seulement).
- **Tests :** ctest 44/44, test `texcache` 30/30 sous charge parallèle ; nouveaux tests `texture_pack_zone_stream` (changement hors de la zone : remplacement gardé sans renommer ; changement dans la zone : renommé ; flux : 8 nommages puis sauts, puis nommé une fois quand stable). Sommes d'images sur 14 400 VBLANK : sans pack identiques à l'état de départ, avec le pack identiques à DEC-132 (combat compris).
- **Résultats (pack HD, 4 min) :** nommages en combat 181 → 10,7 par seconde ; fil GS en combat 425-496 → 322-381 ms/s (surcoût du pack ~+35 ms/s au lieu de ~+190) ; images en retard à la 4ᵉ minute 61 → 27 ; images > 25 ms 22 → 14. Sans pack : pas de surcoût (profil du fil GS à 2 % près).
- **Limites ⚠ :** heuristique des images en flux : une image d'un flux qui correspondrait au pack après 8 changements consécutifs ne serait pas remplacée ; arrêts restants : début du combat 65 ms, image 1847 (55 ms), 1438-1440 ; AMD, Intel, Steam Deck non mesurés.

## DEC-134 — Sans interlock : couches calculées par boîtes compactes et SIMD ; bilan de vitesse toutes les 10 s dans le journal du joueur

- **Date :** 2026-12-12. **Statut :** Testé (sommes d'images sans interlock sur 14 400 VBLANK identiques à DEC-133, 1 010 040 groupes ; rejeu hors jeu de 10 041 159 requêtes réelles d'un combat : 0 différence en SSE2 et en scalaire ; test `ordering_and_flush` étendu à 400 sprites ; ctest 44/44). ⚠ Gain en jeu cadencé non mesuré (mesure interrompue) ; bloc NEON (ARM64) seulement compilé.
- **Contexte :** son coupé sur le PC portable Windows (Radeon intégrée sans interlock, ISSUE-134). Mesure sur la RTX forcée sans interlock : `layer_for` = 34,5 % du fil GS en combat.
- **Décision :**
  - `Ps2Gpu::LayerTile` (`engine/graphics/ps2_gpu.cpp`) : boîtes rangées en int16 `x0, y0, -x1, -y1` (8 octets au lieu de 24) et `{couche, forme}` à part ; 32 boîtes testées par pas (SSE2, NEON, ou scalaire sans branche), puis mêmes tests de contour qu'avant, de la couche la plus haute vers le bas. Même algorithme, même résultat ; rejeu : −24 % ;
  - `engine/host/ps2_runner.c` : la ligne `runner: live period …` (attente du GPU, du fil GS, trous du son) est écrite toutes les 600 VBLANK (≈ 10 s) par défaut sur tous les systèmes ; `PS2_RUNNER_STATS_EVERY=n` la règle, 0 la coupe. Les journaux des joueurs disent ainsi si la machine manque de processeur ou de GPU ;
  - test `texcache` rendu déterministe (décodages retenus pendant les rafales).
- **Limites ⚠ :** effet sur le portable et les téléphones non mesuré ; réserve de son plus grande écartée (mesure : le silence total ne change pas).

## DEC-135 — Analyse du matériel au lancement et plafonds mémoire des textures HD (20 % de la RAM disponible, 10 % de la mémoire du GPU)

- **Date :** 2026-12-12. **Statut :** Testé sur Linux x86-64 (RTX 5060 : ligne `runner: hardware scan …` écrite, budgets 11 276 Mio RAM / 839 Mio GPU, cache de textures `mib=11271 budget_full` avec le pack HD ; fonction de calcul testée par `tests/gs/test_hwprofile.c`). ⚠ Windows x86-64 / ARM64 et Android : compilé, jamais exécuté ; effet sur la fluidité non mesuré (mesure faussée : un autre programme occupait le GPU à 95 %).
- **Contexte :** mission « scanner matériel » de l'utilisateur : ne jamais prendre plus de 20 % de la RAM disponible ni plus de 10 % de la VRAM pour les ressources HD, avec une configuration simple à modifier.
- **Décision :**
  - `engine/platform/ps2_hwconfig.h`, lignes 1 à 4 : `HARDWARE_SCANNER_ENABLED`, `MAX_RAM_USAGE_PERCENT`, `MAX_VRAM_USAGE_PERCENT` ; budgets standard (lignes 8-9) et minimums techniques (lignes 12-13) ;
  - `engine/platform/ps2_hwprofile.{c,h}` : processeur, cœurs, architecture, RAM totale et disponible, système (Windows, Linux, SteamOS, Android), Steam Deck, écran, classe d'appareil ; le GPU et sa mémoire viennent du moteur de rendu (`ps2_gpu_info`, `VK_EXT_memory_budget`) ;
  - `ps2_hw_budget` (fonction pure) : plafond RAM du cache des PNG décodés, plafond GPU du tampon des remplacements (toujours ≤ 256 Mio et ≤ le plus grand tampon du GPU) ; GPU à mémoire partagée : la part GPU est retirée du plafond RAM ;
  - appliqué par `ps2_gpu_set_texture_budgets` ; `PS2_RUNNER_TEXTURE_CACHE_MB` garde la priorité (ligne de journal dédiée).
- **Conséquences :** ce sont des plafonds, jamais des objectifs. Plafond atteint : les textures les moins récemment dessinées sont libérées et rechargées ensuite (l'original est dessiné quelques images), la qualité n'est jamais réduite. Documentation complète avec les numéros de ligne : `docs/GUIDE.md` §3.7 bis.

## DEC-136 — Mods : priorité par l'ordre de `mods.ini`, gestionnaire de mods dans le launcher Qt

- **Date :** 2026-12-12. **Statut :** Testé (tests `mods`, `mods-scan`, `launcher-qt-mods`, `launcher-qt-mods-ui` ; capture de la page à 800 px de large). ⚠ Jamais essayé par un joueur.
- **Contexte :** la mission demande un gestionnaire de mods dans le launcher Qt (import, liste, interrupteur réel, conflits, priorités, ordre de chargement, restauration).
- **Décision :**
  - priorité = ordre des lignes `id=` de `mods.ini` (première ligne = plus haute priorité) ; les anciens fichiers gardent le même sens. Le jeu applique les entrées AFS de la plus basse priorité à la plus haute (la plus haute gagne) ; textures : le premier mod trouvé gagne ;
  - `launcher-qt/core/ModManager` : liste, import d'un dossier ou d'une archive, état, ordre, analyse des conflits (même entrée AFS, octets de mémoire communs, même texture ; conflit critique = même entrée AFS remplacée par des contenus différents ou illisibles, ou mêmes octets de mémoire écrits avec des valeurs différentes ; le même contenu n'est pas critique), sauvegarde et restauration de `mods.ini` ; `launcher-qt/ui/ModsPage` : interrupteurs, monter / descendre, conflits, travaux hors du thread de l'interface ;
  - `GameRunner` passe `PS2_RUNNER_MODS_DIR`, `PS2_RUNNER_MODS_STATE` et `PS2_RUNNER_GAME_ID` : un mod fait pour une autre version n'est pas chargé.
- **Correction pendant les tests :** le contrôle des conflits critiques était lancé avant la fin réelle du travail (le travail en cours bloquait l'avertissement) : déplacé à la fin du fil.

## DEC-137 — DBZ Studio médias : ADX, WAV, FLAC écrits par le projet ; vidéos SFD converties sans perte en MKV, MP4, AVI

- **Date :** 2026-12-12. **Statut :** Testé (test `dbz-media` : allers-retours ADX / WAV / FLAC, entrées abîmées ; flux SFD synthétique ; avec les 9 disques réels (Budokai 1, 2, 3 PS2 et Budokai 1 GameCube) : 20 288 ADX décodés, 0 écart avec leur en-tête ; les 14 SFD des disques Budokai 2 et 3 (Japon, Europe) démultiplexés et convertis, sorties relues par GStreamer, MKV et MP4 décodés en images identiques). ⚠ Lecture des images MPEG-1 dans le studio : non disponible.
- **Contexte :** mission « gestionnaire ADX » et « vidéo SFD ». ffmpeg, LAME et libFLAC absents de la machine ; aucune bibliothèque ajoutée sans accord.
- **Décision :**
  - `tools/dbz-studio/media/` : codec ADX (décodage, encodage avec boucles, en-tête gardé), FLAC (écriture et lecture), WAV, lecteur SDL3 (lecture, pause, reprise, arrêt, position, durée), page « Audio ADX » (archives de l'ISO, import et export par lots) ;
  - MP3 : écriture seulement par un programme externe (`ffmpeg` ou `lame`) s'il est installé, jamais fourni ; lecture MP3 en attente de l'accord pour minimp3 (CC0) — faite par DEC-142 ;
  - `sfd.c` : démultiplexage borné du flux MPEG système (vidéo 0xE0, ADX 0xC0..0xC3), index des images MPEG-1 (type, ordre d'affichage) ; `mux.c` : Matroska, MP4 (décalages de composition et liste d'édition) et AVI (ordre de décodage), vidéo recopiée telle quelle, son ADX en PCM 16 bits ;
  - page « Vidéo SFD » : informations, extraction brute (.sfd, .m1v, .adx, .wav), conversion par lots sur un fil de travail avec annulation, aperçu par le lecteur vidéo du système ; aucun fichier existant remplacé.
- **Limites :** pas de décodeur MPEG-1 dans le projet (pl_mpeg, MIT, en attente d'accord) : pas de lecture ni d'agrandissement des vidéos dans le studio — levé par DEC-142 ; remplacer une cinématique dans le jeu est impossible (les mods ne remplacent que des entrées AFS ; Budokai 1 PS2 n'a pas de SFD).

## DEC-138 — Lecteurs des disques GameCube de Budokai (GCM, textures GX, #ACT, #ACO, TPL, bannière)

- **Date :** 2026-12-12. **Statut :** Testé (test `gamecube` ; `gamecube-real-iso` sur GD7E70 et GZBJB2). ⚠ Budokai 2 GameCube : aucune ISO, non vérifié.
- **Décision :** `games/dbz_budokai/assets/gc/` : `gc_disc` (en-tête, table de fichiers FST, lectures bornées en gros-boutiste), `gc_gx` (formats de texture GX I4 à CMPR, palettes), `gc_formats` (#ACT, .tpl, bannière 96 × 32, #ACO : os, noms, parties ; #ACB ; reconnaissance du type de chaque fichier). La géométrie des modèles GameCube n'est pas décodée (pas de VIF : le décodeur #AMG PS2 ne s'applique pas).

## DEC-139 — Disques GameCube nommés par le launcher (« non pris en charge »), page GameCube de DBZ Studio

- **Date :** 2026-12-12. **Statut :** Testé (`dbz-launcher-cli inspect` sur les deux ISO : « disque GameCube (GCM) », GD7E70 — États-Unis, GZBJB2 — Japon, verdict non pris en charge ; test `inspectGameCubeRecognized` ; capture de la page du studio avec l'ISO USA).
- **Décision :**
  - launcher Qt : codes de jeu GameCube à 6 caractères acceptés par le catalogue, GD7E70 et GZBJB2 ajoutés à `games.json` (« reconnu ») ; région et code lus dans l'en-tête ; message : le jeu est reconnu mais ce moteur ne reconstruit que des jeux PlayStation 2 (règle CLAUDE.md) ;
  - page « GameCube » du studio : ouverture d'une ISO en lecture seule, en-tête et bannière, fichiers par type, vue hexadécimale, textures #ACT / .tpl, structure #ACO, extraction de fichiers et export PNG sur un fil de travail (annulation, fichiers existants jamais remplacés), version choisie à la main si l'en-tête n'est pas reconnu (seuls les noms affichés et les dossiers en dépendent).
- **Hors périmètre :** exécuter un jeu GameCube (il faudrait un recompilateur PowerPC et un runtime GameCube) : non commencé.

## DEC-140 — Kit de mod de textures HD x4 dans DBZ Studio

- **Date :** 2026-12-12. **Statut :** Testé (vérifications par `dbz-studio-tests` ; capture de la page). ⚠ Export complet jamais fait depuis l'interface par un utilisateur.
- **Décision :** page « Kit mod HD x4 » : version visée (Budokai 1, 2, 3 de chaque région de `games.json`, ou toutes), import de dossiers ou d'images nommées par le nom de texture (16 chiffres hexadécimaux, même règle que le jeu), vérifications (`modkit/hd_check` : nom, image lisible, 8 192 px au plus, mêmes proportions que l'original pris dans le catalogue du disque ou les textures exportées par le jeu, facteur x4 attendu, transparence, doublons), comparaison côte à côte, export dans `mods/<jeu>-<code>-<nom>` avec `game` = code de la version. Les images refusées ne sont jamais exportées ; un mod existant n'est complété qu'après confirmation.
- **Limite :** les mods pour Budokai 2 et 3 ne peuvent pas être essayés en jeu (versions reconnues, pas reconstruites).

## DEC-141 — Visionneuse 3D de DBZ Studio, géométrie #AMG vérifiée, export OBJ et réécriture d'un OBJ sur le même modèle

- **Date :** 2026-12-12. **Statut :** Testé (Budokai 1 Japon : les 3 658 parties #AMG des 1 014 modèles décodées, indices valides, valeurs finies, 4 763 565 normales unitaires, 1 293 190 poids tous rattachés ; rendu de personnages en pose de repos avec leurs textures ; OBJ réécrit sur 3 personnages animés, sommets relevés de 0,5 relus à 2·10⁻⁶ près). ⚠ Autres versions non essayées.
- **Décision :**
  - `games/dbz_budokai/assets/dbz_amg.{c,h}` : os, groupes par matériau, bandes de triangles (lots VIF UNPACK du microcode VU1), sommets, listes de poids ;
  - `tools/dbz-studio/model3d/` : `soft_raster` (rendu logiciel : tampon de profondeur, textures avec correction de perspective, éclairage, fil de fer, normales ; le Qt du studio n'a pas OpenGL), `amo_mesh` (modèle en maillage ; textures : le #AMT suivant dans un paquet #AMB, sinon celles de l'entrée, sinon l'entrée suivante), `obj_io`, page « Visionneuse 3D » (orbite, déplacement, zoom, parties masquées ou mises en évidence, matériaux, source des textures au choix, image PNG) ;
  - export OBJ + MTL + PNG, un sommet par sommet du jeu dans son ordre, liste de ce qui est perdu (os et poids, couleurs de sommets, registres GS, bandes, animations) ;
  - OBJ → AMO : seulement sur le modèle d'origine, même nombre et même ordre de sommets (positions, normales, coordonnées de texture) ; les listes de poids sont réécrites pour que les os placent le sommet au même endroit ; écrit dans un nouveau fichier `.amo`. Autre topologie refusée avec la raison (les lots du microcode ont des tailles fixes).
- **Limites ⚠ :** quelques triangles parasites relient deux bandes ; textures « automatiques » introuvables pour 1 999 groupes sur 21 480 ; un modèle dans un paquet #AMB ne peut pas encore être remis dans le jeu (l'entrée entière serait à reconstruire) ; glTF et FBX non faits.

## DEC-142 — DBZ Studio : décodeurs tiers pl_mpeg (vidéo MPEG-1) et minimp3 (MP3), lecture des SFD et images agrandies

- **Date :** 2026-12-12. **Statut :** Testé (Budokai 2 Europe et Budokai 3 Japon : les 5 vidéos SFD décodées en entier, autant d'images que l'index, 0 image manquante ; les 345 premières images de l'intro de Budokai 3 comparées à GStreamer : 39 à 41 dB, l'écart restant vient de la conversion des couleurs ; saut en arrière vérifié image pour image ; MP3 fabriqué par GStreamer depuis un WAV connu relu à 30,5 dB ; studio hors écran : image affichée = horloge du son, 6 930 images PNG + WAV exportées sans échec). ⚠ Lecture jamais regardée par l'utilisateur ; Windows non essayé.
- **Contexte :** DEC-137 laissait la lecture et l'agrandissement des vidéos et la lecture des MP3 bloqués faute de décodeur (ISSUE-135, ISSUE-136). L'utilisateur a accepté le téléchargement (2026-12-12).
- **Décision :**
  - `tools/dbz-studio/media/third_party/` : `pl_mpeg.h` (MIT) et `minimp3.h` / `minimp3_ex.h` (CC0), copiés sans modification depuis leurs dépôts officiels, empreintes SHA-256 et licences dans `third_party/README.md` ; compilés une seule fois dans `third_party_impl.c`, sans avertissements. Utilisés seulement par le studio, jamais par le jeu ni le moteur ;
  - `mpeg_video.{c,h}` : images RGBA dans l'ordre d'affichage. Le flux est donné à pl_mpeg par morceaux de 64 Kio dans un tampon à lui, car pl_mpeg déplace les octets d'un tampon « en mémoire » (il modifierait les données de l'appelant et recopierait le reste du flux à chaque image) ; `dbz_plm_video_decode_all` (dans `third_party_impl.c`) rend les deux dernières images, que pl_mpeg perd quand le flux finit par des images B (toutes les SFD du jeu) ;
  - `mp3_decode.{c,h}` : MP3 en PCM 16 bits, branché dans `decodeAudio` (page Audio ADX) ;
  - page « Vidéo SFD » : onglet Lecture (décodage sur un fil à part, file de 6 images, l'image suit l'horloge du son ADX, ou un chronomètre sans son ; lire, pause, arrêt, barre de position) ; image affichée en PNG ; toutes les images en PNG + `son.wav` dans un nouveau dossier, à la taille d'origine ou agrandies ×2 à ×4 par l'agrandisseur des textures (`ps2_upscale`, styles lissé et art numérique). Un dossier existant n'est jamais réutilisé.
- **Limites ⚠ :** pas de vidéo HD : le projet n'a pas d'encodeur vidéo (les PNG et le WAV sont ce qu'il faut à un outil externe) ; saut en arrière = décodage depuis le début, sans conversion des couleurs (environ 1 s pour 300 images) ; pas d'encodeur MP3.

## DEC-143 — Le jeu démarre indépendamment du launcher Qt, qui se ferme une fois la fenêtre du jeu ouverte

- **Date :** 2026-12-12. **Statut :** Testé sur le portable de référence : JOUER dans le vrai launcher → fenêtre du jeu en 4,1 s, launcher fermé 4,8 s après le clic, aucun processus Qt restant, jeu actif ; tests Qt réussis (démarrage prêt, échec avec code de sortie, ligne coupée entre deux lectures). ⚠ Message d'échec jamais vu à l'écran ; Steam Deck non vérifié.
- **Contexte :** le launcher Qt restait ouvert et parent du jeu pendant toute la partie (`QProcess`, sortie du jeu lue par le launcher), sans utilité et avec sa mémoire. Demande de l'utilisateur : vérifier, préparer, démarrer, confirmer le démarrage, puis se fermer complètement sans arrêter le jeu ; afficher l'erreur si le jeu ne démarre pas.
- **Décision :**
  - `ps2_runner.c` : `PS2_RUNNER_LOG` sur toutes les plateformes (Android gardait seul `PS2_ANDROID_LOG`, toujours lu) : le jeu ouvre lui-même son journal (stderr et stdout ; chemin UTF-8 converti pour `_wfreopen` sous Windows). Sans la variable, rien ne change ;
  - `launcher-qt/core/DetachedGame` (sans Qt Widgets) : démarrage par `QProcess::startDetached` (arguments séparés, aucun tube, pas de console sous Windows), ancien journal gardé en `game.prev.log`, puis surveillance non bloquante : prêt quand le journal contient `runner: presentation ` (écrit juste après la création de la fenêtre), échec si le processus se termine avant (code de sortie sous Windows, aucun sous Linux où le jeu n'est plus notre enfant), prêt aussi après 45 s si le processus vit encore ;
  - `MainWindow::launchDetached` : prêt → journal du launcher puis fermeture ; arrêt pendant le démarrage → code 7 « déjà lancé », 0 / 5 retour normal, autre → message avec la fin du journal et « Réessayer » ;
  - réglage `games/closeLauncherOnPlay` (activé par défaut) dans Paramètres : désactivé, l'ancien lancement (launcher parent) est gardé tel quel.
- **Limites ⚠ :** un launcher lancé dans un objet job Windows qui tue ses enfants à la fermeture (certains lanceurs tiers) arrêterait aussi le jeu ; non rencontré, non traité. Steam (Deck) suit les descendants par son « reaper » : supposé, non vérifié.

## DEC-144 — Nombre de compilations simultanées réglé par la mémoire disponible

- **Date :** 2026-12-12. **Statut :** Testé sur le portable de référence : `tests/launcher` (179 / 0 échec) ; décompilation complète 459 s, compilation suivante retenue 6 fois, mémoire disponible ≥ 1 073 Mio pendant les compilations (665 Mio au plus bas, pendant l'édition de liens ou l'extraction). Contrepartie : compilation 220 → 387 s.
- **Contexte :** l'utilisateur voit la mémoire disponible tomber de 2,4 Go à 500 Mo pendant la recompilation. Mesures (`docs/performance/MEMORY_OPTIMIZATION.md`) : une compilation `zig cc -O2` d'une unité générée monte à ≈ 440 Mio de mémoire physique (≈ 660 Mio engagés) ; 3 en parallèle : 799 Mio ; la traduction `ps2-recomp` lit l'ISO par secteurs (136 Mio). Le réglage automatique lançait `fils − 1` = 7 compilations sur 4 cœurs.
- **Décision :** `launcher_core.c` : `lc_ram_avail_mib`, `lc_jobs_for_memory` (⌊(disponible − 768 Mio) / 450 Mio⌋ entre 1 et la limite du processeur) et `lc_memory_allows_job` (une compilation de plus seulement s'il reste 768 + 450 Mio ; la première toujours). Appliqué au launcher Qt (réglage automatique ; un nombre choisi ou une limite mémoire explicite restent prioritaires ; garde dynamique dans `ProcessRunner`, attente notée dans `build.log`) et au launcher SDL. `performance/lowPriority` agit enfin sous Windows (`BELOW_NORMAL_PRIORITY_CLASS`).
- **Rejeté :** `-O1` (jeu plus lent), plus de 16 parties (non mesuré).

## DEC-126 (complément du 2026-12-12) — rendu par tuiles mesuré sur le portable AMD

Deux paires A/B de 5 400 VBLANK (`docs/performance/BENCHMARKS.md`) : 49,40 contre 49,45 images/s, 1 % low 19,22 contre 19,24. Aucun gain : sur ce portable la limite est le fil GS côté processeur, pas le GPU. Le mode reste désactivé par défaut ; le journal dit maintenant s'il est actif ou pourquoi il est refusé.

## DEC-145 — Ce que le jeu demande au système PS2 est fait par des appels natifs, sans recréer le système

- **Date :** 2026-12-12. **Statut :** Décidé (orientation). Première application : l'affichage (DEC-146).
- **Contexte :** le code du jeu est traduit en natif, mais sous lui le projet a recréé, en natif, des pièces du système de la console : serveurs de l'IOP appelés par RPC (carte mémoire `card0.ps2` de 8 Mo derrière MCSERV, son, manette, disque), DMA, VIF, mémoire locale du GS relue à chaque image. L'utilisateur juge à raison que cela revient à un émulateur écrit en natif, et la mesure lui donne raison sur le coût : 85 % du fil GS part dans la lecture de l'image affichée depuis la mémoire du GS imitée (`NATIVE_ARCHITECTURE.md` §3 bis).
- **Décision :** chaque service que le jeu demande au système est remplacé **au niveau des fonctions du jeu ou des bibliothèques Sony liées dans son exécutable** (libmc, libpad, libsd, libgraph, accès disque…), par du code natif qui appelle directement le PC : fichiers dans un dossier de sauvegarde, GPU (Vulkan, Direct3D 11, OpenGL), SDL pour la manette et le son, système de fichiers pour les données. Exemple donné par l'utilisateur : la sauvegarde devient un dossier `save/` lu comme si c'était la carte mémoire.
  - Le code reste portable : Windows et Linux, x86-64 et ARM64 (téléphones, Raspberry Pi), sans code propre à une architecture hors des chemins accélérés déjà prévus (SSE2 / NEON).
  - Une couche PS2 recréée est retirée dès que plus rien du jeu ne l'utilise ; d'ici là elle reste, pour que le jeu tourne à chaque étape.
  - Demande de l'utilisateur : le code PS2 remplacé est **supprimé** du dépôt (pas gardé en option) dès que sa version native est vérifiée. L'état d'avant, qui fonctionne, est gardé dans la branche `backup/avant-natif-2026-12-12` (créée au commit 9a387e8) pour revenir en arrière en cas de régression.
  - Chaque remplacement est vérifié contre le comportement actuel (sommes d'images, sauvegarde rechargée, parties scriptées).
  - On n'étend plus les réimplémentations de l'IOP, du GS, du VIF ou du DMA, sauf impossibilité expliquée.
- **Ordre :** affichage (gain mesuré le plus grand), sauvegardes, dessin des personnages (`vu1_002c8064`), manette, son, disque.

## DEC-146 — Dessin natif : test de profondeur et écriture de couleur du GPU pour les primitives opaques

- **Date :** 2026-12-17 (mesures du 12 au 17/12). **Statut :** Testé (tests de rendu sur les trois API, intro de 90 s mesurée sur le portable de référence). Pas encore validé en combat ni sur Linux / ARM64.
- **Contexte :** sans « pixel interlock » (Radeon du portable de référence), le moteur de rendu refaisait le test Z et le mélange du GS dans le shader (`imageLoad` / `imageStore`) et séparait chaque primitive qui en recouvre une autre dans un appel de dessin à part (DEC-112/123/124). Intro : 500 000 à 650 000 appels par 10 s, fil GS en attente du GPU, 33–35 images/s dans les scènes 3D. 99,8 % des primitives des modèles 3D (`vu1_002c8064`) sont opaques, testées GEQUAL sur un Z 24 bits, sans masque d'image (relevé des réglages GS).
- **Décision :** une primitive (triangle ou sprite) qui n'utilise ni mélange, ni masque d'image, ni test d'alpha de destination, sur une image PSMCT32, avec Z24 testé GEQUAL et écrit, tous ses Z < 2^24, et un test d'alpha absent ou en AFAIL KEEP, est dessinée par le **test de profondeur et l'écriture de couleur du GPU** :
  - toutes les primitives consécutives de ce genre en **un seul appel** : l'API garantit l'ordre des primitives, plus de couches ;
  - même shader de texture / palette / fonction de texture / brouillard / test d'alpha (`gs_draw.frag`, variante `PS2_NATIVE`), qui écrit la couleur dans l'image comme cible de rendu et le Z calculé comme les anciennes passes (`gl_FragDepth = Z / 2^24`, exact en flottant) : **résultat identique au bit près** à l'ancien chemin ;
  - le Z de la zone touchée passe de l'image Z (r32ui) à une profondeur D32F avant le lot et revient après, bits 24..31 gardés (`gs_zconv.vert/.frag`) ;
  - le choix se fait sur les réglages GS de chaque primitive, pas sur son origine : toutes les primitives qui remplissent ces conditions en profitent.
  - Interface commune `Dev::draw_native` ; implémentée pour **Vulkan, OpenGL 4.3 et Direct3D 11**. Direct3D 12 : le projet n'a pas de moteur D3D12 ; les PC sans Vulkan passent par D3D11 ou OpenGL. Un moteur sans ce dessin garde l'ancien chemin. `PS2_NATIVE_DRAW=0` force l'ancien chemin (comparaisons).
- **Vérification :**
  - `tests/gs/test_render.c` `native_draw_test` : 4 scènes de 600 primitives qui se recouvrent (plat / Gouraud, texturées ou non, test d'alpha, FBA, égalités de Z, primitives non éligibles intercalées), comparées à l'ancien chemin : 0 pixel et 0 valeur Z différents sur 262 144, Z constant et Z interpolé, sur Vulkan, OpenGL et Direct3D 11 (Radeon du portable, avec et sans ordre par barrières). Couche de validation : messages de débogage OpenGL et D3D11 actifs (0 message) ; couche Vulkan non installée (pas de SDK) : non vérifié.
  - Intro de 90 s (5 400 VBLANK, `scripts` de mesure hors dépôt, jeu installé copié) : 95 % des primitives dessinées en natif ; scène la plus chargée : 651 000 → 78 000 appels de dessin par 10 s ; images/s par période de 10 s, ancien chemin → natif : 59,9 / 59,9 / 50,4 / 33,4 / 35,8 / 59,9 / 52,6 / 43,8 → 59,9 / 59,9 / 59,9 / 58,4 / 60,0 / 59,9 / 59,9 / 59,9 ; CPU 68,8 → 58,2 s ; coupures audio 155 → 3. Répété le 17/12 : 58,5 / 60,0 / 59,9 aux mêmes périodes. Des retards ponctuels restent (période 3000 : 86 à 201 images en retard, 3 coupures).
  - Images (`PS2_RUNNER_FRAME_SUMS`, captures) : chaque mode est reproductible d'une exécution à l'autre tant qu'il tient 60 images/s ; là, les deux modes donnent les mêmes images, sauf quelques-unes où 2 à 8 pixels sur 356 608 diffèrent d'un niveau sur une composante (attribué à l'arrondi différent de deux shaders compilés séparément ; non prouvé). Là où l'ancien chemin prend du retard, il n'est plus reproductible lui-même (image affichée selon le retard, parfois 797 pixels de large au lieu de 796) : 123 de ses 301 images y sont identiques à une image du mode natif à ±3 VBLANK près, les autres ne sont pas comparables.
- **Limites :** le microprogramme VU1 et le GS imité produisent encore ces primitives : seul le dessin a changé. Le chemin en couches reste pour les primitives non éligibles (mélange, etc.), donc rien n'est supprimé à cette étape. La fermeture du programme (build GCC) se termine toujours par la violation d'accès connue (ISSUE-141), dans les deux modes.

## DEC-147 — Diagnostic du jeu activable (journal asynchrone, fichiers par domaine, plantage)

- **Date :** 2026-12-17. **Statut :** Testé (test unitaire, test du launcher, intro sur le portable de référence). Linux / Android : compilé dans le même code, non exécuté.
- **Contexte :** les mesures du jeu existaient (bilan toutes les 10 s, `PS2_RUNNER_BENCH`, `PS2_RUNNER_GS_SOURCES`, profileur DEC-124), mais en lignes de texte dans `game.log`, sans niveaux, sans fichier par domaine, sans trace d'un plantage, et sans réglage dans le launcher.
- **Décision :** module `engine/platform/ps2_debug.c` :
  - modes **désactivé** (par défaut : un test d'une variable globale par point d'appel, rien d'autre), **léger** (INFO et plus), **complet** (TRACE et plus, plus le travail du GPU par période) ; `PS2_DEBUG=off|light|full`, `PS2_DEBUG_DIR` ;
  - niveaux TRACE, DEBUG, INFO, WARNING, ERROR, CRITICAL ; chaque ligne a la date et l'heure, le domaine, le fichier, la ligne et la fonction ;
  - file d'attente fixe de 2 048 messages et fil d'écriture : le jeu n'attend jamais le disque ; file pleine = message perdu et compté ;
  - fichiers `debug.log`, `graphics.log`, `audio.log`, `memory.log`, `performance.log`, `diagnostic_report.json` (machine, moteur de rendu, images/s minimum et moyenne, images en retard, images noires, coupures du son, pics de mémoire, messages par niveau) et `crash.log` (faute, module + décalage, 128 derniers messages). Sous Windows, gestionnaire vectoriel (vu avant tout autre) ; le fichier est retiré si le programme finit normalement (faute rattrapée). Linux / Android : signaux.
  - Le jeu y envoie : bilan de chaque période de 10 s (images/s, retards, temps d'attente des fils), avertissements (plus de 1 % d'images en retard, images noires, coupures du son), mémoire du processus, moteur de rendu et GPU choisis, échec d'un moteur de rendu.
  - Launcher Qt : Réglages → Avancé → « Diagnostic du jeu » (Désactivé / Léger / Complet), fichiers dans `logs/diagnostic` du projet.
- **Mesures (portable de référence, intro de 90 s) :** léger contre désactivé : CPU 59,7 s contre 59,6 s, mêmes images/s (58,4–60) : pas de coût mesurable.
- **Premier usage :** le `crash.log` a donné la cause d'ISSUE-141 (voir `KNOWN_ISSUES.md`), corrigée.
- **Pas encore fait :** journaux de validation Vulkan / OpenGL / D3D11 envoyés dans `graphics.log`, temps de chargement, détails du son (latence, fréquence), événements de jeu (scènes, personnages), et la fenêtre de diagnostic Android (`docs/technical/DEBUG_SYSTEM.md`).

## DEC-148 — Panneau de diagnostic Android dans le jeu

- **Date :** 2026-12-17. **Statut :** Testé dans l'émulateur Android (Android 14 x86_64, `dbz_test`, APK 0.0.196+git51464d3) ; pas encore essayé sur un vrai téléphone.
- **Décision :**
  - Le panneau (`android/java/.../DiagnosticsOverlay.java`) est une vue Android posée sur la surface SDL de `GameActivity` : le jeu continue dessous ; un bouton « DIAG » l'ouvre. Il ne fait que **lire** les fichiers du journal natif (DEC-147) une fois par seconde dans un fil à lui : aucun appel dans la boucle du jeu.
  - Onglets Overview, Graphics, Audio, Memory, CPU, Logs, Errors, Performance ; courbes des 120 dernières secondes, recherche et filtre par niveau, pause, effacement, export vers `Download/DBZ-Budokai/diagnostic-<date>/`, interrupteur du journal (désactivé / léger / complet) par un appel JNI (`GameActivity.nativeSetDiagnostics` → `ps2_debug_set_mode`).
  - Nouvelles données natives : `live.csv`, une ligne par seconde (images/s, retards, coupures du son, mémoire, CPU du processus, nombre de fils) ; avertissements et erreurs copiés dans Logcat (`adb logcat -s ps2game`).
  - Ce qu'Android ne donne pas à une application (mémoire et température du GPU) est affiché « non disponible » ; la température montrée est celle de la batterie, et l'état thermique celui de `PowerManager`.
  - Le lanceur Android passe toujours le journal léger au jeu (`<données>/diagnostic`) : coût non mesurable sur PC (DEC-147), à mesurer sur Android.
- **Essai du 2026-12-17 (émulateur) :**
  - APK construit dans WSL + Podman (`scripts/package_android.sh`), installé par adb, ISO copiée dans `Download`.
  - Le lanceur trouve l'ISO ; la recompilation sur l'appareil échoue dans l'émulateur (Zig arm64 sous traduction, ISSUE-147). `game.so` compilé sur le PC avec le même Zig et les mêmes options, déposé dans les données de l'application, `GameActivity` lancée avec les arguments du lanceur.
  - Le jeu tourne (logos BANDAI puis Dimps) à ≈ 4,4 images/s : c'est le coût de la traduction arm64 → x86-64, pas une mesure de téléphone.
  - Panneau : les 8 onglets s'affichent avec des valeurs réelles ; Exporter copie les 6 fichiers ; l'interrupteur passe léger → complet et le jeu l'écrit dans `debug.log` ; les avertissements et erreurs arrivent dans Logcat (`ps2game`).
  - Défauts trouvés et corrigés (51464d3, d0c84eb) : double libération à chaque retour de `main` (ISSUE-146) ; mémoire « privée » à 17 Gio (espace réservé, maintenant `RssAnon + VmSwap`) ; ligne de la partie précédente affichée à la place de la première ligne nouvelle ; compteurs annoncés « par seconde » alors qu'ils couvraient 60 images ; nombres entiers avec décimale ; courbes tassées à droite ; bouton DIAG sur le bouton L1 ; erreur de disque absente du journal ; `diagnostic_report.json` jamais écrit sur Android (les `atexit` ne tournent pas avec `System.exit` sous traduction : le runner l'écrit maintenant au retour de `main`, vérifié sur PC, à revérifier sur Android).
- **Reste à faire :** essai sur un vrai téléphone arm64 (coût du journal léger, températures, recompilation sur l'appareil) ; vérifier le rapport de fin sur Android ; le bouton retour ne ferme pas le jeu (comportement à décider).

## DEC-149 — Profil matériel : la limite de résolution vaut aussi pour la largeur

- **Date :** 2026-12-17. **Statut :** Testé (test `live` : 16:9 dans une fenêtre 1600 × 900 → 640 × 448 en profil bas, 1280 × 896 en profil moyen, 1600 × 900 sans limite ; le test échoue sans la correction (796 et 1592) ; intro réelle mesurée sur le PC portable de référence, ci-dessous).
- **Constat :** sur le PC portable (profil bas : Radeon intégrée sans interlock, DEC-122, « résolution de la console »), l'intro en 16:9 perdait des images vers le VBLANK 3000 alors qu'en 4:3 elle restait à 60 images/s. La limite du profil ne portait que sur la hauteur : une image 16:9 de 448 lignes fait 796 pixels de large, plus que les 640 de la console. L'échelle horizontale n'était donc plus 1 et tout passait par l'image agrandie : chaque envoi au GPU dessiné deux fois, pages comparées et recopiées (`record_refresh`, `memcmp`), lectures de l'image agrandie. Le profilage par échantillons (`PS2_RUNNER_SAMPLE`) montrait le fil du GS dans `on_picture`, `resolve`, `memcmp` et les attentes du pilote.
- **Décision :** `ps2_live.c` (`auto_scale`) : la largeur de l'image native est aussi plafonnée à `max_scale × 640`. En profil bas, le 16:9 est dessiné en 640 × 448 comme en 4:3, puis étiré à l'écran (ce que faisait déjà la console). En profil moyen, 1080p 16:9 donne 1280 × 896 au lieu de 1592 × 896. Le profil haut et les réglages choisis par le joueur ne changent pas.
- **Mesures (PC portable, build MSYS2, intro 5 400 VBLANK, fenêtre 1600 × 900, 16:9, journal de diagnostic éteint) :**
  - avant : 796 × 448, 240 images en retard, 60 arrêts, pire image 172 ms, période 3000 à 57,9 images/s, temps CPU 66,4 s, GPU 3D 43 % en moyenne, mémoire privée max 443 Mio ;
  - après : 640 × 448, 12 images en retard (toutes au premier chargement, comme en 4:3), 5 arrêts, pire image 164 ms, 60 images/s sur toutes les périodes, temps CPU 53,4 s, GPU 3D 27 %, mémoire privée max 338 Mio.
- **Limites ⚠ :** l'image 16:9 du profil bas a la netteté horizontale de la console (étirée), comme avant DEC-108 ; 640 est la largeur habituelle de la console, un jeu dessinant en 512 serait encore légèrement agrandi. Pas mesuré avec le `ps2-game.exe` du paquet (llvm-mingw) ni sur le Steam Deck (profil moyen, 16:10 1280 × 800 : inchangé par le calcul).

## DEC-150 — Présentation : rendu SDL « gpu » (sur Vulkan) à la place du rendu Vulkan de SDL

- **Date :** 2026-12-17. **Statut :** Testé (suites `window`, `live`, `hwprofile`, `debug-log` ; intro réelle mesurée et images de l'écran comparées sur le PC portable de référence, ci-dessous). ⚠ Linux, Steam Deck et Android non essayés.
- **Constat :** profil par échantillons de l'intro (`PS2_RUNNER_SAMPLE`, après DEC-149) : le fil principal, le plus chargé (56 % du travail), passait ≈ 7,6 % du travail du jeu dans le pilote (`D3DKMTCreateAllocation`, `FreeGpuVirtualAddress`, `DestroyAllocation2`, `Lock2`). Cause, lue dans les sources de SDL : à chaque image, `SDL_UpdateTexture` du rendu Vulkan de SDL crée un tampon, alloue sa mémoire (`vkAllocateMemory`) et la libère deux images plus tard ; `SDL_LockTexture` fait de même. Déjà noté « non traité » dans DEC-125. Le rendu « gpu » de SDL (SDL_gpu) prend cette mémoire dans ses réserves.
- **Décision :** `ps2_window.c` (`make_renderer`) : quand l'API choisie est Vulkan, la fenêtre essaie d'abord le rendu SDL `gpu` avec un appareil Vulkan (`SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING`) : la présentation reste en Vulkan (DEC-079). Repli sur le rendu Vulkan de SDL s'il n'est pas disponible. En HDR (le rendu `gpu` de SDL n'a que la sortie SDR) et avec `PS2_PRESENT_GPU=0`, rendu Vulkan de SDL comme avant. OpenGL et Direct3D 11 inchangés. Journal : `runner: presentation gpu/vulkan`.
- **Outil :** `PS2_PRESENT_SHOT=<fichier.ppm>[@n]` enregistre la n-ième image présentée telle que l'écran la reçoit (relue dans le rendu juste avant la présentation).
- **Mesures (PC portable, build MSYS2, SDL 3.4.22, intro 5 400 VBLANK, fenêtre 1 600 × 900, 16:9, filtre net, journal éteint, passages alternés) :**
  - temps processeur : rendu Vulkan de SDL 53,4 / 52,7 / 54,0 s (moyenne 53,4) ; rendu `gpu` 46,0 / 48,9 / 50,4 / 47,7 / 47,8 s (moyenne 48,2), soit −9,7 % ;
  - attente du fil principal sur 90 s : 51,5 à 53,4 s → 57,2 à 60,4 s ;
  - 60 images/s sur toutes les périodes dans les deux cas ; images en retard 12 / 17 / 25 contre 13 / 16 / 14 / 44 (le passage à 44 : retards de 8 à 33 ms répartis, non reproduits) ;
  - image à l'écran à la 2 950ᵉ présentation (scène 3D) : 1 600 × 900, identique au bit près entre les deux rendus.
- **Coût ⚠ :** mémoire privée maximale 338–343 → 413–421 Mio (+75 Mio) et mémoire GPU partagée 122 → 175–191 Mio : réserves de SDL_gpu et son propre appareil. À surveiller sur les machines à 8 Go.
- **Suite :** l'image fait encore l'aller-retour GPU du GS → processeur → GPU de présentation (≈ 4 % du travail, fil GS) ; la supprimer demande de partager l'image entre les deux appareils, par API (DEC-125).

## DEC-151 — L'image reste sur la carte : présentation directe par notre rendu Vulkan

- **Date :** 2026-12-17. **Statut :** Testé (suites `window`, `live`, `hwprofile`, `debug-log`, `gs-vulkan`, `gs-vulkan-tiles`, `gs-vulkan-staged` ; intro réelle mesurée et images de l'écran comparées sur le PC portable de référence, ci-dessous). ⚠ Linux, Steam Deck et Android non essayés ; HDR non essayé (écran SDR).
- **Constat :** après DEC-150, chaque image faisait GPU du GS → processeur (`image_to_stage` + `run()` qui attend la carte, puis boucle processeur de placement des lignes) → GPU de présentation de SDL. Le Radeon n'a qu'une file graphique : pas de deuxième appareil utile, mais le même appareil peut présenter.
- **Décision :**
  - `ps2_gpu_vk.cpp` : l'instance active les extensions de surface offertes, l'appareil `VK_KHR_swapchain` et les sémaphores « timeline » (Vulkan 1.2). Des « emplacements d'image » RGBA8 (16) sont remplis par le fil GS avec `vkCmdCopyImage` depuis l'image r32ui du GS (formats de même taille : octets R, G, B, A dans l'ordre de l'image processeur) ; le placement des lignes (mode demi-image, décalage, dernière colonne répétée en résolution native) devient la liste des régions copiées. Envoi sans attente (`run_async`).
  - Présentation sur le fil principal par notre propre swapchain : effacement en noir, puis `vkCmdBlitImage` vers le rectangle calculé par la fenêtre (plus proche / linéaire ; « net » en deux étapes comme avant). Deux images en vol, verrou unique autour de `vkQueueSubmit` / `vkQueuePresentKHR` / `vkDeviceWaitIdle` (une seule file pour les deux fils). VSync : désactivée = IMMEDIATE (sinon MAILBOX, sinon FIFO), activée = FIFO, adaptative = FIFO_RELAXED.
  - Le tampon de capture d'une image restée sur la carte ne contient qu'un enregistrement (`PS2_GPU_SLOT_MAGIC` dont le 4ᵉ octet vaut 0, jamais une image processeur dont l'alpha vaut 255, puis le numéro d'emplacement) ; un emplacement par tampon (le runner fait tourner ses tampons sans copie, DEC-070). Aucune modification du runner pour le trajet des images.
  - `ps2_window.c` : fenêtre `SDL_WINDOW_VULKAN`, surface créée sur l'instance du rendu, pas de rendu SDL tant que la présentation directe tient. Journal : `runner: presentation vulkan/direct`.
  - Replis (rendu SDL de DEC-150, images processeur comme avant) : HDR (sortie scRGB de SDL), commandes tactiles, `PS2_RUNNER_FRAME_SUMS` / `PS2_RUNNER_SNAP_DIR` (ils lisent les pixels capturés), `PS2_PRESENT_DIRECT=0`, et tout échec (surface, swapchain, copie). Une image restée sur la carte qui arrive pendant le passage au HDR n'est pas affichée (la précédente reste, compteur au journal de fin).
  - OpenGL et Direct3D 11 : inchangés (rendu SDL et relecture) ; à faire séparément.
- **Mesures (PC portable, build MSYS2, intro 5 400 VBLANK, fenêtre 1 600 × 900, 16:9, filtre net, VSync désactivée, passages alternés du même build, `PS2_PRESENT_DIRECT=0` pour l'ancien trajet) :**
  - temps processeur : 46,8 / 47,5 / 47,3 s → 45,3 / 45,1 / 45,2 s (−4,2 %) ;
  - mémoire privée maximale 414 → 307–308 Mio (−107 Mio, plus que les +75 Mio de DEC-150) ; mémoire GPU partagée 175–191 → 98 Mio ;
  - images par seconde identiques par période (60 en jeu) ; images en retard 13 / 13 / 24 contre 10 / 10 / 13 ;
  - image à l'écran à la 2 950ᵉ présentation (`PS2_PRESENT_SHOT`), 1 600 × 900 : filtre net 16:9 : 99 octets sur 4 320 000 diffèrent d'une unité ; linéaire 16:9 avec VSync : 258 octets d'une unité ; plus proche 4:3 : 46 colonnes et 2 lignes décalées d'un pixel, toutes à des points d'échantillonnage tombant exactement sur la frontière entre deux pixels de la console (coordonnées source 28,0 ; 36,0 ; … ; lignes 56,0 et 168,0) : la copie Vulkan et le rendu de SDL ne choisissent pas le même côté à l'égalité.
- **Limites :** présentation directe non mesurée sous Linux (X11 / Wayland), ni en plein écran exclusif, ni avec un redimensionnement en cours de partie (géré : swapchain refaite, non mesuré).

## DEC-152 — Présentation directe pour Direct3D 11 et OpenGL

- **Date :** 2026-12-17. **Statut :** Testé (suites ci-dessous ; intro réelle mesurée et images de l'écran comparées sur le PC portable de référence). ⚠ Linux, Steam Deck non essayés ; OpenGL désactivé par défaut (ISSUE-148).
- **Décision :** la présentation directe de DEC-151 étendue aux deux autres API. `Dev::present_kind()` dit ce que la fenêtre fournit : 1 surface Vulkan, 2 fenêtre SDL créée avec `SDL_WINDOW_OPENGL`, 3 `HWND` (Direct3D 11). Même enregistrement d'emplacement dans le tampon, mêmes replis (HDR, tactile, sommes / captures, `PS2_PRESENT_DIRECT=0`, échec).
  - **Direct3D 11** (`ps2_gpu_d3d11.cpp`) : Direct3D 11 ne copie qu'entre formats de la même famille : un petit compute shader convertit l'image `R32_UINT` du GS en emplacement RGBA8 (ligne y ← ligne source `rows[y]`, colonne répétée comme les copies de DEC-151). Présentation : swapchain DXGI « flip » sur le `HWND` de la fenêtre, dessin d'un triangle échantillonné (point / linéaire, « net » en deux passes) enregistré dans un contexte différé du fil principal puis exécuté sur le contexte immédiat avec son état restauré (`ExecuteCommandList(…, TRUE)`) ; l'appareil est rendu sûr entre fils (`ID3D11Multithread::SetMultithreadProtected`). Pas de VSync adaptative en DXGI : activée.
  - **OpenGL** (`ps2_gpu_gl.cpp`) : emplacements RGBA8 remplis par `glCopyImageSubData` (R32UI et RGBA8 : même classe de 32 bits) ; second contexte sur la fenêtre du jeu, partageant les objets du contexte du rendu, `glBlitFramebuffer` vers l'écran (y inversé) ; barrières entre contextes par `GLsync` (copie → affichage, affichage → copie suivante). Le contexte du rendu est maintenant protégé par un verrou (un seul fil à la fois). **Désactivé par défaut** : un plantage dans le pilote OpenGL d'AMD sur 26 lancements (ISSUE-148) ; `PS2_PRESENT_DIRECT=1` l'active.
- **Images à l'écran** (2 950ᵉ présentation, 1 600 × 900, filtre net, `PS2_PRESENT_SHOT`) :
  - Direct3D 11, échelle fixe (`dynamic_scale = 0`) : identique au bit près à l'ancien trajet ; deux passages directs identiques entre eux. Avec l'échelle dynamique, l'ancien trajet (plus lent) change de résolution en cours de route : images non comparables.
  - OpenGL : 99 octets sur 4 320 000 diffèrent d'une unité de l'ancien trajet ; identique au bit près à la présentation directe Vulkan.
- **Mesures (PC portable, build MSYS2, intro 5 400 VBLANK, 1 600 × 900, 16:9, filtre net, échelle fixe, passages alternés, `PS2_PRESENT_DIRECT=0` pour l'ancien trajet) :**
  - Direct3D 11 : temps processeur 76,5 / 77,6 s → 59,0 / 57,7 s (−24 %) ; durée 113 → 104 s ; images/s par période les plus basses 43,4 → 51,9 (le GPU reste la limite de Direct3D 11 sur ce portable, sans « pixel interlock ») ; mémoire privée 365 → 361 Mio.
  - OpenGL (activé à la main) : temps processeur 88,2 / 88,5 s → 83,8 / 83,9 s (−5 %) ; 60 images/s dans les deux cas ; mémoire privée 405 → 377 Mio.
- **Tests :** suites `window`, `live`, `hwprofile`, `debug-log`, `gs-vulkan` (et variantes), `gs-d3d11` passent ; `gs-opengl` se saute sous ctest (pilote SDL « offscreen » sans OpenGL sous Windows, déjà le cas avant) : lancé à la main avec le pilote normal, 670 vérifications, 0 échec. Replis tactile et sommes de contrôle vérifiés en Vulkan (DEC-151).

## DEC-153 — Le programme VU1 des modèles 3D remplacé par du code natif

- **Date :** 2026-12-17. **Statut :** Testé (intro complète contrôlée paquet par paquet, images comparées et mesurées sur le portable de référence). Linux non essayé. **En combat, ce programme ne tourne pas** (banc de combat, `performance/FIGHT_BENCH.md`) : le gain ne concerne que les scènes de l'intro qui l'utilisent.
- **Décision :** le microprogramme `vu1_002c8064` (étape 2 du plan de migration) ne tourne plus pour les lots de maillage : `dbz_draw3d_run` (`games/dbz_budokai/dbz_draw3d.c`) fait tout son travail en C, en flottants du PC, à partir des mêmes entrées (lot du maillage, registres laissés par l'installation `MSCAL 0`, qui elle tourne encore) :
  - sommets (position, lumières, couleur, coordonnées de texture) ;
  - rejet des triangles entièrement hors de la bande de garde, et découpage de ceux qui la traversent contre les six plans, envoyés en éventail comme le programme, avec ADC sur le triangle d'origine ;
  - les mêmes paquets GIF, dans le même ordre (éventails puis lot), et les mêmes écritures en mémoire VU1 et adresse de reprise (`MSCNT`).
  - Accroche générique `Ps2Vu.native_run` (`ps2_vu1.c`), sortie `ps2_vu_send`. Tout ce que le code natif ne reproduit pas (autre point d'entrée, lot vide ou trop long, autres balises GIF) laisse tourner le programme d'origine.
  - Actif par défaut ; `PS2_NATIVE_VU=0` fait tourner le programme recompilé, `PS2_NATIVE_VU=check` fait les deux et compare.
- **Ce qui n'est pas fait :** le dessin GPU des maillages (tampons de sommets gardés sur la carte, calcul dans un shader) : les paquets passent toujours par le GS reconstruit puis le dessin natif de DEC-146. Le programme recompilé reste dans le jeu (installation, repli) : rien n'est supprimé à cette étape.
- **Contrôle (intro de 5 400 VBLANK, `PS2_NATIVE_VU=check`) :** 942 736 exécutions, **structure des paquets identique dans 100 %** des cas (mêmes balises, mêmes triangles rejetés, mêmes 8 923 exécutions avec découpage, mêmes ADC) ; valeurs :
  - sommets des lots dans la bande de garde : position à 2/16 de pixel au plus (180 405 sur 15,6 M à 1 ou 2/16), couleur à 1 unité au plus (143), coordonnées de texture à 10⁻⁴ près ; 6 759 profondeurs à plus de 10⁻⁵ en relatif ;
  - écarts plus grands seulement sur des sommets hors de la bande de garde (jamais dessinés) ;
  - morceaux découpés : 6 positions à plus de 2/16 de pixel (au pire 6/16), profondeur à 4,7·10⁻⁴ en relatif au plus.
- **Image à l'écran** (2 950ᵉ présentation, 1 600 × 900, échelle fixe) : 283 pixels sur 1 440 000 diffèrent, de 3 niveaux au plus. Même nombre de paquets et de quadwords envoyés au GS (109 503 100) dans les deux modes.
- **Mesures (portable, build MSYS2, intro 5 400 VBLANK, 16:9, échelle fixe, Vulkan, passages alternés) :** temps processeur 44,3 / 44,8 s → 41,3 / 41,9 s (−6,7 %) ; images/s identiques (60 dans les scènes 3D, l'intro y était déjà) ; mémoire identique.
- **Tests :** `tests/formats/test_dbz_draw3d.c` (53 vérifications : lot visible, rejeté, découpé, bande, reprise, refus) ; suites `vu`, `pipe`, `gs-vulkan` et variantes, `gs-d3d11`, `window`, `live`, `debug-log`.

## DEC-154 — Image agrandie : les primitives mélangées dessinées par le mélange de la carte

- **Date :** 2026-12-17. **Statut :** Testé (Vulkan : lavapipe et Radeon du portable ; combat comparé image par image). Direct3D 11 et OpenGL : non faits. Linux non essayé. **Sans effet par défaut sur le portable** : le profil (DEC-122) y garde la résolution de la console, et l'utilisateur a choisi de garder ce réglage (HD mise de côté) après la mesure ci-dessous.
- **Décision :** dans la passe de l'image agrandie seulement (la passe à la résolution console reste exacte, la mémoire locale en est lue), les primitives des lots en couches que le mélange fixe de la carte sait rendre ne passent plus par le dessin en couches. Elles sont dessinées par le mélange de la carte (*dual-source blending*) dans une vue RGBA8 de l'image r32ui (`VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT`), avec le test Z lu dans le shader (variante `PS2_BLEND` de `gs_draw.frag`) :
  - GS : `((A − B) × C >> 7) + D` écrit `Cs·s (op) Cd·k`, avec k parmi 0, 1, C, 1 − C (C = As ou FIX, sur 128), op addition, soustraction ou soustraction inversée : 12 pipelines (`hd_blend_mode`, `ps2_gpu.cpp`).
  - Conditions : triangle ou sprite, trame 32 bits sans masque, pas de DATE, Z non écrit (ZMSK), test alpha sans RGB_ONLY, couleurs bornées (COLCLAMP), pas de PABE, C ≠ Ad. La carte borne le facteur à 1 : quand C multiplie Cd, il doit valoir au plus 0x80 quel que soit le pixel (FIX, alpha des sommets, alpha maximal de la texture quand TEXA le donne). Sinon, la primitive reste dans le dessin en couches.
  - Ordre : les couches (deux primitives qui se recouvrent sont dans deux couches) sont parcourues dans l'ordre ; les couches entièrement prises sont regroupées en un seul rendu, les autres restent au dessin en couches. Une couche mixte est dessinée en deux parties, qui ne se recouvrent pas.
  - Le terme de la source est calculé dans le shader : exact quand il ne contient pas Cd, sinon corrigé d'un demi-niveau (la carte arrondit au plus proche, le GS tronque).
  - `PS2_HD_BLEND=0` coupe ce chemin.
- **Écart d'image :** test `gs-vulkan` (scène de 500 primitives mélangées, toutes les formules, au 25/16) : mémoire locale identique, image agrandie à 2 niveaux près (3 avec des alphas jusqu'à 0xff), sur lavapipe comme sur la Radeon. Combat du jeu en 1 600 × 900, 9 captures (VBLANK 5 900 à 6 700) : 2 niveaux au plus, au plus 74 valeurs à plus de 1 sur 4,3 M.
- **Mesure (portable, combat COM contre COM, 1 600 × 900, `PS2_RUNNER_MAX_SCALE=0`) :** 18,0 → **20,0 images/s** de moyenne (19,0 au plus bas). 1,27 M de primitives passent par ce chemin. Le gain est faible : la carte reste saturée par le décodage des textures et le dessin à partir de la mémoire du GS reconstruite, à la taille de l'écran (`performance/FIGHT_BENCH.md`).
- **Tests :** `gs-vulkan` (390 vérifications), `gs-vulkan-tiles`, `gs-vulkan-staged`, `gs-d3d11`, `window`, `live`, `hwprofile`.

## DEC-155 — Textures décodées une fois sur la carte, lues par tous les dessins Vulkan

- **Date :** 2026-12-17. **Statut :** Testé (Vulkan : lavapipe et Radeon du portable ; combat comparé image par image). Direct3D 11 et OpenGL : non faits (ils décodent toujours la mémoire du GS par pixel). Linux non essayé. Étape 1 (dessin natif de l'image agrandie, première version ci-dessous) puis étape 2 (tous les dessins, toutes les passes : **mise à jour** en fin de section).
- **Décision :**
  - **Cache de textures sur la carte** (`light_slot`, `ps2_gpu.cpp`) : une texture lue par une primitive est décodée une fois (compute shader `TEX_DECODE`, la même fonction `texel()` que les dessins : mélange des adresses, CLUT, TEXA) dans une texture RGBA8 de la carte. Clé : TEX0 (adresse, largeur, format, taille, TCC, CLUT), TEXA, empreinte de la CLUT. Jusqu'à 1 024 textures, 96 Mio.
  - **Validité par le contenu :** le jeu renvoie ses textures dans la mémoire du GS à chaque image ; les pages sont donc marquées changées alors que leur contenu est le même. Une page réécrite est hachée une fois (64 bits) ; la texture n'est décodée à nouveau que si le contenu de ses pages a changé. Sans cela, 98 % des primitives étaient refusées (mesuré). Une texture dont le contenu change plus de 3 fois (cible de rendu) reste au shader natif. `ps2_gpu_forget` invalide tout (mémoire écrite sans le GS).
  - **Shader léger** (variante `PS2_NATIVE` + `PS2_LIGHT` de `gs_draw.frag`) : mêmes calculs que le shader natif (position 1/16 de texel, LOD, REPEAT / CLAMP, filtre « plus proche » ou bilinéaire à poids entiers sur 4 bits, fonction de texture, brouillard, test alpha, Z), mais les texels sont lus un par un (`texelFetch`) dans la texture décodée. **Résultat identique au bit près** au shader natif. Un premier essai avec le filtrage de la carte donnait 2 niveaux d'écart en test, mais des pixels isolés jusqu'à 52 niveaux en jeu (alpha à ±1 au seuil du test alpha) : abandonné pour la lecture exacte.
  - Primitives prises : texturées depuis la mémoire du GS, REPEAT ou CLAMP, pas de sprite en mode UV (son calcul exact par pixel reste au shader natif), pas de texture de pack ni de copie de l'image agrandie. Dans le même rendu, le dessin passe du shader natif au shader léger par suites de sommets, dans l'ordre (`draw_native_runs`) : pas de barrière en plus.
  - La passe à la résolution de la console ne change pas. `PS2_LIGHT=0` coupe ce chemin. Statistiques : `light_prims`, `light_decodes` (ligne `runner: render`), temps `texdec` (`PS2_VK_GPU_TIMES=1`).
- **Image :** test `gs-vulkan` (300 triangles, textures 32, 8 et 4 bits, filtres, modes, UV et STQ, tests alpha, puis textures changées) : mémoire locale et image agrandie identiques, le changement de texture est suivi. Combat du jeu en 1 600 × 900, 9 captures (VBLANK 5 900 à 6 700) : **identiques au bit près** à `PS2_LIGHT=0`.
- **Mesure (portable, combat COM contre COM, 1 600 × 900, `PS2_RUNNER_MAX_SCALE=0`) :** 48,8 M de primitives sur 52,3 M du dessin natif passent par le shader léger, avec **101 décodages de textures pour tout le parcours** (5 ms de carte). Dessin natif agrandi : 41,8 → 35,3 s de carte (−16 %). **Images/s inchangées (20,0)** : le dessin natif n'est qu'une petite part du temps ; le dessin en couches agrandi (94 s) et le mélange par la carte (64 s) décodent encore les textures pixel par pixel. Ce sont les étapes suivantes.
- **Tests :** `gs-vulkan` (408 vérifications ; 816 avec la Radeon), `gs-vulkan-tiles`, `gs-vulkan-staged`, `gs-d3d11`, `window`, `live`, `hwprofile`.
- **Mise à jour (étape 2, même jour) : tous les dessins.** La variante légère et les suites de sommets sont retirées : chaque shader de dessin Vulkan (couches, interlock, natif, mélange par la carte) existe en variante `PS2_DTEX` qui lit, par primitive, un tableau de 1 024 textures décodées (jeu 1, indexation non uniforme et entrées partiellement écrites de Vulkan 1.2 ; sinon les anciennes variantes). `tex_read()` remplace `texel()` dans `sample_texture()` : même position, même mode de bouclage, même filtre, même valeur. Les primitives prises : texturées depuis la mémoire du GS, hors pack et copie agrandie ; modes REGION seulement si leurs bornes restent dans la texture. Les deux passes (console et agrandie) lisent les textures décodées, puisque le résultat est le même au bit près.
  - Ordre dans une soumission : attribution avant l'envoi des primitives (création des emplacements avant `begin()`, après attente de la carte si une image change), décodages enregistrés juste après les envois.
  - **Image :** test `gs-vulkan` élargi (dessin natif, mélangé et en couches, sprites UV, modes REGION) identique ; les 408 vérifications de `gs-vulkan` (dont les tests de formats de texture et de modes, comparés à des valeurs calculées sur le processeur) passent par ce chemin. Combat en 1 600 × 900, 9 captures : **identiques au bit près** à `PS2_LIGHT=0`.
  - **Mesure (même combat) :** 51,1 M de primitives sur 55,6 M lisent une texture décodée, 945 décodages (56 ms de carte) pour tout le parcours. **20,0 → 21,6 images/s** ; temps de la carte 253 → 234 s (couches agrandies 94 → 84 s, mélange 64 → 58 s, couches console 28 → 26 s). Mémoire privée maximale : 445 → 522 Mio.
  - **Ce qui reste :** on approche le plafond de la sonde « texture constante » (23 images/s) : le décodage des textures n'est plus le problème. Le reste du coût est le travail par pixel de la lecture-écriture de l'image en mémoire de stockage, les passes, barrières et conversions du Z (`performance/FIGHT_BENCH.md`).

## DEC-156 — Mélange par la carte : alpha maximal lu dans les palettes 32 bits

- **Date :** 2026-12-17. **Statut :** Testé (Vulkan : lavapipe et Radeon du portable ; combat comparé image par image). Linux non essayé.
- **Constat (compteurs temporaires, combat en 1 600 × 900) :** dans l'image agrandie, 1,16 M de primitives restaient au dessin en couches parce que leur alpha pouvait dépasser 0x80 (le mélange de la carte borne le facteur à 1). Toutes lisaient une texture à palette 32 bits, pour laquelle `max_source_alpha` supposait 0xFF faute de lire la palette. Le reste du dessin en couches : 0,2 M de primitives mélangées qui écrivent le Z, quelques milliers d'autres.
- **Décision :** `max_source_alpha` lit la palette telle que la primitive la lira (`gs->clut`, chargée avant elle) : le plus grand alpha des entrées que la texture peut indexer (256 en 8 bits, les 16 de CSA en 4 bits). Résultat gardé tant que la palette ne change pas (`clut_loads`).
- **Image :** test `gs-vulkan` (nouvelle scène : texture 8 bits, palette 32 bits, toutes les formules) : 1 395 primitives par la carte, mémoire locale identique, image agrandie à 2 niveaux près. Combat, 9 captures : 2 niveaux au plus (arrondi du mélange de la carte, comme DEC-154), aucune valeur au-delà.
- **Mesure (portable, même combat) :** primitives mélangées par la carte 1,27 M → 3,15 M ; rendus du dessin en couches agrandi 176 209 → 55 796, rendus du mélange 110 371 → 32 283 ; **21,6 → 22,1 images/s** ; temps de la carte 234 → 228 s (couches 84 → 66 s, mélange 58 → 70 s). Le coût suit les pixels des effets, pas le nombre de rendus.
- **Tests :** `gs-vulkan` (435 vérifications ; 870 avec la Radeon), suites `gs-`, `window`, `live`, `hwprofile`.

## DEC-157 — Textures décodées : texels empaquetés, filtre bilinéaire en une lecture groupée

- **Date :** 2026-12-17. **Statut :** Testé (Vulkan : lavapipe et Radeon du portable ; combat comparé image par image). Linux non essayé.
- **Sondes (combat court en 1 600 × 900, 8 000 VBLANK, rien de gardé) :** référence 22,5 images/s. Sans le test de ciseaux du shader : 22,9 (peu). Index de texture uniforme au lieu de `nonuniformEXT` : 22,0 (rien). Texture constante : 29,3. Filtre « plus proche » forcé : 24,4. Le coût restant des textures est surtout les 4 lectures du filtre bilinéaire.
- **Décision :** les textures décodées sont stockées en `R32_UINT`, un texel empaqueté comme `texel()` le rend (R | G << 8 | B << 16 | A << 24). Le filtre bilinéaire du GS lit ses 4 texels en un seul `textureGather` quand les deux axes sont en REPEAT ou en CLAMP (échantillonneur REPEAT ou CLAMP_TO_EDGE, qui enroule comme `wrap()` : l'empreinte de (i + 1) / taille couvre les texels i et i + 1). Les poids restent ceux du GS en entiers : résultat identique au bit près. Les modes REGION et le cas mixte gardent les 4 `texelFetch`.
- **Image :** test « decoded textures » de `gs-vulkan` : 0 écart. Combat, 9 captures : identiques au bit près à celles de DEC-156.
- **Mesure (portable, même combat) :** **22,1 → 22,9 images/s** (minimum 21,5 → 21,9) ; temps de la carte 228 → 221 s (mélange 70 → 66 s, couches 66 → 64 s ; le natif agrandi ne bouge pas, ses textures sont surtout en « plus proche »).
- **Tests :** `gs-vulkan` (435 vérifications ; 870 avec la Radeon), suites `gs-`, `window`, `live`, `hwprofile`.

## DEC-158 — « Scale de résolution » : la taille dessinée en pourcentage de l'image à l'écran (25 % à 400 %, jusqu'à 7 680 × 4 320)

- **Date :** 2026-12-18. **Statut :** Testé (tests `window` : lecture et écriture de `render_scale`, tailles calculées, bornes ; `live` : pourcentage dessiné tel quel même sur le profil bas, AUTO gardant sa limite, nouvelle taille envoyée une seule fois 20 images après le dernier changement ; partie scriptée SLPS-25174 : ligne SCALE du menu 画面設定 → グラフィクス, valeurs `AUTO 640x448`, `45% 720x405`, passage à 400 % depuis le menu ; combat mesuré à 50 %, 75 % et 100 %). Vulkan seulement pour la réduction par moitiés ; Direct3D 11 et OpenGL gardent une seule réduction bilinéaire ⚠. Linux non essayé.
- **Demande de l'utilisateur :** un réglage « Scale de résolution » de 25 % à 400 % par pas de 5 % dans le menu « Écran », la résolution interne affichée à côté, bornée à 7 680 × 4 320 et à la carte graphique, sauvegardée ; images de rendu refaites seulement quand la taille change ; au-dessus de 100 %, une réduction propre ; en dessous, un agrandissement net. Le jeu rame en 1 600 × 900 sur le portable.
- **Analyse :** le moteur dessine déjà les triangles du jeu directement à la taille demandée (DEC-108) ; le format 4:3 / 16:9 est déjà gardé sans étirement. Il suffisait de multiplier cette taille. Le menu « Écran » est la page グラフィクス du jeu (画面設定), dessinée avec des morceaux de textures du jeu : la ligne レンダリング (NATIVE / OFF) devient SCALE, sans nouvelle texture empruntée. Sous la taille de la console, le rendu dessine quand même 640 × 448 (le reste du moteur lit l'image de la console à cette taille) : 25 % ne descend donc pas plus bas.
- **Décision :**
  - `display.ini` : `render_scale = auto|25..400` (pas de 5). AUTO (défaut) = 100 % dans la limite du profil matériel (DEC-122, DEC-149 : la résolution de la console sur le portable) ; un pourcentage choisi est dessiné tel quel, sans cette limite ;
  - `ps2_render_scaled_size` : taille arrondie, forme gardée, au plus 7 680 × 4 320 (les deux côtés réduits du même rapport), au moins 320 × 240 ; `ps2_live_render_size` : la taille réellement dessinée (au moins 640 × 448, 512 lignes en PAL) ; le rendu la réduit encore d'un huitième à la fois si la carte ne peut pas la tenir (`native_scale`, `maxImageDimension2D`) ;
  - le pourcentage n'est appliqué qu'après 20 images sans changement : une touche maintenue ne refait les images du rendu que pour la dernière valeur ;
  - menu : ligne SCALE (lettres dessinées, toutes langues), valeurs AUTO, 25 % … 400 %, OFF, avec la taille (`50% 800x450`) ; « % » et espace ajoutés aux glyphes ; une valeur trop large est resserrée ; la taille affichée est refaite quand le format, la taille de fenêtre, le plein écran ou DYNAMIC changent ;
  - présentation Vulkan : une image plus de deux fois plus grande que son rectangle est d'abord réduite par moitiés (chaque étape fait la moyenne de 2 × 2 pixels : filtre box), puis copiée en bilinéaire ; images intermédiaires faites seulement quand les tailles changent.
- **Mesures (portable de référence, combat, fenêtre 1 600 × 900 en 16:9) :**

| Scale | Taille dessinée | Images/s (min) | Temps de la carte |
|---|---|---|---|
| 50 % | 800 × 450 | 40,9 (39,9) | 91 s |
| 75 % | 1 200 × 675 | 30,5 (29,7) | 148 s |
| 100 % | 1 600 × 900 | 22,7 (22,0) | 222 s |
| 400 % | 6 400 × 3 600 | 2 à 7 (intro) | — |

  À 400 %, menu : l'écran (1 600 × 900) diffère d'une moyenne 4 × 4 exacte de l'image dessinée de 0,18 niveau en moyenne (0,4 % des pixels à plus de 2 niveaux, captures prises à 20 images d'écart) ; mémoire au plus 2,1 Gio, aucune erreur.
- **Limites ⚠ :** 60 images/s en 1 600 × 900 à 100 % ne sont pas atteintes sur le portable (22,7) ; même à 50 %, le dessin en couches à la résolution de la console (25 s sur 91) reste. Pas d'agrandissement avec netteté adaptative (type CAS) sous 100 % : les filtres NEAREST / BILINEAR / SHARP existants s'appliquent. Anticrénelage (FXAA, SMAA) non fait. La taille affichée dans le menu suit la fenêtre au moment où la valeur est dessinée.

## DEC-159 — Tampons affichés dessinés à la grande taille seulement ; la mémoire locale rattrapée quand on la lit

- **Date :** 2026-12-18. **Statut :** Testé (tests Vulkan lavapipe et Radeon : 457 / 914 vérifications, dont `lazy_lo_test` ; suite `gs-`, `window`, `live`, `hwprofile` : 9 / 9 ; combat SLPS-25174 mesuré et capturé). Vulkan seulement ; Direct3D 11 et OpenGL gardent le double dessin ⚠. Linux non essayé.
- **Demande de l'utilisateur :** 60 images/s à 100 % en 1 600 × 900, sans recalculer sans cesse ce qui ne change pas. Première étape choisie : supprimer le dessin à 640 × 448.
- **Analyse :** chaque envoi au tampon affiché était dessiné deux fois : à la taille de la console (pour la mémoire locale) et à la grande taille (ce qu'on voit). Sonde sur un combat : sur 10 000 relectures, 9 997 venaient de l'image affichée elle-même, qui se lit aussi dans la grande image ; aucune ne venait d'une texture, d'un alias ou d'un remplacement d'image. Le jeu recopie en plus tout le tampon (640 × 224) environ une image sur deux, pour son effet de profondeur sur le fond (4 930 fois dans le combat).
- **Décision :**
  - un envoi au tampon affiché, quand sa grande image (et celle du Z s'il y en a un) existe, n'est dessiné qu'à la grande taille ; la zone touchée est notée `behind` sur la copie console au lieu de `dirty` ;
  - l'image affichée est lue depuis la grande image sans rattraper la mémoire locale (`flush_shown`) ;
  - toute autre lecture (transfert, texture, effacement ou refonte de la grande image, `ps2_gpu_forget`) rattrape d'abord : sur la carte, une ligne de la grande image par ligne GS dans une image de travail, puis une colonne par colonne GS dans la copie console (`copy_rects`, un seul appel chacun), puis la relecture habituelle. Le GS échantillonne au coin du pixel ; le pixel GS (x, y) prend le pixel agrandi (`up(x)`, `up(y)`), le premier dont l'échantillon n'est pas avant le sien ;
  - un dessin à la taille de la console sur une zone en retard la rattrape d'abord ;
  - `PS2_GPU_LAZY_LO=0` ou `ps2_gpu_set_lazy_lo(g, 0)` remet le double dessin (mémoire locale exacte) ; les anciens tests tournent dans ce mode, `lazy_lo_test` compare les deux.
- **Mesures (portable de référence, combat, fenêtre 1 600 × 900, 100 %) :**

| | Images/s (min) | Temps de la carte | Dessin console | Relectures |
|---|---|---|---|---|
| Avant (double dessin) | 22,7 (22,0) | 222 s | 33 s (couches 25, natif 5,7, Z 2,1) | 15 221 / 8 323 Mio |
| DEC-159 | 24,7 (24,1) | 198 s | 0 (rattrapages : copies 4,5 s) | 4 933 / 2 697 Mio |

- **Image :** mode exact identique à l'avant (0 écart sur 9 captures). Mode rapide : sur 9 captures, 13 % des valeurs diffèrent de plus d'un niveau, 7 % de plus de deux, au plus 109, uniquement sur les bords des objets du fond (falaise, ciel, horizon), là où l'effet de profondeur du jeu remet la copie console de l'image par-dessus. À l'échelle 2,5 (640 → 1 600), une colonne GS sur deux tombe entre deux pixels agrandis : aucun choix de pixel n'y est exact. À l'œil, les deux images sont semblables (blocs du fond décalés d'un pixel).
- **Limites ⚠ :** la mémoire locale des tampons affichés n'est plus le résultat exact du GS quand l'échelle n'est pas entière (bords des primitives) ; ce qui la lit (ici l'effet de profondeur) le montre. Le fond reste en blocs de la taille de la console dans les deux modes : cet effet mélange une copie 640 × 224 de l'image par-dessus le décor lointain (à traiter à part). 60 images/s restent loin (24,7).

## DEC-160 — Copie locale faite sur la carte, fond lointain net, envois sans relecture au bloc près

- **Date :** 2026-12-18. **Statut :** Testé (tests Vulkan lavapipe et Radeon : 463 / 926 vérifications, dont `gpu_copy_test` ; suite `gs-`, `window`, `live`, `hwprofile` : 9 / 9 ; suite complète 49 / 51, les deux échecs `host-input` et `mods-scan` existaient avant et ne touchent pas ces fichiers ; combat SLPS-25174 mesuré et capturé). Vulkan seulement ; Direct3D 11 et OpenGL gardent le chemin par la mémoire locale ⚠. Linux non essayé.
- **Demande de l'utilisateur :** pas de relecture inutile ; faire la copie sur la carte et rendre le fond net.
- **Analyse (sondes sur un combat) :** à chaque image, le jeu copie le tampon affiché (640 × 224, 32 bits) par un transfert local → local (TRXDIR 2) vers le bloc 6720, puis dessine cette copie comme texture sur le décor lointain (effet de profondeur, 4 primitives sur 7 d'un envoi). Lue à la taille de la console, elle donnait les gros blocs du fond. Ensuite le jeu réutilise la zone : textures 8 bits (pages entières), textures 4 bits 384 × 64 (blocs entiers, moitié de page), palettes. Une texture 8 bits de 128 × 128 lit encore 8 lignes de la copie (v jusqu'à 72) à chaque image.
- **Décision :**
  - GS : un transfert local → local de pixels 32 bits passe par le rappel `local_copy` ; un envoi hôte → local par `host_pages` avec la liste des blocs remplacés en entier (`trx_full_blocks`) ; le chargement d'une palette ne vide que les blocs qu'il lit (`flush_blocks`) ;
  - rendu : la copie est faite sur la carte (copie console → console, et grande image → grande image quand la source est un tampon affiché agrandi : `HdTarget.copy`). Les primitives qui lisent la copie la lisent directement à la grande taille (`hs_direct`, mélange en couches `draw_hd_blend`) ;
  - un envoi hôte sur un tampon gardé sur la carte ne le relit pas quand la mémoire locale est juste pour ce qu'il n'écrit pas : blocs remplacés en entier, blocs sans rien de dessiné depuis la dernière relecture, ou blocs écrits en partie (les bits écrits sont gardés, `Target.partial`, et pris dans la mémoire locale à la relecture). La mémoire locale prend ces blocs (`Target.gone`, un bit par bloc) ; un dessin dans le tampon les reprend d'abord (`regain`) ;
  - une texture n'oblige à relire que si les texels qu'elle peut lire tombent dans un bloc en retard : zone lue calculée depuis les sommets de chaque primitive (CLAMP, REPEAT dans la texture ; sinon toute la zone du mode), bloc par bloc ;
  - `PS2_GPU_COPY=0` ou `ps2_gpu_set_gpu_copies(g, 0)` remet le chemin par la mémoire locale ; `gpu_copy_test` compare les deux (mémoire locale et image identiques).
- **Mesures (portable de référence, combat, fenêtre 1 600 × 900, 100 %) :**

| | Images/s (min) | Temps de la carte | Relectures |
|---|---|---|---|
| DEC-159 | 24,7 (24,1) | 198 s | 4 933 / 2 697 Mio |
| DEC-160 | 23,2 (22,6) | 212 s (couches agrandies 77 s au lieu de 67 s) | 4 531 / 2 477 Mio |

- **Image :** le moulin, la falaise et le ciel du fond sont nets (plus de blocs de la taille de la console) ; le reste ne change pas. 9 captures identiques entre deux passages.
- **Limites ⚠ :** le fond net coûte 1,5 image/s (−6 %) : l'effet de profondeur est maintenant mélangé à la grande taille. Il reste une relecture par image : la texture 8 bits qui lit 8 lignes de la copie a besoin de la mémoire locale à jour. La supprimer demanderait d'écrire la copie dans la mémoire locale de la carte au format du GS (conversion sur la carte), sans passer par le processeur. 60 images/s restent loin.

## DEC-161 — Les textures lisent les tampons de la carte sans relecture : conversion au format du GS sur la carte

- **Date :** 2026-12-18. **Statut :** Testé (tests Vulkan lavapipe et Radeon : 467 / 934 vérifications, `gpu_copy_test` étendu ; suite `gs-`, `window`, `live`, `hwprofile` : 9 / 9 ; suite complète 49 / 51, mêmes deux échecs anciens `host-input` et `mods-scan` ; combat SLPS-25174 mesuré et capturé). Vulkan seulement ; Direct3D 11 et OpenGL relisent comme avant ⚠. Linux non essayé.
- **Demande de l'utilisateur :** supprimer la dernière relecture de DEC-160.
- **Analyse :** à chaque image, une texture 8 bits de 128 × 128 (bloc 6720, TBW 2) lit 8 lignes de la copie de l'image (page 211), dont un bloc écrit en partie par un envoi 8 bits de 344 pixels de large. Les textures lisent une copie de la mémoire locale sur la carte (`B_VRAM`), remplie depuis la mémoire du processeur à chaque envoi : il fallait donc relire l'image du tampon dans la mémoire du processeur.
- **Décision :**
  - nouveau programme de la carte `gs_to_vram.comp` : les blocs d'une image de tampon 32 bits sont écrits dans `B_VRAM` au format du GS (page 64 × 32, bloc 8 × 8, tables de `ps2_gs.c`), une page par appel, les blocs choisis par un masque. Pour un bloc écrit en partie par le processeur, les bits envoyés sont gardés grâce au masque de chaque mot, envoyé derrière les 4 Mio de mémoire locale (256 blocs au plus par envoi) ;
  - `Dev::image_to_vram` (Vulkan), appelé après les envois de l'envoi et avant les dessins et le décodage des textures ;
  - dans `draw_pending`, quand une texture lit des blocs qu'un tampon gardé sur la carte a dessinés, ces blocs vont dans `B_VRAM` sur la carte au lieu d'une relecture (`to_vram`) ; la mémoire du processeur reste en retard et le tampon reste « en attente » : une vraie lecture par le processeur relit comme avant. Tampons Z, plus de 8 tampons ou de 256 blocs partiels par envoi : relecture ;
  - `PS2_GPU_VRAM=0` ou `ps2_gpu_set_gpu_vram(g, 0)` remet la relecture ; `gpu_copy_test` compare les trois chemins (mémoire locale, copies sur la carte, textures sur la carte) : mémoire locale et image identiques.
- **Mesures (portable de référence, combat, fenêtre 1 600 × 900, 100 %) :**

| | Images/s (min) | Temps de la carte | Relectures |
|---|---|---|---|
| DEC-160 | 23,2 (22,6) | 212 s | 4 531 / 2 477 Mio |
| DEC-161 | 24,1 (23,5) | 209 s | 7 / 3 Mio |

- **Image :** 9 captures du combat identiques au pixel près à celles de DEC-160 (fond net).
- **Limites ⚠ :** chaque envoi qui lit ces blocs les réécrit (la copie de la mémoire locale est remplie à nouveau depuis le processeur) : quelques blocs, coût négligeable mesuré. Il reste 7 relectures sur tout le combat. 60 images/s restent loin : la carte passe son temps dans le dessin agrandi (couches 75 s, dessin 61 s, natif 38 s, Z 17 s).

## DEC-162 — Rendu Vulkan 1.1 (téléphones modestes) et APK de test fabriqué sous Windows

- **Date :** 2026-12-30. **Statut :** Testé pour les tests de rendu ; le jeu lui-même n'a pas encore tourné par ce chemin sur un appareil Vulkan 1.1 ⚠.
- **Demande de l'utilisateur :** optimiser Android, d'abord sur un Galaxy A20e (Mali-G71, Vulkan 1.1.131, 2,8 Go de RAM).
- **Analyse :** le moteur exigeait Vulkan 1.3 (`dynamicRendering`) : sur cet appareil il se serait replié sur le rendu par le processeur (déduit du code, non mesuré).
- **Décision :**
  - appareils à partir de Vulkan 1.1 avec écritures dans les fragments : passes de rendu et framebuffers gardés en cache à la place de `dynamicRendering` ; sémaphores de chronologie par l'extension KHR avant Vulkan 1.2 ; `PS2_VK_RENDER_PASS=1` force ce chemin sur tout appareil (tests) ;
  - présentation Android : `preTransform` IDENTITY si possible, `VK_SUBOPTIMAL_KHR` accepté ; non vérifié à l'écran ⚠ ;
  - `ps2_gpu.cpp` : un commentaire de DEC-161 avait avalé la création de deux tampons (`B_CLUT`, `B_REP`), d'où un plantage du pilote Mali ; corrigé ;
  - `scripts/package_android_windows.py` : APK de test sans WSL ; `--beside` : autre identifiant (`.test`), installé à côté de la version du joueur ; `--debuggable` : `LauncherActivity` accepte des arguments de test (`am start --esa test …`), toujours ignorés dans une version publiée.
- **Tests :** Mali-G71 : 465 vérifications, 0 échec (premier passage ; fin du second non vue ⚠). RTX 5060 : 934 vérifications, 7 échecs, les mêmes avec HEAD (67177c5) et avec le chemin 1.1 forcé ; mode tuiles 918 / 10, idem HEAD. Rendu processeur : 130 / 0 (A20e et PC).
- **Limites ⚠ :** sans mélange HD (DEC-154) ni textures décodées (DEC-155) sur ce Mali ; le mode tuiles (`PS2_GPU_TILES=1`, désactivé par défaut) y donne des images fausses (ISSUE-149).

## DEC-163 à DEC-169 — Android sur Galaxy S24 Ultra : moins d'attentes, calculs NEON, démarrage, diagnostics

- **Date :** 2026-12-31. **Statut :** Testé (tests PC, jeu lancé sur le S24 en Wi-Fi) ; mesures de vitesse faites sur le S24 seulement.
- **Demande de l'utilisateur :** optimiser Android, trouver d'où vient chaque problème, fermer le lanceur pendant le jeu.
- **Décisions :**
  - **DEC-163** : plusieurs envois en vol sur le GPU, chacun avec ses tampons (`PS2_VK_FRAMES`, 4 sous Android, 1 ailleurs) ; les tampons sont agrandis après tout ce qui peut changer d'envoi (défaut reproduit puis corrigé : 80 000 sprites, `large_batch_test`) ;
  - **DEC-164** : calculs flottants VU en NEON sur ARM64, mêmes résultats que le chemin scalaire (`test_float_simd.c`) ;
  - **DEC-165** : la lecture de profondeur du reflet de lentille arrive plus tard au lieu d'arrêter le jeu (`PS2_LATE_READ=0` : comme avant) ; 36 → 47 images/s en combat chargé. Adresse connue pour la version japonaise seulement ⚠ ;
  - **DEC-166** : les petits rectangles relus par le jeu viennent directement du GPU ; 347 Mio relus au lieu de 3 356. Gain en images/s non prouvé ⚠ ;
  - **DEC-167** : le lanceur Android se ferme, processus compris, quand le jeu démarre, et revient à la fin ;
  - **DEC-168** : journal des étapes du démarrage avec leur durée, `limit=` (quelle partie retient le jeu) et `device drawing` (part dessinée par le GPU seul, raison pour le reste) à chaque période ;
  - **DEC-169** : programmes GPU compilés gardés sur disque (`PS2_VK_CACHE`) ; préparation du rendu 5,1 s → 43 ms.
- **Relecture de sécurité (ECC) :** 9 corrections : débordements possibles (carte mémoire abîmée, PNG de pack trop grand, relecture GS), mémoire du GPU bornée ou rendue (textures décodées, changement d'échelle, images présentées), arguments reçus par `LauncherActivity`. Non relus ⚠ : chargeur ELF, réglages du lanceur, import du lanceur Qt.

## DEC-170 — Une seule passe par envoi (attachements relus)

- **Date :** 2026-12-31. **Statut :** Testé, désactivé par défaut (`PS2_VK_ONE_PASS=1`).
- **Demande de l'utilisateur :** vérifier si la lenteur vient des tâches séparées.
- **Décision :** les groupes d'un envoi dans une seule passe, l'image et le Z relus comme attachements d'entrée (Vulkan sans extension).
- **Résultat :** image identique (24 scènes, 0 différence), mais **plus lent** sur le S24 : 22,7 images/s au lieu de 27,1 (1440p, 2 400 images). La séparation n'était pas la cause : c'est le calcul de chaque pixel. Mesure par pixel : `ps2-vk-tests fill [l h]`.

## DEC-171 — Un programme GPU par sorte de dessin

- **Date :** 2026-12-31. **Statut :** Testé, désactivé par défaut (`PS2_VK_VARIANTS=1` ; `sync` : attend la compilation, pour les tests).
- **Analyse (S24, dessin plein écran 1920 × 1440) :** 0,5 ms pour lire et écrire l'image, 2,0 ms avec la lecture de la fiche de la primitive à chaque pixel, 4,6 ms avec le programme complet.
- **Décision :** l'état commun à une sorte de dessin devient des constantes de spécialisation, le reste arrive par les sommets ; compilation dans un fil à part, le programme général dessine en attendant. Le combat japonais utilise 65 sortes.
- **Résultat :** 4,3 → 1,4 ms par dessin plein écran (0,9 ms avec DEC-170), images identiques sur PC ; peu de gain en jeu seul (les attentes entre groupes restent).

## DEC-172 — Profondeur et transparence faites par le GPU lui-même

- **Date :** 2026-12-31. **Statut :** Testé (tests PC ; vitesse mesurée sur le S24). **Image du combat non regardée sur le S24 ⚠.** Actif seulement avec `PS2_VK_VARIANTS=1` (`PS2_VK_HW=0` le coupe) ; sans effet sur les GPU qui ont l'interlock de pixels.
- **Demande de l'utilisateur :** laisser le GPU calculer par lui-même.
- **Décision :**
  - dessin agrandi en une passe, dans l'ordre du jeu, sans barrière : test de profondeur et mélange du GPU (termes de DEC-154, plus `Cd × C + Cd`) ;
  - le Z reste dans le tampon de profondeur et ne revient en mots GS que si quelque chose le lit ;
  - les rares dessins impossibles ainsi (mélange par l'alpha de destination : 2 par image de combat) sont faits à part, entre les autres (64 au plus, 12 tronçons) ;
  - les textures lues dans une image agrandie ont leur propre programme ; les textures qui changent à chaque image sont toujours décodées.
- **Tests :** 3 808 vérifications, 0 échec, 0 message de validation ; `hw_test` : Z identique, couleurs à 4 niveaux près au plus (355 valeurs sur 720 000 à plus de 1).
- **Mesures (S24, 1440p, 4 300 images, temps GPU relevés) :**

| | Moyenne | Passage chargé | Combat | Temps GPU |
|---|---|---|---|---|
| DEC-170 + 171 | 23,7 | 22,6 | 11,0 | 120 s |
| + DEC-172 | 41,4 | 48,3 | 22,5 | 49 s |

- **Limites ⚠ :** le combat reste loin de 60 images/s ; restent les copies d'image (9 s de GPU) et les personnages (32 s). Vulkan seulement ; Linux non essayé.

## DEC-173 — Premier cran d'échelle : image reprise en une passe, taille console sous 640 × 448

- **Date :** 2026-12-31. **Statut :** Testé (PC Windows, Vulkan ; ci-dessous). ⚠ Portable, Steam Deck, Linux et Android non mesurés.
- **Constat (audit, `docs/technical/AUDIT_MOTEUR_PC.md`) :** dès la première échelle au-dessus de la console, `catch_up_gpu` (DEC-159) reprenait l'image agrandie par une région de copie par ligne puis une par colonne : 1 810 fois dans le banc de combat, 2 s de GPU, presque autant à toutes les échelles.
- **Décision :**
  - `gs_pick.comp` : une passe de calcul, même pixel choisi (`ceil(x × n / d)`). `PS2_GPU_PICK=0` : anciennes copies (comparaisons, et repli si la passe manque) ;
  - une taille demandée plus petite que 640 × 448 (512 lignes en PAL) sur un côté est dessinée à la taille de la console sur les deux. Avant, chaque côté était relevé séparément : en 16:9 dans 1 600 × 900, 45 % donnait 720 × 448, avec tout le coût du rendu agrandi. On perd ces quelques colonnes de détail. Garder les proportions aurait donné 796 × 448, plus coûteux ;
  - journal : `vif_wait`, `room_wait` (attentes du jeu non chronométrées avant), `audio_low_ms` (plus petite réserve de son), `audio_dropped`, `audio_errors`. Le son refusé par SDL est signalé et le démarrage de la lecture réessayé ;
  - `ps2_runner.c` : `#include <time.h>` manquant depuis `2e351df` (échec de compilation Windows avec Zig).
- **Tests :** `pick_pass_test` (6 échelles, 30 reprises : pixels identiques aux copies) ; Vulkan sur RTX 5060 : 3 échecs déjà connus (ISSUE-150), 0 message de validation ; `live` 292, `pipe`, `audio`, `hwprofile`, `kernel`, `gs`, `sw` : 0 échec. Jeu réel à 50 % : 26 captures jusqu'au VBLANK 7 800 identiques octet pour octet entre les deux méthodes.
- **Mesures (combat, sans interlock, jeu limité à 2 fils, un essai à la fois ; période finissant au VBLANK 6 600) :**

| Échelle | Reprises | GPU, essai entier | Attente du GPU | Fil GS occupé |
|---|---|---|---|---|
| 50 % (800 × 450) | par copies | 6,00 s | 126 ms/s | 585 ms/s |
| 50 % | en une passe | 4,06 s (−32 %) | 41 ms/s | 453 ms/s |
| 100 % (1 600 × 900) | par copies | 9,99 s | 153 ms/s | 594 ms/s |
| 100 % | en une passe | 7,76 s (−22 %) | 72 ms/s | 480 ms/s |
| 45 % | taille console | 3,62 s (5,87 s avant) | 35 ms/s | 416 ms/s |

  La reprise seule : 10 à 12 ms de GPU au lieu d'environ 2 s.
- **Problèmes antérieurs trouvés en testant :** ISSUE-151 (`window`, HDR) et ISSUE-152 (OpenGL), identiques sur le commit `2e351df`.
- **Limites ⚠ :** toutes ces mesures tiennent 60 images/s avant comme après : le gain est une marge, pas encore une cadence prouvée sur un PC modeste. Banc compilé avec Zig, son factice.

## DEC-174 — Vraie carte graphique avant tout rendu logiciel, OpenGL réparé, rendu montré au joueur

- **Date :** 2026-12-31. **Statut :** Testé (PC Windows, RTX 5060). ⚠ Direct3D 11 modifié sans être compilé ici ; lanceur Qt modifié sans être compilé ici ; aucun vrai pilote logiciel (lavapipe, WARP) essayé.
- **Constat :** un PC sans pilote Vulkan matériel, mais avec un Vulkan logiciel installé, jouait sur le processeur alors qu'OpenGL aurait utilisé sa carte. Et ce repli OpenGL ne marchait pas (ISSUE-152).
- **Décision, choix du rendu (`ps2_runner.c`) :** en automatique, deux tours : d'abord toutes les API en refusant les pilotes logiciels (`Ps2GpuOptions.no_software`), puis les pilotes logiciels. Le rendu choisi par le joueur est essayé en premier. `PS2_GPU_AS_SOFTWARE=<api>` fait passer une carte pour un pilote logiciel (tests).
- **Décision, OpenGL :** `targets_forget` (appelé par les transferts GS) lisait l'image sans le contexte OpenGL : erreurs sans fin et contenu perdu. Le contexte est maintenant pris. Corrigé aussi, pour toutes les API : la première ligne ou colonne d'une image agrandie pouvait être coupée, et une primitive très fine entre deux pixels du GS était perdue.
- **Décision, affichage :**
  - ligne stable `runner: status renderer= asked= software= profile= device=` dans le journal du jeu, lue par `lc_run_status` (commune aux deux lanceurs) ;
  - accueil des deux lanceurs : rendu, carte et profil de la dernière partie, avec un avertissement si la carte graphique n'est pas utilisée ou si le rendu choisi a été remplacé ;
  - dans le jeu, AUTO montre le rendu trouvé (« AUTO VULKAN ») ; titre de la fenêtre « RENDU LOGICIEL (LENT) » le cas échéant.
- **Tests :** OpenGL 3 784 vérifications, 0 échec (sans fin avant) ; Vulkan : les 3 échecs connus d'ISSUE-150 seulement. Combat de 6 600 VBLANK à 59,9 images/s en OpenGL et en Vulkan : 17 captures sur 22 identiques octet pour octet, les 5 du combat différentes par le flou du décor, plus fin en Vulkan (ISSUE-153). Choix automatique essayé avec Vulkan puis OpenGL déclarés logiciels.

## DEC-175 — Son légèrement étiré quand la réserve baisse

- **Date :** 2026-12-31. **Statut :** Testé (calcul). ⚠ Jamais écouté.
- **Constat :** sous 60 images/s, le jeu produit moins de son que la carte n'en joue : la réserve de 80 ms se vide et le son est coupé.
- **Décision (`ps2_stretch.c`, `ps2_audio.c`) :** sous 45 ms de réserve, un court morceau du son déjà joué (4 à 16 ms, choisi pour continuer l'onde) est répété avec un fondu, jusqu'au retour à 60 ms ; 40 % de son ajouté au plus. Au-dessus de 130 ms, des morceaux sont retirés de la même façon (8 % au plus). Entre les deux, le son passe sans changement. La hauteur ne change pas et **la vitesse du jeu n'est pas touchée**. `PS2_AUDIO_STRETCH=0` le coupe.
- **Écarté :** changer la fréquence de lecture, plus simple, mais la musique baisserait de ton.
- **Tests (son de 220 Hz, 20 s simulées) :**

| Cadence du jeu | Coupures avant | Coupures après | Son ajouté | Hauteur |
|---|---|---|---|---|
| 55 images/s | 20 | 0 | 8,9 % | 220,0 Hz |
| 50 | 37 | 0 | 19,7 % | 220,0 Hz |
| 45 | 49 | 0 | 33,0 % | 220,0 Hz |

- **Jeu réel ralenti (rendu par le processeur, 2 puis 4 fils ; environ 30 images/s sur le passage chargé, donc sous la plage prévue) :** 16 → 6 puis 13 → 8 coupures audibles.
- **Limites ⚠ :** sous 43 images/s environ, les coupures reviennent. Un arrêt brusque de plus de 45 ms n'est pas rattrapé. Voix et bruitages étirés à juger à l'oreille.

## DEC-176 — Une seule liste de jeux pour les deux lanceurs

- **Date :** 2026-12-31. **Statut :** Testé pour le lanceur SDL (PC Windows).
- **Décision :** `launcher-qt/resources/games.json` devient un tableau C à la configuration (`launcher/games_table.cmake`, `launcher_games.c`). Le lanceur SDL accepte donc aussi SLES-51233 et SLUS-20591, et nomme les jeux reconnus mais non pris en charge.
- **Dossiers :** la version japonaise garde `game/`, `save/` et `display.ini` (rien à refaire). Les autres ont `game-<serial>/`, et partagent `save/<dossier>` et `config/<dossier>` avec le lanceur Qt (DEC-128).
- **Tests :** `launcher` 268 vérifications ; versions Europe et États-Unis compilées par le lanceur (150 s et 127 s) ; version Europe démarrée depuis le lanceur, 1 500 VBLANK, sauvegarde et réglages dans leurs dossiers.

## DEC-177 — Empreintes SHA-256 vérifiées, autres ISO refusées

*Refus des autres copies remplacé par DEC-220.*

- **Date :** 2026-12-31. **Statut :** Testé pour le lanceur SDL ; lanceur Qt écrit avec ses tests, non compilé ici ⚠.
- **Demande de l'utilisateur :** « Base SHA-256 et refus des ISO inconnues ». Remplace le choix de DEC-093 (empreinte informative).
- **Décision :** une version jouable n'est acceptée que si l'empreinte complète de son ISO est dans `games.json`. Sinon : refus avant toute traduction, avec l'empreinte affichée. Lanceur SDL : lecture dans un fil à part au début de la préparation, résultat gardé (`iso-sha256.txt`, par chemin, taille et date).
- **Base :** 8 copies de l'utilisateur : Budokai 1 Japon, Europe, États-Unis (jouables) ; Budokai 2 Japon et Europe, Budokai 3 Japon, Europe et Europe Collector (reconnues). ⚠ Non comparées à une base publique (RISK-008).
- **Limites ⚠ :** une copie légitime différente (autre pressage, autre outil) est refusée tant que son empreinte n'est pas ajoutée. Un jeu déjà préparé par le lanceur Qt reste jouable.
- **Tests :** copie américaine avec un seul octet changé : refusée ; Budokai 2 : « reconnu, mais non pris en charge » ; les trois versions jouables : au moins une empreinte (test).

## DEC-178 — Le joueur est averti quand l'échelle choisie dépasse son matériel

- **Date :** 2026-12-31. **Statut :** Testé (PC Windows, limite simulée).
- **Constat :** AUTO respecte la limite du profil matériel, un pourcentage choisi à la main ne la respecte pas (audit, C4).
- **Décision :** le choix du joueur est gardé tel quel. Dans les réglages du jeu, SCALE montre un « ! » après la taille quand elle dépasse la limite d'AUTO, et le journal l'explique. Rien ne s'affiche pour AUTO, ni sur un PC sans limite.
- **Tests :** `live` ; menu du jeu regardé avec `PS2_RUNNER_MAX_SCALE=1`.

## DEC-179 — Pages comparées seulement si elles ont été écrites

- **Date :** 2026-12-31. **Statut :** Testé (Vulkan et OpenGL, RTX 5060).
- **Constat :** à chaque lot, chaque page de 8 Ko sous une image agrandie était comparée octet par octet pour savoir si elle avait changé (audit, C3).
- **Décision (`ps2_gpu.cpp`) :** chaque écriture dans la mémoire du GS (transfert, copie, relecture du GPU) note un numéro par page. Une page dont le numéro n'a pas bougé n'est plus comparée ; les autres le sont comme avant. Pendant un transfert en cours, rien n'est tenu pour sûr.
- **Contrôle :** `PS2_GPU_PAGE_CHECK=1` compare quand même et compte les oublis (`pages_missed`, qui doit rester à 0).
- **Tests :** combat japonais de 6 600 VBLANK : 5 035 306 comparaisons évitées, 0 restante, 0 oubli. 66 captures et tout le son identiques octet pour octet avant et après.
- **Mesure (même combat de 7 200 VBLANK, deux passages de chaque, un à la fois) :** temps processeur 53,7 et 53,4 s → 50,8 et 50,9 s (−5 %) ; fil graphique occupé environ 9 % de moins pendant le combat (de 355 à 324 ms par seconde). Toujours 60 images/s : ce PC n'était pas limité.

## DEC-180 — Échecs signalés, mémoire bornée

- **Date :** 2026-12-31. **Statut :** Testé, sauf le lanceur Qt, non compilé ici ⚠.
- **Réglages du jeu :** écrits dans un fichier à part puis renommés ; en cas d'échec, message dans le journal et nouvel essai toutes les 30 images. Avant, l'échec était muet et le réglage perdu.
- **Son :** une pause refusée par le système est comptée et signalée, comme les autres erreurs (DEC-173).
- **Textures agrandies par le jeu :** 128 Mio au plus en attente (la dernière acceptée peut dépasser) ; les suivantes sont redemandées quand elles sont dessinées à nouveau.
- **Mémoire partagée (GPU intégré, Android, Steam Deck) :** seule la part que le GPU peut vraiment prendre (256 Mio) est retirée du budget RAM des textures, au lieu de tout son plafond. Exemple : 12 Go libres sur un PC Intel, 2 144 Mio au lieu de 1 600.
- **Lanceur Qt :** si la compilation pour ce processeur échoue, un second essai est fait pour un processeur générique, comme dans le lanceur SDL (DEC-119). Pas si le joueur a modifié les sources.
- **Tests :** `live` (dossier absent, puis créé), `hwprofile` (83) ; jeu réel, textures ×4 : file limitée exprès à 2 Mio, 591 mises en attente, 17 Mio au plus, 140 textures sur 142 agrandies quand même. Avec la limite normale : 59 Mio au plus, aucune attente.

## DEC-181 — Programme VU1 reconnu par son code, référence image et son du combat

- **Date :** 2026-12-31. **Statut :** Testé (Japon, États-Unis). Europe : code identique, mais non exécuté pendant l'essai ⚠.
- **Constat :** le programme des modèles remplacé par du code natif (DEC-153) était cherché par son nom, qui contient son adresse. **Les versions Europe et États-Unis ne l'utilisaient donc jamais**, alors qu'elles contiennent les mêmes 4 808 octets à une autre adresse.
- **Décision :** `dbz_draw3d_is_program` le reconnaît par sa taille et une empreinte de son code. Absent : le programme d'origine tourne et le journal le dit.
- **Contrôle, intro américaine (`PS2_NATIVE_VU=check`) :** 581 542 exécutions, structure des paquets identique dans 100 % des cas ; sommets visibles des lots à 2/16 de pixel au plus, 6 sommets de découpe jusqu'à 6/16 (comme au Japon, DEC-153). Dans l'intro européenne jusqu'à 4 500 VBLANK, ce programme ne tourne pas (0 exécution).
- **Référence des combats :** `scripts/fight_reference.ps1` rejoue le combat du banc sans carte mémoire et garde les empreintes d'une image par seconde et de tout le son, jamais les images ni le son. Relancé après une modification, il dit ce qui a changé. Images comparables seulement sur la même carte graphique, le même rendu et la même échelle : sinon, refus. ⚠ Un nouveau pilote peut aussi changer les images.
- **Tests :** deux passages identiques (26 images et le son) ; empreinte modifiée : détectée ; échelle différente : refusée.

## DEC-182 — Les modèles 3D des combats calculés en natif

- **Date :** 2026-12-31. **Statut :** Testé (Japon, États-Unis, Europe ; PC Windows, RTX 5060, Vulkan). ⚠ Android et Linux non essayés.
- **Demande de l'utilisateur :** « commence le dessin natif des combats » (audit, priorité 4, point 2). Ceci est la première partie.
- **Constat :** les personnages et décors des combats passent par deux programmes VU1, `vu1_002b58dc` et `vu1_002c368c`. Ce sont des variantes de celui de DEC-153 : brouillard en plus, et couleur par sommet au lieu des lumières pour le second (`NATIVE_DRAW_3D.md` §4 sexies).
- **Décision :** `dbz_draw3d_run` reçoit la variante (`Dbz3dProgram` : empreinte du code, adresses de reprise, lumières, brouillard) au lieu de trois copies du même code. Lot non reconnu : le programme d'origine tourne, comme avant. `PS2_NATIVE_VU=0` remet les programmes d'origine, `check` compare.
- **Comparaison valeur par valeur (`check`) :**

| Partie | Exécutions des deux programmes | Structure différente | Pire écart d'un sommet visible |
|---|---|---|---|
| Combat japonais, 8 400 VBLANK | 4 047 359 | 0 | 1/16 de pixel |
| Intro et combat de démonstration, Europe, 6 600 VBLANK | 3 082 984 | 4 | 4/16 (modèles, relevé jusqu'à 5 400 VBLANK), 8/16 (morceaux découpés) |
| Intro, États-Unis, 5 400 VBLANK | 230 793 | 0 | 4/16 (modèles), 6/16 (morceaux découpés) |

  Couleurs et brouillard : 1 unité d'écart au plus. Les 4 cas : un sommet de plus ou de moins sur un triangle coupé au bord.
- **Images du combat, avant et après :** pas identiques octet pour octet (flottants du PC au lieu de ceux de la PS2 imités) ; au pire 0,012 % des points visiblement différents (plus de 24 sur 255). **Son identique octet pour octet.**
- **Mesure (même programme, combat de 7 200 VBLANK, natif coupé puis activé) :** temps processeur 55,4 → 47,6 s (−14 %) ; travail du fil des modèles pendant le combat 4,1 → 1,2 s (−71 %), échantillons `ntdll` non comptés. 88 % des exécutions VU1 sont natives. Toujours 60 images/s : ce PC n'était pas limité.
- **Limites ⚠ :** seul le calcul des modèles est natif. Les paquets passent encore par le GS reconstruit ; le dessin direct par la carte graphique n'est pas commencé.
- **Suite, d'après les mesures :** dans ce combat, 66 % du temps de traitement du GS vient des envois directs (`path2`, 306 M de quadwords), surtout des textures renvoyées à chaque image. Les garder décodées sur la carte est la prochaine étape la plus rentable.

## DEC-183 — Textures envoyées : rangées 64 octets à la fois

- **Date :** 2026-12-31. **Statut :** Testé (Windows, Japon et Europe). ⚠ Version ARM (NEON) compilée pour Android, jamais exécutée.
- **Mesure de départ (combat de 7 200 VBLANK) :** 4,8 Go de textures en 151 000 envois. 22,2 milliards de cycles dans la copie vers la mémoire locale, pixel par pixel ; 14,3 dans ce qui précède chaque envoi, surtout les dessins en attente.
- **Décision (`trx_columns`, `ps2_gs.c`) :** les colonnes entières (16 × 4 pixels en 8 bits, 32 × 4 en 4 bits, 8 × 2 en 32 bits) sont rangées d'un coup, en SSE2 ou NEON. Bords, lignes non alignées et envois coupés en morceaux : chemin d'avant. Autre processeur : rien ne change.
- **Écarté pour l'instant :** garder les textures décodées sur la carte (proposé dans DEC-182). Le jeu réutilise les mêmes zones pour des textures différentes : il faut de toute façon écrire la mémoire, et un cache mal invalidé donnerait de fausses images.
- **Tests :** 3 000 transferts aléatoires identiques à l'écriture pixel par pixel, dont 2 400 sur des colonnes ; une erreur volontaire est détectée. En jeu : 96 images (Japon, combat compris) et 66 (Europe) identiques octet pour octet, son compris.
- **Mesure (deux passages de chaque, un à la fois) :**

| | Avant | Après |
|---|---|---|
| Copie des textures (un passage avec sonde) | 22,2 milliards de cycles | 3,3 |
| Traitement du GS | 20,0 et 20,9 s | 16,2 et 16,0 s |
| Temps processeur du jeu | 48,9 et 52,2 s | 46,9 et 45,2 s |

- **Suite :** ce qui précède chaque envoi (dessins en attente, environ 7 lots par image) est maintenant la plus grosse part de ces envois.

## DEC-184 — Lots de dessins : moins de travail refait, trois défauts d'image corrigés

- **Date :** 2026-12-31. **Statut :** Testé (Windows, RTX 5060 : Vulkan au Japon et en Europe, OpenGL par ses tests seulement). ⚠ États-Unis, Android, Linux et Direct3D 11 non essayés.
- **Mesure de départ (combat de 7 200 VBLANK, 52 000 lots) :** le nombre de lots n'est pas le problème principal. Enregistrer et envoyer les commandes : 6,0 milliards de cycles ; attendre la carte : 7,3 ; retrouver la texture décodée de chaque primitive : 5,3 ; renvoyer 1,5 million de pages de 8 Ko, souvent inchangées : 2,2.
- **Décision (`ps2_gpu.cpp`) :**
  - une page de texture n'est renvoyée que si elle a été écrite depuis (numéros de DEC-179). `PS2_GPU_KEEP_PAGES=0` : comme avant ; `PS2_GPU_PAGE_CHECK=1` contrôle aussi ces pages ;
  - une primitive qui lit la même texture que la précédente reprend sa réponse.
- **Écarté : réunir les lots.** Le jeu écrit une nouvelle texture là où les dessins en attente lisent l'ancienne : il faudrait garder plusieurs versions de chaque page, pour gagner au mieux une partie des 6,0 milliards ci-dessus.
- **Écarté : quatre envois en vol sur PC (`PS2_VK_FRAMES=4`) :** écart dans le bruit, environ 40 Mio de plus.
- **Défauts anciens trouvés par le nouveau test (`kept_pages_test`) et corrigés :** ISSUE-154, ISSUE-155, ISSUE-156.
- **Tests :** `kept_pages_test` : 400 étapes au hasard, image comparée toutes les 4 étapes à celle où tout est renvoyé. Cinq essais avec une correction retirée : quatre détectés ; la remise à zéro après une copie faite par la carte n'est pas détectée, gardée par prudence. OpenGL 0 échec, Vulkan 3 (ISSUE-150). `tests_and_masks` prépare maintenant ses valeurs de Z avant de dessiner : il écrivait la mémoire sans le signaler.
- **En jeu :** 260 images comparées avec la version précédente, 256 identiques octet pour octet, son identique, 0 page oubliée. Les 4 autres étaient fausses avant : à la taille de la console, jusqu'à 73 % de points visiblement différents du rendu par le processeur, 0 maintenant.
- **Mesure (deux passages de chaque, un à la fois) :**

| | Avant | Après |
|---|---|---|
| Traitement du GS | 14,5 et 14,4 s | 13,4 et 13,2 s (−8 %) |
| Temps processeur du jeu | 37,8 et 38,6 s | 36,5 et 36,5 s (−4 %) |

- **Limite :** lire la partie non encore arrivée d'une texture pendant son envoi, par-dessus un ancien dessin, peut encore donner d'anciens points. Jamais vu dans le jeu.
- **Suite :** le dessin direct des modèles par la carte graphique (audit, priorité 4, point 2).

## DEC-185 — Modèles envoyés directement au rendu

- **Date :** 2026-12-31. **Statut :** Testé (Windows, RTX 5060, Vulkan : Japon, Europe, États-Unis ; OpenGL par ses tests). ⚠ Android, Linux et Direct3D 11 non essayés.
- **Constat (combat de 7 200 VBLANK) :** le calcul des modèles ne coûte plus que 1,2 s (DEC-182), mais le fil graphique passait 3,6 s à relire leurs 22 millions de triangles registre par registre, et à recalculer pour chacun des réglages identiques à ceux du précédent.
- **Décision :**
  - `model_vertices` (`ps2_gs.c`) : les sommets d'un modèle sont lus d'un coup et leurs triangles donnés au rendu. Tout autre paquet, ou un paquet coupé au milieu d'un sommet, suit le chemin d'avant ;
  - `Ps2GsPrim.state` : numéro qui change dès qu'un réglage change. Un triangle au même numéro reprend les réglages du précédent (`Ps2Gpu.same`), sauf avec un pack de textures ou quand la texture est dans l'image dessinée. `PS2_GPU_SAME_STATE=0` : comme avant.
- **Pas encore fait :** la transformation des sommets par la carte graphique (`NATIVE_DRAW_3D.md` §5). Elle ne peut plus retirer que le calcul restant du processeur (1,2 s sur ce combat) et changerait légèrement l'image (arrondis). À décider sur un PC ou un téléphone que ce calcul limite.
- **Tests :** `model_vertices_fast` : 4 000 suites de paquets au hasard, mêmes triangles et mêmes registres que mot par mot ; `same_state_test` : 60 images de couleur et de profondeur identiques, 6 217 triangles concernés. Échecs restants, déjà présents avant : 3 en Vulkan (ISSUE-150), 9 en mode tuiles.
- **En jeu :** 228 images et le son identiques octet pour octet (Japon, Europe, États-Unis).
- **Mesure (deux passages de chaque, alternés) :**

| | Avant | Après |
|---|---|---|
| Relecture des deux programmes de modèles du combat | 3,8 et 3,6 s | 2,5 et 2,4 s (−34 %) |
| Traitement du GS, combat entier | 14,6 et 13,2 s | 13,5 et 12,0 s (−8 %) |
| Fil graphique occupé, fin du combat | environ 235 ms/s | environ 191 ms/s (−19 %) |
| Temps processeur du jeu | 40,2 et 37,0 s | 38,4 et 35,8 s (−4 %) |

## DEC-186 — Mélange exact sur les cartes qui arrondissent le facteur (ISSUE-150)

- **Date :** 2026-12-31. **Statut :** Testé (Windows, RTX 5060, Vulkan, version japonaise). ⚠ Vitesse non mesurée ; Radeon, lavapipe, Adreno, Linux non essayés.
- **Cause :** dans l'image agrandie, DEC-154 confie certains mélanges à la carte. La RTX 5060 n'y garde que 8 bits du facteur (le ramener à 9, 10 ou 11 bits dans le shader ne change aucun résultat ; le GS compte en 1/128). Un seul mélange donne déjà ±1 sur environ 30 % des valeurs ; les couches les ajoutent.
- **Décision :**
  - `Dev::blend_factor()` : faux sur NVIDIA. Les formules où la couleur de l'image est multipliée par un facteur y passent par le dessin en couches, exact ; les autres restent au mélange de la carte, exact pour elles ;
  - toutes les cartes : correction de 127/256 de niveau au lieu de 1/2, pour qu'aucun 1/128 ne tombe à mi-chemin de deux niveaux ;
  - `PS2_HD_BLEND=1` : ancien choix, pour comparer.
- **Portée :** seulement les cartes NVIDIA sans dessin ordonné (*interlock*), ou avec `PS2_VK_NO_INTERLOCK=1`. Avec l'interlock, réglage normal de la RTX 5060, ce chemin ne sert pas : 96 images et le son inchangés. La règle vise tout le fabricant alors qu'une seule carte a été mesurée.
- **En jeu, sans interlock, 1 600 × 900 :** avant, 24 images sur 96 différentes du dessin ordonné (5 niveaux au plus sur 255) ; après, 96 identiques.
- **Coût :** primitives mélangées par la carte 976 744 → 262 167, en 7 628 → 25 916 rendus : plus lent en principe, non mesuré (la carte servait à un autre programme).
- **Tests :** `blend_once_test` : une couche de chacune des 11 formules ; il échoue, avec les 3 contrôles d'origine, quand la correction NVIDIA est retirée. Vulkan 4 022 vérifications, 0 échec ; OpenGL, variantes, `live`, `pipe`, `gs`, `sw` : 0 échec. Mode tuiles (désactivé par défaut) : 9 → 5 échecs, d'une autre cause (ISSUE-157).

## DEC-187 — Budokai 2 et 3 (Japon) : du démarrage au combat

- **Date :** 2027-01-01. **Statut :** Testé sur le banc de développement (Windows, RTX 5060, Vulkan ; SLPS-25330 et SLPS-25460). Pas proposé aux joueurs : les lanceurs affichent toujours « non pris en charge ».
- **Résultat (appuis scriptés) :** logos, film d'introduction, titre, combat de démonstration, menus, création de la sauvegarde, choix des personnages et du décor, duel contre l'ordinateur ; jusqu'au vainqueur sur Budokai 3. Aucune faute.
- **Ajouts au moteur :**
  - analyse : deux débuts de fonction manqués (`EE_ANALYSIS.md`) ;
  - instructions MMI par demi-mots, `vftoi0`, drapeaux MAC de VU1 ;
  - noyau : table des appels système, interruptions des minuteurs, retour par ErrorEPC, bit IE de Status ;
  - décodeur vidéo natif (`IPU_PHASE5.md`), arrêt du DMAC, chaîne du canal 9 ;
  - bibliothèque disque récente, pilote CRI 8 et 9, MTAPMAN.
- **Budokai 1 :**
  - code traduit : aucune fonction existante changée sur les trois versions ;
  - images : 228 comparées, toutes identiques ;
  - son : les bibliothèques de Budokai 1 cherchent elles aussi la table des appels système, présente sur la console et absente de l'ancien moteur. Elles la trouvent maintenant : démarrage plus court (2 368 128 cycles sur la version européenne, une demi-image), son décalé ensuite de 512 échantillons (11 ms) au plus. Moteur reconstruit sans cette table : son identique au bit près sur les trois versions, combat japonais de 105 s compris.
- **Pas vérifié :** le son des deux jeux n'a été écouté par personne (mesuré seulement : présent) ; versions européennes, autres modes, autres personnages ; Linux, Android, OpenGL, Direct3D 11.
- **Limite :** Budokai 3 est lent (ISSUE-158, corrigé par DEC-188).

## DEC-188 — Budokai 3 : ne compter que la région lue d'une texture

- **Date :** 2027-01-01. **Statut :** Testé (Windows, RTX 5060, Vulkan ; tests unitaires aussi en OpenGL et sur processeur).
- **Cause de la lenteur (ISSUE-158) :** Budokai 3 assemble son image par 16 dessins (8 bandes, deux fois) qui relisent le tampon dessiné : région de 512 × 448 d'une texture déclarée 1024 × 1024. Le moteur comptait la taille déclarée ; le tampon de profondeur, rangé juste après, semblait lu. Il était donc relu depuis la carte graphique et le lot coupé à chaque bande.
- **Correction (`ps2_gpu.cpp`) :** quand la texture déclarée déborde sur un tampon en cours de dessin ou gardé sur la carte graphique, et que la région n'y va pas, seule la région compte (`texel_last`). Aucune copie décodée n'est alors faite, car elle couvre la texture entière.
- **Essai écarté :** compter la région partout. Une copie décodée gardait alors des morceaux non envoyés (un œil faux dans un menu, 1 image sur 95). Test ajouté.
- **Mesures, Budokai 3 jusqu'au combat (5 700 VBLANK) :** relectures 93 176 → 1 819, lots 232 455 → 147 072 ; 38 → 60 images/s en combat.
- **Budokai 2 :** relectures 16 677 → 5 275.
- **Comparaison avant/après :** images et son identiques sur Budokai 1 (228 images, trois versions), 2 et 3 (95 images chacun).

## DEC-189 — Versions européennes de Budokai 2 et 3 ; profondeur inutilisée

- **Date :** 2027-01-01. **Statut :** Testé sur le banc (Windows, RTX 5060, Vulkan, appuis scriptés). Toujours « non pris en charge » dans les lanceurs.
- **Disques :** Budokai 2 (SLES-51839), Budokai 3 (SLES-52730), Budokai 3 Collector's Edition (SLES-53346). Traduits sans instruction refusée.
- **Résultat :** choix de la langue, logos, film, titre, sauvegarde créée, menus en français, duel contre l'ordinateur ; jusqu'au vainqueur sur l'édition Collector. Aucune faute. 50 images/s (cadence d'origine, 50 Hz) sans coupure de son.
- **Défaut corrigé (Budokai 3) :** tirets et texte abîmé. La copie finale fait 512 lignes, avec un test de profondeur toujours vrai et l'écriture interdite. Le moteur lui attribuait le tampon de profondeur (448 lignes) ; les 64 lignes suivantes, où le jeu range ses textures, étaient traitées comme des profondeurs et réécrites depuis l'image agrandie.
- **Correction (`ps2_gpu.cpp`) :** un tel dessin n'utilise plus de tampon de profondeur ; un tampon seulement lu (ZMSK) n'est plus marqué comme modifié (`writes_z`).
- **Effet :** relectures de Budokai 2 (Japon) 5 275 → 2 073, de Budokai 3 (Japon) 1 819 → 1 493.
- **Comparaison avant/après :** images et son identiques sur Budokai 1 (trois versions) et les versions japonaises de Budokai 2 et 3.
- **Pas vérifié :** option 60 Hz, autres langues que l'anglais et le français, autres modes.

## DEC-190 — Tous les modes de Budokai 2 et 3 (Europe) essayés une fois

- **Date :** 2027-01-01. **Statut :** Testé sur le banc (Windows, RTX 5060, Vulkan, appuis scriptés, en français). Aucune correction du moteur nécessaire.
- **Budokai 2 :** histoire (introduction, carte, allié, combat contre un Saibaiman), tournoi jusqu'à la défaite et au retour au menu, entraînement, modification des techniques, options ; duels jusqu'au vainqueur. Combattants : Goku, Gohan, Goten, Trunks petit, Piccolo, Radditz. Trois décors.
- **Budokai 3 :** histoire (introduction, technique gagnée, survol de la carte, combat contre Radditz), tournoi jusqu'à la fin du premier combat, entraînement, techniques, options ; duels ordinateur contre ordinateur. Combattants : Goku, Krilin, Yamcha, Gohan petit, Radditz. Trois décors.
- **Résultat :** aucune faute. Cadence mesurée sans limite, un jeu à la fois : au moins 73 images/s à l'entraînement de Budokai 2 et 74 au combat d'histoire de Budokai 3, pour 50 demandées.
- **Compteur `hw 2` (TTE sur le canal GIF) :** environ 3,5 par VBLANK sur ces deux jeux, 1 en tout sur Budokai 1. L'indicateur est ignoré, sans effet visible sur les images.
- **Outil :** `PS2_RUNNER_PRESS` connaît aussi le stick droit (`rup`, `rright`, `rdown`, `rleft`) ; sur la carte de Budokai 3, le stick gauche avance et le droit tourne.
- **Pas vérifié :** deux joueurs, suite des histoires, rechargement d'une sauvegarde, 60 Hz, personnages à débloquer, comparaison avec une console ⚠.

## DEC-191 — Budokai 2 et 3 proposés en « expérimental » sous Windows

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** lanceur SDL Testé (Windows) ; lanceur Qt Testé (Windows, DEC-192).
- **Décision :** troisième niveau dans `games.json`, `experimental`, entre `playable` et `recognized`. Il permet de préparer et de lancer le jeu, toujours avec la mention « expérimental ». Il ne vaut que sous Windows, seul système essayé ; ailleurs ces versions restent « non prises en charge ».
- **Versions :** SLPS-25330, SLES-51839, SLPS-25460, SLES-52730, SLES-53346. Seules les copies vérifiées sont acceptées (DEC-177). Les autres versions (États-Unis, Corée, Chine) restent reconnues seulement.
- **Dossiers :** sauvegardes et réglages dans `DBZ2/…` et `DBZ3/…`, séparés de ceux de Budokai 1.
- **Essais :** paquet monté comme celui de distribution, dossier de données à part. Les cinq disques sont préparés par `Lancer.exe` ; Budokai 2 et 3 (Europe) lancés par « Jouer » : sauvegarde créée dans leur dossier ; pour Budokai 3, rechargée après un redémarrage (« Chargement réussi »), puis menu principal et Monde du Dragon.
- **Pour passer à « jouable » :** une partie réelle à la manette, le son écouté, les histoires plus avancées.

## DEC-192 — Lanceur Qt nommé « Opendbzdc », construit et essayé sous Windows, paquet portable

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (Windows 11, une machine).
- **Nom :** toutes les fenêtres du lanceur Qt s'appellent « Opendbzdc » (les boîtes de dialogue finissent par ce nom) ; le programme du paquet Windows est `Opendbzdc.exe`, avec le logo comme icône. La disposition et les couleurs de DEC-093 ne changent pas. Les fenêtres des jeux gardent leur titre (`games.json`).
- **Portable :** si `portable.txt` est à côté du programme, toutes les données vont dans `data/` à côté de lui ; sinon, le dossier habituel (DEC-092). L'ancien lanceur ouvert par la combinaison secrète reçoit le même dossier. `package_launcher_qt.py --portable` crée ce fichier.
- **SHA-256 :** `Sha256Stream` utilise Windows (CNG) sous Windows et OpenSSL ailleurs. La bibliothèque OpenSSL officielle pour Windows demandait `VCRUNTIME140.dll`, absent de certains PC.
- **Construction :** Qt 6.8.3 officiel (`win64_llvm_mingw`) et son compilateur llvm-mingw 17.0.6, puis ajout au paquet Windows de la CI. La CI ne construit toujours pas le lanceur Qt.
- **Essais :** quatre séries de tests Qt réussies (64 cas, dont la vraie ISO SLPS-25174 ; un cas ignoré). Deux tests étaient faux (liste temporaire détruite, dossier absent) et ont été corrigés : ils n'avaient jamais tourné depuis DEC-174 et DEC-177. Paquet ouvert depuis un dossier avec espace et accents, sans les outils de développement : Budokai 3 (Europe) préparé en 106 s, reprise d'un travail interrompu, JOUER jusqu'à l'écran titre, lanceur fermé ensuite.
- **Non essayé :** autre PC, Windows 10, manette dans le lanceur, paquet Linux depuis ce changement.

## DEC-193 — Page « Vidéo » et vraie image large dans Budokai 2 et 3

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (banc Windows, RTX 5060, Vulkan, appuis scriptés). Pas encore essayé par un joueur ⚠.
- **Versions :** SLPS-25330, SLES-51839, SLPS-25460, SLES-52730, SLES-53346 (`dbz23_builds.inc`).
- **Ce que voit le joueur :** une ligne de plus dans Options → Écran, qui ouvre les dix réglages de Budokai 1 (DEC-076, DEC-129). Budokai 2 : sur son ciel, sous la bannière « Options ». Budokai 3 : dans le radar, sous l'onglet « Écran », avec la barre de sélection du jeu. Les boutons sont ceux de chaque édition (rond et croix au Japon, croix et triangle en Europe).
- **Lettres :** découpées pendant la partie dans les textures du jeu ; le dépôt ne contient que des coordonnées (`dbz23_letters.inc`, produit par `tools/dbz23_glyphs.py`). Les quelques caractères absents du jeu sont tracés dans le même style. Page dessinée dans les six langues.
- **Dessin :** Budokai 3 trie ses images par profondeur ; la page est ajoutée à sa propre liste. Dessinée tout de suite, elle passait derrière le fond.
- **Image large :** en 16:9 et 16:10, les trois caméras de chaque jeu montrent une scène plus large, personnages non déformés ; un combat en 16:9 regardé dans chaque version. Les barres de vie et les menus restent étirés (ISSUE-161).
- **Code commun :** `dbz_graft_page.h` ; Budokai 1 passe par le même code.
- **Comparaison avec v0.0.99, Budokai 1 :** images identiques, page ouverte et réglages changés, sur les trois versions (Japon : 100 images jusqu'au combat et 37 sur la page ; Europe 29 ; États-Unis 30).
- **Non repris :** EXIT de l'écran titre (DEC-097), car Budokai 2 et 3 n'ont pas de menu à cet endroit ; échange des boutons de validation (DEC-110).
- **Pas vérifié :** Linux, Android, une vraie manette, OpenGL sur ces pages.

## DEC-194 — Trophées des trois jeux, logos et jaquettes par version

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (Windows, sans partie réelle ⚠).
- **Trophées :** 19 pour Budokai 1, 16 pour Budokai 2, 23 pour Budokai 3, plus un platine par jeu. Liste, origine, conditions et limites : `docs/games/DBZ_TROPHIES.md`. Le jeu écrit, le lanceur affiche (page « Trophées », un onglet par jeu, L1 / R1 à la manette).
- **Images des trophées :** les images originales trouvées sur le site donné ne sont pas copiées (droits) ; dessins propres, remplaçables par les fichiers du joueur.
- **Logos :** les 8 logos fournis par l'utilisateur remplacent les jaquettes dans la colonne JEUX ; celui de la version jouée est pris d'abord.
- **Jaquettes :** affichées seulement pour une ISO identifiée par son SHA-256. Sans ISO ou sans image, une jaquette neutre porte le logo. Les jaquettes définitives seront fournies par l'utilisateur.
- **Essais :** `dbz-trophies`, `launcher-qt-core` (46 réussis, 1 ignoré), `launcher-qt-ui` (10 réussis, 1 ignoré), `launcher-qt-mods`, `launcher-qt-mods-ui` ; pages regardées en 800×560, 1280×800 et 1920×1080. `QT_QPA_FONTDIR=C:/Windows/Fonts` permet de lancer les tests d'interface sous Windows sans ouvrir de fenêtre.

## DEC-195 — Mises à jour du lanceur par les releases GitHub

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (Windows 11, une machine).
- **Vérification :** une demande à l'API GitHub à l'ouverture (désactivable) ou sur demande ; seul le nom « Opendbzdc » est envoyé. Toute la liste est lue : les versions du projet sont des « pré-versions », absentes de l'adresse « latest ».
- **Installation :** version portable Windows seulement, après un clic. Taille et SHA-256 publiés par GitHub vérifiés, puis fichiers remplacés par renommage ; `data/` et `portable.txt` ne sont jamais touchés ; retour complet en arrière si un fichier bloque. L'ancienne version reste dans `data/Library/Backups` (une seule gardée).
- **Ailleurs (.deb, .rpm, AppImage, Flatpak) :** le bandeau ouvre la page de la version.
- **Sécurité :** confiance placée dans GitHub et sa connexion chiffrée. Le paquet n'est **pas signé** par une clé du projet (phase 7 de l'audit) ⚠.
- **Essais :** vraie réponse de GitHub (module TLS de Windows) ; paquet v0.0.100 servi localement et installé en 9 à 14 s sur une copie, avec trois DLL en cours d'usage ; serveur sans fichier, paquet tronqué, mauvaise empreinte, fichier bloqué : ancienne version gardée.
- **Non essayé :** le téléchargement depuis GitHub lui-même et le redémarrage final, possibles seulement quand deux versions avec ce bandeau seront publiées. Les versions jusqu'à v0.0.100 n'ont pas le bandeau.

## DEC-196 — Flatpak construit par GitHub

- **Date :** 2027-01-01, demandé par l'utilisateur (remplace le « Flatpak : écarté » de DEC-087). **Statut :** Testé sur la machine de GitHub seulement (2027-01-01, commit 8ae567f : construit, 57 Mo, installé, chaîne de compilation OK, lanceur démarré sans écran). Aucun jeu lancé, jamais essayé sur un vrai PC Linux ni un Steam Deck ⚠.
- **Contenu :** lanceur Qt Opendbzdc, ancien lanceur, moteur et Zig ; environnement KDE 6.10 de Flathub ; toutes les sources sont fixées par empreinte ou commit. `flatpak/io.github.thomasdevweb.Opendbzdc.yml`, job `flatpak` de `build.yml`, fichier `DBZ-Budokai-Native-Linux-x86_64.flatpak` à joindre aux releases.
- **Droits demandés :** affichage, son, manettes, réseau (mises à jour), lecture seule du dossier personnel et des disques pour trouver l'ISO. Les sauvegardes sont dans `~/.var/app/io.github.thomasdevweb.Opendbzdc/data`, séparées de celles de l'AppImage.
- **Contrôle dans GitHub :** paquet installé, chaîne de compilation essayée, lanceur démarré sans écran. Aucun jeu n'y est lancé.
- **Limite :** Budokai 2 et 3 restent proposés sous Windows seulement (DEC-191). Publication sur Flathub : non demandée.

## DEC-197 — Menus recentrés dans Budokai 1 Europe et États-Unis, icône sans fond noir

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (banc Windows, Europe ; code commun aux États-Unis).
- **Page « Vidéo » et liste « Écran » :** chaque texte ajouté est centré sur sa colonne d'après sa largeur réelle, au lieu d'une position fixe calée sur les textes japonais.
- **Icône :** le logo Opendbzdc a maintenant un fond transparent (fenêtre, programme Windows, Flatpak).

## DEC-198 — ÉCHELLE identique dans les trois jeux

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (Vulkan et OpenGL, Windows) ; Direct3D 11 ni compilé ni essayé ici (outil `spirv-cross` absent) ⚠.
- **Cause :** Budokai 2 et 3 dessinent la scène dans une image à part avant de la recopier. Cette image restait à la taille de la console ; le réglage ne changeait donc presque rien.
- **Décision :** ces images intermédiaires sont aussi dessinées à la taille choisie (`ps2_gpu.cpp`). `PS2_GPU_SCENE=0` revient à l'ancien comportement. Budokai 1 n'est pas concerné.

## DEC-199 — Message et son quand un trophée est obtenu en jouant

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (trophée provoqué en écrivant la mémoire du jeu) ; jamais gagné à la manette ⚠.
- **Message :** panneau en haut à droite, 4 secondes, nom du trophée et couleur de son niveau ; plusieurs trophées passent l'un après l'autre. Il est posé sur l'image montrée, jamais dans la mémoire du jeu (`Ps2Gs.overlay`, `ps2_toast.c`).
- **Son :** petit carillon calculé, d'environ 1,3 s, ajouté au son du jeu.
- **Essais :** trois jeux, 4:3 et 16:9, taille console et agrandie, Vulkan, OpenGL et processeur ; `dbz-language-tests` vérifie panneau, durée et carillon.

## DEC-200 — Budokai 2 : image qui ne saute plus

- **Date :** 2027-01-01, signalé par l'utilisateur. **Statut :** Testé (Europe et Japon).
- **Cause :** le jeu réduit son image de moitié à chaque trame en partant tour à tour de la ligne 0 et de la ligne 1, pour un téléviseur entrelacé. Sur un écran d'ordinateur, toute l'image bougeait d'une ligne 60 fois par seconde.
- **Décision :** les deux trames partent de la ligne 0. Mesuré : décalage de ±0,6 ligne avant, 0 après. Budokai 1 et 3 n'avaient pas ce défaut.

## DEC-201 — Quitter depuis les menus des trois jeux

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (banc, appuis scriptés). Prolonge DEC-097.
- **Ce que voit le joueur :** « L1 : EXIT » en haut à gauche de l'écran titre, du menu de départ et du menu principal. L1 pose la question « Quitter le jeu ? », avec les boutons de chaque édition. Le bouton revient à chaque retour au menu.
- **Budokai 1 Japon :** garde en plus son entrée EXIT d'origine (DEC-097).
- **Sécurité :** les fonctions de menu sont reconnues par empreinte ; sur une version inconnue, rien n'est ajouté.

## DEC-202 — Langue du PC dans les versions européennes

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (Windows, Budokai 1, 2, 3 et 3 Collector's).
- **Choix :** d'abord le pays réglé dans le système, quand une seule des cinq langues du jeu y est courante ; sinon (Belgique, Suisse, Canada, pays inconnu) la première langue du système que le jeu possède ; sinon l'anglais. L'heure n'est pas utilisée : un fuseau horaire ne donne pas une langue.
- **Écran du démarrage :** il n'est plus montré ni entendu. Le moteur y répond comme une manette, en contrôlant la position du curseur dans la mémoire du jeu. Si l'écran ne répond pas comme prévu en 15 secondes, il est montré au joueur.
- **Options → Langue :** inchangé. Un autre choix est gardé (`language.txt`, à côté de la carte mémoire) et repris au lancement suivant, avant la langue du PC.
- **Sauvegardes :** dans Budokai 3, charger une partie remet la langue de cette partie ; c'est le jeu d'origine qui le fait. Budokai 2 garde la langue en cours.
- **Commun aux lanceurs et au jeu seul :** le choix est fait par le jeu (`dbz_language.c`). `DBZ_LANGUAGE=en|fr|de|it|es` l'impose, `ask` remet l'écran.
- **Essais :** français, espagnol et allemand au démarrage dans les versions ci-dessus ; changement dans les options puis relance (Budokai 3) ; `dbz-language-tests` : cinq langues, quatre versions, pays et langues inconnus, écran muet.
- **Non essayé :** Linux, Android, un vrai Windows réglé sur un autre pays. Le lanceur lui-même n'existe qu'en français.

## DEC-203 — Lanceur Opendbzdc (Qt) dans l'APK, dépôt suivi par son numéro

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (Galaxy S24 Ultra ; lanceur seulement sur Galaxy A20e) ; APK bêta.
- **Application :** `OpendbzdcActivity` (Qt 6.8.3) est l'écran de départ. Le jeu garde son propre processus (`GameActivity`). L'ancien lanceur SDL reste accessible par la combinaison secrète (`LauncherActivity`).
- **Outils :** traducteurs et Zig voyagent comme bibliothèques de l'APK, seul endroit d'où Android laisse lancer un programme. Les en-têtes et la bibliothèque de Zig sont copiés au premier usage.
- **Choix de l'ISO :** liste de dossiers du lanceur (`PathChooser`), depuis la mémoire partagée.
- **Fenêtre Android :** Qt décale deux fois les copies partielles de la fenêtre quand l'interface est agrandie ; le lanceur recopie la fenêtre entière (`WholeWindow`, `ui/main.cpp`).
- **Mises à jour :** le dépôt s'appelle maintenant `Thomasdevweb/opendbzdc`. Le lanceur le demande par son numéro, qui ne change pas avec le nom. Les versions v0.0.101 et v0.0.102 déjà installées utilisent l'ancien nom (ISSUE-165).
- **Limite :** GitHub ne fabrique pas l'APK (clé de signature à y déposer par l'utilisateur).

## DEC-204 — Style du site OpenDBZ dans le lanceur

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé (tests d'interface, captures 975×450, 800×560, 1280×800 ; A20e).
- **Repris du site :** couleurs, ciel, boutons penchés à bord noir, jauge de combat pour les barres de progression et les trophées, avis à bord coloré, polices Saiyan Sans (titres) et Kanit (`ui/SiteWidgets`, `ui/style/`). Les logos de gauche et la jaquette du milieu n'ont pas changé.
- **Nom :** logo OPENDBZDC suivi de « Launcher ».
- **Connexion :** l'entrée ouvre la page de connexion du site dans le navigateur. Une vraie connexion dans le lanceur demande une interface (API) côté site : il n'y en a pas de connue.
- **Provenance :** Kanit vient de Google Fonts (licence OFL jointe), réduite aux lettres utiles. Saiyan Sans et les images du ciel et du logo viennent du site ; la licence de Saiyan Sans n'est pas connue ⚠.

## DEC-205 — Le lanceur s'adapte à l'appareil

- **Date :** 2027-01-01, demandé par l'utilisateur. **Statut :** Testé pour les calculs (`deviceFit`, tests d'interface) et l'A20e ; jamais essayé sur un vrai Steam Deck ni un écran 4K ⚠.
- **Interface :** sa taille est calculée d'après l'écran (`core/Device.cpp`) : 100 % sur un PC ou un Steam Deck, agrandie sur un écran 4K laissé à 100 %, réduite sur un petit portable ; sur un téléphone, les pages tiennent toujours. Le réglage « Taille de l'interface » multiplie cette valeur.
- **Fenêtre :** plein écran du bureau quand l'écran n'est pas plus grand qu'elle (Steam Deck).
- **Jeu, premier lancement sur PC :** fenêtre 4:3 aux quatre cinquièmes de la hauteur de l'écran, au lieu de 1440×1080 pour tous. Un réglage déjà enregistré n'est pas changé.
- **Compilation :** nombre de tâches d'après les cœurs et la mémoire libre (déjà en place).
- **Paramètres → Performances :** montre processeur, mémoire et écran trouvés, et le nombre de tâches réellement choisi.
- **Dans le jeu :** la résolution et les fils suivent toujours l'analyse du moteur (DEC-122, DEC-135).

## DEC-206 — Deux Zig dans l'APK, choisis d'après le téléphone

- **Date :** 2027-01-01, choix de l'utilisateur. **Statut :** Testé (Galaxy S24 Ultra ; compilation seulement sur Galaxy A20e).
- **Cause :** sur l'A20e, la compilation s'arrêtait au premier fichier (« CacheCheckFailed »). Zig 0.14 lit l'état des fichiers avec `statx`, absent des noyaux Linux d'avant 4.11 ; l'A20e a un 4.4.
- **Décision :** l'APK contient Zig 0.14.1 et 0.13.0. Le lanceur prend le 0.14.1 avec Android 11 ou plus et un noyau 4.19 ou plus (minimum annoncé par Zig), sinon le 0.13.0. Le noyau compte plus que la version d'Android : l'A20e est sous Android 11. Le choix est commun aux deux lanceurs (`lc_android_old_zig`, `launcher_core.c`).
- **Coût :** l'APK passe de 98 à 171 Mo ; seule la bibliothèque du Zig utilisé est copiée sur le téléphone.
- **Essais :** `launcher` (sept cas). S24 Ultra (Android 17, noyau 6.1) : 0.14.1, 6 tâches, Budokai 1 Japon préparé en 169 s. A20e : 0.13.0, 1 tâche (un gros module prend 400 Mo, 930 Mo libres), 25 unités sur 28 en 48 minutes ; arrêté là à la demande de l'utilisateur, le jeu n'y a pas été lancé ⚠.
- **Version affichée :** en bas de la colonne JEUX, sur toutes les plateformes ; « bêta » sur Android.

## DEC-207 — Programmes GPU spécialisés et mélange du GPU actifs sur Android

- **Date :** 2027-01-01, ralentissements signalés par l'utilisateur pendant les attaques. **Statut :** Testé (Galaxy S24 Ultra, Adreno 750).
- **Décision :** DEC-171 et DEC-172 sont actifs d'office sur Android avec un GPU Adreno (`PS2_VK_VARIANTS=0` les coupe) ; les autres GPU de téléphone gardent l'ancien chemin, `=1` les active, tant qu'aucune image n'y a été contrôlée. Ils étaient éteints faute d'avoir regardé l'image du combat sur un téléphone ; c'est fait. Sans effet sur PC.
- **Mesure, démonstration de combat, sans pack HD :** échelle 100 % (1920 × 1440) : 20 images/s avant, 52 après au même instant ; 35 % en 16:9 : 48 à 54 avant, 57 à 60 après, GPU occupé 40 % au lieu de 67 %.
- **DEC-170 (une seule passe) :** aucun gain mesurable en plus, reste éteint.
- **Limites :** à 100 %, certains passages descendent encore à 38 images/s ; la toute première partie saccade pendant que les programmes se préparent (gardés ensuite dans `vulkan-cache.bin`).

## DEC-208 — Le lanceur mesure la machine et choisit la qualité de l'image

- **Date :** 2027-01-02, demande de l'utilisateur. **Statut :** Testé sous Windows (RTX 5060) ; Android : mesure essayée seule sur le S24 Ultra ; l'essai dans le lanceur et en jeu (720p, grosses attaques) est reporté à la demande de l'utilisateur ⚠.
- **Mesure :** `ps2-game --measure FICHIER` (`engine/host/ps2_measure.c`) dessine pendant 1,5 s, sans fenêtre, des images entières texturées, filtrées, mélangées, avec test de profondeur, en 640 × 480 puis 1920 × 1440. Le lanceur la démarre en arrière-plan à son ouverture (processus à part sur PC, tâche à part sur Android) et garde le résultat dans `quality.ini`.
- **Calcul (`launcher-qt/core/Quality.cpp`) :** temps des passages les plus lourds d'un combat, en 16:9, comparé à 10 ms sur PC et 8 ms sur téléphone (une image dure 16,7 ms). Tailles : PS2, 540p, 720p, 900p, 1080p, 1440p, 4K, 8K. La 4K et la 8K demandent aussi assez de mémoire. Un téléphone ne dépasse jamais son écran.
- **Application :** `PS2_RUNNER_AUTO_LINES` ; l'échelle AUTO du jeu dessine ce nombre de lignes, même au-delà de l'écran, au plus 400 % et 7680 × 4320. Une échelle choisie par le joueur reste prioritaire. Sans mesure, le profil de DEC-122 décide comme avant.
- **Calage :** RTX 5060, combat automatique : 5,6 ms par image à 2160 lignes, 14,2 à 3600 ; neuf fois le coût d'une image mesurée. Sans verrou de pixels, seul le coût par pixel sert (facteur 21, tiré du S24 ; la RTX forcée dans ce mode : 9 à 14).
- **Résultats :** RTX 5060 : 4K, 59,9 images/s tenues. S24 Ultra : 720p.
- **Machine occupée pendant la mesure :** une mesure où neuf fois plus de pixels ne coûtent presque rien de plus est refusée et refaite toutes les minutes, dix fois au plus (vu sur la RTX 5060 pendant une compilation : 448p trouvé au lieu de la 4K). Sinon la qualité déjà trouvée n'est pas baissée ; « Recalculer » (Paramètres, Performances) remplace toujours.
- **Coût :** première ouverture sur téléphone environ 13 s en arrière-plan (programmes du GPU préparés et gardés pour le jeu).
- **Limites :** ⚠ calage sur deux appareils seulement ; le processeur n'entre pas dans le calcul ; les packs de textures HD non plus.

## DEC-209 — EXIT dans le menu de départ de Budokai 1, traduit

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (banc, appuis scriptés). Prolonge DEC-097, remplace le panneau de DEC-201 dans Budokai 1.
- **Ce que voit le joueur :** sous « Nv Partie / Charger » (et « Continuer » après un retour du menu principal), une entrée du jeu lui-même : Exit, Quitter, Beenden, Esci, Salir ou 終了, avec sa description. Le panneau « L1 : EXIT » disparaît de Budokai 1.
- **Méthode :** le code du titre a les mêmes instructions dans les trois éditions et son fichier la même disposition ; l'entrée japonaise de DEC-097 est reprise avec une table d'adresses par édition, contrôlée par empreinte. Petites lettres et signes japonais tracés par le projet, au trait du menu.
- **Langue :** celle affichée, reconnue à la largeur de la première description ; l'octet de DEC-202 n'est pas encore rempli à cet écran.
- **Essais :** sept éditions et langues ; quatre entrées en français et en allemand ; sortie en PAL et US ; nouvelle partie jusqu'à l'histoire ; combat japonais.
- **Budokai 2 et 3 :** même entrée, traduite, dans leur menu de départ (même jour) ; le panneau « L1 : EXIT » y disparaît aussi.

## DEC-210 — Textes du jeu : le PC à la place de la carte mémoire PS2

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (banc, appuis scriptés).
- **Décision :** les images de texte qui parlent de la carte mémoire PS2 ou de la console sont redessinées au moment où le disque est lu, avec « PC » et « périphérique », dans les langues de chaque édition. L'ISO n'est pas modifiée, aucune image du jeu n'est livrée : `dbz_pctext.inc` ne contient que des places, des tailles et des phrases. `DBZ_PC_TEXT=0` rend les textes d'origine.

## DEC-211 — Boutons de la manette branchée

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (banc ; vraie manette Xbox 360 reconnue).
- **Décision :** les dessins de boutons des aides suivent la manette utilisée en dernier (Xbox 360, Xbox One / Series, DualShock 4, DualSense, Switch et Switch 2, Steam Deck, générique, clavier avec ses lettres, PlayStation 2 / 3) ; un changement se voit tout de suite. `DBZ_PAD_ICONS` : 0 dessins d'origine, 1 à 8 un type imposé.
- **Limite :** sur la page de réglage de la manette, le dessin de la manette PS2 et les étiquettes posées autour (L1, △…) restent ceux du jeu (ISSUE-169).

## DEC-212 — Versions européennes : 60 images/s, opening japonais, sans paroles

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (banc).
- **60 Hz :** comme DEC-130 pour Budokai 1, des variantes de code remplacent les constantes à 50 Hz de Budokai 2, 3 et 3 Collector (`dbz_pal60_SLES-*.inc`, outil `tools/dbz23_pal60.py`) ; la simulation n'est pas accélérée. `PS2_RUNNER_PAL50=1` rend le 50 Hz. ⚠ Le jeu doit être préparé de nouveau par le lanceur.
- **Opening japonais :** lu sur l'ISO japonaise du même jeu quand les deux versions sont préparées (`PS2_RUNNER_OPENING`), avec un interrupteur dans le lanceur (Paramètres, Jeux).
- **Sous-titres :** compris comme les paroles affichées sur l'opening japonais de Budokai 1 ; elles ne sont plus dessinées dans la version européenne.
- **Corrigé au passage :** IPU_TOP donnait une mauvaise position, les vidéos de Budokai 2 et 3 s'arrêtaient avant la fin (ISSUE-167).

## DEC-213 — Lanceur en six langues

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé sous Windows (tests, lanceur réel en japonais puis en espagnol).
- **Décision :** français, English, Deutsch, Italiano, Español, 日本語 ; au premier démarrage la langue du système, ensuite celle choisie dans Paramètres, changée sans redémarrer. Le texte français est la clé (`TR("…")`), les traductions sont dans `launcher-qt/resources/lang.tsv` ; un test refuse un texte sans traduction. Police du système pour le japonais.
- **Limite :** ⚠ traductions faites par le projet, non relues par des personnes de langue maternelle.

## DEC-214 — Panneau « Manette PC » dans les options des trois jeux

*Bouton L1 remplacé par DEC-222.*

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (banc, huit éditions ; vraie Xbox 360 reconnue, panneau non conduit avec elle ⚠).
- **Ce que voit le joueur :** Options > Manette, puis L1 : type de manette (Auto par défaut, avec le nom de celle trouvée, ou un des neuf types), techniques dans la manette (désactivé, 10 à 100 %), radar dans la manette (Budokai 3 seulement). Dans la langue du jeu ; celle du PC dans les éditions japonaises et américaine, l'anglais sur un PC en japonais.
- **Méthode :** la fonction de cette page du jeu est enveloppée, contrôlée par empreinte ; le panneau n'existe donc que là. Le jeu ne reçoit aucun bouton pendant qu'il est ouvert. Réglages dans `pad-options.ini`, à côté de `display.ini`, communs aux trois jeux. L1 et non SELECT : SELECT sert déjà à cette page dans Budokai 2.

## DEC-215 — Techniques dans le haut-parleur de la DualShock 4 et de la DualSense

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Implémenté ; signal testé, ⚠ **jamais entendu sur une vraie DualShock 4 ou DualSense** (aucune disponible).
- **Quels sons :** dans les trois jeux le port 12 est la voix du joueur 1 et le 13 celle de l'adversaire ; les notes 40 et plus sont les techniques (Kaméhaméha : 50, 42, 43). Les effets du port 11 joués pendant la technique suivent, sauf ceux de tous les échanges de coups. L'adversaire n'est jamais envoyé.
- **Méthode :** seconde sortie mono du synthétiseur (`ps2_hsyn_aux`), la sortie normale ne change pas. En USB ces manettes sont aussi des cartes son : `ps2_pad_speaker.c` ouvre celle qui porte le nom de la manette et lui demande son haut-parleur (formats de SDL et du pilote Linux ; les bits d'activation de la DualShock 4 viennent de notes publiques).
- **Essais :** signal enregistré dans les trois jeux, du son pendant les techniques du joueur 1 et seulement là ; ouverture essayée avec une carte factice.
- **Limites :** USB seulement ; en Bluetooth ces manettes ne sont pas des cartes son. Une seule manette, joueur 1.

## DEC-216 — Radar des boules de cristal dans la manette (Budokai 3)

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Implémenté ; signal testé dans l'édition européenne (radar affiché en forçant le mode en mémoire), ⚠ haut-parleur réel non essayé, éditions japonaise et Collector d'après leur code.
- **Décision :** dans Dragon Universe, le son du radar (toutes les 150 images) va aussi dans la manette. Quand le joueur appuie sur R1, le radar se coupe dans la manette et la recherche de ki y prend sa place (compris ainsi de la demande). Un seul réglage, activé par défaut, pour les deux.
- **Le même son sert au choix du personnage :** il n'est envoyé que si le minuteur du cadran avance.

## DEC-217 — Lanceur relié au compte du site (connexion, mods, trophées)

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (serveur local factice ; vrai site pour la liste des mods et la demande de code) ; ⚠ acceptation d'un code avec un vrai compte non essayée.
- **Connexion :** le bouton du haut ouvre la page Compte ; le lanceur demande un code au site, ouvre le navigateur, et reçoit une clé quand le joueur accepte. Il ne voit jamais le mot de passe. Clé gardée dans `Library/site.json`, protégée par Windows (DPAPI, compte Windows courant) ou lisible par son seul propriétaire sous Linux. L'appareil se présente par son système (« PC Windows 11 », « Steam Deck »), jamais par le nom de l'ordinateur.
- **Mods :** la page Mods montre ceux du site (bouton Installer, sans compte aussi). Avec un compte, un mod activé sur le site s'installe au démarrage ou à l'ouverture de la page, et un choix fait dans le lanceur est noté sur le site : le côté qui a changé depuis le dernier accord l'emporte. Taille et SHA-256 vérifiés ; archive prise seulement à l'adresse du site ; un mod importé à la main n'est jamais remplacé ; si une nouvelle version est refusée, l'ancienne est remise.
- **Trophées :** envoyés au démarrage, à la connexion et après une partie.
- **Sauvegardes : en local seulement**, décision de l'utilisateur. Le site propose des sauvegardes en ligne, le lanceur ne les utilise pas ; un test vérifie qu'aucune demande ne les concerne.
- **Découpage :** `core/SiteAccount` (sans réseau), `ui/SiteClient` (seul à parler au site), `ui/AccountPage`. Rien n'a été modifié sur le serveur.
- **Limites :** Android n'a pas l'autorisation réseau (DEC-203) : le bouton ouvre le navigateur, comme avant. Clé lisible par un programme lancé sous le même compte Windows.

## DEC-218 — Préparation ancienne signalée, aucun chemin personnel dans le lanceur

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé sous Windows (sept séries de tests du lanceur ; copie d'un vrai Budokai 2 européen préparé par une ancienne version : refait en 1 min 40, 50 puis 60 images/s avec le même moteur).
- **Préparation ancienne :** une traduction terminée n'était jamais refaite ; un Budokai 2 ou 3 européen préparé avant DEC-212 restait donc à 50 images/s. Le catalogue dit maintenant quelles variantes de code une version doit avoir (`variants`), et `translationOutdated` les cherche dans `recomp.json` : un jeu préparé avec la v0.0.105 n'est pas dérangé.
- **Ce que voit le joueur :** une note sur l'accueil et sur la page du jeu, le bouton « Refaire la préparation », et la question au premier JOUER de chaque démarrage du lanceur. « Jouer sans la refaire » reste possible. DÉCOMPILER refait la traduction et la compilation, pas la copie du disque ; l'ancien dossier `source/` va dans les sauvegardes de la bibliothèque et les parties ne sont pas touchées.
- **Chemin personnel :** le programme contenait le dossier des sources, donc le nom du compte Windows (v0.0.104 au moins ; retiré à la main de la v0.0.105). Un lanceur essayé depuis le dossier de construction le lit maintenant dans `dbzl-source.txt`, jamais livré, et `package_launcher_qt.py` refuse un programme qui contient ce chemin.

## DEC-219 — Steam Deck : choix de l'ISO dans le lanceur, manette vivante, bouton pour quitter

- **Date :** 2027-01-02, signalé par l'utilisateur (Steam Deck, version non précisée : bloqué au choix de l'ISO, aucune fenêtre, impossible de fermer). **Statut :** Testé sous Windows (tests automatiques) et sous Linux (les deux mêmes tests, dans la construction du Flatpak) ; ⚠ pas encore essayé sur un Steam Deck.
- **Cause prouvée :** une fenêtre ouverte par le bouton A l'était pendant la lecture de la manette ; celle-ci restait alors muette jusqu'à la fermeture de la fenêtre. Un test avec une manette virtuelle échoue avec l'ancien code et passe avec le nouveau (les boutons sont traités après la lecture).
- **Cause probable, non reproduite :** sous Linux la fenêtre de choix venait d'un autre programme (portail du système), que le mode Jeu peut ne jamais montrer ; le lanceur l'attendait sans fin.
- **Décision :** sous Linux, la liste de fichiers du lanceur (celle d'Android, DEC-203) remplace celle du système, avec le dossier personnel et la carte SD ; plus aucune fenêtre de dialogue du système ; pages web et dossiers ouverts par `xdg-open`, lancé à part. Windows garde sa fenêtre de choix.
- **Quitter :** croix en haut à droite, et B sur l'accueil, avec confirmation. B sur une autre page ramène à l'accueil.
- **Contrôle sous Linux :** la construction du Flatpak lance maintenant les deux tests.

## DEC-220 — Les autres copies d'un disque pris en charge sont acceptées

- **Date :** 2027-01-02, demandé par l'utilisateur (édition européenne de Budokai 1 refusée, SHA-256 `3ff26f73…`, 8 Kio de moins que la copie vérifiée). **Statut :** Testé (copies modifiées pour l'essai) ; ⚠ la copie refusée elle-même n'a pas été essayée. Remplace le refus de DEC-177.
- **Décision :** le SHA-256 de l'image entière ne sert plus à refuser. Le lanceur compare le programme du jeu (fichier `SLES_…`) à celui de la copie vérifiée : identique, c'est dit ; différent, un avertissement prévient que cette copie n'a jamais été essayée et que nos ajouts peuvent manquer, car ils sont reconnus par empreinte du code.
- **Toujours refusé :** image coupée, système de fichiers abîmé, fichier qui dépasse du disque, édition jamais reconstruite (Budokai 2 et 3 américains, Corée) : aucune ISO de ces éditions n'est disponible pour l'essayer.
- **Ancien lanceur (SDL) :** même choix, noté dans son journal.

## DEC-221 — Page « Vidéo » de retour dans Budokai 2 et 3

- **Date :** 2027-01-02, signalé par l'utilisateur. **Statut :** Testé (banc, cinq éditions, menu de départ puis Options > Écran).
- **Cause prouvée :** depuis la v0.0.105, l'entrée EXIT du menu de départ (DEC-209) écrit dans une petite zone que la page « Vidéo » contrôlait ensuite : elle la croyait prise par le jeu et s'effaçait. La v0.0.107 perd la ligne dans Budokai 2 et 3, la version corrigée la garde.
- **Correction :** la zone commune est contrôlée une seule fois, avant notre première écriture.
- **Leçon :** nos essais ouvraient cette page sans refaire le chemin complet du joueur ; l'essai part maintenant du menu de départ.

## DEC-222 — « Manette PC » : pavé tactile, sinon Start

- **Date :** 2027-01-02, demandé par l'utilisateur. **Statut :** Testé (banc, manettes virtuelles) ; ⚠ pas sur une vraie DualShock 4 ou DualSense. Remplace L1 (DEC-214).
- **Manette avec pavé tactile :** un clic sur le pavé ouvre et ferme le panneau. Start garde son rôle dans le jeu.
- **Autres manettes et clavier :** Start, nommé comme sur la manette (Menu, +, START, Entrée).
- **Budokai 1 et 2 :** Start est le seul bouton qui quitte cette page. Il ouvre donc le panneau, et un second appui quitte la page ; l'écran l'indique (« 2 fois : quitter »). Dans Budokai 3, le bouton retour quitte la page comme avant.
