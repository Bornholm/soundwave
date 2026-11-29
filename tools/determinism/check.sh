#!/bin/sh
# Vérifie que la simulation rend le même résultat au bit près sur x86 et sur
# ARM : compile l'essai pour les deux, lance la version ARM sous qemu, et
# compare les empreintes de la piste et de la course sur plusieurs morceaux.
#
#   ANDROID_NDK=/chemin/du/ndk tools/determinism/check.sh [dossier de travail]
#
# Il faut qemu-aarch64-static (paquet qemu-user-static).
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
work=${1:-$root/build-determinism}
ndk=${ANDROID_NDK:?Indiquer le NDK dans ANDROID_NDK}

cmake -S "$root/tools/determinism" -B "$work/x86" -G Ninja > /dev/null
cmake --build "$work/x86" > /dev/null
cmake -S "$root/tools/determinism" -B "$work/arm" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ndk/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=33 -DANDROID_STL=c++_static \
    -DCMAKE_EXE_LINKER_FLAGS=-static > /dev/null 2>&1
cmake --build "$work/arm" > /dev/null

status=0
for song in canyon neon fonderie meduse; do
    # L'analyse diffère d'une plateforme à l'autre : les deux partent de la
    # même partition, celle de x86, comme le feraient le jeu et le serveur.
    "$work/x86/determinism" "$root/assets/music/$song.ogg" - "$work/$song.bin" > /dev/null
    "$work/x86/determinism" x "$work/$song.bin" > "$work/$song.x86.txt"
    qemu-aarch64-static "$work/arm/determinism" x "$work/$song.bin" > "$work/$song.arm.txt"
    if cmp -s "$work/$song.x86.txt" "$work/$song.arm.txt"; then
        echo "$song : identique"
    else
        echo "$song : DIFFÉRENT"
        diff "$work/$song.x86.txt" "$work/$song.arm.txt" | head -20
        status=1
    fi
done
# Le décompte du score aussi : la course enregistrée des tests, rejouée par
# le vérificateur du classement sur les deux architectures.
replay=$root/tests/data/neon.swrp
partition=$root/assets/partitions/neon.bin
"$work/x86/verify" "$replay" "$partition" > "$work/verify.x86.txt"
qemu-aarch64-static "$work/arm/verify" "$replay" "$partition" > "$work/verify.arm.txt"
if cmp -s "$work/verify.x86.txt" "$work/verify.arm.txt"; then
    echo "score rejoué : identique"
else
    echo "score rejoué : DIFFÉRENT"
    cat "$work/verify.x86.txt" "$work/verify.arm.txt"
    status=1
fi
exit $status
