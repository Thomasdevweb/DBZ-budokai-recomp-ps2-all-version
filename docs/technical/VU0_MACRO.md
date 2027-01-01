# VU0 en mode macro (COP2) — modèle recompilé

Date : 2026-11-22. Statut : **Testé** (Linux x86-64) contre la spécification. **Non vérifié sur matériel.**

## Portée
- **Mode macro :** les instructions COP2 exécutées par l'EE. Chacune devient un appel C (`engine/runtime/ps2_vu0.c`) dont les numéros de registres sont des constantes fixées à la recompilation.
- **Exclus :** les microprogrammes VU0/VU1 (`vcallms`, `vcallmsr`). Rien n'est décodé ni exécuté à l'exécution, et aucun VU n'est modélisé (CLAUDE.md §2).
- **Méthode :** la portée a été fixée par l'inventaire de SLPS-25174, qui contenait 2 385 instructions VU0 dans le code atteint. Les variantes de même forme ont été ajoutées pour la cohérence.

| Pris en charge | Formes |
|---|---|
| `vadd`, `vsub`, `vmul`, `vmadd`, `vmsub` | vecteur, broadcast (`x`/`y`/`z`/`w`), `Q` |
| `vmax`, `vmini` | vecteur, broadcast |
| `vadda`, `vsuba`, `vmula`, `vmadda`, `vmsuba` | vecteur, broadcast, `Q` (vers ACC) |
| `vopmula`, `vopmsub` | `.xyz` uniquement (forme documentée) |
| `vmove`, `vmr32` | masque `dest` quelconque |
| `vdiv`, `vsqrt`, `vrsqrt`, `vwaitq` | sélecteurs de composante `fsf`/`ftf` |
| `qmtc2`, `qmfc2` (`.i`/`.ni`), `lqc2`, `sqc2`, `vnop` | 128 bits, composante x aux adresses basses |

**Non pris en charge** (faute « unsupported », visible dans le rapport `ps2-recomp`) :
- les formes utilisant le registre `I` ;
- les registres entiers `vi` et `cfc2`/`ctc2`, sauf vi28 (FBRST) et vi29 (VPU-STAT), qui commandent VU1 et sont pris en charge depuis le jalon 5.4 (`VU1_PHASE5.md`). Sans matériel attaché, ils font toujours une faute ;
- `vclipw`, `vitof*`/`vftoi*`, `vabs`, `vlqi`/`vsqi`, `vrnext`… (absents du jeu) ;
- `bc2*`.

## Sémantique retenue (⚠ = à confirmer)
- **Arithmétique :** même cœur que le FPU EE (`EE_FPU.md`) : troncature, pas d'Inf ni de NaN, saturation à ±max, dénormaux mis à 0. `vmadd`/`vmsub` font deux troncatures, produit puis somme ⚠. Le comportement d'arrondi propre au VU n'est pas documenté publiquement (ISSUE-018).
- **Registres :**
  - **vf0** se lit toujours (0, 0, 0, 1.0) et ignore les écritures.
  - **dest :** bit 3 = x … bit 0 = w. Les composantes hors masque sont conservées.
  - **Aliasing :** toutes les composantes sont calculées avant d'être écrites, donc fd peut être aussi fs ou ft.
- **Q :**
  - `vdiv`/`vsqrt`/`vrsqrt` écrivent Q immédiatement et `vwaitq` n'a aucun effet natif ⚠. Un code qui lirait l'ancien Q avant la fin d'une division donnerait un résultat différent ; il n'a pas été observé.
  - Division par zéro : ±max ; 0/0 → +max.
- **Drapeaux MAC, statut et clip :** non modélisés. Ils ne sont lisibles que par `cfc2` (vi16 à vi18), qui est refusé : l'absence est donc détectée, jamais silencieuse.
- **`lqc2`/`sqc2` :** une adresse non alignée sur 16 octets provoque une faute ⚠ (`lq`, lui, ignore les bits bas). C'est le choix prudent : un écart éventuel se manifeste par une faute, pas par un résultat silencieusement faux.
- **Interlock `.i` :** aucun effet, puisqu'aucun microprogramme VU0 ne tourne.

## Tests (`ctest -R recomp-exec`)
- **Calcul composante par composante :**
  - 31 cas d'arithmétique, chacun sur 2 000 entrées, comparés au FPU hôte en arrondi vers zéro dans le domaine normal (même méthode que COP1) ;
  - masques `dest` partiels, broadcast sur les 4 composantes, Q, formes ACC ;
  - vérification que les sources, fd ou ACC (selon la forme) et les composantes hors masque restent intacts.
- **Cas spécifiques :**
  - produit vectoriel `vopmula` + `vopmsub` ;
  - `vmove`/`vmr32`, y compris en place ;
  - vf0 en lecture et en écriture ;
  - `vdiv`/`vsqrt`/`vrsqrt` avec sélecteurs de composante, x/0 et 0/0 ;
  - `qmtc2`/`qmfc2`, octets de `lqc2`/`sqc2`, faute sur `lqc2` non aligné ;
  - refus de `cfc2 vi28`, des formes `I` et de `vopmula.xyzw`.
- **Résultat :** 785 131 vérifications au total (toutes catégories), 0 échec.
- **Mutations détectées (9/9) :**
  - ordre des bits de `dest` ;
  - constante vf0.w ;
  - broadcast ignoré ;
  - ordre des composantes de `vopmula` ;
  - sens de rotation de `vmr32` ;
  - `vmadd` sans ACC ;
  - ordre des composantes de `qmfc2` ;
  - `fsf`/`ftf` inversés ;
  - aliasing de `vmr32` en place.
- **Effet sur SLPS-25174 :**
  - les 4 523 fonctions ne contenaient plus que 5 instructions non prises en charge : `cfc2`/`ctc2` sur vi28/vi29, dans le code d'initialisation matérielle de VU1. Depuis le jalon 5.4, il n'en reste aucune ;
  - 886 fonctions feuilles sont entièrement prises en charge (contre 832).

## Limites
- Pas de comparaison avec du matériel ou des traces (DEC-006). Les cas en dehors du domaine normal (exposant 255, dénormaux) suivent le modèle FPU, sans test propre au VU.
- Performance non optimisée : un appel de fonction par instruction VU0.
- DEC-187 : `vftoi0` ajouté (troncature, saturation).
