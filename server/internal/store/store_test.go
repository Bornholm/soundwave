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

// La liste publique des morceaux du joueur : les plus courus d'abord, sans les
// morceaux livrés, ceux jamais courus, ni les pilotes suspendus.
func TestSongs(t *testing.T) {
	ctx := context.Background()
	s, err := Open(ctx, filepath.Join(t.TempDir(), "songs.sqlite"))
	if err != nil {
		t.Fatal(err)
	}
	defer s.Close()
	now := time.Now()
	exec := func(query string, args ...any) {
		t.Helper()
		if _, err := s.db.ExecContext(ctx, query, args...); err != nil {
			t.Fatal(err)
		}
	}
	for i, name := range []string{"A", "B", "C", "Suspendu"} {
		exec("INSERT INTO players (id, subject, name, deletion_code, banned, created_at) VALUES (?, ?, ?, 'X', ?, 0)", i+1, "s|"+name, name, name == "Suspendu")
	}
	builtin := 0
	songs := map[string]Song{
		"pulse":   {Hash: []byte("pulse"), Title: "Slipknot - Pulse of the Maggots", Duration: 259},
		"cent":    {Hash: []byte("cent"), Title: "Daft Punk - 100% Pulse", Duration: 200},
		"seul":    {Hash: []byte("seul"), Title: "Personne ne l'a couru", Duration: 180},
		"suspect": {Hash: []byte("suspect"), Title: "Couru par un suspendu", Duration: 180},
		"livre":   {Hash: []byte("livre"), Builtin: &builtin, Title: "Néon City", Duration: 120},
	}
	for _, song := range songs {
		if err := s.AddSong(ctx, song, []byte("p"), nil, now); err != nil {
			t.Fatal(err)
		}
	}
	run := func(player int, song string, ship int) {
		exec("INSERT INTO runs (player_id, song_hash, rules, difficulty, ship, score, time, rank, racers, detail, journal, created_at) VALUES (?, ?, 1, 2, ?, 100, 60, 1, 4, '{}', x'00', 0)",
			player, []byte(song), ship)
	}
	run(1, "pulse", 0)
	run(1, "pulse", 1) // même pilote, autre vaisseau : compté une fois
	run(2, "pulse", 0)
	run(3, "cent", 0)
	run(4, "suspect", 0)
	run(1, "livre", 0)

	got, total, err := s.Songs(ctx, "", SortPlayers, false, 10, 0)
	if err != nil {
		t.Fatal(err)
	}
	if total != 2 || len(got) != 2 || got[0].Title != songs["pulse"].Title || got[0].Players != 2 || got[1].Players != 1 {
		t.Errorf("liste : %d %+v", total, got)
	}
	if got, total, _ := s.Songs(ctx, "pulse", SortPlayers, false, 1, 1); total != 2 || len(got) != 1 || got[0].Title != songs["cent"].Title {
		t.Errorf("recherche paginée : %d %+v", total, got)
	}
	if got, total, _ := s.Songs(ctx, "100%", SortPlayers, false, 10, 0); total != 1 || got[0].Title != songs["cent"].Title {
		t.Errorf("recherche d'un %% : %d %+v", total, got)
	}
	if _, total, _ := s.Songs(ctx, "%", SortPlayers, false, 10, 0); total != 1 {
		t.Errorf("« %% » pris pour un joker : %d", total)
	}
	// Tris : par titre, par durée, et un tri inconnu retombe sur les pilotes.
	if got, _, _ := s.Songs(ctx, "", SortTitle, true, 10, 0); got[0].Title != songs["cent"].Title {
		t.Errorf("tri par titre : %+v", got)
	}
	if got, _, _ := s.Songs(ctx, "", SortDuration, false, 10, 0); got[0].Title != songs["pulse"].Title {
		t.Errorf("tri par durée : %+v", got)
	}
	if got, _, _ := s.Songs(ctx, "", SongSort("1; DROP TABLE songs"), true, 10, 0); len(got) != 2 {
		t.Errorf("tri inconnu : %+v", got)
	}
	// Statistiques de morceaux donnés, livrés compris ; un morceau jamais couru est absent.
	stats, err := s.SongStats(ctx, [][]byte{[]byte("pulse"), []byte("livre"), []byte("seul")})
	if err != nil || len(stats) != 2 {
		t.Fatalf("statistiques : %v %+v", err, stats)
	}
	for _, st := range stats {
		if (string(st.Hash) == "pulse" && st.Players != 2) || (string(st.Hash) == "livre" && st.Players != 1) {
			t.Errorf("statistiques : %+v", st)
		}
	}
}
