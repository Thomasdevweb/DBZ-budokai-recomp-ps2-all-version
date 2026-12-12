# Bibliothèques tierces de DBZ Studio (DEC-142)

Copiées sans modification, téléchargées le 2026-12-12 avec l'accord de l'utilisateur, depuis leurs dépôts officiels. Utilisées seulement par DBZ Studio (jamais par le jeu ni le moteur).

| Fichier | Origine | Licence | SHA-256 |
|---|---|---|---|
| `pl_mpeg.h` | https://github.com/phoboslab/pl_mpeg (branche master) | MIT (`SPDX-License-Identifier: MIT` en tête du fichier), Dominic Szablewski | 3a8cb30c83c2a1147719c30fe0c8b93da2987aa43140077c575b39aaa75fc2c9 |
| `minimp3.h` | https://github.com/lieff/minimp3 (branche master) | CC0 1.0 (`minimp3-LICENSE.txt`) | 329779f0a72c8b2169e020ddbf358567543b20c96b0d7e5a84862dc86708d203 |
| `minimp3_ex.h` | idem | CC0 1.0 | 69ea568a51df8f488e17f5226953ef699ea698cae4cb63ea870de5a922e4dc2f |

Rôle : `pl_mpeg.h` décode la vidéo MPEG-1 des SFD (lecture et agrandissement dans la page Vidéo SFD) ; `minimp3` décode les MP3 (page Audio ADX). L'implémentation est compilée une seule fois dans `../third_party_impl.c`, sans avertissements (code tiers).

Texte de la licence MIT de pl_mpeg :

```
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
