# Corrections trouvées grâce au diagnostic

| Date | Problème | Cause (preuve) | Fichiers | Correction | Résultat vérifié |
|---|---|---|---|---|---|
| 2026-12-17 | ISSUE-141 : violation d'accès à chaque arrêt du jeu compilé avec MSYS2 GCC | `crash.log` : faute dans `ntdll.dll+0x20191`, lecture d'une adresse de pile, pendant le `longjmp` de fin de partie : MinGW-w64 GCC fait dérouler la pile par Windows (`RtlUnwindEx`) | `engine/host/ps2_runner.c` | `setjmp` sans cadre (`_setjmp(jb, NULL)`) avec GCC : le `longjmp` restaure les registres sans déroulement (rien à nettoyer en C) | 3 arrêts propres (code 6, rapport écrit, pas de `crash.log`) au lieu de 0xC0000005 à chaque fois |
