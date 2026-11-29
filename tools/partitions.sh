#!/bin/sh
# Partitions des morceaux livrés, calculées une fois et embarquées dans le jeu :
# l'analyse audio ne donne pas exactement le même résultat d'une plateforme à
# l'autre, et tous les joueurs doivent courir la même piste, condition pour
# comparer leurs scores.
#
#   tools/partitions.sh           régénère assets/partitions
#   tools/partitions.sh --check   échoue si elles ne sont plus à jour
#
# Il faut build/analyze, compilé sous Linux x86 : c'est la référence.
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
analyze=${ANALYZE:-$root/build/analyze}
out=$root/assets/partitions
check=false
[ "${1:-}" = --check ] && check=true

mkdir -p "$out"
status=0
for name in neon canyon station fonderie chaine fourneau fosse meduse leviathan; do
    if $check; then
        tmp=$(mktemp)
        "$analyze" "$root/assets/music/$name.ogg" --pack "$tmp" > /dev/null
        if ! cmp -s "$tmp" "$out/$name.bin"; then
            echo "$name : partition périmée, relancer tools/partitions.sh"
            status=1
        fi
        rm -f "$tmp"
    else
        "$analyze" "$root/assets/music/$name.ogg" --pack "$out/$name.bin" > /dev/null
        echo "$name : $(wc -c < "$out/$name.bin") octets"
    fi
done
exit $status
