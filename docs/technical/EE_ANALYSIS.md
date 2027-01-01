# Décodeur R5900 et analyse statique EE — Phase 2

Statut : **Testé** (Linux x86-64, GCC 15, ASan/UBSan, 2026-11-22). Décodage du code atteint de SLPS-25174 vérifié par deux oracles indépendants (LLVM pour MIPS III, GNU binutils `mips:5900` pour l'ensemble R5900). Pas encore « Validé » : un seul jeu a été testé, et aucun homebrew de test n'a encore été écrit.

## Composants
| Fichier | Rôle |
|---|---|
| `engine/ee/ee_ops.def` | table unique des instructions (mnémonique, format d'opérandes, drapeaux) |
| `engine/ee/ee_decode.cpp` | décodage total : tout mot 32 bits → une `Op` ou `Op::Invalid` (encodage réservé) |
| `engine/ee/ee_format.cpp` | rendu texte |
| `engine/ee/analysis.*` | découverte de fonctions, CFG, tables de saut, classification des mots |
| `tools/ps2-disasm` | CLI : `--stats`, `--listing`, `--linear`, `--elf-out` |
| `tools/oracle/` | comparaison avec `llvm-objdump` et GNU `objdump -m mips:5900` (test `ctest` `oracle-disasm`) |

Couverture du décodage : MIPS III sans multiplication/division 64 bits, MIPS IV `MOVZ/MOVN/PREF`, extensions EE (`MULT` à 3 opérandes, pipeline 1, `LQ/SQ`, registre SA, 107 instructions MMI), COP0, COP1 simple précision avec instructions EE (`ADDA.S`, `MADD.S`, `MAX.S`…), COP2 = VU0 en mode macro (special1 et special2). 351 opérations au total. Décoder n'est pas traduire : aucune de ces instructions n'est encore recompilée.

Politique de décodage : un champ normalement nul mais non nul (ex. `rs` de `SLL`) ne rend **pas** le mot invalide. Cela suppose que le matériel ignore ces champs. **Non vérifié sur console** ; ces mots n'apparaissent pas dans le code atteint de SLPS-25174.

## Algorithme d'analyse
1. Descente récursive depuis le point d'entrée. Les slots de délai sont modélisés, et une instruction de contrôle dans un slot de délai rejette la fonction. `beq $zero,$zero` et `bgez $zero` sont traités comme inconditionnels.
2. Les cibles `jal`/`bal` deviennent des fonctions de confiance (origine `call`).
3. Tables de saut : on reconnaît le motif `sltiu` / `beqz` / `sll 2` / base `lui`(+`addiu`) / `addu` / `lw` / `jr`. La borne vient de `sltiu`. Si le `lui` est hors de portée du balayage arrière (sorti d'une boucle), la base est obtenue par propagation de constantes sur le CFG. Toute base est revérifiée sur le CFG final (voir `RUNTIME_PHASE4.md`).
4. Pointeurs, considérés comme de simples hypothèses : constantes `lui`+`addiu/ori` (origine `code-pointer`) et mots de données (origine `data-pointer`). Un candidat est accepté s'il suit un `jr $ra`/`j` (bourrage `nop` toléré), si la descente réussit, s'il n'écrit jamais `$zero` (hors `nop` et multiplications à rd optionnel) et s'il ne fait pas `jr $zero`.
5. Itération jusqu'au point fixe (limite 256 tours), puis reconstruction de toutes les fonctions avec l'ensemble final des entrées : un `j` vers une autre fonction devient un appel terminal (tail call).

Aucun interpréteur, aucune exécution : un saut indirect non résolu est signalé, jamais deviné (DEC-003).

## Résultats sur SLPS-25174 (`/SLPS_251.74`)
| Mesure | Valeur |
|---|---|
| Mots du segment (fichier) | 622 240 |
| Mots de code atteints | 364 306 (58,5 %) |
| Données de tables de saut | 571 mots |
| Non atteints, décodables | 244 422 |
| Non atteints, encodage réservé | 12 941 |
| Fonctions | 4 536 depuis le jalon 5.17 : une cible de paire `lui`/`addiu` placée après un « b » (`beq $zero, $zero`) est acceptée comme début de fonction. C'est le gestionnaire VBLANK 0x1558b0 ; ses 5 fonctions appelées sont trouvées avec lui. Les 6 ont été vérifiées une par une. La règle ne s'applique pas aux mots en données : elle y ajoutait 229 « fonctions », presque toutes des cas de `switch` (« cas ; b fin ») atteints par des tables de saut. Avant 5.17 : 4 530 depuis le jalon 5.5 (entrée 1, appels 2 540, pointeurs de code 1 131, pointeurs de données 858). Ce sont 7 fonctions de plus que les 4 523 précédentes, trouvées par la propagation de constantes sur le graphe : paires `lui`/`addiu` éloignées. Elles ont été vérifiées une par une. 0x104af0 raccourcit : elle finit maintenant par un appel terminal vers 0x1029d0 |
| Tours de découverte | 37 (convergé) |
| Candidats rejetés | 20, tous issus de pointeurs, aucun issu d'un appel direct |
| Tables de saut | 49 (48 bornées par `sltiu`) |
| Sauts indirects non résolus | 0 |
| Appels indirects `jalr` | 374 (cibles non résolues, à traiter au runtime via la table adresse → fonction) |
| Mots partagés par plusieurs fonctions | 480 |
| Instructions EE spécifiques / FPU / VU0 macro dans le code | 38 739 / 44 960 / 2 292 |

Le code occupe `0x00100000–0x0027750c`, et tout ce qui suit est une zone de données. Dans la zone de code, 20 018 mots ne sont pas atteints, dont 12 679 non nuls : probablement des fonctions de bibliothèque jamais référencées (code mort), **non démontré**.

## Comparaison avec LLVM (oracle MIPS III)
`llvm-objdump --mcpu=mips3`, alias normalisés (`move`, `b`, `nop`, `c.olt.s`…) :
- **Code atteint** : 324 131 mots concordants, **0 désaccord**. 39 993 mots EE/MIPS IV/VU exclus, 182 « inconnus » LLVM, tous des `mult` à 3 opérandes (forme EE).
- **Segment entier** (informatif) : 542 192 concordants. 281 mots « non canoniques » dans les données : rotations MIPS32r2 que l'EE ne possède pas, et `jalr rd=0` affiché `jr`. 12 988 mots réservés pour nous, dont LLVM décode certains comme des instructions absentes de l'EE (`mfc2`, `movf`, `ll`, `jalx`…).

## Comparaison avec GNU binutils (oracle R5900, 2.46)
`objdump -m mips:5900` connaît MMI, LQ/SQ, SA, COP1 EE et VU0 macro. Sur le **code atteint** :
- 364 268 mots concordants, soit **toutes** les instructions sauf 38, extensions EE comprises.
- 33 écarts de nom : `cvt.w.s`, que GNU appelle `trunc.w.s`. **Le point de sémantique est à respecter en phase 3 : la conversion EE tronque toujours vers zéro.**
- 5 `sqrt.s` que GNU ne décode pas (`c1`). GNU ne connaît que la forme MIPS générique (opérande dans `fs`), alors que le manuel EE utilise `sqrt.s fd, ft`. Dans SLPS-25174, toutes les occurrences ont `fs` = 0 et `ft` variable, ce qui est cohérent avec la forme EE. Le test vérifie `fs` = 0 avant d'accepter cet écart.
- **0 désaccord.**

Sur le segment entier, 29 528 mots de données que nous décodons sont refusés par GNU, qui rejette les champs réservés non nuls (voir ISSUE-012). Aucun ne se trouve dans le code atteint.

## Limites
- Les oracles ne comparent que les mnémoniques, pas les opérandes. Les opérandes sont couverts par les tests unitaires et par les champs bruts de l'IR (phase 3).
- Les instructions EE absentes du code de SLPS-25174 ne sont vérifiées que par les tests unitaires. 
- Le microcode VU (mode micro, envoyé par VIF `MPG`) n'est pas analysé : ce sera un décodeur séparé.
- Un saut vers le slot de délai d'un appel ne découpe pas le bloc (cas non observé).
- Les fonctions atteintes uniquement par un `j` (sans `jal`) sont incluses dans le corps de l'appelant.
- Les mesures de référence sont figées dans `tests/test_real_iso.cpp`. Il faut les mettre à jour en même temps que tout changement volontaire de l'analyse.
- **DEC-187, deux débuts de fonction de plus :**
  - une adresse construite par le code et atteinte aussi par le `j` d'une voisine devient une fonction ; le saut devient un appel terminal (SLPS-25330, 0x160cb8) ;
  - un mot de données qui suit une fonction finie par `jr` sur un pointeur est accepté s'il est à côté d'une fonction connue dans la table (SLPS-25330, table d'états 0x3955bc). Une adresse seule reste refusée : ce même `jr` ouvre aussi les `switch`.
  - Effet sur Budokai 1 : code japonais identique ; versions européenne et américaine, aucune fonction changée, 5 fausses fonctions ajoutées dans des données, jamais appelées.
