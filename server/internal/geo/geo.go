// Package geo range les pays (codes ISO 3166-1 alpha-2) par continent, pour
// les classements par pays et par continent.
package geo

import "strings"

// Codes des continents : Afrique, Antarctique, Asie, Europe, Amérique du
// Nord (Amérique centrale et Caraïbes comprises), Océanie, Amérique du Sud.
var continents = map[string]string{
	"AF": "AO BF BI BJ BW CD CF CG CI CM CV DJ DZ EG EH ER ET GA GH GM GN GQ GW KE KM LR LS LY MA MG ML MR MU MW MZ NA NE NG RE RW SC SD SH SL SN SO SS ST SZ TD TG TN TZ UG YT ZA ZM ZW",
	"AN": "AQ BV GS HM TF",
	"AS": "AE AF AM AZ BD BH BN BT CC CN CX GE HK ID IL IN IO IQ IR JO JP KG KH KP KR KW KZ LA LB LK MM MN MO MV MY NP OM PH PK PS QA SA SG SY TH TJ TL TM TR TW UZ VN YE",
	"EU": "AD AL AT AX BA BE BG BY CH CY CZ DE DK EE ES FI FO FR GB GG GI GR HR HU IE IM IS IT JE LI LT LU LV MC MD ME MK MT NL NO PL PT RO RS RU SE SI SJ SK SM UA VA XK",
	"NA": "AG AI AW BB BL BM BQ BS BZ CA CR CU CW DM DO GD GL GP GT HN HT JM KN KY LC MF MQ MS MX NI PA PM PR SV SX TC TT UM US VC VG VI",
	"OC": "AS AU CK FJ FM GU KI MH MP NC NF NR NU NZ PF PG PN PW SB TK TO TV VU WF WS",
	"SA": "AR BO BR CL CO EC FK GF GY PE PY SR UY VE",
}

var countryContinent = func() map[string]string {
	m := map[string]string{}
	for continent, list := range continents {
		for _, country := range strings.Fields(list) {
			m[country] = continent
		}
	}
	return m
}()

// Continent renvoie le continent d'un pays, ou "" pour un code inconnu.
func Continent(country string) string { return countryContinent[country] }

// ValidContinent dit si le code désigne un continent.
func ValidContinent(code string) bool {
	_, ok := continents[code]
	return ok
}
