package match

import (
	"encoding/binary"
	"math/rand/v2"
	"testing"
)

func encode(v []uint32) []byte {
	out := make([]byte, 4*len(v))
	for i, x := range v {
		binary.LittleEndian.PutUint32(out[4*i:], x)
	}
	return out
}

func TestDistance(t *testing.T) {
	r := rand.New(rand.NewPCG(1, 2))
	song := make([]uint32, 960)
	for i := range song {
		song[i] = r.Uint32()
	}
	// Le même, décalé de 12 valeurs, avec 3 % de bits changés.
	same := append([]uint32(nil), song[12:]...)
	for i := range same {
		for b := 0; b < 32; b++ {
			if r.Float64() < 0.03 {
				same[i] ^= 1 << b
			}
		}
	}
	other := make([]uint32, 960)
	for i := range other {
		other[i] = r.Uint32()
	}
	if d := Distance(song, same); d > 0.05 {
		t.Errorf("même morceau décalé : %.3f", d)
	}
	if d := Distance(song, other); d < 0.4 {
		t.Errorf("morceaux différents : %.3f", d)
	}
	if d := Distance(song, song[:50]); d != 1 {
		t.Errorf("recouvrement trop court : %.3f", d)
	}
}

func TestDecode(t *testing.T) {
	v := make([]uint32, MinValues)
	v[3] = 0xdeadbeef
	got, err := Decode(encode(v))
	if err != nil || got[3] != 0xdeadbeef {
		t.Fatalf("lecture : %v %x", err, got[3])
	}
	for name, raw := range map[string][]byte{
		"trop courte": encode(v[:MinValues-1]),
		"trop longue": encode(make([]uint32, MaxValues+1)),
		"tronquée":    encode(v)[:4*MinValues-1],
	} {
		if _, err := Decode(raw); err == nil {
			t.Errorf("empreinte %s acceptée", name)
		}
	}
}
