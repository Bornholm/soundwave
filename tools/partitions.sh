#!/bin/sh
# Partitions des morceaux livrés, calculées une fois et embarquées dans le jeu :
# l'analyse audio ne donne pas exactement le même résultat d'une plateforme à
# l'autre, ni d'un compilateur à l'autre, et tous les joueurs doivent courir la
# même piste, condition pour comparer leurs scores.
#
#   tools/partitions.sh           régénère assets/partitions
#   tools/partitions.sh --check   échoue si l'analyse a changé depuis
#
# Le contrôle ne refait pas l'analyse, dont le résultat dépend du compilateur :
# il compare l'empreinte des sources de l'analyse et du décodage à celle notée
# à la dernière régénération (assets/partitions/SOURCES).
#
# Il faut build/analyze, compilé sous Linux x86 : c'est la référence.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
analyze=${ANALYZE:-$root/build/analyze}
out=$root/assets/partitions
stamp=$out/SOURCES

sources() {
    cd "$root" && sha256sum src/music/analysis.h src/music/analysis.cpp src/music/decode.h src/music/decode.cpp \
        assets/music/neon.ogg assets/music/canyon.ogg assets/music/station.ogg assets/music/fonderie.ogg \
        assets/music/chaine.ogg assets/music/fourneau.ogg assets/music/fosse.ogg assets/music/meduse.ogg \
        assets/music/leviathan.ogg
}

if [ "${1:-}" = --check ]; then
    if sources | cmp -s - "$stamp"; then
        echo "partitions à jour"
        exit 0
    fi
    echo "L'analyse ou les morceaux ont changé depuis les partitions embarquées : relancer tools/partitions.sh"
    sources | diff "$stamp" - || true
    exit 1
fi

mkdir -p "$out"
for name in neon canyon station fonderie chaine fourneau fosse meduse leviathan; do
    "$analyze" "$root/assets/music/$name.ogg" --pack "$out/$name.bin" > /dev/null
    echo "$name : $(wc -c < "$out/$name.bin") octets"
done
sources > "$stamp"
