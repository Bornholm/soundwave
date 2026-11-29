package api

import (
	"html/template"
	"net/http"
	"strings"
	"time"
	"unicode/utf8"
)

// Page web de suppression de compte, que Google Play exige en plus de
// l'option du jeu : on peut y demander la suppression sans réinstaller le jeu.
var deletionTemplate = template.Must(template.New("page").Parse(`<!doctype html>
<html lang="fr"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Soundwave : supprimer son compte</title>
<style>body{font-family:system-ui,sans-serif;max-width:40rem;margin:2rem auto;padding:0 1rem;line-height:1.5;color:#111;background:#fff}
input,button{font:inherit;padding:.4rem .6rem;margin:.2rem 0}label{display:block;margin-top:.8rem}</style></head>
<body>
<h1>Supprimer son compte Soundwave</h1>
{{if .Done}}<p><strong>Demande reçue.</strong> Le compte et tous ses scores seront effacés sous 30 jours.</p>{{else}}
<p>Le plus simple : dans le jeu, ouvrez <em>Options</em>, puis <em>Compte</em>, et choisissez <em>Supprimer mon compte</em>. Le compte, le pseudo, le pays et tous les scores sont effacés aussitôt.</p>
<p>Sans le jeu, remplissez ce formulaire. Nous effaçons le compte sous 30 jours et vous prévenons à l'adresse indiquée.</p>
<form method="post">
<label>Pseudo dans le jeu <input name="name" required maxlength="16"></label>
<label>Adresse e-mail du compte Google utilisé <input name="contact" type="email" required maxlength="120"></label>
<p><button type="submit">Demander la suppression</button></p>
</form>{{end}}
<p>Données gardées par le classement : un identifiant de compte Google (sans nom ni adresse), le pseudo, le pays s'il a été choisi, et les meilleures courses avec leur journal de commandes.</p>
</body></html>`))

func (s *Server) deletionPage(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	deletionTemplate.Execute(w, map[string]bool{"Done": false})
}

func (s *Server) deletionRequest(w http.ResponseWriter, r *http.Request) {
	if !s.limits.allow("deletion:"+clientIP(r), 5, time.Hour, s.now()) {
		http.Error(w, "Trop de demandes, réessayez plus tard.", http.StatusTooManyRequests)
		return
	}
	r.Body = http.MaxBytesReader(w, r.Body, 4<<10)
	if err := r.ParseForm(); err != nil {
		http.Error(w, "Formulaire illisible.", http.StatusBadRequest)
		return
	}
	name := strings.TrimSpace(r.PostForm.Get("name"))
	contact := strings.TrimSpace(r.PostForm.Get("contact"))
	if name == "" || !strings.Contains(contact, "@") || utf8.RuneCountInString(name) > 16 || len(contact) > 120 {
		http.Error(w, "Pseudo et adresse e-mail requis.", http.StatusBadRequest)
		return
	}
	if err := s.Store.AddDeletionRequest(r.Context(), name, contact, s.now()); err != nil {
		internal(w, r, err)
		return
	}
	w.Header().Set("Content-Type", "text/html; charset=utf-8")
	deletionTemplate.Execute(w, map[string]bool{"Done": true})
}
