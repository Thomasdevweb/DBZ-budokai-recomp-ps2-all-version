# Jalon 5.18 — Minuteurs EE natifs

Date : 2026-11-23. Plateforme : Linux x86-64. Décision : DEC-030.

| Partie | Statut |
|---|---|
| Minuteurs 0 à 3 : COUNT, MODE, COMP, horloges bus, bus/16, bus/256 et H-BLANK, comptage activé ou arrêté, remise à zéro sur COMP (`engine/runtime/ps2_timer.{h,c}`) | **Testé** (`timer`, homebrew `vsync` de -O0 à -O3) |
| Branchement dans le noyau (accès mémoire 0x10000000 à 0x10001fff) | **Testé** (`homebrew-selftest`, `game-boot`) |
| Interruptions de comparaison et de dépassement (bits 8 et 9), porte (bit 2), HOLD | **Non commencé** : refusés, l'accès donne une faute et est compté par raison |
| Indicateurs EQUF / OVFF (bits 10 et 11) en lecture | **Bloqué** sur la documentation : lus à 0, lecture comptée comme incertaine après une comparaison ou un dépassement |

Rien n'est vérifié sur console.

## Sources
- ps2tek (« EE Timers »), lu comme donnée (DEC-006) :
  - adresses 0x10000000 + n × 0x800 ;
  - COUNT +0x00, MODE +0x10, COMP +0x20 et HOLD +0x30 (minuteurs 0 et 1), sur 16 bits ;
  - bits de MODE : horloge (0 bus ≈ 147 MHz, 1 bus/16, 2 bus/256, 3 H-BLANK), porte, remise à zéro sur COMP, activation, interruptions et indicateurs (« écriture : efface ») ;
  - le minuteur 3 est réservé par le BIOS aux alarmes ;
  - interruptions INTC 9 à 12 (lu dans un résumé, non utilisé ici).
- Le code du jeu, recompilé :
  - 0x155654 : `T0_COUNT = 0`, puis `T0_MODE = 0xc82` (horloge bus/256, comptage, effacement des deux indicateurs) ;
  - 0x153500 et 0x15352c : lecture de `T0_COUNT` avant et après un rappel. La différence est rangée dans l'objet du rappel (+0x78), c'est une mesure de durée ;
  - 0x102764 (libkernel) : lecture de `T3_MODE`, bit 8.

## Modèle
- **Pas de tic.** La valeur du compteur est calculée lors d'un accès, à partir de l'horloge invitée : T = (horloge − base) / période.
  - Périodes : 2, 32 ou 512 cycles EE (le bus est à la moitié de l'horloge EE).
  - En H-BLANK, une ligne vaut période de trame × 2 / 525 (NTSC) ou / 625 (PAL), soit 18 743,3 cycles en NTSC. Le noyau fournit cette valeur. La phase des lignes n'est pas alignée sur le début du VBLANK ⚠.
- **Calcul sans dérive.** La base avance d'un nombre entier de tics. Une écriture de COMP ou de MODE sans changement d'horloge garde la fraction de tic en cours. Un changement d'horloge ou d'activation repart de l'instant de l'écriture.
- **Remise à zéro sur COMP (bit 6).** Le compteur va de 0 à COMP, puis revient à 0 au tic suivant : COMP est visible pendant un tic ⚠. Parti au-dessus de COMP, il monte jusqu'à 0xffff, repasse à 0, puis suit ce cycle.
- **Écritures.**
  - COUNT prend la valeur sur 16 bits.
  - MODE garde ses bits 0 à 9 ; les bits 10 et 11 écrits à 1 effacent les indicateurs.
  - Une écriture de MODE ne remet pas COUNT à zéro, ce que ps2tek ne précise pas ⚠.
  - Les bits au-delà de 16 sont ignorés ⚠.
- **Accès.** Seuls les accès sur 32 bits sont acceptés ; les autres tailles ne sont pas documentées.
- **Refusés** (`Ps2Timers.unsupported`, accès en faute) :
  - porte ;
  - interruptions : le jeu ne les active pas ;
  - HOLD : capture sur interruption SBUS ;
  - autres tailles ou adresses.
- **Indicateurs.** ps2tek ne dit pas s'ils sont mis quand leur interruption est coupée. Ils sont donc lus à 0, et une lecture de MODE après une comparaison ou un dépassement non effacé est comptée (`PS2_TIMU_FLAG_READ`). L'incertitude reste visible au lieu d'être cachée.
- **Ce n'est pas de l'émulation :** il n'y a ni horloge matérielle reproduite ni tic par cycle. Les registres sont réécrits comme un service natif, lu à partir du temps invité que le noyau tient déjà (DEC-018).

## Tests
| Test | Contenu | Résultat |
|---|---|---|
| `timer` | vitesses des 4 horloges (bord exact de chaque tic, bouclage sur 16 bits) ; H-BLANK (1 000 lignes = 18 743 296 cycles, 525 000 lignes sans dérive) ; écriture de COUNT (au-delà de 16 bits, en milieu de tic) ; comptage à 0xffff sans dépassement ; relecture de MODE et de COMP ; arrêt et reprise ; changement d'horloge ; phase gardée lors d'une écriture de COMP ; remise à zéro sur COMP depuis le bas et depuis le haut ; lecture incertaine des indicateurs et leur effacement ; refus (porte, interruptions, HOLD, tailles, trous) sans effet | 187/187 |
| `homebrew-selftest`, `vsync` de -O0 à -O3 | l'alarme de 1 000 lignes est mesurée : minuteur 0 à bus/256 (réglé comme le jeu) entre 36 606 et 36 612 (attendu 36 607,99 plus le temps du réveil) ; minuteur 1 en H-BLANK à 1 000 ou 1 001 ; minuteur 2 à bus/16 avec COMP = 999 toujours ≤ 999 ; minuteur 3 arrêté qui garde 0x1234 ; relecture de MODE et de COMP ; le minuteur 0 avance pendant une boucle | réussi, `fail=0`, 34 VBLANK comme avant |

Mutations (`ps2_timer.c` et branchement dans le noyau) : 26/26 détectées. Le premier passage en laissait survivre 4, qui étaient de vrais trous de test : comptage à 0xffff sans dépassement, écriture de COUNT au-delà de 16 bits, phase après une écriture de COUNT en milieu de tic, phase après un changement d'horloge à un cycle impair. Des cas ont été ajoutés.

## Le jeu (SLPS-25174)
`timers loads=16 stores=4`, minuteur 0 en mode 0x82.

Le jeu va plus loin :
- 9 VBLANK ;
- 14 paquets GS, dont des images (1 266 qwords) et 9 primitives ;
- la manette passe en mode configuration (ID 0xf3).

Il s'arrête sur la fonction 12 du serveur S-command de cdvdfsv (0x80000593), une commande disque pas encore écrite (ISSUE-056).

## Interruptions (DEC-187)

Les bibliothèques de Budokai 2 et 3 utilisent l'interruption du minuteur 2. Comparaison et dépassement lèvent maintenant la cause INTC du minuteur à l'instant calculé d'avance (`ps2_timer_next`, `ps2_timer_poll`). Test `timer` : 278 vérifications.
