// Package replay lit l'en-tête d'un journal de course (voir src/sim/replay.h
// du jeu) : de quoi trouver la partition et classer la course. Le reste, et la
// validité du tout, c'est le vérificateur qui en juge.
package replay

import (
	"encoding/binary"
	"errors"
)

// Circuit des morceaux du joueur ; en dessous, un morceau livré.
const CustomTrack = 9

type Header struct {
	Rules      int
	Partition  [32]byte
	Track      int
	Difficulty int
	Racers     int
	Ship       int
}

var ErrInvalid = errors.New("journal invalide")

func Parse(b []byte) (Header, error) {
	var h Header
	if len(b) < 47 || string(b[:4]) != "SWRP" || binary.LittleEndian.Uint16(b[4:]) != 1 {
		return h, ErrInvalid
	}
	h.Rules = int(binary.LittleEndian.Uint16(b[6:]))
	copy(h.Partition[:], b[8:40])
	h.Track = int(int16(binary.LittleEndian.Uint16(b[40:])))
	h.Difficulty = int(b[42])
	h.Racers = int(b[45])
	local := int(b[46])
	at := 47 + 2*local
	if h.Track < 0 || h.Track > CustomTrack || h.Difficulty > 2 || local >= h.Racers || len(b) < at+2 {
		return h, ErrInvalid
	}
	h.Ship = int(b[at])
	return h, nil
}
