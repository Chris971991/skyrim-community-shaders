# Bullet 3.24, headers only

Fourteen headers of the Bullet physics library, unchanged, from https://github.com/bulletphysics/bullet3 (tag 3.24, folder `src`),
under the zlib licence (`LICENSE.txt`). `src/Dovakarn/ClothWindFsmp.cpp` reads cloth's rigid bodies with them, which Faster HDT-SMP
(hdtSMP64, built with the same version) hands to its listeners. Nothing of Bullet is linked in: only functions written in the headers
are called. Another Bullet in a later hdtSMP64 is refused at start by its own version number.
