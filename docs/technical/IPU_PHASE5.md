# Décodeur vidéo natif (IPU), DEC-187

Budokai 2 et 3 lisent leurs films (Sofdec, MPEG-1 512 × 448) en confiant les macroblocs à l'unité vidéo de l'EE. `engine/runtime/ps2_ipu.c` exécute ces commandes directement en C. Budokai 1 ne s'en sert pas.

**Sources :** manuel utilisateur de l'EE (chapitre IPU), ISO/IEC 11172-2, tables d'ISO/IEC 13818-2 annexe B.

## Ce qui est fait

- **Commandes :** BCLR, IDEC, BDEC, VDEC, FDEC, SETIQ, SETVQ, CSC, SETTH.
- **Entrée et sortie :** registres CMD, CTRL, BP, TOP, les deux files, canaux DMA 3 (vers la mémoire) et 4 (depuis la mémoire, normal ou chaîne : refe, cnt, next, ref, refs, end).
- **Déroulement :** une commande va jusqu'au bout dès son écriture. Elle ne reste « occupée » que s'il manque des données ou si la sortie est pleine ; elle reprend quand un canal démarre ou que l'arrêt du DMAC (D_ENABLEW) est levé.
- **Transformée inverse :** entière, produits sur 64 bits, comparée dans les tests à une référence en virgule flottante.

## Ce qui est refusé (faute signalée, jamais un résultat inventé)

PACK, table intra MPEG-2 (IVF), étiquettes call et ret, mode entrelacé, commande écrite pendant qu'une autre travaille, écriture dans une file pleine.

## Limites

- Aucune durée : un film est décodé instantanément pour le jeu ⚠.
- Jamais comparé à une vraie console ⚠ : les films sont justes à l'œil, pas vérifiés point par point.

## Tests

`ipu` (`tests/gs/test_ipu.c`) : 844 vérifications. En jeu : introductions de Budokai 2 et 3 japonais, images correctes.
