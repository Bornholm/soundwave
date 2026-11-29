package store

import (
	"context"
	"crypto/sha256"
	"fmt"
	"os"
	"path/filepath"
	"time"
)

// Morceaux livrés avec le jeu, dans l'ordre de leurs circuits.
var BuiltinSongs = []struct{ File, Title string }{
	{"neon", "Néon City"}, {"canyon", "Canyon Solaire"}, {"station", "Station Orbitale"},
	{"fonderie", "Fonderie"}, {"chaine", "Chaîne de montage"}, {"fourneau", "Haut fourneau"},
	{"fosse", "La Fosse"}, {"meduse", "Méduses"}, {"leviathan", "Léviathan"},
}

// RegisterBuiltin enregistre les partitions des morceaux livrés, lues dans
// dir (assets/partitions du jeu). duration donne la durée de chacune.
func (s *Store) RegisterBuiltin(ctx context.Context, dir string, duration func([]byte) (float64, error), now time.Time) error {
	for i, b := range BuiltinSongs {
		data, err := os.ReadFile(filepath.Join(dir, b.File+".bin"))
		if err != nil {
			return fmt.Errorf("partition de %s : %w", b.File, err)
		}
		d, err := duration(data)
		if err != nil {
			return fmt.Errorf("partition de %s : %w", b.File, err)
		}
		sum := sha256.Sum256(data)
		track := i
		if err := s.AddSong(ctx, Song{Hash: sum[:], Builtin: &track, Title: b.Title, Duration: d}, data, nil, now); err != nil {
			return err
		}
	}
	return nil
}
