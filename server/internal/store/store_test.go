package store

import (
	"context"
	"database/sql"
	"path/filepath"
	"testing"
	"time"
)

// Une base créée avant la migration 002 la reçoit au démarrage suivant, et
// ses joueurs y gagnent un code de suppression.
func TestMigrateFromVersion1(t *testing.T) {
	ctx := context.Background()
	path := filepath.Join(t.TempDir(), "old.sqlite")
	db, err := sql.Open("sqlite3", "file:"+path)
	if err != nil {
		t.Fatal(err)
	}
	script, _ := migrations.ReadFile("migrations/001_init.sql")
	if _, err := db.Exec(string(script)); err != nil {
		t.Fatal(err)
	}
	db.Exec("PRAGMA user_version = 1")
	db.Exec("INSERT INTO players (google_sub, name, created_at) VALUES ('ancien', 'Ancien', 0)")
	db.Close()

	s, err := Open(ctx, path)
	if err != nil {
		t.Fatal(err)
	}
	defer s.Close()
	p, err := s.PlayerForSubject(ctx, "ancien", time.Now())
	if err != nil || p.Name != "Ancien" || len(p.DeletionCode) != 10 {
		t.Fatalf("joueur migré : %+v %v", p, err)
	}
	fresh, err := s.PlayerForSubject(ctx, "nouveau", time.Now())
	if err != nil || len(fresh.DeletionCode) != 10 {
		t.Fatalf("nouveau joueur : %+v %v", fresh, err)
	}
}
