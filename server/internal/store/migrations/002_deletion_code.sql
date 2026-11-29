-- Code secret de suppression, montré au seul joueur dans le jeu : il suffit,
-- avec le pseudo, à supprimer le compte depuis la page web. Les comptes
-- existants reçoivent un code tiré au hasard.
ALTER TABLE players ADD COLUMN deletion_code TEXT NOT NULL DEFAULT '';
UPDATE players SET deletion_code = substr(upper(hex(randomblob(8))), 1, 10) WHERE deletion_code = '';
