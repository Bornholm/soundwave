// Package match compare les empreintes acoustiques Chromaprint des morceaux
// du joueur : un même morceau, quel que soit son encodage, n'a qu'une
// partition de référence et qu'un classement.
package match

import (
	"encoding/binary"
	"errors"
	"math/bits"
)

// Threshold : en dessous de cette part de bits différents, deux empreintes
// désignent le même morceau. Mesuré : au plus 0,05 pour un même morceau
// réencodé (MP3, AAC, Ogg, coupé, plus faible), au moins 0,39 pour deux
// morceaux différents.
const Threshold = 0.2

// Bornes d'une empreinte : environ 8 valeurs par seconde, sur les deux
// premières minutes d'un morceau d'au moins 30 secondes.
const (
	MinValues = 200
	MaxValues = 1200
)

// DurationTolerance : écart de durée, en secondes, au-delà duquel deux
// morceaux ne sont pas comparés.
const DurationTolerance = 7.0

var ErrInvalid = errors.New("empreinte invalide")

// Decode lit une empreinte : entiers de 32 bits, petit-boutistes.
func Decode(raw []byte) ([]uint32, error) {
	if len(raw)%4 != 0 || len(raw)/4 < MinValues || len(raw)/4 > MaxValues {
		return nil, ErrInvalid
	}
	out := make([]uint32, len(raw)/4)
	for i := range out {
		out[i] = binary.LittleEndian.Uint32(raw[4*i:])
	}
	return out, nil
}

// Distance est la part des bits qui diffèrent entre deux empreintes, au
// meilleur décalage (jusqu'à environ 10 s). 1 si elles ne se recouvrent pas
// assez. Même calcul que music::fingerprintDistance dans le jeu.
func Distance(a, b []uint32) float64 {
	const maxShift = 80
	const minOverlap = 100
	best := 1.0
	for shift := -maxShift; shift <= maxShift; shift++ {
		ia, ib := max(0, shift), max(0, -shift)
		if ia >= len(a) || ib >= len(b) {
			continue
		}
		n := min(len(a)-ia, len(b)-ib)
		if n < minOverlap {
			continue
		}
		diff := 0
		for i := 0; i < n; i++ {
			diff += bits.OnesCount32(a[ia+i] ^ b[ib+i])
		}
		best = min(best, float64(diff)/float64(32*n))
	}
	return best
}
