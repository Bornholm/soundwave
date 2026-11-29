#!/usr/bin/env python3
# Génère src/game/countries.cpp : la liste des pays, nommés en français, en
# anglais et en espagnol, d'après la base iso-codes (LGPL-2.1) du système.
# Seuls les pays que le serveur du classement rattache à un continent sont
# gardés. Les noms sont ramenés au Latin-1, que couvre la police du jeu.
#
#   python3 tools/countries.py > src/game/countries.cpp
import gettext
import json
import re
import sys
import unicodedata

ISO = "/usr/share/iso-codes/json/iso_3166-1.json"
GEO = "server/internal/geo/geo.go"

def latin1(text):
    out = []
    for c in text:
        try:
            c.encode("latin-1")
            out.append(c)
        except UnicodeEncodeError:
            base = unicodedata.normalize("NFKD", c).encode("latin-1", "ignore").decode("latin-1")
            out.append(base)
    return "".join(out).replace("’", "'")

def sort_key(name):
    plain = unicodedata.normalize("NFKD", name).encode("ascii", "ignore").decode().lower()
    return plain

known = set(re.findall(r"\b[A-Z]{2}\b", open(GEO).read().split("var countryContinent")[0].split("continents = map[string]string{")[1]))
countries = json.load(open(ISO))["3166-1"]
tr = {lang: gettext.translation("iso_3166-1", "/usr/share/locale", [lang], fallback=True) for lang in ("fr", "es")}
rows = []
for c in countries:
    code = c["alpha_2"]
    if code not in known:
        continue
    msgid = c.get("common_name", c["name"])
    names = {"en": msgid, "fr": tr["fr"].gettext(msgid), "es": tr["es"].gettext(msgid)}
    if names["fr"] == msgid and "common_name" in c:
        names["fr"] = tr["fr"].gettext(c["name"])
    if names["es"] == msgid and "common_name" in c:
        names["es"] = tr["es"].gettext(c["name"])
    rows.append((code, {k: latin1(v) for k, v in names.items()}))
rows.sort(key=lambda r: r[0])

def utf8_literal(s):
    data = s.encode("utf-8")
    out = '"'
    for b in data:
        ch = chr(b)
        if 32 <= b < 127 and ch not in '"\\?':
            out += ch
        else:
            out += "\\%03o" % b
    return out + '"'

w = sys.stdout.write
w("// Généré par tools/countries.py d'après la base iso-codes (LGPL-2.1) : ne\n")
w("// pas modifier à la main.\n")
w('#include "game/countries.h"\n\nnamespace game {\n\n')
w("const Country kCountries[] = {\n")
for code, n in rows:
    w("    {\"%s\", %s, %s, %s},\n" % (code, utf8_literal(n["fr"]), utf8_literal(n["en"]), utf8_literal(n["es"])))
w("};\nconst int kCountryCount = %d;\n\n" % len(rows))
for lang, index in (("fr", 1), ("en", 2), ("es", 3)):
    order = sorted(range(len(rows)), key=lambda i: sort_key(rows[i][1][lang]))
    w("const short kCountryOrder%s[] = {%s};\n" % (lang.capitalize(), ", ".join(str(i) for i in order)))
w("\n} // namespace game\n")
