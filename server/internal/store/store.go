// Package store garde les joueurs, les morceaux et les courses dans SQLite.
package store

import (
	"context"
	"crypto/rand"
	"database/sql"
	"embed"
	"errors"
	"fmt"
	"math/big"
	"sort"
	"strings"
	"time"

	_ "github.com/ncruces/go-sqlite3/driver"
	_ "github.com/ncruces/go-sqlite3/embed"
)

//go:embed migrations/*.sql
var migrations embed.FS

var (
	ErrNotFound  = errors.New("introuvable")
	ErrNameTaken = errors.New("pseudo déjà pris")
)

type Store struct {
	db *sql.DB
}

// Open ouvre la base et applique les migrations qui manquent.
func Open(ctx context.Context, path string) (*Store, error) {
	dsn := "file:" + path + "?_pragma=busy_timeout(10000)&_pragma=journal_mode(wal)&_pragma=foreign_keys(1)&_pragma=synchronous(normal)"
	db, err := sql.Open("sqlite3", dsn)
	if err != nil {
		return nil, err
	}
	s := &Store{db: db}
	if err := s.migrate(ctx); err != nil {
		db.Close()
		return nil, err
	}
	return s, nil
}

func (s *Store) Close() error { return s.db.Close() }

func (s *Store) migrate(ctx context.Context) error {
	entries, err := migrations.ReadDir("migrations")
	if err != nil {
		return err
	}
	names := make([]string, 0, len(entries))
	for _, e := range entries {
		names = append(names, e.Name())
	}
	sort.Strings(names)
	var version int
	if err := s.db.QueryRowContext(ctx, "PRAGMA user_version").Scan(&version); err != nil {
		return err
	}
	for i := version; i < len(names); i++ {
		script, err := migrations.ReadFile("migrations/" + names[i])
		if err != nil {
			return err
		}
		tx, err := s.db.BeginTx(ctx, nil)
		if err != nil {
			return err
		}
		if _, err := tx.ExecContext(ctx, string(script)); err != nil {
			tx.Rollback()
			return fmt.Errorf("migration %s : %w", names[i], err)
		}
		if _, err := tx.ExecContext(ctx, fmt.Sprintf("PRAGMA user_version = %d", i+1)); err != nil {
			tx.Rollback()
			return err
		}
		if err := tx.Commit(); err != nil {
			return err
		}
	}
	return nil
}

// Player est un joueur, tel que le jeu le voit.
type Player struct {
	ID           int64  `json:"id"`
	Name         string `json:"name"`
	Country      string `json:"country"`
	Continent    string `json:"continent"`
	DeletionCode string `json:"deletionCode"`
	Banned       bool   `json:"-"`
}

const playerColumns = "id, name, country, continent, deletion_code, banned"

func scanPlayer(row interface{ Scan(...any) error }) (Player, error) {
	var p Player
	err := row.Scan(&p.ID, &p.Name, &p.Country, &p.Continent, &p.DeletionCode, &p.Banned)
	if errors.Is(err, sql.ErrNoRows) {
		return p, ErrNotFound
	}
	return p, err
}

// PlayerForSubject renvoie le joueur d'un compte Google, créé au besoin avec
// un pseudo provisoire.
func (s *Store) PlayerForSubject(ctx context.Context, subject string, now time.Time) (Player, error) {
	p, err := scanPlayer(s.db.QueryRowContext(ctx, "SELECT "+playerColumns+" FROM players WHERE subject = ?", subject))
	if !errors.Is(err, ErrNotFound) {
		return p, err
	}
	for attempt := 0; attempt < 10; attempt++ {
		n, _ := rand.Int(rand.Reader, big.NewInt(9000))
		name := fmt.Sprintf("Pilote%d", 1000+n.Int64())
		_, err := s.db.ExecContext(ctx, "INSERT INTO players (subject, name, deletion_code, created_at) VALUES (?, ?, ?, ?)", subject, name, newCode(), now.Unix())
		if err == nil {
			return scanPlayer(s.db.QueryRowContext(ctx, "SELECT "+playerColumns+" FROM players WHERE subject = ?", subject))
		}
		if !isUnique(err) {
			return Player{}, err
		}
	}
	return Player{}, errors.New("aucun pseudo provisoire libre")
}

func (s *Store) Player(ctx context.Context, id int64) (Player, error) {
	return scanPlayer(s.db.QueryRowContext(ctx, "SELECT "+playerColumns+" FROM players WHERE id = ?", id))
}

// UpdatePlayer change le pseudo et le pays d'un joueur.
func (s *Store) UpdatePlayer(ctx context.Context, id int64, name, country, continent string) error {
	_, err := s.db.ExecContext(ctx, "UPDATE players SET name = ?, country = ?, continent = ? WHERE id = ?", name, country, continent, id)
	if isUnique(err) {
		return ErrNameTaken
	}
	return err
}

// DeletePlayer efface un joueur, ses sessions et ses courses.
func (s *Store) DeletePlayer(ctx context.Context, id int64) error {
	_, err := s.db.ExecContext(ctx, "DELETE FROM players WHERE id = ?", id)
	return err
}

// DeletePlayerByCode efface le compte désigné par son pseudo et son code de
// suppression. ErrNotFound si l'un ou l'autre ne correspond pas.
func (s *Store) DeletePlayerByCode(ctx context.Context, name, code string) error {
	res, err := s.db.ExecContext(ctx, "DELETE FROM players WHERE name = ? AND deletion_code = ? AND deletion_code != ''", name, strings.ToUpper(code))
	return mustAffect(res, err)
}

// newCode tire un code de suppression de dix caractères, sans ceux qui se
// confondent à la lecture (0 et O, 1 et I).
func newCode() string {
	const alphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789"
	b := make([]byte, 10)
	for i := range b {
		n, _ := rand.Int(rand.Reader, big.NewInt(int64(len(alphabet))))
		b[i] = alphabet[n.Int64()]
	}
	return string(b)
}

func (s *Store) SetBanned(ctx context.Context, id int64, banned bool) error {
	res, err := s.db.ExecContext(ctx, "UPDATE players SET banned = ? WHERE id = ?", banned, id)
	return mustAffect(res, err)
}

func (s *Store) CreateSession(ctx context.Context, playerID int64, tokenHash []byte, expires time.Time) error {
	_, err := s.db.ExecContext(ctx, "INSERT INTO sessions (token_hash, player_id, expires_at) VALUES (?, ?, ?)", tokenHash, playerID, expires.Unix())
	return err
}

// PlayerForSession renvoie le joueur d'une session encore valable.
func (s *Store) PlayerForSession(ctx context.Context, tokenHash []byte, now time.Time) (Player, error) {
	return scanPlayer(s.db.QueryRowContext(ctx, "SELECT p.id, p.name, p.country, p.continent, p.deletion_code, p.banned FROM sessions s JOIN players p ON p.id = s.player_id WHERE s.token_hash = ? AND s.expires_at > ?", tokenHash, now.Unix()))
}

func (s *Store) PurgeSessions(ctx context.Context, now time.Time) error {
	_, err := s.db.ExecContext(ctx, "DELETE FROM sessions WHERE expires_at <= ?", now.Unix())
	return err
}

// Song est un morceau connu du serveur.
type Song struct {
	Hash        []byte  `json:"-"`
	Builtin     *int    `json:"builtin,omitempty"`
	Title       string  `json:"title"`
	Duration    float64 `json:"duration"`
	Fingerprint []byte  `json:"-"` // empreinte acoustique, morceaux du joueur seulement
}

func (s *Store) Song(ctx context.Context, hash []byte) (Song, error) {
	var song Song
	var builtin sql.NullInt64
	err := s.db.QueryRowContext(ctx, "SELECT hash, builtin, title, duration FROM songs WHERE hash = ?", hash).Scan(&song.Hash, &builtin, &song.Title, &song.Duration)
	if errors.Is(err, sql.ErrNoRows) {
		return song, ErrNotFound
	}
	if builtin.Valid {
		b := int(builtin.Int64)
		song.Builtin = &b
	}
	return song, err
}

func (s *Store) Partition(ctx context.Context, hash []byte) ([]byte, error) {
	var p []byte
	err := s.db.QueryRowContext(ctx, "SELECT partition FROM songs WHERE hash = ?", hash).Scan(&p)
	if errors.Is(err, sql.ErrNoRows) {
		return nil, ErrNotFound
	}
	return p, err
}

// AddSong enregistre un morceau, sans rien changer s'il est déjà connu.
func (s *Store) AddSong(ctx context.Context, song Song, partition []byte, createdBy *int64, now time.Time) error {
	_, err := s.db.ExecContext(ctx, "INSERT INTO songs (hash, builtin, title, duration, partition, fingerprint, created_by, created_at) VALUES (?, ?, ?, ?, ?, ?, ?, ?) ON CONFLICT (hash) DO NOTHING",
		song.Hash, song.Builtin, song.Title, song.Duration, partition, song.Fingerprint, createdBy, now.Unix())
	return err
}

// SongsNear renvoie les morceaux du joueur, avec leur empreinte, dont la durée
// est à moins de `tolerance` secondes de `duration`, les plus proches d'abord
// et au plus `limit` : le coût d'une reconnaissance reste borné.
func (s *Store) SongsNear(ctx context.Context, duration, tolerance float64, limit int) ([]Song, error) {
	rows, err := s.db.QueryContext(ctx, "SELECT hash, title, duration, fingerprint FROM songs WHERE fingerprint IS NOT NULL AND duration BETWEEN ? AND ? ORDER BY abs(duration - ?) LIMIT ?",
		duration-tolerance, duration+tolerance, duration, limit)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	var out []Song
	for rows.Next() {
		var song Song
		if err := rows.Scan(&song.Hash, &song.Title, &song.Duration, &song.Fingerprint); err != nil {
			return nil, err
		}
		out = append(out, song)
	}
	return out, rows.Err()
}

// SongSummary est un morceau du joueur dans la liste publique : ceux qui ont
// au moins une course classée.
type SongSummary struct {
	Hash     []byte  `json:"-"`
	Title    string  `json:"title"`
	Duration float64 `json:"duration"`
	Players  int     `json:"players"` // pilotes classés, joueurs suspendus exclus
	LastRun  int64   `json:"lastRun"` // date de la dernière course, en secondes Unix
}

// SongSort ordonne la liste publique.
type SongSort string

const (
	SortPlayers  SongSort = "players"
	SortTitle    SongSort = "title"
	SortDuration SongSort = "duration"
	SortRecent   SongSort = "recent"
)

// songOrder rend la clause ORDER BY d'un tri, choisie dans une liste fermée.
// Les ex aequo se départagent toujours de la même façon, pour une pagination
// stable.
func songOrder(sort SongSort, ascending bool) string {
	column := map[SongSort]string{
		SortPlayers:  "players",
		SortTitle:    "s.title COLLATE NOCASE",
		SortDuration: "s.duration",
		SortRecent:   "last_run",
	}[sort]
	if column == "" {
		column = "players"
	}
	direction := " DESC"
	if ascending {
		direction = " ASC"
	}
	return column + direction + ", players DESC, s.title COLLATE NOCASE, s.hash"
}

// Songs liste les morceaux du joueur courus au moins une fois. `search`
// filtre sur le titre, sans tenir compte de la casse des lettres sans accent.
func (s *Store) Songs(ctx context.Context, search string, sort SongSort, ascending bool, limit, offset int) ([]SongSummary, int, error) {
	pattern := "%" + strings.NewReplacer(`\`, `\\`, "%", `\%`, "_", `\_`).Replace(search) + "%"
	const from = ` FROM songs s JOIN runs r ON r.song_hash = s.hash JOIN players p ON p.id = r.player_id
		WHERE s.builtin IS NULL AND p.banned = 0 AND s.title LIKE ? ESCAPE '\'`
	// Total et page lus ensemble : ils concordent toujours.
	tx, err := s.db.BeginTx(ctx, &sql.TxOptions{ReadOnly: true})
	if err != nil {
		return nil, 0, err
	}
	defer tx.Rollback()
	var total int
	if err := tx.QueryRowContext(ctx, "SELECT COUNT(DISTINCT s.hash)"+from, pattern).Scan(&total); err != nil {
		return nil, 0, err
	}
	rows, err := tx.QueryContext(ctx, "SELECT s.hash, s.title, s.duration, COUNT(DISTINCT r.player_id) AS players, MAX(r.created_at) AS last_run"+from+
		" GROUP BY s.hash ORDER BY "+songOrder(sort, ascending)+" LIMIT ? OFFSET ?", pattern, limit, offset)
	if err != nil {
		return nil, 0, err
	}
	defer rows.Close()
	out := []SongSummary{}
	for rows.Next() {
		var song SongSummary
		if err := rows.Scan(&song.Hash, &song.Title, &song.Duration, &song.Players, &song.LastRun); err != nil {
			return nil, 0, err
		}
		out = append(out, song)
	}
	return out, total, rows.Err()
}

// SongStats rend, pour des morceaux donnés, le nombre de pilotes classés et
// la date de la dernière course. Un morceau jamais couru est absent.
func (s *Store) SongStats(ctx context.Context, hashes [][]byte) ([]SongSummary, error) {
	if len(hashes) == 0 {
		return []SongSummary{}, nil
	}
	args := make([]any, len(hashes))
	for i, h := range hashes {
		args[i] = h
	}
	rows, err := s.db.QueryContext(ctx, "SELECT r.song_hash, COUNT(DISTINCT r.player_id), MAX(r.created_at) FROM runs r JOIN players p ON p.id = r.player_id"+
		" WHERE p.banned = 0 AND r.song_hash IN (?"+strings.Repeat(", ?", len(hashes)-1)+") GROUP BY r.song_hash", args...)
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := []SongSummary{}
	for rows.Next() {
		var song SongSummary
		if err := rows.Scan(&song.Hash, &song.Players, &song.LastRun); err != nil {
			return nil, err
		}
		out = append(out, song)
	}
	return out, rows.Err()
}

// RenameSong change le titre d'un morceau du joueur (modération).
func (s *Store) RenameSong(ctx context.Context, hash []byte, title string) error {
	res, err := s.db.ExecContext(ctx, "UPDATE songs SET title = ? WHERE hash = ? AND builtin IS NULL", title, hash)
	return mustAffect(res, err)
}

// DeleteSong retire un morceau du joueur et ses courses (modération).
func (s *Store) DeleteSong(ctx context.Context, hash []byte) error {
	tx, err := s.db.BeginTx(ctx, nil)
	if err != nil {
		return err
	}
	defer tx.Rollback()
	if _, err := tx.ExecContext(ctx, "DELETE FROM runs WHERE song_hash = ? AND EXISTS (SELECT 1 FROM songs WHERE hash = ? AND builtin IS NULL)", hash, hash); err != nil {
		return err
	}
	res, err := tx.ExecContext(ctx, "DELETE FROM songs WHERE hash = ? AND builtin IS NULL", hash)
	if err := mustAffect(res, err); err != nil {
		return err
	}
	return tx.Commit()
}

// Run est une course vérifiée.
type Run struct {
	PlayerID   int64
	SongHash   []byte
	Rules      int
	Difficulty int
	Ship       int
	Score      int
	Time       float64
	Rank       int
	Racers     int
	Detail     string
	Journal    []byte
	Platform   string
	Version    string
}

// SubmitRun garde la course si elle bat la meilleure du joueur pour ce
// classement : meilleur score, ou même score en moins de temps.
func (s *Store) SubmitRun(ctx context.Context, r Run, now time.Time) (bool, error) {
	res, err := s.db.ExecContext(ctx, `INSERT INTO runs (player_id, song_hash, rules, difficulty, ship, score, time, rank, racers, detail, journal, platform, version, created_at)
VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
ON CONFLICT (player_id, song_hash, rules, difficulty, ship) DO UPDATE SET
    score = excluded.score, time = excluded.time, rank = excluded.rank, racers = excluded.racers,
    detail = excluded.detail, journal = excluded.journal, platform = excluded.platform,
    version = excluded.version, created_at = excluded.created_at
WHERE excluded.score > runs.score OR (excluded.score = runs.score AND excluded.time < runs.time)`,
		r.PlayerID, r.SongHash, r.Rules, r.Difficulty, r.Ship, r.Score, r.Time, r.Rank, r.Racers, r.Detail, r.Journal, r.Platform, r.Version, now.Unix())
	if err != nil {
		return false, err
	}
	n, err := res.RowsAffected()
	return n > 0, err
}

func (s *Store) DeleteRun(ctx context.Context, id int64) error {
	res, err := s.db.ExecContext(ctx, "DELETE FROM runs WHERE id = ?", id)
	return mustAffect(res, err)
}

// BoardQuery choisit un classement. Ship à -1 : tous vaisseaux confondus,
// chaque joueur avec sa meilleure course. Country ou Continent restreignent
// aux joueurs qui l'ont déclaré.
type BoardQuery struct {
	SongHash   []byte
	Rules      int
	Difficulty int
	Ship       int
	Country    string
	Continent  string
	Limit      int
	Offset     int
}

type Entry struct {
	Position int     `json:"position"`
	RunID    int64   `json:"run"`
	PlayerID int64   `json:"player"`
	Name     string  `json:"name"`
	Country  string  `json:"country"`
	Ship     int     `json:"ship"`
	Score    int     `json:"score"`
	Time     float64 `json:"time"`
	Date     int64   `json:"date"`
}

func (q BoardQuery) ranked() (string, []any) {
	where := []string{"r.song_hash = ?", "r.rules = ?", "r.difficulty = ?", "p.banned = 0"}
	args := []any{q.SongHash, q.Rules, q.Difficulty}
	if q.Ship >= 0 {
		where = append(where, "r.ship = ?")
		args = append(args, q.Ship)
	}
	if q.Country != "" {
		where = append(where, "p.country = ?")
		args = append(args, q.Country)
	} else if q.Continent != "" {
		where = append(where, "p.continent = ?")
		args = append(args, q.Continent)
	}
	query := `WITH best AS (
    SELECT r.id, r.player_id, p.name, p.country, r.ship, r.score, r.time, r.created_at,
        ROW_NUMBER() OVER (PARTITION BY r.player_id ORDER BY r.score DESC, r.time ASC, r.created_at ASC) AS n
    FROM runs r JOIN players p ON p.id = r.player_id
    WHERE ` + strings.Join(where, " AND ") + `
), ranked AS (
    SELECT *, ROW_NUMBER() OVER (ORDER BY score DESC, time ASC, created_at ASC) AS position FROM best WHERE n = 1
)
SELECT position, id, player_id, name, country, ship, score, time, created_at FROM ranked`
	return query, args
}

func scanEntries(rows *sql.Rows) ([]Entry, error) {
	defer rows.Close()
	entries := []Entry{}
	for rows.Next() {
		var e Entry
		if err := rows.Scan(&e.Position, &e.RunID, &e.PlayerID, &e.Name, &e.Country, &e.Ship, &e.Score, &e.Time, &e.Date); err != nil {
			return nil, err
		}
		entries = append(entries, e)
	}
	return entries, rows.Err()
}

// Board renvoie une page d'un classement et, si playerID n'est pas nul, la
// ligne de ce joueur, d'une seule requête.
func (s *Store) Board(ctx context.Context, q BoardQuery, playerID int64) ([]Entry, *Entry, int, error) {
	query, args := q.ranked()
	// Page, place du joueur et nombre de pilotes lus ensemble : ils concordent.
	tx, err := s.db.BeginTx(ctx, &sql.TxOptions{ReadOnly: true})
	if err != nil {
		return nil, nil, 0, err
	}
	defer tx.Rollback()
	var total int
	if err := tx.QueryRowContext(ctx, "SELECT COUNT(*) FROM ("+query+")", args...).Scan(&total); err != nil {
		return nil, nil, 0, err
	}
	rows, err := tx.QueryContext(ctx, query+" WHERE (position > ? AND position <= ?) OR player_id = ? ORDER BY position",
		append(args, q.Offset, q.Offset+q.Limit, playerID)...)
	if err != nil {
		return nil, nil, 0, err
	}
	all, err := scanEntries(rows)
	if err != nil {
		return nil, nil, 0, err
	}
	page := []Entry{}
	var me *Entry
	for i := range all {
		if playerID != 0 && all[i].PlayerID == playerID {
			e := all[i]
			me = &e
		}
		if all[i].Position > q.Offset && all[i].Position <= q.Offset+q.Limit {
			page = append(page, all[i])
		}
	}
	return page, me, total, nil
}

// BoardEntry renvoie la place d'un joueur dans un classement.
func (s *Store) BoardEntry(ctx context.Context, q BoardQuery, playerID int64) (Entry, error) {
	query, args := q.ranked()
	rows, err := s.db.QueryContext(ctx, query+" WHERE player_id = ?", append(args, playerID)...)
	if err != nil {
		return Entry{}, err
	}
	entries, err := scanEntries(rows)
	if err != nil {
		return Entry{}, err
	}
	if len(entries) == 0 {
		return Entry{}, ErrNotFound
	}
	return entries[0], nil
}

// DeletionRequest est une demande de suppression faite sans code, à traiter
// à la main après vérification auprès du demandeur.
type DeletionRequest struct {
	ID      int64  `json:"id"`
	Name    string `json:"name"`
	Contact string `json:"contact"`
	Date    int64  `json:"date"`
}

func (s *Store) DeletionRequests(ctx context.Context) ([]DeletionRequest, error) {
	rows, err := s.db.QueryContext(ctx, "SELECT id, name, contact, created_at FROM deletion_requests ORDER BY created_at")
	if err != nil {
		return nil, err
	}
	defer rows.Close()
	out := []DeletionRequest{}
	for rows.Next() {
		var d DeletionRequest
		if err := rows.Scan(&d.ID, &d.Name, &d.Contact, &d.Date); err != nil {
			return nil, err
		}
		out = append(out, d)
	}
	return out, rows.Err()
}

func (s *Store) DeleteDeletionRequest(ctx context.Context, id int64) error {
	res, err := s.db.ExecContext(ctx, "DELETE FROM deletion_requests WHERE id = ?", id)
	return mustAffect(res, err)
}

func (s *Store) AddDeletionRequest(ctx context.Context, name, contact string, now time.Time) error {
	_, err := s.db.ExecContext(ctx, "INSERT INTO deletion_requests (name, contact, created_at) VALUES (?, ?, ?)", name, contact, now.Unix())
	return err
}

func isUnique(err error) bool {
	return err != nil && strings.Contains(err.Error(), "UNIQUE constraint failed")
}

func mustAffect(res sql.Result, err error) error {
	if err != nil {
		return err
	}
	if n, err := res.RowsAffected(); err != nil {
		return err
	} else if n == 0 {
		return ErrNotFound
	}
	return nil
}
