# Avancement (point d'entrée pour reprendre le travail)

Mis à jour : 2026-12-17.

- Feuille de route détaillée : `architecture/ROADMAP.md`. Décisions : `decisions/DECISIONS.md` (dernière : DEC-150). Problèmes : `technical/KNOWN_ISSUES.md`.
- Plan de migration : `MIGRATION_PLAN.md`. Audit : `DEBUG_AUDIT.md`. Diagnostic : `technical/DEBUG_SYSTEM.md`.
- Points de restauration (locaux) : `backup/avant-natif-2026-12-12`, `backup/avant-migration-2026-12-17`.
- Fait le 17/12 : diagnostic activable (DEC-147, moteur + launcher), ISSUE-141 corrigée grâce à lui.
- Reste du diagnostic : validation GPU dans les journaux, son détaillé, fenêtre Android (`technical/DEBUG_SYSTEM.md`).
- Ensuite : étape 2 du plan de migration (maillages des personnages sans le microprogramme VU1).
- Pas fait : `config/native_migration.json` (seul l'affichage a deux chemins aujourd'hui, `PS2_NATIVE_DRAW=0`) ; compilation silencieuse du launcher : non vérifiée visuellement.
- Travail non commité d'une autre session (2026-12-13) dans l'arbre : mode `PS2_NATIVE_DRAW3D` (pipe, runner, `dbz_draw3d`, tests) ; non validé, laissé tel quel.

- 2026-12-17 (partage de l'image, EN DÉVELOPPEMENT, DEC-151 à écrire) : rendu Vulkan : extensions de surface / swapchain et sémaphores timeline activées ; emplacements d'image RGBA8 remplis par le fil GS (copie GPU, sans relecture) et présentation par notre propre swapchain (`picture_slot`, `slot_upload`, `present_*` dans `ps2_gpu_vk.cpp`). Compilé, rien ne l'appelle encore. Reste : branchement dans `ps2_gpu.cpp`, le runner (`capture`), la fenêtre (mode direct, repli SDL en HDR / tactile / échec), tests, mesures, OpenGL et Direct3D 11.
- 2026-12-17 (présentation) : image envoyée à l'écran par le rendu SDL « gpu » sur Vulkan (DEC-150) : plus d'allocation GPU à chaque image, temps processeur de l'intro −9,7 %, image écran identique au bit près ; +75 Mio de mémoire. Étape 2 de la migration (modèles 3D sur le GPU) mise après, sur décision de l'utilisateur.
- 2026-12-17 (optimisation) : profilage de l'intro en 16:9 sur le PC portable ; le profil bas dessinait en 796 × 448 (image agrandie, tout dessiné deux fois). Largeur plafonnée aussi (DEC-149) : 240 → 12 images en retard, CPU 66 → 53 s. Android en pause (reprise sur un meilleur PC).
- 2026-12-17 (fin) : APK essayé dans l'émulateur Android (DEC-148) : panneau de diagnostic testé, ISSUE-146 (double libération à chaque sortie sur Android) trouvée et corrigée, ISSUE-147 (recompilation impossible sous la traduction de l'émulateur) contournée. Comment refaire l'essai : `technical/DEBUG_SYSTEM.md`.
- 2026-12-17 (suite) : nettoyage (expérience `PS2_NATIVE_DRAW3D` sauvée dans `backup/experience-draw3d-2026-12-13` puis retirée) ; SDK Android Windows + émulateur installés dans `C:\Users\Beatrice\Android` ; WSL installé (redémarrage requis) ; panneau Android DEC-148 en développement.
