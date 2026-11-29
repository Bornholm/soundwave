// Package verify appelle le vérificateur C++ du jeu, qui rejoue une course à
// partir de son journal et recalcule son score.
package verify

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"time"
)

// Result est le résultat d'une course rejouée.
type Result struct {
	OK         bool    `json:"ok"`
	Error      string  `json:"error"`
	Ranked     bool    `json:"ranked"`
	Rules      int     `json:"rules"`
	Track      int     `json:"track"`
	Difficulty int     `json:"difficulty"`
	Ship       int     `json:"ship"`
	Racers     int     `json:"racers"`
	Rank       int     `json:"rank"`
	Ticks      int     `json:"ticks"`
	Time       float64 `json:"time"`
	Score      int     `json:"score"`
	Grade      string  `json:"grade"`
	Place      int     `json:"place"`
	Tempo      int     `json:"tempo"`
	Clean      int     `json:"clean"`
	Items      int     `json:"items"`
	Hits       int     `json:"hits"`
	Pickups    int     `json:"pickups"`
}

// PartitionInfo décrit une partition acceptée.
type PartitionInfo struct {
	OK       bool    `json:"ok"`
	Error    string  `json:"error"`
	Duration float64 `json:"duration"`
	Tempo    float64 `json:"tempo"`
	Beats    int     `json:"beats"`
}

var ErrRejected = errors.New("refusé par le vérificateur")

type Verifier struct {
	Binary  string
	Timeout time.Duration
	// Slots borne le nombre de vérifications simultanées : un canal de la
	// capacité voulue. Nil : pas de limite.
	Slots chan struct{}
}

// Replay rejoue une course.
func (v Verifier) Replay(ctx context.Context, journal, partition []byte) (Result, error) {
	var r Result
	err := v.run(ctx, &r, map[string][]byte{"course.swrp": journal, "partition.bin": partition}, "course.swrp", "partition.bin")
	if err == nil && !r.OK {
		err = fmt.Errorf("%w : %s", ErrRejected, r.Error)
	}
	return r, err
}

// Partition contrôle une partition envoyée par un joueur.
func (v Verifier) Partition(ctx context.Context, partition []byte) (PartitionInfo, error) {
	var p PartitionInfo
	err := v.run(ctx, &p, map[string][]byte{"partition.bin": partition}, "--partition", "partition.bin")
	if err == nil && !p.OK {
		err = fmt.Errorf("%w : %s", ErrRejected, p.Error)
	}
	return p, err
}

func (v Verifier) run(ctx context.Context, out any, files map[string][]byte, args ...string) error {
	if v.Slots != nil {
		select {
		case v.Slots <- struct{}{}:
			defer func() { <-v.Slots }()
		case <-ctx.Done():
			return fmt.Errorf("vérificateur occupé : %w", ctx.Err())
		}
	}
	dir, err := os.MkdirTemp("", "soundwave-verify-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	for name, data := range files {
		if err := os.WriteFile(filepath.Join(dir, name), data, 0o600); err != nil {
			return err
		}
	}
	timeout := v.Timeout
	if timeout == 0 {
		timeout = 20 * time.Second
	}
	ctx, cancel := context.WithTimeout(ctx, timeout)
	defer cancel()
	// Le vérificateur travaille dans le dossier temporaire : son chemin doit
	// être absolu, ou trouvé dans PATH.
	binary, err := exec.LookPath(v.Binary)
	if err != nil {
		return fmt.Errorf("vérificateur : %w", err)
	}
	if binary, err = filepath.Abs(binary); err != nil {
		return err
	}
	cmd := exec.CommandContext(ctx, binary, args...)
	cmd.Dir = dir
	var stdout bytes.Buffer
	cmd.Stdout = &stdout
	runErr := cmd.Run()
	// Code 0 : succès ; code 1 : refus, avec son JSON. Tout autre code (arrêt
	// sur délai, plantage) est une erreur, même si la sortie se lit.
	code := 0
	if runErr != nil {
		var exit *exec.ExitError
		if !errors.As(runErr, &exit) || exit.ExitCode() != 1 {
			return fmt.Errorf("vérificateur : %w", runErr)
		}
		code = 1
	}
	var status struct {
		OK *bool `json:"ok"`
	}
	if err := json.Unmarshal(stdout.Bytes(), &status); err != nil || status.OK == nil || *status.OK != (code == 0) {
		return fmt.Errorf("vérificateur : réponse incohérente (code %d)", code)
	}
	return json.Unmarshal(stdout.Bytes(), out)
}
