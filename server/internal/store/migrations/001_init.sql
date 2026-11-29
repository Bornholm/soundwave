-- Joueurs : l'identifiant Google, un pseudo choisi, un pays facultatif.
CREATE TABLE players (
    id INTEGER PRIMARY KEY,
    google_sub TEXT NOT NULL UNIQUE,
    name TEXT NOT NULL UNIQUE COLLATE NOCASE,
    country TEXT NOT NULL DEFAULT '',
    continent TEXT NOT NULL DEFAULT '',
    banned INTEGER NOT NULL DEFAULT 0,
    -- Code secret, montré au seul joueur dans le jeu : il suffit, avec le
    -- pseudo, à supprimer le compte depuis la page web.
    deletion_code TEXT NOT NULL,
    created_at INTEGER NOT NULL
);

-- Sessions du jeu : seule l'empreinte du jeton est gardée.
CREATE TABLE sessions (
    token_hash BLOB PRIMARY KEY,
    player_id INTEGER NOT NULL REFERENCES players(id) ON DELETE CASCADE,
    expires_at INTEGER NOT NULL
);
CREATE INDEX sessions_player ON sessions (player_id);

-- Morceaux, désignés par l'empreinte SHA-256 de leur partition : celle qui
-- fait la piste. Les morceaux livrés ont un numéro, ceux des joueurs non.
CREATE TABLE songs (
    hash BLOB PRIMARY KEY,
    builtin INTEGER,
    title TEXT NOT NULL DEFAULT '',
    duration REAL NOT NULL,
    partition BLOB NOT NULL,
    created_by INTEGER REFERENCES players(id) ON DELETE SET NULL,
    created_at INTEGER NOT NULL
);

-- Meilleure course de chaque joueur, par morceau, règles, difficulté et
-- vaisseau. Le journal est gardé pour une nouvelle vérification, et plus
-- tard pour les fantômes.
CREATE TABLE runs (
    id INTEGER PRIMARY KEY,
    player_id INTEGER NOT NULL REFERENCES players(id) ON DELETE CASCADE,
    song_hash BLOB NOT NULL REFERENCES songs(hash),
    rules INTEGER NOT NULL,
    difficulty INTEGER NOT NULL,
    ship INTEGER NOT NULL,
    score INTEGER NOT NULL,
    time REAL NOT NULL,
    rank INTEGER NOT NULL,
    racers INTEGER NOT NULL,
    detail TEXT NOT NULL,
    journal BLOB NOT NULL,
    platform TEXT NOT NULL DEFAULT '',
    version TEXT NOT NULL DEFAULT '',
    created_at INTEGER NOT NULL,
    UNIQUE (player_id, song_hash, rules, difficulty, ship)
);
CREATE INDEX runs_board ON runs (song_hash, rules, difficulty, score DESC, time ASC);

-- Demandes de suppression de compte faites depuis la page web.
CREATE TABLE deletion_requests (
    id INTEGER PRIMARY KEY,
    name TEXT NOT NULL,
    contact TEXT NOT NULL,
    created_at INTEGER NOT NULL
);
