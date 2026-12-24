# Bullet 3.24, headers only

Twenty headers of the Bullet physics library, unchanged, from https://github.com/bulletphysics/bullet3 (tag 3.24, folder `src`),
under the zlib licence (`LICENSE.txt`). `src/Dovakarn/ClothWindFsmp.cpp` reads cloth's rigid bodies with them, which Faster HDT-SMP
(hdtSMP64) hands to its listeners. hdtSMP64 4.1.1 reports 3.24 and is built with 3.25: these twenty are the same in both but the
version number in btScalar.h, compared on 2026-12-23, 24 and 25. Nothing of Bullet is linked in: only functions written in the headers
are called. Its version number is no proof of a later Bullet:
compare these headers with a new hdtSMP64's own source (cmake/ports/bullet3) before it is used.
