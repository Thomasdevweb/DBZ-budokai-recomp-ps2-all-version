# CLAUDE.md — PS2 Native Reconstruction Engine

Version : 1.0  
Langue du projet : Français  
Langue du code : Anglais  
Type : rétro-ingénierie, décompilation, compilation native et reconstruction de jeux PlayStation 2.

---

# 1. IDENTITÉ ET VISION DU PROJET

L'objectif est de permettre l'exécution native de jeux PlayStation 2 sur des ordinateurs modernes, à partir d'une ISO fournie par l'utilisateur.

Le projet doit progressivement disposer de ses propres composants :

- Analyseur ISO PS2 et extracteur de ressources.
- Désassembleur et décompilateur.
- Représentation intermédiaire (IR).
- Compilateur, optimiseur et backends natifs.
- Runtime de compatibilité logicielle.
- Moteur graphique et audio.
- Système de gestion des entrées.
- Launcher multiplateforme.
- Outils de débogage et de profilage.

Plateformes cibles prioritaires : Windows et Linux, en x86-64. ARM64 sera étudié lorsque les dépendances et les performances le permettront.

# 2. RÈGLE ABSOLUE : AUCUNE ÉMULATION PS2

Il est strictement interdit d'intégrer PCSX2, Play!, un autre émulateur PS2, un cœur d'émulation PS2 ou un système qui reproduit virtuellement le matériel de la console.

Ne jamais contourner cette règle.

Le projet doit privilégier :
1. La décompilation statique.
2. La reconstruction du code.
3. La traduction des instructions vers une représentation intermédiaire.
4. La recompilation native.
5. La réimplémentation native des fonctionnalités nécessaires.
6. Le remplacement des services spécifiques à la PS2 par des services PC.

Ne pas confondre :
- Décompilation.
- Désassemblage.
- Traduction binaire.
- Recompilation statique.
- Traduction dynamique.
- Émulation.

La traduction dynamique d'instructions PS2 ne doit pas être présentée comme une recompilation native complète. Toute technique proposée doit être évaluée selon la contrainte d'absence d'émulation. Si une approche implique l'interprétation ou la reproduction du matériel PS2, elle ne doit pas être utilisée sans accord explicite de l'utilisateur.

Ne jamais prétendre qu'un programme est natif si son exécution repose en réalité sur un interpréteur d'instructions PS2 ou un émulateur.

# 3. RÉFLÉCHIR AVANT DE CODER

Avant toute tâche :
1. Comprendre le besoin.
2. Examiner le code concerné.
3. Identifier les dépendances.
4. Comprendre l'architecture existante.
5. Identifier les risques.
6. Déterminer les fichiers à modifier.
7. Définir une stratégie.
8. Prévoir les tests.
9. Implémenter.
10. Vérifier le résultat.

Ne pas modifier des fichiers au hasard. Ne pas réécrire un module entier lorsqu'une correction ciblée suffit. Ne pas créer de systèmes redondants. Ne pas ajouter de dépendances sans justification technique. Éviter les abstractions inutiles.

En cas de difficulté :
- Ne pas inventer une solution.
- Ne pas supprimer silencieusement une fonctionnalité.
- Ne pas créer un faux système fonctionnel.
- Comparer les approches possibles.
- Expliquer les limites et les risques.
- Documenter les décisions.

L'honnêteté technique est obligatoire.

# 4. ARCHITECTURE GÉNÉRALE

Architecture indicative :

```text
PS2NativeEngine/
├── CLAUDE.md
├── README.md
├── LICENSE
├── docs/
│   ├── architecture/
│   ├── technical/
│   └── decisions/
├── engine/
│   ├── core/
│   ├── iso/
│   ├── extractor/
│   ├── disassembler/
│   ├── decompiler/
│   ├── ir/
│   ├── compiler/
│   ├── optimizer/
│   ├── backends/
│   ├── runtime/
│   ├── graphics/
│   ├── audio/
│   ├── input/
│   ├── platform/
│   ├── debugger/
│   └── profiler/
├── launcher/
├── tools/
├── tests/
├── games/
├── scripts/
└── build/
```

Cette organisation est indicative. Ne créer les modules que lorsque leur utilité est établie. Chaque module doit avoir une responsabilité claire. Éviter les dépendances circulaires. Séparer le cœur du moteur, les systèmes natifs, les outils et le launcher.

# 5. ISO ET ANALYSE DES JEUX

Le fichier ISO est obligatoire pour le processus de reconstruction.

Le système doit progressivement pouvoir :
- Lire une ISO PS2 et vérifier sa structure.
- Identifier son système de fichiers.
- Extraire les fichiers sans modifier l'original.
- Identifier les exécutables et bibliothèques.
- Identifier les ressources et formats propriétaires.
- Produire un rapport technique.

Étudier notamment ISO 9660, les structures de disques PS2, ELF PS2, les exécutables propriétaires, les fichiers audio, textures, modèles 3D et animations.

Conserver une copie de l'ISO originale. Vérifier les tailles, offsets et chemins lors de l'extraction.

# 6. DÉCOMPILATEUR

Le décompilateur doit être un composant indépendant. Il doit progressivement prendre en charge :
- Analyse des exécutables.
- Désassemblage MIPS.
- Analyse des fonctions, appels et branches.
- Analyse des références mémoire.
- Reconstruction du flot de contrôle.
- Identification des structures.
- Génération d'une représentation intermédiaire.
- Export de résultats exploitables.

Étudier particulièrement l'Emotion Engine, les instructions MIPS et spécifiques à la PS2, COP0/COP1/COP2, VU0/VU1, DMA et les interactions avec les composants graphiques et audio.

La décompilation ne récupère pas nécessairement le code source original. Conserver les correspondances entre adresses originales et éléments reconstruits.

# 7. COMPILATEUR NATIF

Prévoir une architecture évolutive :
- Frontend d'analyse.
- Représentation intermédiaire.
- Optimiseur.
- Backend x86-64.
- Backend ARM64, si pertinent.
- Génération de code natif.
- Gestion des symboles et dépendances.
- Gestion des erreurs.
- Vérification du code produit.

Ne pas essayer de supporter toutes les instructions dès le premier prototype. Chaque instruction prise en charge doit avoir une spécification, une implémentation, des tests et une documentation.

La compilation doit préserver la logique originale du jeu. Les optimisations ne doivent pas modifier le comportement sans justification et validation.

# 8. RECONSTRUCTION DES FONCTIONNALITÉS PS2

Le projet doit remplacer les fonctionnalités spécifiques à la console par des implémentations PC natives.

Étudier notamment :

**Processeur :** Emotion Engine, instructions, mémoire, synchronisation et opérations vectorielles.

**Graphismes :** Graphics Synthesizer, textures, framebuffers, Z-buffer, blending, sprites, primitives, effets et géométrie.

**Audio :** SPU2, canaux, voix, musiques, effets sonores, audio positionnel et échantillons.

**Mémoire et périphériques :** DMA, buffers, communications entre composants, interruptions, contrôleurs et services système.

L'objectif est de reconstruire les fonctionnalités réellement utilisées par le jeu et de les remplacer par des systèmes adaptés au PC. Ne pas reproduire inutilement les limitations matérielles de la console.

# 9. RESSOURCES ORIGINALES

Préserver autant que possible les textures, images, modèles, animations, sons, musiques, voix, cinématiques, données de niveaux et configurations.

Ne jamais remplacer arbitrairement les ressources originales. Conserver les formats originaux lorsque leur utilisation directe est possible. Les conversions doivent être vérifiables et réversibles lorsque le format le permet.

# 10. MULTIPLATEFORME

Le moteur doit être indépendant du système d'exploitation. Isoler les fonctionnalités spécifiques dans des modules dédiés.

Priorités :
- Windows 10 et 11 x86-64.
- Linux : Ubuntu, Debian, Fedora, Arch Linux.
- ARM64 lorsque techniquement pertinent.

Ne jamais supposer qu'un chemin, une bibliothèque ou une fonctionnalité est identique sous Windows et Linux. Utiliser des chemins portables et prévoir une compilation indépendante pour chaque plateforme.

# 11. GRAPHISMES

La première version doit afficher correctement les graphismes originaux. Les améliorations graphiques sont secondaires.

À terme, prévoir :
- Résolution personnalisée.
- 4:3 et 16:9.
- Mise à l'échelle proportionnelle.
- Filtrage des textures et anisotropic filtering.
- Antialiasing et shaders.
- Amélioration des ombres et effets.

Ne jamais déformer les proportions originales. Les améliorations doivent être configurables individuellement. Étudier Vulkan et Direct3D selon les plateformes, ainsi que les solutions de rendu multiplateformes adaptées.

# 12. AUDIO

Le son doit fonctionner dès la première version jouable. Prévoir musiques, voix, bruitages, audio positionnel, volume, synchronisation, canaux et échantillons. Le système doit être multiplateforme.

# 13. PERFORMANCES

Objectif à long terme : 60 FPS minimum lorsque le matériel et le jeu le permettent. Ne jamais sacrifier la stabilité.

Distinguer fréquence de simulation, fréquence de rendu, fréquence audio et fréquence d'affichage.

Prévoir multithreading, optimisation CPU/GPU, gestion mémoire, cache, chargement asynchrone, profilage, frame pacing, VSync et limiteur FPS.

Ne jamais accélérer artificiellement la simulation du jeu pour obtenir plus de FPS.

# 14. MANETTES

Après validation du fonctionnement principal, prévoir une abstraction commune pour :
- PlayStation 2 via adaptateur USB.
- PlayStation 3, 4 et 5.
- Xbox 360, One et Series.
- Manettes USB génériques.
- Clavier et souris.

Fonctionnalités : détection, remappage, profils par jeu, sticks analogiques, gâchettes, vibrations et plusieurs joueurs. Tester sous Windows et Linux.

# 15. LAUNCHER

Le launcher est une application indépendante du moteur et communique avec celui-ci via une interface interne définie.

Fonctionnalités : bibliothèque, import d'ISO, analyse, extraction, décompilation, compilation, lancement, sauvegardes, configurations graphiques/audio/manettes, journaux, diagnostics et gestion des versions.

Interface moderne, professionnelle et intuitive. Ne pas mélanger la logique du launcher avec celle du compilateur.

DBZ Launcher (DEC-093, `launcher-qt/`, spécification `docs/launcher/AUDIT.md`) :
- `core/` n'inclut jamais Qt Widgets ; aucune opération lourde dans le thread de l'interface ; processus externes avec arguments séparés, jamais de shell.
- L'ancien lanceur `launcher/` (SDL3) est conservé et reste accessible par la combinaison secrète ; ne pas le supprimer.
- Une ISO n'est jamais identifiée par son extension ; jamais modifiée ; un espace de travail n'est jamais supprimé ni écrasé sans confirmation explicite.
- Un jeu reconnu mais non reconstruit par le moteur est affiché « non pris en charge », jamais présenté comme jouable.
- Le launcher doit rester utilisable à la manette seule (Steam Deck).

# 16. TESTS ET VALIDATION

Aucune fonctionnalité ne doit être considérée comme terminée sans validation.

Prévoir tests unitaires, intégration, compilation, régression, multiplateformes, performances, ressources, audio et graphiques.

États autorisés :
- Non commencé.
- En développement.
- Implémenté.
- Testé.
- Validé.
- Bloqué.

Ne jamais utiliser le statut « Validé » sans tests correspondants. Une compilation réussie ne prouve pas que le jeu fonctionne. Un affichage correct ne prouve pas que le gameplay est fonctionnel. Documenter les limitations.

# 17. MÉTHODE DE DÉVELOPPEMENT

Ordre recommandé :
1. Recherche et architecture.
2. Analyseur et extracteur ISO.
3. Analyse binaire et désassemblage.
4. Décompilation et IR.
5. Compilation native.
6. Runtime natif.
7. Premier jeu jouable avec graphismes et audio.
8. Launcher.
9. Manettes.
10. Améliorations graphiques.
11. Optimisations.
12. Distribution Windows et Linux.

Ne pas passer à une nouvelle phase simplement parce que la précédente compile. Respecter ses critères de validation.

# 18. AGENTS CLAUDE CODE

Si plusieurs agents sont disponibles, répartir les responsabilités :
- Architect : architecture et décisions techniques.
- Reverse Engineer : exécutables et formats PS2.
- Compiler Engineer : compilateur, IR et backends.
- Runtime Engineer : reconstruction des fonctionnalités PS2.
- Graphics Engineer : rendu graphique.
- Audio Engineer : système audio.
- Platform Engineer : Windows et Linux.
- QA Engineer : tests et validation.
- Tech Lead : cohérence globale et intégration.

Les agents ne doivent pas modifier simultanément les mêmes fichiers sans coordination. Le Tech Lead valide les interfaces. Ne pas utiliser plusieurs agents pour des tâches triviales.

# 19. GESTION DES TOKENS ET DU CONTEXTE

Le projet sera développé sur une longue durée.

- Lire uniquement les fichiers nécessaires à la tâche.
- Éviter de relire constamment l'intégralité du projet.
- Ne pas répéter inutilement les analyses déjà effectuées.
- Centraliser les décisions techniques.
- Documenter les changements importants.
- Éviter les rapports interminables.
- Utiliser les agents uniquement lorsqu'ils apportent une réelle valeur.

Maintenir :
- `CLAUDE.md` : règles permanentes.
- `docs/architecture/ARCHITECTURE.md` : architecture globale.
- `docs/architecture/ROADMAP.md` : avancement.
- `docs/decisions/DECISIONS.md` : décisions techniques.
- `docs/technical/KNOWN_ISSUES.md` : problèmes connus.
- `docs/technical/COMPATIBILITY.md` : compatibilité.

Mettre à jour les documents concernés après chaque modification architecturale importante. Ne pas recopier inutilement les mêmes informations dans plusieurs documents.

# 20. SÉCURITÉ ET DROITS

Traiter chaque ISO comme un fichier potentiellement malformé.

Prévoir vérification des offsets et tailles, protection contre les dépassements, protection contre les chemins d'extraction malveillants, gestion sécurisée de la mémoire, validation des entrées et journaux d'erreurs.

Ne jamais exécuter automatiquement du code extrait sans contrôle.

Respecter les droits d'auteur. L'utilisateur doit travailler avec des ISO et des ressources qu'il est autorisé à utiliser. Ne pas intégrer de mécanisme de téléchargement ou de distribution non autorisée de jeux commerciaux.

# 21. PREMIÈRE SESSION OBLIGATOIRE

Lors du premier démarrage :
1. Examiner le dossier existant.
2. Identifier les outils disponibles.
3. Identifier les langages appropriés.
4. Étudier l'architecture PS2.
5. Identifier les difficultés de reconstruction native.
6. Comparer les solutions techniques.
7. Définir une architecture réaliste.
8. Définir le premier prototype.
9. Définir les critères de réussite.
10. Rédiger les documents techniques.

Ne commence pas le moteur complet avant d'avoir présenté l'étude technique et l'architecture à l'utilisateur.

# 22. PREMIER OBJECTIF CONCRET

Le premier objectif est de prouver que le concept fonctionne, pas de créer immédiatement un launcher complet.

Construire un prototype capable de :
1. Charger une ISO PS2.
2. Analyser son contenu.
3. Identifier un exécutable.
4. Désassembler son code.
5. Reconstruire une représentation intermédiaire.
6. Traduire un sous-ensemble d'instructions vers du code natif.
7. Compiler ce code.
8. Vérifier son exécution sur PC.

Sélectionner ensuite un programme ou jeu de test simple et légalement utilisable. Étendre progressivement les fonctionnalités nécessaires à son fonctionnement réel.

# DIRECTIVE FINALE

La qualité technique prime sur la vitesse.

Je préfère un système limité, propre, réellement fonctionnel et correctement testé plutôt qu'un système immense rempli de fonctionnalités incomplètes.

Réfléchis avant de coder. Comprends avant de modifier. Teste avant de valider. Documente avant de généraliser.

L'objectif final est de créer notre propre technologie de reconstruction native de jeux PS2, multiplateforme, sans émulation. Toutes les décisions techniques doivent servir cet objectif.
