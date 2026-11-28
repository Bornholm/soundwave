#!/bin/sh
# Notes de version d'un tag, lues dans fastlane/notes/<tag>/<langue>.txt.
#
#   tools/release-notes.sh v0.13.0 check          vérifie les notes
#   tools/release-notes.sh v0.13.0 play <dossier>  fichiers « whatsnew-<langue> » du Play Store
#   tools/release-notes.sh v0.13.0 github          texte de la release GitHub, sur la sortie
#
# Le Play Store limite chaque note à 500 caractères.
set -eu
export LC_ALL=C.UTF-8

tag=$1
mode=$2
dir="$(dirname "$0")/../fastlane/notes/$tag"
locales="fr-FR en-US"

for locale in $locales; do
    file="$dir/$locale.txt"
    if [ ! -s "$file" ]; then
        echo "Notes de version absentes : $file" >&2
        exit 1
    fi
    length=$(tr -d '\n' < "$file" | wc -m)
    if [ "$length" -gt 500 ]; then
        echo "$file : $length caractères, le Play Store en accepte 500" >&2
        exit 1
    fi
done

case $mode in
check) ;;
play)
    mkdir -p "$3"
    for locale in $locales; do cp "$dir/$locale.txt" "$3/whatsnew-$locale"; done
    ;;
github)
    cat "$dir/fr-FR.txt"
    printf '\n---\n\n'
    cat "$dir/en-US.txt"
    ;;
*)
    echo "Mode inconnu : $mode" >&2
    exit 1
    ;;
esac
