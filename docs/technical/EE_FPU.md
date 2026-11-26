# FPU de l'Emotion Engine (COP1) — modèle recompilé

Date : 2026-11-22. Statut : **Testé** (Linux x86-64) contre la spécification. **Non vérifié sur matériel.**

## Modèle (`engine/runtime/ps2_fpu.c`)
Source : manuel *EE Core User's Manual* (Sony), chapitre FPU. Aucune source d'émulateur n'a été consultée.

| Aspect | Comportement retenu |
|---|---|
| Précision | simple précision uniquement |
| Arrondi | toujours vers zéro (troncature du résultat exact) |
| Dénormaux | opérande dénormal = 0 ; résultat sous la plage normale → ±0, drapeau U |
| Inf / NaN | n'existent pas : l'exposant 255 est un exposant ordinaire (valeurs jusqu'à (2 − 2⁻²³)·2¹²⁸) |
| Dépassement | saturation à ±0x7FFFFFFF, drapeau O |
| Division | x/0 → ±max, drapeau D ; 0/0 → +max, drapeau I |
| `sqrt`, `rsqrt` | calculés sur \|x\|, drapeau I si x < 0 |
| `madd`/`msub`/`madda`/`msuba` | produit tronqué, puis somme tronquée (deux arrondis) ⚠ |
| `rsqrt` | `sqrt` tronquée, puis division tronquée ⚠ |
| `cvt.w.s` | troncature ; saturation à 0x7FFFFFFF / 0x80000000 au-delà de 2³¹ ⚠ |
| `cvt.s.w` | troncature au-delà de 2²⁴ |
| Comparaisons, `min`/`max` | sur la valeur (dénormal = 0, +0 = −0, l'exposant 255 est ordonné) |
| FCR31 | C (bit 23) ; I, D, O, U (17–14) mis à jour par opération ; drapeaux collants SI, SD, SO, SU (6–3) ⚠ |
| FCR0 | 0x2E00 ⚠ |

Le calcul se fait en arithmétique entière pure : il est déterministe et indépendant du FPU hôte et du mode d'arrondi. Les tests interdisent d'utiliser le FPU hôte dans le runtime.

## Tests (`ctest -R recomp-exec`)
- **Référence 1 — FPU hôte en mode `FE_TOWARDZERO` (IEEE RTZ) :**
  - Elle couvre `add`, `sub`, `mul`, `div`, `sqrt`, `rsqrt`, `madd`, `msub`, `madda`, `msuba`, `adda`, `suba`, `cvt.*`, `abs`, `neg`, `mov`, `min`, `max`, les comparaisons et `bc1t`/`bc1fl`.
  - Elle n'est valable que là où IEEE RTZ et le modèle EE coïncident par définition : opérandes et résultat normaux. Les cas où l'IEEE renvoie `FLT_MAX` après un dépassement sont exclus, car l'EE continue alors jusqu'à l'exposant 255.
  - Entrées : 2 000 tirages par opération, avec des annulations et des opérandes voisins.
- **Référence 2 — table de 24 cas spécifiques EE** dérivés à la main des règles : exposant 255, saturation, mise à zéro, signe des underflows, x/0, 0/0, sqrt négatif, troncatures, `cvt.w.s` saturé, ±0.
- **Résultat :** 542 888 vérifications (programmes entiers et FPU), 0 échec.
- **Mutations détectées :** sticky absent, sticky perdu pour les grands écarts d'exposant, normalisation de `sqrt`, drapeau U manquant, arrondi au plus proche dans `mul`. 5 sur 5.

## Limites connues
- **ISSUE-018 :** le matériel réel s'écarterait parfois d'une troncature exacte, de 1 ulp, sur `add` et `mul` : bits de garde réduits de l'additionneur, multiplieur. La règle exacte n'est pas documentée publiquement et elle n'est pas reproduite. Une console ou une trace matérielle serait nécessaire pour la caractériser, ce qui demande un accord explicite (DEC-006).
- Les points marqués ⚠ suivent l'interprétation la plus plausible du manuel, sans vérification.
- Le coût en performance n'a pas été optimisé : un appel de fonction par instruction FPU. La compilation du module complet passe d'environ 26 s à environ 76 s.
