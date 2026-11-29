package geo

import "testing"

func TestContinent(t *testing.T) {
	for country, want := range map[string]string{"FR": "EU", "BE": "EU", "CA": "NA", "BR": "SA", "JP": "AS", "AU": "OC", "SN": "AF", "ZZ": ""} {
		if got := Continent(country); got != want {
			t.Errorf("Continent(%q) = %q, attendu %q", country, got, want)
		}
	}
	// Chaque pays n'apparaît que dans un continent.
	seen := map[string]bool{}
	total := 0
	for _, list := range continents {
		for _, c := range splitFields(list) {
			if seen[c] {
				t.Errorf("%s apparaît deux fois", c)
			}
			seen[c] = true
			total++
		}
	}
	if total < 240 {
		t.Errorf("%d pays seulement", total)
	}
}

func splitFields(s string) []string {
	var out []string
	for i := 0; i+2 <= len(s); i += 3 {
		out = append(out, s[i:i+2])
	}
	return out
}
