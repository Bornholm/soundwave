# Développer

## Tests

```sh
ctest --test-dir build
```

Quatre suites : `music` pour l'analyse audio sur des signaux synthétiques, `sim` pour la simulation, la génération des pistes et les règles de rythme, `net` pour le réseau en boucle locale, y compris avec 25 % de paquets perdus, et `balance`.

Cette dernière joue 864 courses entre IA sur les pistes des morceaux livrés et échoue si un vaisseau ou une personnalité gagne plus de 40 % ou moins de 10 % des courses.

Essai réseau entre deux instances sur la même machine, chacune filmée :

```sh
./build/soundwave --headless --screen salon --host-auto 2 --frames 540 --fps 30 --realtime --out "out/h/f_%04d.png" &
./build/soundwave --headless --screen multi --join-auto --frames 510 --fps 30 --realtime --out "out/c/f_%04d.png"
```

Essai d'une coupe entière en réseau, sans interface. Les deux instances enchaînent seules les trois courses et écrivent le classement dans leur journal après chacune. Compter sept minutes, le temps des morceaux :

```sh
./build/soundwave --headless --screen salon --host-auto 2 --auto-cup 0 --track 0 --frames 15000 --fps 30 --realtime --no-audio &
./build/soundwave --headless --screen multi --join-auto --auto-play --frames 15000 --fps 30 --realtime --no-audio
```

## Déterminisme

La simulation (`src/sim`) rend le même résultat au bit près sur Linux, Windows et Android, x86 comme ARM : c'est ce qui permet au serveur du classement de rejouer une course faite sur un téléphone. Trois règles le garantissent :

- Tout le projet est compilé avec `-ffp-contract=off`. Sans cette option, le compilateur ARM fusionne multiplications et additions, pas celui de x86, et l'écart, minuscule au départ, change l'issue d'une course de plusieurs secondes.
- Pas de fonction de la bibliothèque mathématique dans `src/sim`, dont les résultats varient d'une plateforme à l'autre : `detSin` et `detCos` de `sim/fmath.h` remplacent `sin` et `cos`. La racine carrée, exacte par la norme, reste permise.
- Les tris ont un ordre total : à égalité, `std::sort` ne range pas les éléments de la même façon selon la bibliothèque standard.

L'analyse audio, elle, n'est pas déterministe d'une plateforme à l'autre. Deux appareils ne courent la même piste que s'ils partent de la même partition. C'est pourquoi le jeu embarque les partitions de ses morceaux, calculées une fois sous Linux x86, dans `assets/partitions`. Après une modification de l'analyse, les régénérer avec `tools/partitions.sh` ; la CI vérifie qu'elles sont à jour avec `tools/partitions.sh --check`. Ce contrôle ne refait pas l'analyse, dont le résultat change aussi d'un compilateur à l'autre : il compare l'empreinte des sources de l'analyse, du décodage et des morceaux à celle notée dans `assets/partitions/SOURCES` à la dernière régénération.

## Journal de course et vérificateur

Une course solo est enregistrée dans un journal (`sim/replay.h`) : la configuration de la course, l'empreinte SHA-256 de la partition, et les commandes du joueur pas à pas, en plages identiques. Un journal pèse quelques dizaines de kilo-octets. Le jeu arrondit la direction au 1/127 avant chaque pas, comme le journal la garde, pour que la course rejouée soit exactement celle courue. Le décompte du score (`game/tally.h`) est commun au jeu et au vérificateur.

`build/verify course.swrp partition.bin` rejoue la course et écrit son résultat en JSON : temps, place, score et son détail. Le serveur du classement s'en sert pour recalculer chaque score envoyé.

`sim::kRulesVersion` désigne les règles de course. Tout changement qui modifie l'issue d'une course doit l'augmenter : le classement tient un tableau par version. Le test `replay` le rappelle, en rejouant `tests/data/neon.swrp` et en comparant le résultat à `tests/data/neon.verify.json`. Pour régénérer ces deux fichiers :

```sh
./build/soundwave --headless --track 0 --difficulty 2 --no-audio --replay-out tests/data/neon.swrp
./build/verify tests/data/neon.swrp assets/partitions/neon.bin > tests/data/neon.verify.json
```

`--replay-out` fait courir le jeu avec des commandes scriptées, comme un joueur, sans rendu.

`tools/determinism/check.sh` compile un essai pour x86 et pour ARM, lance la version ARM sous `qemu-aarch64-static`, et compare les empreintes de la piste et d'une course entre IA sur quatre morceaux, puis le score rejoué de `tests/data/neon.swrp`. Le job `determinism` de la CI le lance à chaque push.

```sh
ANDROID_NDK=~/Android/Sdk/ndk/27.2.12479018 tools/determinism/check.sh
```

## Analyse d'un morceau

`build/analyze` lit un fichier MP3, Ogg Vorbis, FLAC, WAV, M4A ou AAC et affiche ce que le jeu en tire : tempo, temps, attaques, sections.

```sh
./build/analyze assets/music/neon.ogg
./build/analyze morceau.wav --clicks clics.wav --image analyse.png
./build/analyze morceau.wav --image zoom.png --from 30 --to 50
```

`--clicks` écrit le morceau avec un clic sur chaque temps détecté, plus aigu sur le premier temps de la mesure. C'est le moyen de juger l'analyse à l'oreille. `--image` dessine, de haut en bas, les sections et les temps, le spectrogramme, les attaques dans les aigus, les médiums et les graves, puis la courbe d'énergie. `--beats` liste les temps.

## Captures et vidéos

Le mode sans fenêtre avance la course d'un pas fixe, donc deux exécutions produisent les mêmes images.

```sh
./build/soundwave --headless --frames 1 --time 14 --out out/capture.png
./build/soundwave --headless --frames 300 --size 1280x720 --out "out/frames/f_%04d.png"
ffmpeg -framerate 60 -i out/frames/f_%04d.png -c:v libx264 -pix_fmt yuv420p out/course.mp4
```

`--theme N` impose le thème de la course, de 0 à 10, quel que soit le morceau. C'est le moyen de filmer les thèmes 9 et 10, l'océan de nuit et la forêt de cristal, qui ne servent qu'aux morceaux du joueur :

```sh
./build/soundwave --headless --race --autopilot --track 1 --theme 9 --time 25 --frames 3 --out out/ocean.png
```

## Validation Vulkan

`tools/run.sh` lance le jeu avec les couches de validation. Si le système ne les fournit pas, le script utilise celles extraites dans `.cache/vk-layers/usr`, par exemple depuis le paquet `vulkan-validation-layers` de la distribution.

## Organisation du code

```
src/core      journalisation
src/gfx       Vulkan : périphérique, swapchain, pipelines, passes de rendu, interface 2D
src/music     décodage et analyse des morceaux : tempo, temps, attaques, sections
src/sim       circuits, vaisseaux, IA et simulation, sans dépendance au rendu
src/net       réseau local : découverte, salon, instantanés, prédiction
src/game      menus, course, commandes, caméra, son, interface
tools         lanceur avec validation, outil d'équilibrage, analyse d'un morceau
tests         tests de la simulation et du réseau
shaders       GLSL, compilé en SPIR-V et inclus dans le binaire
assets/fonts  police Orbitron, licence OFL
assets/music  musique des menus et des circuits, en Ogg Vorbis
android       projet Gradle pour Android
docs          documentation
```
