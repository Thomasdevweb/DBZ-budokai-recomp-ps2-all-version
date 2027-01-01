# Jalon 5.5 — VSync, interruptions et threads du noyau EE (natif)

Date : 2026-11-22. Plateforme : Linux x86-64. Statut : **Testé** pour la partie homebrew (tests unitaires du noyau + homebrew VSync auto-vérifié, de -O0 à -O3). Le second critère du jalon, « initialisation graphique de SLPS-25174 », était bloqué par l'absence de SIF/IOP ; il est **En développement** depuis le jalon 5.6 (`SIF_PHASE5.md`). Le jeu entre dans son initialisation graphique et s'arrête sur VIF1_FBRST. **Rien n'est vérifié sur console.**

Décision : DEC-018 (noyau EE natif : fibres, horloge invitée, interruptions aux points d'événement).

## Principe
Aucun code du noyau de la console n'est utilisé ni exécuté. Chaque service est une fonction C choisie par le numéro placé dans `$v1` (ABI de libkernel ; numéros et structures tirés des en-têtes publics de ps2sdk, utilisés comme documentation). Les gestionnaires d'interruption, les fonctions d'alarme et les threads du programme sont du code **recompilé** : le noyau les appelle comme des fonctions C. Rien n'est interprété.

```text
code recompilé ─ PS2_BLOCK(c, pc, n) ─► horloge += n ─► horloge ≥ échéance ? ─► ps2_tick ─► noyau
                 syscall ───────────────────────────────────────────────────────────────►  noyau
                 écriture matérielle (hw_store) / ei ─► échéance = 0 (point d'événement)

noyau : événements datés (début/fin VBLANK, alarmes) ─► INTC_STAT / D_STAT
        ─► chaînes de gestionnaires (fonctions recompilées, état sauvegardé puis restauré)
        ─► ordonnancement (priorités, FIFO) ─► changement de fibre (pile native par thread)
```

## Composants
| Fichier | Rôle |
|---|---|
| `engine/platform/ps2_fiber.{h,c}` | fibres : une pile native par thread invité (ucontext, pile `mmap` avec page de garde, annotations ASan). Linux uniquement |
| `engine/runtime/ps2_kernel.{h,c}` | services du noyau, ordonnanceur, sémaphores, gestionnaires INTC/DMAC, alarmes, VSync, `SetSyscall`/`GetEntryAddress`, `SetTLBEntry` contrôlé, registres INTC_STAT/INTC_MASK |
| `engine/runtime/ps2_runtime.h` | `Ps2Ctx.clock`, `deadline`, `tick` ; macro `PS2_BLOCK` ; `ps2_phys` (correction du miroir 0x3xxxxxxx) |
| `engine/backends/c/c_emitter.cpp` | `PS2_BLOCK` en tête de chaque bloc avec son nombre d'instructions invitées ; `ei` crée un point d'événement |
| `engine/runtime/ps2_hw.c` | une écriture matérielle crée un point d'événement ; chaînage des lectures (`prev_load`) |
| `engine/graphics/ps2_gs.c` | CSR.FIELD (bit 13) basculé à chaque début de VBLANK |
| `engine/ee/analysis.cpp` | pointeurs de fonction trouvés aussi par propagation de constantes sur le graphe (paires `lui`/`addiu` éloignées) |

## Règles appliquées
Les règles marquées ⚠ sont des hypothèses : elles sont cohérentes avec la documentation publique consultée, mais ne sont ni confirmées par un manuel officiel ni vérifiées sur console (DEC-006).

**Horloge**
- 1 cycle par instruction invitée exécutée (approximation : ni cache, ni blocages, ni double émission) ⚠.
- Fréquence EE : 294 912 000 Hz. Trame NTSC : 294 912 000 × 1001 / 60 000 cycles (comptée en cinquièmes de cycle, donc exacte) ; PAL : 294 912 000 / 50.
- Fin de VBLANK 22 lignes (NTSC) ou 25 lignes (PAL) après son début ⚠ ; demi-lignes : 525 ou 625 lignes par trame.
- Les interruptions sont prises aux points d'événement : début de bloc, après chaque service, après une écriture matérielle et après `ei`. Une interruption ne coupe donc jamais un bloc de base ; le décalage est d'au plus un bloc.
- Inactivité : quand aucun thread ne peut tourner, l'horloge saute au prochain événement. Après `idle_limit` (60 s d'horloge invitée par défaut) sans événement utile : faute `deadlock`.

**Threads**
- Priorités 0 à 127 (0 = la plus urgente), FIFO à priorité égale, pas de tranche de temps.
- Changement de thread seulement dans un service ou après les gestionnaires. Préemption différée tant qu'un gestionnaire s'exécute.
- Le premier thread (main) a la priorité 0 ⚠.
- Pile d'un thread : `stack + stack_size − 0x2a0` ⚠.
- `ChangeThreadPriority` place le thread prêt à la fin de sa nouvelle priorité ⚠. Réveil FIFO des threads en attente d'un sémaphore ⚠.
- `SignalSema` à `max_count` est refusé (−1) et compté (`sema_overflows`) ⚠.
- Une faute dans un thread est renvoyée au thread principal hôte : elle termine le programme proprement.

**Interruptions**
- Le noyau acquitte INTC_STAT avant d'appeler les gestionnaires ⚠, et efface le bit CIS de D_STAT pour le DMAC ⚠.
- Appel d'un gestionnaire : a0 = cause (ou canal), a1 = argument, a2 = 0 ; `$gp` est celui de l'appelant d'`AddIntcHandler` ; pile dédiée en 0x00074ff0 (RAM réservée au noyau) ; `ei` dans un gestionnaire ne permet pas l'imbrication.
- Une valeur de retour négative arrête la chaîne ⚠ (comptée : `PS2_KU_HANDLER_STOP`). `next == 0` place le gestionnaire en tête de chaîne ⚠.
- Alarmes en lignes HSYNC, à un seul coup ⚠ ; appel : a0 = identifiant, a1 = temps, a2 = argument.
- Écriture d'INTC_STAT : 1 efface le bit. Écriture d'INTC_MASK : 1 inverse le bit.
- `SetVSyncFlag` : le drapeau et le CSR sont écrits à chaque début de VBLANK ⚠.

**Correctifs du noyau installés par le programme**
- `SetSyscall(n, adresse)` : une adresse utilisateur fait appeler la fonction recompilée du programme pour ce service. Une adresse noyau signifie qu'un service natif est requis.
- `GetEntryAddress` (0x5b) rend le jeton `0x80000000 | n` : aucun code noyau n'est copié ni exécuté.
- `SetTLBEntry` (0x56) est contrôlé contre la carte mémoire fixe du runtime : un écart est compté (`PS2_KU_TLB`), pas appliqué.

## Correction de la carte mémoire
Avant ce jalon, une adresse 0x3xxxxxxx était traduite par `& 0x1fffffff`, ce qui est faux. Elle donnait 0x10000000 et plus, c'est-à-dire les registres matériels, au lieu de la RAM. C'est le miroir « non caché accéléré » (UCAB) de la RAM, que le jeu installe par `InitTLB` (0x30100000 → 0x100000).

Nouvelle règle (`ps2_phys`) : 0x2xxxxxxx et 0x3xxxxxxx → `& 0x0fffffff`, sinon `& 0x1fffffff`.

Elle est testée dans `tests/recomp/harness.c` : 0x30200000 donne la RAM, 0x32000000 hors RAM donne une faute.

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `kernel` (`tests/kernel/test_kernel.c`) | fonctions invitées écrites en C, 174 vérifications : ordre des priorités, pas de préemption à priorité égale, sémaphore VSync, attente active + `di`/`ei`, `$gp`/pile des gestionnaires, préemption par interruption, alarme, rotation FIFO, libération d'une attente, faute dans un thread, interblocage, TLB/`SetSyscall`, gestionnaires GS/INTC/DMAC, ordre des chaînes (`next == 0`), date de fin de VBLANK, dépassement de sémaphore | 174/174 |
| `homebrew-selftest` (`tests/homebrew/vsync.c`) | homebrew écrit pour le projet, compilé par clang pour la PS2 puis recompilé. Il installe un gestionnaire VBLANK (iSignalSema), un thread de dessin (30 trames, une colonne de 8 pixels envoyée par DMA à chaque trame), un gestionnaire DMAC, une attente active sur CSR.VSINT, la même attente sous `di` (gestionnaire retenu, puis livré dès `ei`), une alarme de 1 000 lignes, et vérifie que le gestionnaire DMAC passe juste après l'écriture qui lance le transfert. Code de sortie = masque des vérifications échouées. L'image finale est comparée à celle produite par la compilation hôte du même fichier | `frames=30 fields=34 alarm_fields=3 dma=30 fail=0`, image identique, -O0 à -O3 et -Os |
| `game-boot` (`tests/kernel/run_game_boot.py`, ISO requise) | recompile tout SLPS-25174 et le lance depuis son point d'entrée. Fige la frontière atteinte et les appels au noyau faits avant elle | voir « Le jeu » |

Mutations : voir la section suivante.

## Mutations
21 erreurs volontaires, une à la fois (script hors dépôt, fichiers restaurés ensuite), contrôlées par `kernel`, `homebrew-selftest` et `recomp-exec` :
- période VBLANK (1001 → 1000) ;
- FIFO inversé ;
- préemption à priorité égale ;
- préemption non différée dans un gestionnaire ;
- dépassement de sémaphore accepté ;
- `$gp` du gestionnaire non fixé ;
- gestionnaire sur la pile du thread ;
- INTC non acquitté ;
- CIS du DMAC non effacé ;
- alarme répétée ;
- `next == 0` en fin de chaîne ;
- chaîne arrêtée sur un retour nul ;
- fin de VBLANK à 0 ligne ;
- FIELD non basculé ;
- réserve de pile à 0 ;
- écart TLB non compté ;
- `ei` sans point d'événement ;
- écriture matérielle sans point d'événement ;
- 1 cycle par bloc ;
- miroir 0x3 supprimé ;
- analyse sans propagation de constantes.

**21/21 détectées.** Le premier passage en laissait survivre 6. Les tests ont été renforcés en conséquence (scénarios `H` et `Q` du test `kernel`, `$gp` différent dans le code interrompu, vérifications 64 et 128 du homebrew).

Un des survivants révélait un piège de test : le point d'événement de `FlushCache`, situé dans le même bloc que l'écriture de CHCR, livrait l'interruption DMAC à la place de l'écriture. Le homebrew insère maintenant quelques blocs entre les deux.

## Le jeu (SLPS-25174)
Lancé depuis 0x100008, le jeu exécute 706 692 cycles invités puis s'arrête sur une faute d'adresse, à `pc=0x00103dd4`, adresse 0x1000c000 (D5_CHCR, canal DMA SIF0). Avant cette faute, il passe par :
- `SetupThread` et `SetupHeap` ;
- le correctif du noyau de libkernel : 8 `SetSyscall` et 5 `GetEntryAddress`, avec le service 0x5a redirigé vers la routine de copie du jeu 0x109d40, recompilée ;
- 4 `FlushCache`.

`kernel_unsupported=0` : aucun service du noyau n'est refusé avant cette frontière.

La fonction fautive, 0x103c70, est l'initialisation des commandes SIF. Elle vérifie D_STAT, lit D5_CHCR, puis installe un gestionnaire DMAC sur le canal 5.

L'initialisation du jeu (0x147bf0, appelée par `main` 0x155520 via 0x155a50) appelle d'abord les fonctions SIF/RPC : 0x104340, 0x10cd50, 0x109b38, 0x108938, 0x10d228, 0x10d030, 0x109638… Elle n'appelle la réinitialisation du GS (0x100130 : `SetGsCrt`, `GsPutIMR`, gestionnaires) qu'ensuite. L'initialisation graphique du jeu dépend donc d'un SIF/IOP natif :
- DMA SIF0/SIF1 ;
- registres SIF ;
- services `sceSif*` 0x6b et 0x76–0x7c ;
- réponses RPC des modules IOP chargés par le jeu.

Ce travail n'est pas du ressort de ce jalon (ISSUE-036). Il a été fait au jalon 5.6 (`SIF_PHASE5.md`).

## Attentes actives sautées (DEC-039, ISSUE-068)
Une boucle « pure » repérée par le recompilateur (`engine/ir/idle.{hpp,cpp}` : lectures et calculs seulement, rien de porté d'un tour à l'autre) porte `PS2_IDLE` sur son arête de retour et `PS2_IDLE_ENTER` sur ses entrées.

`ps2_idle` (`ps2_runtime.c`) avance l'horloge de tours entiers quand deux conditions sont réunies :
- deux arêtes de retour consécutives de la même boucle sont atteintes ;
- entre les deux, il n'y a eu ni point d'événement ni lecture de périphérique instable (`idle_seq`). Seul le gestionnaire d'INTC_STAT et d'INTC_MASK déclare ses lectures stables (`io_stable`).

L'avance s'arrête avant l'échéance. L'événement suivant tombe donc dans le même bloc, avec la même horloge. La cadence de la fenêtre n'est pas touchée.

Pour SLPS-25174, c'est l'attente VBLANK à 0x101f50 (97 % du temps invité). Le scénario `I` du test `kernel` compare la même boucle avec et sans marques ; une boucle sur le minuteur 0 n'est jamais sautée.

## Limites
- Horloge à 1 cycle par instruction : les durées réelles (cache, blocages FPU/COP2, DMA) ne sont pas reproduites. VU1 et DMA restent instantanés (ISSUE-033).
- Fibres : seule l'implémentation Linux (ucontext) existe ; la version Windows (Fibers Win32) n'est pas écrite (ISSUE-038).
- Services utilisés par le jeu et non implémentés : SIF/RPC (0x6b, 0x76–0x7c) et 0x7f, 0x82, 0x83 (recensement statique des `syscall` du jeu). Les autres services absents de la liste (par exemple `ReleaseAlarm`) ne sont pas implémentés non plus. Chacun donne une faute `syscall` explicite, qui indique le numéro.
- Règles ⚠ ci-dessus (ISSUE-037).

## Bibliothèques plus récentes (Budokai 2 et 3, DEC-187)

- Lecture de la table des appels système par le programme.
- `mtc0 Status` suivi de `mtc0 ErrorEPC ; eret` : retour à l'appelant avec l'état des interruptions écrit ; les autres usages restent refusés.
- **Status, bit IE :** lu à 1. `di` ne l'efface jamais, et le `StartThread` de Budokai 3 rend -1 sans lui : ses fils ne démarraient pas et l'écran restait noir.
- Interruptions des minuteurs et du décodeur vidéo.
