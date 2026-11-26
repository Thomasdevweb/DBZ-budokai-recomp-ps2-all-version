# Phase 4 — noyau EE HLE, sortie console et homebrew auto-vérifiant

Date : 2026-11-22. Plateforme : Linux x86-64, GCC 15 (hôte), clang/ld.lld 21 (cible EE). Statut des éléments ci-dessous : **Testé** (Linux), sauf mention contraire. Rien n'est vérifié sur console.

## Noyau EE de haut niveau (`engine/runtime/ps2_kernel.{h,c}`)
- **Principe :** les appels système sont remplacés par des fonctions C natives. Aucun code du BIOS n'est chargé ni exécuté, et aucun processeur n'est modélisé.
- **Convention :** le numéro de service est lu dans `$v1`, comme dans la libkernel. Le code de l'instruction `syscall` est ignoré.

| N° | Service | Implémentation native |
|---|---|---|
| 2 | `SetGsCrt(interlace, mode, ffmd)` | ajouté en phase 5 : mode vidéo enregistré pour l'affichage natif, sans autre effet ⚠ (`GS_PHASE5.md`) |
| 4 | `Exit(status)` | faute `PS2_FAULT_EXIT` (addr = statut), interceptée par l'hôte |
| 60 | `SetupThread(gp, stack, size, args, root)` | fixe `$gp` ; pile en fin de RAM si `stack = −1` ; renvoie le sommet − 16 ⚠ |
| 61 | `SetupHeap(start, size)` | renvoie la fin du tas (`size = −1` : jusqu'à la pile − 64 Kio ⚠) |
| 100 | `FlushCache` | aucun effet : le code natif n'a pas de cache invité |
| autre | — | faute `PS2_FAULT_SYSCALL` (addr = numéro) : jamais d'effet deviné |

Depuis le jalon 5.5, le noyau gère aussi les threads (sur fibres), les sémaphores, les interruptions INTC/DMAC, la VSync, les alarmes et les correctifs `SetSyscall`/`SetTLBEntry` : voir `KERNEL_PHASE5.md` (DEC-018).

- **Sortie console :** l'écriture d'un octet dans le registre d'émission du port série EE (`0x1000F180`) est remplacée par un rappel `tty` de l'hôte. Elle passe par le crochet `io_store` du runtime (DEC-012). Depuis la phase 5, le DMA canal 2, le GIF et les registres du GS sont aussi remplacés (`ps2_hw.c`, DEC-014). Les autres registres matériels provoquent toujours une faute.
- ⚠ : la disposition exacte de la pile et du tas créés par le vrai noyau n'est pas reproduite. Seul le contrat visible par le programme compte ici.

## Protection de la pile hôte
- **Problème :** chaque appel invité est un appel C natif, donc une récursion invitée sans fin débordait la pile hôte (SIGSEGV).
- **Mesure :** `ps2_enter` / `ps2_leave` comptent l'imbrication. Au-delà de `max_depth` (1 024 par défaut, réglable), le runtime lève `PS2_FAULT_DEPTH`.
- **Tests :** `recomp-exec`, cas `self_recursion` : récursion infinie → faute à 1 025 niveaux, puis limite réglée à 10 → faute à 11.
- **Limite :** le seuil est un compte d'appels, pas une mesure de la pile restante. Un programme aux trames hôte très grandes pourrait déborder avant ce seuil (ISSUE-021).

## Tables de saut : propagation de constantes (`engine/ee/analysis.cpp`)
- **Motif :** clang `-O1` et au-delà sort le `lui` de base hors de la boucle : `addu at, at, t0 ; lw at, %lo(table)(at) ; jr at`. Le balayage linéaire arrière (12 instructions) ne le voit pas.
- **Second passage :** pour chaque `jr` non résolu, une propagation de constantes sur le CFG déjà découvert fournit la base. Elle suit `lui`/`addiu`/`daddiu`/`ori` ; une rencontre de valeurs différentes donne « inconnu » ; un appel ou un `syscall` rend tout inconnu ; les delay slots sont appliqués dans l'ordre d'exécution, et pour un branchement *likely* seulement sur le chemin pris. Seules les tables bornées par `sltiu` sont acceptées.
- **Vérification de toutes les bases, linéaires comprises :** chaque base est revérifiée par propagation sur le CFG **final**. Une base contredite par un autre chemin fait rejeter la table ; le `jr` reste non résolu (faute à l'exécution) et la fonction est reconstruite.
- **Cas où cette vérification est impossible :** s'il reste un `jr` non résolu, des arêtes de cible inconnue manquent au CFG. Les bases issues de la propagation sont alors abandonnées, et les bases linéaires sont conservées comme avant (ISSUE-020).
- **Découverte :** un test a montré que le balayage linéaire seul acceptait une base fausse quand une arête de boucle arrivait entre le `lui` et l'`addu`. C'est désormais corrigé par la vérification.
- **Tests unitaires :** base sortie de boucle → résolue ; base écrasée par un appel → non résolue ; valeurs différentes sur deux chemins → non résolue. Sur SLPS-25174, l'analyse est inchangée (test `real-iso` : 49 tables, 0 saut non résolu).

## Homebrew auto-vérifiant (`tests/homebrew/`, `ctest -R homebrew-selftest`)
- **Source :** `selftest.c` et `crt0.S`, écrits pour ce projet. Le programme calcule des sommes de contrôle : récursion (fib), crible en bss, crc32, divisions et modulos signés, décalages, arithmétique 64 bits, `switch` compilés en tables, pointeurs de fonction, tri par rappels, chaînes, flottants, matrice. Il les affiche sur le port série.
- **Chaîne :**
  1. clang `--target=mipsel-unknown-none-elf -march=mips2 -msingle-float` puis `ld.lld` produisent un ELF.
  2. `ps2-recomp --select all` le recompile.
  3. Le C produit est compilé par le compilateur hôte avec le runtime et le noyau HLE.
  4. Le programme est exécuté nativement.
- **Oracle différentiel :** le même `selftest.c` est compilé pour l'hôte, avec arrondi vers zéro via `fesetround` pour approcher le FPU EE. Les deux sorties doivent être identiques octet pour octet.
- **Conditions de réussite :**
  - statut `Exit` = 0 ;
  - aucune fonction rejetée par l'analyse ;
  - aucune instruction hors sous-ensemble ;
  - au moins une table de saut résolue sur l'ensemble des niveaux.

| Niveau | Fonctions | Tables de saut | `jalr` | Résultat |
|---|---|---|---|---|
| -O0 | 27 | 3 | 2 | sortie identique, exit 0 |
| -O1 | 7 | 1 | 1 | sortie identique, exit 0 |
| -O2 | 9 | 1 | 1 | sortie identique, exit 0 |
| -Os | 9 | 1 | 1 | sortie identique, exit 0 |
| -O3 | 8 | 1 | 1 | sortie identique, exit 0 |

- **Sensibilité vérifiée :**
  - Avec un arrondi au plus proche côté hôte, les sorties diffèrent : le test voit donc l'arrondi.
  - Une mutation de la logique *sticky* du FPU et une mutation du signe de `div` sont détectées.
  - Un `-Os` dont la borne de table est retirée finit en faute `call depth` contrôlée (code 112), et non plus en SIGSEGV.
- **Ce que le test ne couvre pas :**
  - clang cible un MIPS II générique : pas de MMI, de VU0, de COP0 ni d'instructions 128 bits propres à l'EE. Ces instructions restent couvertes seulement par `recomp-exec` (programmes encodés à la main) et par les fonctions réelles du jeu.
  - Les dénormaux et les dépassements du FPU ne sont pas exercés.
  - Aucune trace de console réelle (DEC-006).

## Pipeline 1, multiplication-accumulation, registre SA, COP0 minimal
Ajouts guidés par l'inventaire de SLPS-25174. Avant ces ajouts, il restait 64 instructions non VU0 non prises en charge dans le code atteint. Il n'en reste plus aucune.

| Groupe | Instructions | Sémantique retenue |
|---|---|---|
| Pipeline 1 | `mult1`, `multu1`, `div1`, `divu1`, `mfhi1`, `mflo1`, `mthi1`, `mtlo1` | identique au pipeline 0, mais sur LO1/HI1 (bits 64..127 de LO/HI) ; l'autre pipeline n'est pas modifié |
| Multiplication-accumulation | `madd`, `maddu`, `madd1`, `maddu1` | HI:LO (mots bas) += produit, modulo 2⁶⁴ ; moitiés étendues en signe ; rd = LO |
| SA | `mtsab`, `mtsah`, `qfsrv`, `mfsa`, `mtsa` | `mtsab` : décalage = (rs ⊕ imm) & 15 octets ; `mtsah` : ((rs ⊕ imm) & 7) × 2 octets ; `qfsrv` : rd = 128 bits bas de (rs:rt) >> 8 × décalage |
| COP0 | `di`, `ei`, `mfc0` Status, `mfc0` TagLo, `mtc0` Wired | voir DEC-013 |

- **Représentation de SA ⚠ :** SA est conservé comme un nombre d'octets (0..15). Ce choix n'est visible que par `mfsa` et `mtsa` d'une valeur fabriquée. Un aller-retour `mfsa`/`mtsa` est cohérent dans tous les cas. Le manuel ne fixe pas clairement l'encodage interne, d'où le ⚠.
- **COP0 (DEC-013) :**
  - `di`/`ei` commandent un drapeau natif « délivrance des interruptions ». Aucun gestionnaire n'existe encore : ce drapeau servira aux rappels natifs (VSync…).
  - `mfc0 $12` renvoie seulement le bit EIE (bit 16) ; les autres bits valent 0 ⚠. C'est l'usage observé : les sections critiques de la libkernel testent ce bit.
  - `mfc0 $28` (TagLo) renvoie 0 : le code de vidage de cache lit une étiquette après une instruction `cache`, or il n'y a pas de cache en natif, donc aucune ligne n'est valide.
  - `mtc0 $6` (Wired) n'a aucun effet : il n'y a pas de TLB.
  - Tout autre registre COP0 est rejeté à la recompilation (faute « unsupported »).
- **Tests (`recomp-exec`) :**
  - références écrites d'après le manuel, sans les fonctions d'aide du runtime : produits en 64 bits signés, `qfsrv` octet par octet ;
  - 2 000 entrées par cas, plus la conservation de l'autre pipeline, l'aliasing rd = rs de `qfsrv` et les registres COP0 rejetés ;
  - au total, 583 094 vérifications, 0 échec.
- **Mutations détectées (5/5) :** retenue de `qfsrv` absente, HI ignoré par `madd`, `mult1` écrit dans le pipeline 0, facteur 2 de `mtsah` absent, bit EIE inversé.
- **Effet sur SLPS-25174 :** 832 fonctions feuilles entièrement prises en charge (contre 821). Les 2 385 instructions encore non prises en charge sont toutes du VU0 (`vmove`, `sqc2`, `lqc2`, `vmadda`…).

## VU0 en mode macro
Voir `VU0_MACRO.md`.
- **Tests :** 31 formes arithmétiques plus les transferts, 9 mutations sur 9 détectées.
- **Effet sur SLPS-25174 :** il ne reste que 5 instructions non prises en charge, toutes des commandes de VU1 (`cfc2`/`ctc2` vi28/vi29).

## Suite (hors critère de phase 4)
- Inventorier les services du noyau appelés par SLPS-25174 (par exemple le syscall 86 PutTLBEntry de l'initialisation) avant de les implémenter.
- Commande de VU1, DMA/VIF/GIF : phase 5.
