# Phase 3 — IR et backend C (sous-ensemble entier)

Date : 2026-11-22. Plateforme de test : Linux x86-64, GCC 15, ASan/UBSan (outils) ; code généré compilé en C11 `-O1`.

## Ce qui existe

```text
ee::Function (phase 2) ─► ir::lift ─► ir::verify ─► backend::emit_c ─► module.c
module.c + engine/runtime/ps2_runtime.{h,c} ─► compilateur C ─► code natif
```

| Composant | Fichier | Rôle |
|---|---|---|
| IR | `engine/ir/ir.hpp`, `ir.cpp` | liste d'opérations à trois adresses par fonction, flot explicite, vérificateur, impression |
| Lifting | `engine/ir/lift.cpp` | instruction EE → IR ; linéarisation des delay slots |
| Backend C | `engine/backends/c/c_emitter.cpp` | une fonction C par fonction invitée, table adresse → fonction, commentaire adresse + désassemblage avant chaque instruction |
| Runtime | `engine/runtime/ps2_runtime.h`, `.c` | état invité (GPR 128 bits, LO/HI), mémoire bornée, sémantique fixée par l'IR, fautes |
| CLI | `tools/ps2-recomp` | ISO/ELF → `module.c`, IR texte, rapport JSON, image des segments |
| Chargement | `engine/loader/executable.cpp` | ELF de démarrage via SYSTEM.CNF (partagé avec `ps2-disasm`) |

Ce n'est pas un émulateur. Aucune instruction PS2 n'est décodée à l'exécution : chaque instruction devient du C à la génération. Le runtime fournit seulement l'état invité, l'accès mémoire et des fonctions d'aide arithmétiques. Voir DEC-011.

## Sous-ensemble pris en charge
- ALU entière 32/64 bits, décalages, comparaisons, `movz`/`movn`, `lui`.
- `mult`/`multu` (forme EE à 3 opérandes), `div`/`divu`, `mfhi`/`mflo`/`mthi`/`mtlo`.
- Accès mémoire entiers : `lb`…`sd`, `lq`/`sq` (bits d'adresse bas ignorés), et `lwl`/`lwr`/`ldl`/`ldr`/`swl`/`swr`/`sdl`/`sdr`.
- Branchements (dont *likely*), `j`/`jal`/`jr`/`jalr`, `bltzal`/`bgezal`, tables de saut résolues.
- Traps, `syscall` (délégué à un gestionnaire), `break`. `sync`, `cache` et `pref` n'ont aucun effet natif.
- MMI 128 bits : `pand`, `por`, `pxor`, `pnor`, `pcpyld`, `pcpyud`, `pcpyh`, `psubb`, `psubw`, `paddub`.
- Tout le reste (FPU, VU0 macro, COP0, autres MMI, registre SA) est transformé en `PS2_FAULT_UNSUPPORTED`. L'adresse de l'instruction est conservée.
- (Phase 4) Le FPU COP1 a depuis été ajouté (voir `EE_FPU.md`), ainsi que le pipeline 1, `madd`, le registre SA et un COP0 minimal (voir `RUNTIME_PHASE4.md`).

## Sémantique fixée (hypothèses à confirmer marquées ⚠)
- **Delay slots :** la condition, ou le registre cible d'un `jr`/`jalr`, est lue **avant** le delay slot. Pour un branchement *likely*, le delay slot n'est placé que sur le chemin pris.
- **Ordre des blocs (5.19) :** le code C s'exécute depuis le haut, donc le bloc d'entrée est traduit en premier. Un bloc placé sous l'entrée, atteint par un saut terminal vers du code qui n'est pas une fonction (talon d'appel système), vient ensuite. `ir::verify` refuse une fonction qui ne commence pas par l'étiquette de son entrée (ISSUE-057, DEC-031).
- **Fonctions :** un `jr $ra` analysé comme retour devient un `return` C. Un `jal` devient un appel C. Cela suppose la discipline d'appel standard (ra sauvé et restauré). Un code qui modifie `ra` pour « retourner ailleurs » n'est pas pris en charge.
- **Bits hauts :** les opérations 64 bits conservent les bits 64..127 du GPR ⚠ (hypothèse : opérations non-MMI).
- **Division :** les cas non définis par MIPS ⚠ :
  - `div x/0` : LO = (x<0 ? 1 : −1), HI = x ;
  - `div INT_MIN/−1` : LO = INT_MIN, HI = 0 ;
  - `divu x/0` : LO = −1, HI = x.
- **`lwr` avec k≠0 :** les bits 32..63 de rt sont conservés ⚠. Seule la paire `lwl`+`lwr` (l'idiome produit par les compilateurs) est vérifiée. Une mutation de ce comportement n'est pas détectée par les tests.
- **Mémoire :**
  - `0x70000000–0x70003FFF` correspond au scratchpad.
  - Sinon, l'adresse physique est `adresse & 0x1FFFFFFF` (kseg0, kseg1 et les miroirs 0x2/0x3 tombent tous dans la RAM) et doit être inférieure à 32 Mio.
  - Les registres matériels ne sont pas mappés et provoquent une faute.
  - Un accès non aligné provoque une faute.

## Tests

### Exécution par instruction (`ctest -R recomp-exec`, sans ISO)
- **Méthode :**
  - 88 petits programmes EE encodés à la main (182 fonctions après analyse) passent par la vraie chaîne (analyse → IR → vérificateur → C).
  - Ils sont compilés avec le runtime puis exécutés nativement.
  - Le harnais (`tests/recomp/harness.c`) compare chaque résultat à une référence écrite **directement d'après la spécification**, en C ordinaire, sans les fonctions d'aide du runtime.
- **Couverture :** 2 000 entrées aléatoires par cas, biaisées vers les cas limites. Sont vérifiés en plus la conservation des sources, de `$zero` et de la voie haute des GPR, les octets en mémoire (petit-boutiste) et les octets de garde.
- **Résultat :** 82 groupes de vérifications, 470 431 vérifications, 0 échec.
- **Tests de mutation (manuels) :** une erreur injectée dans `div`, `sra` ou la carte d'adresses est détectée. Une mutation de `lwr` seul ne l'est pas (voir ⚠ ci-dessus).

### Fonctions réelles du jeu (`ctest -R recomp-game-probe`, ISO requise)
- **Méthode :**
  - `ps2-recomp --select all` recompile les 4 523 fonctions de SLPS-25174 (409 938 opérations IR). Le C produit fait 794 155 lignes et compile sans erreur ni avertissement (environ 26 s en `-O1`).
  - `tests/recomp/libc_probe.c` appelle chaque fonction nativement avec des arguments aléatoires, dans le bac à sable mémoire du runtime.
  - Il la compare à 9 routines de référence. Une identification exige 1 000 entrées sur 1 000 correctes : résultat, valeur de retour, et octets de garde intacts.

| Adresse | Routine identifiée | Entrées correctes |
|---|---|---|
| 00118b20 | memcmp | 1000/1000 |
| 00118bb8 | memcpy | 1000/1000 |
| 00118c68 | memcpy | 1000/1000 |
| 00118d70 | memset | 1000/1000 |
| 0011a3a8 | strcasecmp (via la table ctype du jeu en 0x352749) | 1000/1000 |
| 0011a5b0 | strcmp | 1000/1000 |
| 0011a6f8 | strcpy | 1000/1000 |
| 0011a810 | strlen | 1000/1000 |
| 0011aaf8 | strncmp | 1000/1000 |

Interprétation honnête :
- Ces fonctions comprennent des chemins octet par octet et des chemins rapides alignés sur 16 octets en MMI. Les placements aléatoires des tampons exercent les deux.
- Sans MMI, cinq d'entre elles échouaient sur une faute « unsupported ». Aucune n'échouait sur un mauvais résultat. Ce constat a motivé l'ajout des dix opérations MMI.
- `strcasecmp` échoue au test `strcmp` dès que deux lettres ne diffèrent que par la casse. C'est le comportement attendu, et le harnais l'exige comme « expliqué ».
- **Ce que cela ne prouve pas :** que le jeu fonctionne, que les 4 523 fonctions sont correctes, ni que les fonctions qui touchent au matériel, au FPU ou au VU le sont.

## Limites et suite
- Mesures sur le module complet :
  - **Fonctions feuilles :** 664 fonctions feuilles entièrement dans le sous-ensemble ; 223 feuilles rejetées à cause d'instructions non prises en charge ; 3 622 fonctions non feuilles.
  - **Instructions non prises en charge les plus fréquentes :** `lwc1`, `swc1`, `mtc1` et l'arithmétique `*.s` (FPU), `lqc2`/`sqc2` et `v*` (VU0).
- Le module complet compile, mais il n'est **pas exécutable comme jeu**. Il manque le FPU, le VU0 macro, le noyau EE (syscalls), le DMA/GS et l'IOP : c'est la phase 4 et au-delà.
- Les comparaisons de chaînes sont testées sur du texte 7 bits. La signature des `char` sur 8 bits n'est pas caractérisée.
- Windows (MSVC) n'a pas été testé : le harnais utilise `__builtin_*_overflow` (GCC/Clang).
- DEC-187 : instructions MMI par demi-mots et octets utilisées par Budokai 2 et 3, chacune testée par `recomp-exec` (833 141 vérifications).
