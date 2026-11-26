# Jalon 5.16 — Présentation en direct

Date : 2026-11-23. Plateforme : Linux x86-64, SDL 3.4.2. Décision : DEC-028.

| Partie | Statut |
|---|---|
| Image du PCRTC montrée à chaque VBLANK invité, image noire sans circuit actif (`engine/platform/ps2_live.{h,c}`) | **Testé** (`live`, pilote vidéo SDL « offscreen ») |
| Cadence au rythme de la console (59,94 Hz NTSC, 50 Hz PAL), resynchronisation quand l'hôte est en retard | **Testé** (`live` : calendrier exact ; `homebrew-selftest` : 34 trames en au moins 33 périodes) |
| Rappel VBLANK côté hôte dans le noyau (`Ps2Kernel.vblank_hook`), arrêt propre par `PS2_FAULT_STOP` | **Testé** (`kernel`) |
| Runner `-DPS2_RUNNER_WINDOW` : fenêtre en direct, fermeture = arrêt (statut 5), image finale gardée | **Testé** sur le homebrew `vsync` (offscreen) ; la fermeture depuis le runner n'est vérifiée qu'au niveau du module et du noyau |
| Clavier pendant l'exécution (DEC-027) | **Implémenté** : les événements de la fenêtre sont traités à chaque VBLANK. Non testé, car le pilote offscreen ne donne pas le focus clavier |
| Affichage sur un vrai écran | **Non testé** dans les tests automatiques |

## Chaîne
```text
noyau : début de VBLANK (INTC, CSR.VSINT, SetVSyncFlag)  ->  vblank_hook(c, user)
runner : ps2_live_frame(gs, pal)
           1. ps2_window_poll : événements (fermeture, Échap ; le clavier met à jour l'état SDL)
           2. ps2_gs_display  : lecture PCRTC (le rendu Vulkan est vidé avant, par le rappel flush du GS)
           3. cadence         : attente jusqu'à start + n / fréquence
           4. ps2_window_present (4:3, plus proche voisin)
fermeture : ps2_fault(c, PS2_FAULT_STOP)  ->  « runner: stopped by the user », statut 5
```
- Le rappel est appelé au début de chaque VBLANK, une fois l'état de ce VBLANK posé, et avant le gestionnaire d'interruption invité.
- Avec l'entrée de l'hôte (DEC-027), l'interrogation de PADMAN du même VBLANK voit donc l'état clavier que la fenêtre vient de recevoir.

## Cadence
- L'horloge invitée n'est pas le temps réel. Elle avance d'un cycle par instruction et saute les périodes d'attente.
- Sans cadence, un programme qui attend des VBLANK irait aussi vite que l'hôte le permet. Avec la cadence, la trame n n'est jamais montrée avant start + n × 1001/60000 s (NTSC ⚠ : fréquence nominale) ou start + n / 50 s (PAL). Le programme ne va donc **jamais plus vite** que la console.
- Hôte en retard de 3 trames ou plus (chargement long, hôte lent) : le calendrier repart de maintenant, sans rattrapage. Rattraper ferait accélérer la simulation, ce qui est interdit (CLAUDE.md §13).
- La VSync de la fenêtre est coupée pendant la cadence, pour que les deux attentes ne s'additionnent pas. Il peut en résulter du déchirement d'image ; une présentation synchronisée à l'écran est une amélioration à venir.
- `PS2_RUNNER_PACE=0` coupe la cadence, par exemple pour les mesures.
- La fréquence de simulation reste celle de l'horloge invitée : la cadence ne fait qu'attendre.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `live` | calendrier NTSC/PAL exact, attente, seuil de resynchronisation (2,99 / 3 trames), trame noire sans circuit puis image 2 × 1, attente réelle (deux trames ≥ 2 périodes), demande de fermeture, sans cadence pas d'attente | 45/45 |
| `kernel` | rappel une fois par VBLANK, après la pose de l'état ; `PS2_FAULT_STOP` au 4e VBLANK : arrêt avant le gestionnaire invité de ce VBLANK | 254/254 au total |
| `homebrew-selftest` | `vsync` à -O1 dans la fenêtre en direct (offscreen) : 34 trames, image finale identique à la référence, temps réel ≥ 33 périodes NTSC. Les 34 trames sont noires, car `vsync.c` n'active la sortie PCRTC qu'à la fin | réussi |

Mutations (`ps2_live.c` et rappel du noyau) : 14/14 détectées. Elles portent sur la fréquence NTSC ou PAL, la comparaison d'échéance, le seuil et l'origine de resynchronisation, l'attente supprimée, la cadence ignorée, l'image toujours noire, les événements non lus, le compte de trames, le rappel supprimé et le rappel déplacé avant la pose de l'état.

## Dans le jeu (SLPS-25174)
Runner construit avec `-DPS2_RUNNER_WINDOW -DPS2_RUNNER_INPUT` (pilote offscreen) : `live frames=6 black=6 resyncs=3`.
- Le jeu atteint 6 VBLANK avant sa frontière (fonction 3 d'AMSOUND, ISSUE-053).
- Il n'a pas encore programmé la sortie PCRTC, d'où des images noires.
- L'hôte est plus lent que le temps réel pendant le démarrage, d'où les resynchronisations.

## Limites
- Pas de présentation synchronisée à l'écran (VSync coupée pendant la cadence).
- La fréquence NTSC est nominale ⚠.
- Le focus clavier n'est pas vérifié automatiquement : à essayer sur un vrai bureau.
- Il n'existe pas encore de commande simple pour lancer le jeu en fenêtre. Aujourd'hui, `game-boot` recompile le jeu dans un répertoire temporaire.
