// Package api sert l'API du classement en ligne.
package api

import (
	"context"
	"crypto/rand"
	"crypto/sha256"
	"crypto/subtle"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"log/slog"
	"net/http"
	"net/netip"
	"net/url"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"

	"github.com/bornholm/soundwave/server/internal/auth"
	"github.com/bornholm/soundwave/server/internal/geo"
	"github.com/bornholm/soundwave/server/internal/match"
	"github.com/bornholm/soundwave/server/internal/replay"
	"github.com/bornholm/soundwave/server/internal/store"
	"github.com/bornholm/soundwave/server/internal/verify"
)

// CurrentRules suit sim::kRulesVersion du jeu (src/sim/replay.h) : les
// classements demandés sans « rules » sont ceux des règles actuelles.
const CurrentRules = 2

const (
	sessionLifetime = 180 * 24 * time.Hour
	maxJournal      = 512 << 10
	maxPartition    = 4 << 20
	maxBoardPage    = 100
)

// Replayer rejoue une course et contrôle une partition : le vérificateur C++.
type Replayer interface {
	Replay(ctx context.Context, journal, partition []byte) (verify.Result, error)
	Partition(ctx context.Context, partition []byte) (verify.PartitionInfo, error)
}

type Server struct {
	Store    *store.Store
	Auth     auth.Verifier
	Replayer Replayer
	// Échange des codes des versions de bureau ; nil si non configuré.
	Exchanger auth.CodeExchanger
	// Ce que le jeu doit savoir pour lancer une connexion.
	Identity   IdentityConfig
	AdminToken string
	Now        func() time.Time
	// Proxys dont l'en-tête X-Forwarded-For est cru.
	TrustedProxies []netip.Prefix

	limits limiter
	// Sérialise la reconnaissance et l'ajout des morceaux du joueur : deux
	// joueurs qui envoient en même temps le même morceau inconnu ne créent
	// pas deux références.
	songMu sync.Mutex
}

func (s *Server) now() time.Time {
	if s.Now != nil {
		return s.Now()
	}
	return time.Now()
}

func (s *Server) Handler() http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, r *http.Request) { w.Write([]byte("ok")) })
	mux.HandleFunc("GET /v1/auth/config", s.authConfig)
	mux.HandleFunc("POST /v1/auth/token", s.authToken)
	mux.HandleFunc("POST /v1/auth/code", s.authCode)
	mux.HandleFunc("GET /v1/me", s.withPlayer(s.getMe))
	mux.HandleFunc("PATCH /v1/me", s.withPlayer(s.patchMe))
	mux.HandleFunc("DELETE /v1/me", s.withPlayer(s.deleteMe))
	mux.HandleFunc("GET /v1/songs", s.listSongs)
	mux.HandleFunc("POST /v1/songs/stats", s.songStats)
	mux.HandleFunc("GET /v1/songs/{hash}", s.getSong)
	mux.HandleFunc("GET /v1/songs/{hash}/partition", s.getPartition)
	mux.HandleFunc("PUT /v1/songs/{hash}/partition", s.withPlayer(s.putPartition))
	mux.HandleFunc("POST /v1/songs/match", s.withPlayer(s.matchSong))
	mux.HandleFunc("POST /v1/runs", s.withPlayer(s.postRun))
	mux.HandleFunc("GET /v1/boards/{hash}", s.getBoard)
	mux.HandleFunc("DELETE /v1/admin/runs/{id}", s.withAdmin(s.adminDeleteRun))
	mux.HandleFunc("PATCH /v1/admin/songs/{hash}", s.withAdmin(s.adminRenameSong))
	mux.HandleFunc("DELETE /v1/admin/songs/{hash}", s.withAdmin(s.adminDeleteSong))
	mux.HandleFunc("POST /v1/admin/players/{id}/ban", s.withAdmin(s.adminBan))
	mux.HandleFunc("DELETE /v1/admin/players/{id}", s.withAdmin(s.adminDeletePlayer))
	mux.HandleFunc("GET /v1/admin/deletion-requests", s.withAdmin(s.adminDeletionRequests))
	mux.HandleFunc("DELETE /v1/admin/deletion-requests/{id}", s.withAdmin(s.adminCloseDeletionRequest))
	mux.HandleFunc("GET /compte/suppression", s.deletionPage)
	mux.HandleFunc("POST /compte/suppression", s.deletionRequest)
	return mux
}

// --- Réponses

type apiError struct {
	Error string `json:"error"`
	Code  string `json:"code"`
}

func writeJSON(w http.ResponseWriter, status int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	json.NewEncoder(w).Encode(v)
}

func fail(w http.ResponseWriter, status int, code, message string) {
	writeJSON(w, status, apiError{Error: message, Code: code})
}

func internal(w http.ResponseWriter, r *http.Request, err error) {
	slog.ErrorContext(r.Context(), "erreur interne", slog.String("path", r.URL.Path), slog.Any("error", err))
	fail(w, http.StatusInternalServerError, "internal", "erreur interne")
}

// --- Authentification

// IdentityConfig décrit le fournisseur d'identité au jeu. Rien n'y est
// secret : le jeu n'a ainsi besoin que de l'adresse du serveur.
type IdentityConfig struct {
	Provider        Discoverer
	Name            string
	Scope           string
	DesktopClientID string // vide : pas de connexion depuis Windows et Linux
	AndroidClientID string // client « Web » que demande le Credential Manager de Google ; vide sinon
}

// Discoverer donne la configuration publique du fournisseur.
type Discoverer interface {
	Discover(ctx context.Context) (auth.Discovery, error)
}

// authConfig dit au jeu comment se connecter : la page de connexion et
// l'identifiant du client de bureau, et pour Android, le client que demande
// le Credential Manager de Google.
func (s *Server) authConfig(w http.ResponseWriter, r *http.Request) {
	c := s.Identity
	response := map[string]any{"name": c.Name}
	if c.DesktopClientID != "" && c.Provider != nil {
		d, err := c.Provider.Discover(r.Context())
		if err != nil {
			slog.WarnContext(r.Context(), "configuration du fournisseur indisponible", slog.Any("error", err))
			fail(w, http.StatusBadGateway, "provider_unavailable", "fournisseur d'identité injoignable")
			return
		}
		response["desktop"] = map[string]string{"authorizationEndpoint": d.AuthorizationEndpoint, "clientId": c.DesktopClientID, "scope": c.Scope}
	}
	if c.AndroidClientID != "" {
		response["android"] = map[string]string{"serverClientId": c.AndroidClientID}
	}
	writeJSON(w, http.StatusOK, response)
}

func (s *Server) authToken(w http.ResponseWriter, r *http.Request) {
	if !s.limits.allow("auth:"+s.clientIP(r), 20, time.Minute, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop de tentatives")
		return
	}
	var body struct {
		IDToken string `json:"idToken"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 16<<10)).Decode(&body); err != nil || body.IDToken == "" {
		fail(w, http.StatusBadRequest, "bad_request", "jeton attendu")
		return
	}
	s.openSession(w, r, body.IDToken)
}

// authCode reçoit le code d'autorisation obtenu par une version de bureau,
// l'échange auprès du fournisseur avec le secret du client, qui ne quitte
// jamais le serveur, puis ouvre la session comme avec un jeton.
func (s *Server) authCode(w http.ResponseWriter, r *http.Request) {
	if !s.limits.allow("auth:"+s.clientIP(r), 20, time.Minute, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop de tentatives")
		return
	}
	if s.Exchanger == nil {
		fail(w, http.StatusNotImplemented, "unavailable", "connexion de bureau non configurée")
		return
	}
	var body struct {
		Code        string `json:"code"`
		Verifier    string `json:"verifier"`
		RedirectURI string `json:"redirectUri"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 16<<10)).Decode(&body); err != nil || body.Code == "" || len(body.Verifier) < 43 || len(body.Verifier) > 128 {
		fail(w, http.StatusBadRequest, "bad_request", "code et vérificateur attendus")
		return
	}
	// Le jeu reçoit le code sur un port local : rien d'autre n'est accepté.
	redirect, err := url.Parse(body.RedirectURI)
	if err != nil || redirect.Scheme != "http" || redirect.Hostname() != "127.0.0.1" || redirect.Port() == "" || (redirect.Path != "" && redirect.Path != "/") {
		fail(w, http.StatusBadRequest, "bad_redirect", "adresse de retour invalide")
		return
	}
	idToken, err := s.Exchanger.Exchange(r.Context(), body.Code, body.Verifier, body.RedirectURI)
	if errors.Is(err, auth.ErrInvalidCode) {
		fail(w, http.StatusUnauthorized, "invalid_code", "code d'autorisation refusé")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	s.openSession(w, r, idToken)
}

// openSession vérifie un jeton d'identité et ouvre une session de jeu.
func (s *Server) openSession(w http.ResponseWriter, r *http.Request, idToken string) {
	identity, err := s.Auth.Verify(r.Context(), idToken)
	if err != nil {
		if errors.Is(err, auth.ErrInvalidToken) {
			fail(w, http.StatusUnauthorized, "invalid_token", "jeton d'identité refusé")
			return
		}
		internal(w, r, err)
		return
	}
	player, err := s.Store.PlayerForSubject(r.Context(), identity.Subject, s.now())
	if err != nil {
		internal(w, r, err)
		return
	}
	if player.Banned {
		fail(w, http.StatusForbidden, "banned", "compte suspendu")
		return
	}
	raw := make([]byte, 32)
	if _, err := rand.Read(raw); err != nil {
		internal(w, r, err)
		return
	}
	token := base64.RawURLEncoding.EncodeToString(raw)
	expires := s.now().Add(sessionLifetime)
	if err := s.Store.CreateSession(r.Context(), player.ID, hashToken(token), expires); err != nil {
		internal(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, map[string]any{"token": token, "expires": expires.Unix(), "player": player})
}

func hashToken(token string) []byte {
	sum := sha256.Sum256([]byte(token))
	return sum[:]
}

// sessionPlayer renvoie le joueur de la session. ok est faux sans session
// valable ; err signale une panne, qui ne doit pas passer pour une déconnexion.
func (s *Server) sessionPlayer(r *http.Request) (store.Player, bool, error) {
	token, ok := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
	if !ok || token == "" {
		return store.Player{}, false, nil
	}
	p, err := s.Store.PlayerForSession(r.Context(), hashToken(token), s.now())
	if errors.Is(err, store.ErrNotFound) {
		return store.Player{}, false, nil
	} else if err != nil {
		return store.Player{}, false, err
	}
	return p, !p.Banned, nil
}

func (s *Server) withPlayer(next func(http.ResponseWriter, *http.Request, store.Player)) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		p, ok, err := s.sessionPlayer(r)
		if err != nil {
			internal(w, r, err)
			return
		}
		if !ok {
			fail(w, http.StatusUnauthorized, "unauthorized", "connexion requise")
			return
		}
		next(w, r, p)
	}
}

func (s *Server) withAdmin(next http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		token, _ := strings.CutPrefix(r.Header.Get("Authorization"), "Bearer ")
		if s.AdminToken == "" || subtle.ConstantTimeCompare([]byte(token), []byte(s.AdminToken)) != 1 {
			fail(w, http.StatusUnauthorized, "unauthorized", "réservé à l'administration")
			return
		}
		next(w, r)
	}
}

// --- Profil

func (s *Server) getMe(w http.ResponseWriter, r *http.Request, p store.Player) {
	writeJSON(w, http.StatusOK, p)
}

func (s *Server) patchMe(w http.ResponseWriter, r *http.Request, p store.Player) {
	var body struct {
		Name    *string `json:"name"`
		Country *string `json:"country"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 4<<10)).Decode(&body); err != nil {
		fail(w, http.StatusBadRequest, "bad_request", "requête illisible")
		return
	}
	if body.Name != nil {
		name, ok := cleanName(*body.Name)
		if !ok {
			fail(w, http.StatusBadRequest, "invalid_name", "pseudo de 3 à 16 caractères : lettres, chiffres, espace, - _ .")
			return
		}
		p.Name = name
	}
	if body.Country != nil {
		country := strings.ToUpper(strings.TrimSpace(*body.Country))
		if country != "" && geo.Continent(country) == "" {
			fail(w, http.StatusBadRequest, "invalid_country", "code pays ISO inconnu")
			return
		}
		p.Country, p.Continent = country, geo.Continent(country)
	}
	if err := s.Store.UpdatePlayer(r.Context(), p.ID, p.Name, p.Country, p.Continent); err != nil {
		if errors.Is(err, store.ErrNameTaken) {
			fail(w, http.StatusConflict, "name_taken", "pseudo déjà pris")
			return
		}
		internal(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, p)
}

func (s *Server) deleteMe(w http.ResponseWriter, r *http.Request, p store.Player) {
	if err := s.Store.DeletePlayer(r.Context(), p.ID); err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

// cleanName accepte de 3 à 16 caractères que la police du jeu sait afficher :
// lettres et chiffres du Latin-1, espace, tiret, souligné et point.
func cleanName(raw string) (string, bool) {
	name := strings.Join(strings.Fields(raw), " ")
	n := utf8.RuneCountInString(name)
	if n < 3 || n > 16 {
		return "", false
	}
	for _, c := range name {
		ok := c <= 0xFF && (unicode.IsLetter(c) || unicode.IsDigit(c) || c == ' ' || c == '-' || c == '_' || c == '.')
		if !ok {
			return "", false
		}
	}
	return name, true
}

// --- Morceaux

func parseHash(r *http.Request) ([]byte, bool) {
	h, err := hex.DecodeString(r.PathValue("hash"))
	return h, err == nil && len(h) == 32
}

// listSongs liste les morceaux du joueur courus au moins une fois : ?q= filtre
// sur le titre, ?sort= (players, title, duration, recent) et ?order= (asc,
// desc) les ordonnent, les plus courus d'abord par défaut, ?limit= (20 au
// plus) et ?offset= découpent la liste. Les morceaux livrés n'y sont pas, le
// jeu les connaît.
func (s *Server) listSongs(w http.ResponseWriter, r *http.Request) {
	// Deux agrégations sur les courses à chaque appel : limité par adresse.
	if !s.limits.allow("songs:"+s.clientIP(r), 120, time.Minute, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop de demandes")
		return
	}
	v := r.URL.Query()
	search := strings.TrimSpace(v.Get("q"))
	if utf8.RuneCountInString(search) > 80 {
		search = string([]rune(search)[:80])
	}
	limit := min(max(atoi(v.Get("limit"), 10), 1), 20)
	offset := min(max(atoi(v.Get("offset"), 0), 0), 10000)
	sort := store.SongSort(v.Get("sort"))
	ascending := v.Get("order") == "asc"
	songs, total, err := s.Store.Songs(r.Context(), search, sort, ascending, limit, offset)
	if err != nil {
		internal(w, r, err)
		return
	}
	type item struct {
		Hash string `json:"hash"`
		store.SongSummary
	}
	out := make([]item, 0, len(songs))
	for _, song := range songs {
		out = append(out, item{Hash: hex.EncodeToString(song.Hash), SongSummary: song})
	}
	writeJSON(w, http.StatusOK, map[string]any{"songs": out, "total": total})
}

// songStats rend le nombre de pilotes et la date de la dernière course de
// morceaux donnés, 200 au plus : {"hashes": ["..."]}. Le jeu s'en sert pour
// trier les morceaux livrés et les siens.
func (s *Server) songStats(w http.ResponseWriter, r *http.Request) {
	if !s.limits.allow("songs:"+s.clientIP(r), 120, time.Minute, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop de demandes")
		return
	}
	var body struct {
		Hashes []string `json:"hashes"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 64<<10)).Decode(&body); err != nil || len(body.Hashes) > 200 {
		fail(w, http.StatusBadRequest, "bad_request", "corps invalide")
		return
	}
	hashes := make([][]byte, 0, len(body.Hashes))
	for _, h := range body.Hashes {
		raw, err := hex.DecodeString(h)
		if err != nil || len(raw) != 32 {
			fail(w, http.StatusBadRequest, "bad_hash", "empreinte invalide")
			return
		}
		hashes = append(hashes, raw)
	}
	stats, err := s.Store.SongStats(r.Context(), hashes)
	if err != nil {
		internal(w, r, err)
		return
	}
	type item struct {
		Hash    string `json:"hash"`
		Players int    `json:"players"`
		LastRun int64  `json:"lastRun"`
	}
	out := make([]item, 0, len(stats))
	for _, st := range stats {
		out = append(out, item{Hash: hex.EncodeToString(st.Hash), Players: st.Players, LastRun: st.LastRun})
	}
	writeJSON(w, http.StatusOK, map[string]any{"stats": out})
}

func (s *Server) getSong(w http.ResponseWriter, r *http.Request) {
	hash, ok := parseHash(r)
	if !ok {
		fail(w, http.StatusBadRequest, "bad_hash", "empreinte invalide")
		return
	}
	song, err := s.Store.Song(r.Context(), hash)
	if errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "unknown_song", "morceau inconnu")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, song)
}

func (s *Server) getPartition(w http.ResponseWriter, r *http.Request) {
	hash, ok := parseHash(r)
	if !ok {
		fail(w, http.StatusBadRequest, "bad_hash", "empreinte invalide")
		return
	}
	p, err := s.Store.Partition(r.Context(), hash)
	if errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "unknown_song", "morceau inconnu")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	w.Header().Set("Content-Type", "application/octet-stream")
	w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
	w.Write(p)
}

// songTitle nettoie le titre d'un morceau du joueur : celui de ses
// étiquettes, jamais le nom de son fichier, que le jeu n'envoie pas.
func songTitle(title string) string {
	title = strings.Join(strings.Fields(strings.ToValidUTF8(title, "")), " ")
	if utf8.RuneCountInString(title) > 80 {
		title = string([]rune(title)[:80])
	}
	return title
}

// Morceaux comparés au plus par reconnaissance : environ 200 000 opérations
// chacun, soit quelques dizaines de millisecondes en tout.
const maxCandidates = 500

// reference cherche un morceau du joueur déjà connu dont l'empreinte est
// celle-ci.
func (s *Server) reference(ctx context.Context, fingerprint []uint32, duration float64) (store.Song, bool, error) {
	near, err := s.Store.SongsNear(ctx, duration, match.DurationTolerance, maxCandidates)
	if err != nil {
		return store.Song{}, false, err
	}
	best, found := 1.0, store.Song{}
	for _, song := range near {
		other, err := match.Decode(song.Fingerprint)
		if err != nil {
			continue
		}
		if d := match.Distance(fingerprint, other); d < best {
			best, found = d, song
			if d < match.Threshold/4 {
				break // reconnu sans ambiguïté : inutile de comparer le reste
			}
		}
	}
	return found, best < match.Threshold, nil
}

type songReference struct {
	Hash     string  `json:"hash"`
	Title    string  `json:"title"`
	Duration float64 `json:"duration"`
}

func referenceOf(song store.Song) songReference {
	return songReference{Hash: hex.EncodeToString(song.Hash), Title: song.Title, Duration: song.Duration}
}

// putPartition enregistre un morceau du joueur : sa partition, désignée par
// son empreinte SHA-256, son empreinte acoustique et le titre de ses
// étiquettes. La partition est contrôlée par le vérificateur. Si l'empreinte
// acoustique désigne un morceau déjà connu, c'est sa partition qui fait
// référence : 409 reference_exists, et le jeu la télécharge.
func (s *Server) putPartition(w http.ResponseWriter, r *http.Request, p store.Player) {
	hash, ok := parseHash(r)
	if !ok {
		fail(w, http.StatusBadRequest, "bad_hash", "empreinte invalide")
		return
	}
	if !s.limits.allow("partition:"+strconv.FormatInt(p.ID, 10), 20, time.Hour, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop d'envois")
		return
	}
	var body struct {
		Partition   []byte `json:"partition"`
		Fingerprint []byte `json:"fingerprint"`
		Title       string `json:"title"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 2*maxPartition)).Decode(&body); err != nil {
		fail(w, http.StatusBadRequest, "bad_request", "corps invalide")
		return
	}
	if len(body.Partition) > maxPartition {
		fail(w, http.StatusRequestEntityTooLarge, "too_large", "partition trop grande")
		return
	}
	sum := sha256.Sum256(body.Partition)
	if subtle.ConstantTimeCompare(sum[:], hash) != 1 {
		fail(w, http.StatusBadRequest, "hash_mismatch", "l'empreinte ne correspond pas")
		return
	}
	fingerprint, err := match.Decode(body.Fingerprint)
	if err != nil {
		fail(w, http.StatusBadRequest, "bad_fingerprint", err.Error())
		return
	}
	if _, err := s.Store.Song(r.Context(), hash); err == nil {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	info, err := s.Replayer.Partition(r.Context(), body.Partition)
	if errors.Is(err, verify.ErrRejected) {
		fail(w, http.StatusUnprocessableEntity, "invalid_partition", err.Error())
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	s.songMu.Lock()
	defer s.songMu.Unlock()
	if ref, found, err := s.reference(r.Context(), fingerprint, info.Duration); err != nil {
		internal(w, r, err)
		return
	} else if found {
		writeJSON(w, http.StatusConflict, map[string]any{"code": "reference_exists", "error": "ce morceau a déjà une partition de référence", "reference": referenceOf(ref)})
		return
	}
	song := store.Song{Hash: hash, Title: songTitle(body.Title), Duration: info.Duration, Fingerprint: body.Fingerprint}
	if err := s.Store.AddSong(r.Context(), song, body.Partition, &p.ID, s.now()); err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusCreated)
}

// matchSong cherche la partition de référence d'un morceau du joueur par son
// empreinte acoustique, avant la course. Réservé aux joueurs connectés : une
// empreinte dit ce qu'écoute celui qui l'envoie.
func (s *Server) matchSong(w http.ResponseWriter, r *http.Request, p store.Player) {
	if !s.limits.allow("match:"+strconv.FormatInt(p.ID, 10), 60, time.Hour, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop de demandes")
		return
	}
	var body struct {
		Fingerprint []byte  `json:"fingerprint"`
		Duration    float64 `json:"duration"`
	}
	if err := json.NewDecoder(io.LimitReader(r.Body, 64<<10)).Decode(&body); err != nil || body.Duration <= 0 || body.Duration > 3600 {
		fail(w, http.StatusBadRequest, "bad_request", "corps invalide")
		return
	}
	fingerprint, err := match.Decode(body.Fingerprint)
	if err != nil {
		fail(w, http.StatusBadRequest, "bad_fingerprint", err.Error())
		return
	}
	// Simple lecture : pas besoin du verrou, qui ne protège que les ajouts.
	ref, found, err := s.reference(r.Context(), fingerprint, body.Duration)
	if err != nil {
		internal(w, r, err)
		return
	}
	if !found {
		fail(w, http.StatusNotFound, "unknown_song", "morceau inconnu")
		return
	}
	writeJSON(w, http.StatusOK, referenceOf(ref))
}

// --- Courses

// postRun reçoit le journal d'une course, la rejoue et garde son score s'il
// bat le meilleur du joueur. Le score du jeu n'est pas envoyé : seul compte
// celui que recalcule le vérificateur.
func (s *Server) postRun(w http.ResponseWriter, r *http.Request, p store.Player) {
	if !s.limits.allow("run:"+strconv.FormatInt(p.ID, 10), 60, time.Hour, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop d'envois")
		return
	}
	journal, err := io.ReadAll(io.LimitReader(r.Body, maxJournal+1))
	if err != nil || len(journal) > maxJournal {
		fail(w, http.StatusRequestEntityTooLarge, "too_large", "journal trop grand")
		return
	}
	header, err := replay.Parse(journal)
	if err != nil {
		fail(w, http.StatusBadRequest, "invalid_journal", "journal illisible")
		return
	}
	song, err := s.Store.Song(r.Context(), header.Partition[:])
	if errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusConflict, "unknown_song", "partition inconnue : l'envoyer d'abord")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	// Un morceau livré se court sur son propre circuit, un morceau du joueur
	// sur celui des morceaux perso.
	if (song.Builtin != nil) != (header.Track != replay.CustomTrack) || (song.Builtin != nil && *song.Builtin != header.Track) {
		fail(w, http.StatusBadRequest, "track_mismatch", "le circuit ne correspond pas au morceau")
		return
	}
	partition, err := s.Store.Partition(r.Context(), song.Hash)
	if err != nil {
		internal(w, r, err)
		return
	}
	result, err := s.Replayer.Replay(r.Context(), journal, partition)
	if errors.Is(err, verify.ErrRejected) {
		slog.WarnContext(r.Context(), "course refusée", slog.Int64("player", p.ID), slog.String("reason", result.Error))
		fail(w, http.StatusUnprocessableEntity, "rejected", result.Error)
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	// Seule la configuration standard compte : trois adversaires aux
	// personnalités variées, départ arrêté. La course est valable, mais hors
	// classement.
	if !result.Ranked {
		fail(w, http.StatusUnprocessableEntity, "unranked", "course hors classement : configuration non standard")
		return
	}
	detail, _ := json.Marshal(result)
	run := store.Run{
		PlayerID: p.ID, SongHash: song.Hash, Rules: result.Rules, Difficulty: result.Difficulty, Ship: result.Ship,
		Score: result.Score, Time: result.Time, Rank: result.Rank, Racers: result.Racers, Detail: string(detail),
		Journal: journal, Platform: clip(r.Header.Get("X-Soundwave-Platform"), 16), Version: clip(r.Header.Get("X-Soundwave-Version"), 32),
	}
	best, err := s.Store.SubmitRun(r.Context(), run, s.now())
	if err != nil {
		internal(w, r, err)
		return
	}
	response := map[string]any{"result": result, "best": best}
	// La place au classement mondial n'est calculée que si la course bat le
	// record du joueur : sinon elle n'a pas changé.
	if best {
		q := store.BoardQuery{SongHash: song.Hash, Rules: result.Rules, Difficulty: result.Difficulty, Ship: -1}
		if e, err := s.Store.BoardEntry(r.Context(), q, p.ID); err == nil {
			response["position"] = e.Position
		}
	}
	writeJSON(w, http.StatusOK, response)
}

func clip(s string, n int) string {
	if len(s) > n {
		return s[:n]
	}
	return s
}

// --- Classements

func (s *Server) getBoard(w http.ResponseWriter, r *http.Request) {
	// Classement complet calculé à chaque appel : limité par adresse. Le jeu
	// en fait deux à chaque changement de réglage (première page, puis celle
	// du joueur).
	if !s.limits.allow("boards:"+s.clientIP(r), 240, time.Minute, s.now()) {
		fail(w, http.StatusTooManyRequests, "rate_limited", "trop de demandes")
		return
	}
	hash, ok := parseHash(r)
	if !ok {
		fail(w, http.StatusBadRequest, "bad_hash", "empreinte invalide")
		return
	}
	v := r.URL.Query()
	q := store.BoardQuery{SongHash: hash, Rules: atoi(v.Get("rules"), CurrentRules), Difficulty: atoi(v.Get("difficulty"), 2),
		Ship: atoi(v.Get("ship"), -1), Limit: min(max(atoi(v.Get("limit"), 50), 1), maxBoardPage), Offset: max(atoi(v.Get("offset"), 0), 0)}
	if c := strings.ToUpper(v.Get("country")); c != "" {
		if geo.Continent(c) == "" {
			fail(w, http.StatusBadRequest, "invalid_country", "code pays ISO inconnu")
			return
		}
		q.Country = c
	} else if c := strings.ToUpper(v.Get("continent")); c != "" {
		if !geo.ValidContinent(c) {
			fail(w, http.StatusBadRequest, "invalid_continent", "continent inconnu")
			return
		}
		q.Continent = c
	}
	p, ok, err := s.sessionPlayer(r)
	if err != nil {
		internal(w, r, err)
		return
	}
	var playerID int64
	if ok {
		playerID = p.ID
	}
	entries, me, total, err := s.Store.Board(r.Context(), q, playerID)
	if err != nil {
		internal(w, r, err)
		return
	}
	response := map[string]any{"entries": entries, "total": total}
	if me != nil {
		response["me"] = me
	}
	writeJSON(w, http.StatusOK, response)
}

func atoi(s string, fallback int) int {
	if n, err := strconv.Atoi(s); err == nil {
		return n
	}
	return fallback
}

// --- Administration

func (s *Server) adminDeleteRun(w http.ResponseWriter, r *http.Request) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		fail(w, http.StatusBadRequest, "bad_id", "identifiant invalide")
		return
	}
	if err := s.Store.DeleteRun(r.Context(), id); errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "not_found", "course introuvable")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

// adminRenameSong change le titre d'un morceau du joueur : {"title": "..."}.
func (s *Server) adminRenameSong(w http.ResponseWriter, r *http.Request) {
	hash, ok := parseHash(r)
	var body struct {
		Title *string `json:"title"`
	}
	if !ok || json.NewDecoder(io.LimitReader(r.Body, 4<<10)).Decode(&body) != nil || body.Title == nil {
		fail(w, http.StatusBadRequest, "bad_request", "empreinte ou titre invalide")
		return
	}
	if err := s.Store.RenameSong(r.Context(), hash, songTitle(*body.Title)); errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "not_found", "morceau du joueur introuvable")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

// adminDeleteSong retire un morceau du joueur et ses courses.
func (s *Server) adminDeleteSong(w http.ResponseWriter, r *http.Request) {
	hash, ok := parseHash(r)
	if !ok {
		fail(w, http.StatusBadRequest, "bad_hash", "empreinte invalide")
		return
	}
	if err := s.Store.DeleteSong(r.Context(), hash); errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "not_found", "morceau du joueur introuvable")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (s *Server) adminBan(w http.ResponseWriter, r *http.Request) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		fail(w, http.StatusBadRequest, "bad_id", "identifiant invalide")
		return
	}
	banned := !r.URL.Query().Has("lift")
	if err := s.Store.SetBanned(r.Context(), id, banned); errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "not_found", "joueur introuvable")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (s *Server) adminDeletePlayer(w http.ResponseWriter, r *http.Request) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		fail(w, http.StatusBadRequest, "bad_id", "identifiant invalide")
		return
	}
	if _, err := s.Store.Player(r.Context(), id); errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "not_found", "joueur introuvable")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	if err := s.Store.DeletePlayer(r.Context(), id); err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

func (s *Server) adminDeletionRequests(w http.ResponseWriter, r *http.Request) {
	requests, err := s.Store.DeletionRequests(r.Context())
	if err != nil {
		internal(w, r, err)
		return
	}
	writeJSON(w, http.StatusOK, requests)
}

func (s *Server) adminCloseDeletionRequest(w http.ResponseWriter, r *http.Request) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		fail(w, http.StatusBadRequest, "bad_id", "identifiant invalide")
		return
	}
	if err := s.Store.DeleteDeletionRequest(r.Context(), id); errors.Is(err, store.ErrNotFound) {
		fail(w, http.StatusNotFound, "not_found", "demande introuvable")
		return
	} else if err != nil {
		internal(w, r, err)
		return
	}
	w.WriteHeader(http.StatusNoContent)
}

// --- Limite de débit, en mémoire : le serveur tourne sur une seule machine.

type limiter struct {
	mu      sync.Mutex
	windows map[string]*window
}

type window struct {
	start time.Time
	count int
}

func (l *limiter) allow(key string, limit int, period time.Duration, now time.Time) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.windows == nil {
		l.windows = map[string]*window{}
	}
	if len(l.windows) > 100000 {
		for k, w := range l.windows {
			if now.Sub(w.start) > period {
				delete(l.windows, k)
			}
		}
	}
	w, ok := l.windows[key]
	if !ok || now.Sub(w.start) > period {
		l.windows[key] = &window{start: now, count: 1}
		return true
	}
	w.count++
	return w.count <= limit
}

func (s *Server) trusted(a netip.Addr) bool {
	for _, p := range s.TrustedProxies {
		if p.Contains(a) {
			return true
		}
	}
	return false
}

// clientIP renvoie l'adresse du client. X-Forwarded-For n'est cru que si la
// connexion vient d'un proxy de confiance : sinon n'importe qui choisirait sa
// clé de limite de débit à chaque requête.
func (s *Server) clientIP(r *http.Request) string {
	remote, err := netip.ParseAddrPort(r.RemoteAddr)
	if err != nil {
		return r.RemoteAddr
	}
	addr := remote.Addr().Unmap()
	trusted := s.trusted(addr)
	if !trusted {
		return addr.String()
	}
	// Chaque proxy ajoute l'adresse qu'il a vue : de droite à gauche, la
	// première qui n'est pas un proxy de confiance est celle du client.
	parts := strings.Split(r.Header.Get("X-Forwarded-For"), ",")
	for i := len(parts) - 1; i >= 0; i-- {
		a, err := netip.ParseAddr(strings.TrimSpace(parts[i]))
		if err != nil {
			break
		}
		a = a.Unmap()
		if !s.trusted(a) {
			return a.String()
		}
	}
	return addr.String()
}
