# Étude : VIF1/VU1 et GS sur leurs propres fils (suite de DEC-042, ISSUE-068/071)

Statut : **implémenté et testé** (2026-11-26, DEC-046, `PS2_RUNNER_THREADS=1`). Écart à l'étude : SIGNAL/FINISH sont repérés par le fil VIF1 dans les paquets relayés, donc une lecture du CSR n'attend pas le fil GS. Résultats et limites : DEC-046. Les mesures ci-dessous sont celles de l'étude.

## 1. Mesures

Mesures faites dans des copies instrumentées du runner, sans fenêtre, avec Vulkan sur la RTX 5060 : 6 000 VBLANK de SLPS-25174, sans touche pressée, code de DEC-042. On mesure le temps hôte de chaque étage par trame, en médiane sur les passages lourds. Les totaux sont un peu gonflés par les chronomètres.

| VBLANK | Total | VU1 (microprogrammes) | VIF1 (UNPACK, DMA) | GS (DIRECT, XGKICK, GIF, transferts, Vulkan) | EE, noyau, IOP |
|---|---|---|---|---|---|
| 2 300 à 2 600 | 28,8 ms | 9,5 ms | 4,1 ms | 12,5 ms | 3,8 ms |
| 5 250 à 5 500 | 28,0 ms | 7,8 ms | 3,6 ms | 12,9 ms | 3,7 ms |
| 5 750 à 6 000 | 23,7 ms | 6,0 ms | 3,3 ms | 11,7 ms | 2,6 ms |

Le budget est de 16,7 ms. Le code de l'EE ne pèse presque rien : le temps est dans les étages que le jeu ne fait que lancer.

## 2. Ce que l'EE observe de ces étages (exactitude)

Aujourd'hui tout est synchrone et instantané en temps invité. Le DMA s'exécute à l'écriture de CHCR. VIF1, VU1 et GS traitent les données sur place, puis CIS est mis dans D_STAT. L'horloge invitée ne dépend donc d'aucun de ces calculs. Pour rester exact, il suffit que chaque valeur lue par le jeu soit la même qu'en synchrone. Relevé sur les 6 000 VBLANK :

| Accès du jeu | Nombre | Dépend du travail en cours ? | Règle |
|---|---|---|---|
| D1/D2 CHCR, MADR, TADR, D_STAT | 121 864 lectures de D1_CHCR, 60 936 de D_STAT | Non : le parcours de la chaîne DMA (étiquettes, fin, CIS) ne dépend que de la mémoire de l'EE | Le parcours reste sur le fil de l'EE au lancement. Les données sont **copiées** dans la file, car le jeu peut réécrire son tampon juste après |
| Registres VIF1 (STAT…) | 11 988 lectures, 2 écritures | Oui (DBF, TOP, ITOP…) | Attendre que le fil VIF soit vide |
| CSR du GS | 5 996 lectures (une par trame) | Oui (SIGNAL, FINISH venus du flux) | Attendre que les deux fils soient vides |
| Autres registres privilégiés du GS (DISPFB…) | 53 947 écritures | Lus par l'affichage | Passés au fil GS dans l'ordre, par la file |
| Interruption GS (INTC) | IMR = 0xff00 (une seule écriture) : tout est masqué ; 0 SIGNAL, 0 FINISH | Oui si IMR démasque SIGNAL ou FINISH | À chaque point d'événement : si IMR démasque SIGNAL/FINISH et que du travail est en file, attendre (repli exact, jamais atteint par ce jeu aujourd'hui) |
| COP2 vi28/vi29 | 11 990 | vi29 se lit 0 (constant), vi28 en écriture (FBRST) | Écriture passée par la file |
| Mémoire locale (VRAM) | Seulement par l'affichage PCRTC à chaque VBLANK | Oui | Lecture faite par le fil GS à une marque « VBLANK » de la file. L'EE n'attend pas, l'image arrive une trame plus tard ⚠ (à valider à l'écran) |
| Compteurs du runner, statistiques Vulkan | En fin d'exécution | Oui | Attente finale |

Aucune de ces fonctions n'appelle `ps2_fault` ni `longjmp` (VIF1, VU1, GS, Vulkan) : rien ne peut sauter hors d'un fil de travail. Le bit i du VIF (interruption) n'est pas modélisé.

## 3. Options comparées

On simule le pipeline sur une trace réelle horodatée : lancements DMA avec le coût de chaque étage, lectures CSR et VIF, VBLANK. Chaque attente du tableau 2 y est respectée.

| Organisation | Resynchronisations simulées (6 000 VBLANK) | Médiane VBLANK 2 300 à 2 600 | Médiane 5 250 à 5 500 |
|---|---|---|---|
| Synchrone (aujourd'hui, avec chronomètres) | 208 (165 sans chronomètres) | 28,7 ms | 27,7 ms |
| Un seul fil VIF1+VU1+GS | 144 | > 22 ms | > 22 ms |
| Deux fils, le GS commence après chaque microprogramme | 19 | 16,6 ms | 17,1 ms |
| **Deux fils, XGKICK envoyé au GS au fil de l'eau** | **6** | **15,1 ms** | **14,1 ms** |

Un seul fil « VU1+GS » ne suffit pas : il porte à lui seul 20 à 25 ms. Le gain vient de trois étages en parallèle :
- l'EE ;
- VIF1 et VU1 ;
- le GS avec Vulkan.

Avec 12 cœurs sur la machine de l'utilisateur, c'est faisable.

## 4. Conception proposée

- **Fil EE (le fil actuel) :** code du jeu, noyau, IOP, parcours des chaînes DMA. Il copie les quadwords envoyés dans une file à un seul producteur et un seul consommateur, vers le fil VIF1/VU1 (canal 1) ou vers le fil GS (canal 2, FIFO GIF). Les registres du VIF, du GS et COP2 sont transmis comme des commandes de la file, dans l'ordre.
- **Fil VIF1/VU1 :** il possède `Ps2Vif1` et `Ps2Vu`. XGKICK et DIRECT/DIRECTHL ne passent plus par `ps2_gs_gif` : les quadwords partent dans la file du fil GS. Ces quadwords sont copiés, car la mémoire du VU change ensuite.
- **Fil GS :** il possède `Ps2Gs`, la mémoire locale et `Ps2Vk`. Tous les appels Vulkan se font donc sur un seul fil. Une marque VBLANK produit l'image PCRTC pour la fenêtre.
- **Attentes :**
  - lecture d'un registre VIF1 : attendre que la file VIF soit vide ;
  - lecture du CSR et point d'événement avec SIGNAL/FINISH démasqués : attendre les deux files ;
  - fin d'exécution et statistiques : attendre tout.
  - L'attente se fait par un compteur de séquence et une variable de condition, sans scrutation.
- **Plateformes :** un petit module `engine/platform/ps2_thread.{h,c}` (threads POSIX sous Linux, threads Win32 sous Windows) ; pas de dépendance nouvelle.
- **Repli et vérification :** le mode synchrone reste disponible (`PS2_RUNNER_THREADS=0`). C'est la référence de tous les tests : sorties et images identiques entre les deux modes.

## 5. Pourquoi ce n'est pas de l'émulation

Rien de nouveau n'est interprété. Les mêmes fonctions natives (microprogrammes VU1 recompilés, VIF, GS, Vulkan) tournent sur d'autres fils de l'hôte. Le moment où le jeu observe leurs effets est le même qu'avant, aux points de synchronisation du tableau 2. On ne reproduit pas le parallélisme matériel de la PS2. On utilise le parallélisme du PC.

## 6. Risques

- **Courses de données :** tout état partagé doit passer par les files. Contre-mesure : construction de test avec ThreadSanitizer, et une règle de propriété écrite (qui possède quoi).
- **Latence d'image :** la fenêtre affiche l'image produite par le fil GS à la marque VBLANK, donc avec une trame de retard au plus ⚠. Les tests comparent les images numéro par numéro, pas au même instant.
- **Hypothèses propres à ce jeu :** la conception reste exacte pour tout jeu, grâce aux replis (IMR démasqué, lectures VIF). Mais le gain dépend du rythme des lectures CSR et VIF, une et deux par trame ici.
- **Mémoire :** les copies de données DMA et XGKICK représentent ≈ 3 Go en 100 s de jeu, soit environ 30 Mo/s. C'est négligeable.
- **Le temps réel reste juste :** médianes de 14 à 15 ms pour 16,7 ms de budget. Les étages GS (≈ 12,5 ms) et VU1 (≈ 9,5 ms) restent à optimiser séparément si nécessaire.

## 7. Plan et critères

1. `ps2_thread` et files SPSC, avec tests unitaires (ordre, attente, arrêt).
2. Fil GS seul (canal 2, XGKICK, DIRECT, registres privilégiés, affichage). Critère : sorties identiques au mode synchrone sur `gs`, `gs-vulkan`, les homebrew et 6 000 VBLANK du jeu (image et compteurs), et TSan propre.
3. Fil VIF1/VU1. Mêmes critères, plus `vu` et `vu-game`.
4. Mesure en fenêtre : `play_game.py --vblanks 6000` avec Vulkan. Le critère reste resyncs ≈ 0 et underruns ≈ 0.

Estimation : 600 à 900 lignes hors tests, sur plusieurs sessions.
