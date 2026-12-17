# Avancement (point d'entrée pour reprendre le travail)

Mis à jour : 2026-12-17.

- Feuille de route détaillée : `architecture/ROADMAP.md`. Décisions : `decisions/DECISIONS.md` (dernière : DEC-153). Problèmes : `technical/KNOWN_ISSUES.md`.
- Plan de migration : `MIGRATION_PLAN.md`. Audit : `DEBUG_AUDIT.md`. Diagnostic : `technical/DEBUG_SYSTEM.md`.
- Points de restauration (locaux) : `backup/avant-natif-2026-12-12`, `backup/avant-migration-2026-12-17`.
- Fait le 17/12 : diagnostic activable (DEC-147, moteur + launcher), ISSUE-141 corrigée grâce à lui.
- Reste du diagnostic : validation GPU dans les journaux, son détaillé, fenêtre Android (`technical/DEBUG_SYSTEM.md`).
- Ensuite : en combat, l'attente de la carte graphique entre deux lots de dessin (fil GS), puis les programmes VU1 des modèles du combat (`vu1_002b58dc`, `vu1_002c368c`) ; l'écriture des textures ne pèse que ≈ 2 % (`performance/FIGHT_BENCH.md`).
- Pas fait : `config/native_migration.json` (seul l'affichage a deux chemins aujourd'hui, `PS2_NATIVE_DRAW=0`) ; compilation silencieuse du launcher : non vérifiée visuellement.
- Travail non commité d'une autre session (2026-12-13) dans l'arbre : mode `PS2_NATIVE_DRAW3D` (pipe, runner, `dbz_draw3d`, tests) ; non validé, laissé tel quel.

- 2026-12-17 (banc de combat) : combat COM contre COM rejoué à l'identique depuis le démarrage (`scripts/bench_game.ps1 -Fight`, `tools/profile/live_periods.py`, `performance/FIGHT_BENCH.md`). Le combat tient 60 images/s ; le programme remplacé par DEC-153 n'y tourne pas (gain nul en combat) ; le fil GS y est le plus chargé (envois de textures).
- 2026-12-17 (étape 2, modèles 3D) : le programme VU1 des modèles remplacé par du code natif (sommets, rejet et découpage des triangles, mêmes paquets), DEC-153 ; contrôlé sur toute l'intro (942 736 exécutions, structure identique), image à 283 pixels près sur 1,44 M, temps processeur −6,7 %. Rapport de plantage : piles de tous les fils et `crash.dmp` (ISSUE-148).
- 2026-12-17 (partage de l'image, Direct3D 11 et OpenGL) : présentation directe aussi en Direct3D 11 (compute shader de conversion, swapchain DXGI, contexte différé ; temps processeur −24 %, image identique au bit près à échelle fixe) et en OpenGL (second contexte partagé, fences ; −5 %), DEC-152. OpenGL désactivé par défaut après un plantage du pilote AMD sur 26 lancements (ISSUE-148), `PS2_PRESENT_DIRECT=1` pour l'activer.
- 2026-12-17 (partage de l'image) : l'image du jeu reste sur la carte graphique et notre rendu Vulkan l'affiche lui-même (DEC-151) : plus de relecture GPU → processeur → GPU ; temps processeur de l'intro −4,2 % de plus, mémoire privée 414 → 307 Mio ; image écran identique (écarts d'une unité en linéaire ; en « plus proche », côté choisi aux égalités exactes). Repli SDL en HDR, avec les commandes tactiles, en mode sommes / captures ou en cas d'échec. OpenGL et Direct3D 11 inchangés.
- 2026-12-17 (présentation) : image envoyée à l'écran par le rendu SDL « gpu » sur Vulkan (DEC-150) : plus d'allocation GPU à chaque image, temps processeur de l'intro −9,7 %, image écran identique au bit près ; +75 Mio de mémoire. Étape 2 de la migration (modèles 3D sur le GPU) mise après, sur décision de l'utilisateur.
- 2026-12-17 (optimisation) : profilage de l'intro en 16:9 sur le PC portable ; le profil bas dessinait en 796 × 448 (image agrandie, tout dessiné deux fois). Largeur plafonnée aussi (DEC-149) : 240 → 12 images en retard, CPU 66 → 53 s. Android en pause (reprise sur un meilleur PC).
- 2026-12-17 (fin) : APK essayé dans l'émulateur Android (DEC-148) : panneau de diagnostic testé, ISSUE-146 (double libération à chaque sortie sur Android) trouvée et corrigée, ISSUE-147 (recompilation impossible sous la traduction de l'émulateur) contournée. Comment refaire l'essai : `technical/DEBUG_SYSTEM.md`.
- 2026-12-17 (suite) : nettoyage (expérience `PS2_NATIVE_DRAW3D` sauvée dans `backup/experience-draw3d-2026-12-13` puis retirée) ; SDK Android Windows + émulateur installés dans `C:\Users\Beatrice\Android` ; WSL installé (redémarrage requis) ; panneau Android DEC-148 en développement.
