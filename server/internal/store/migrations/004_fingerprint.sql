-- Empreinte acoustique des morceaux du joueur : un même morceau, quel que soit
-- son encodage, n'a qu'une partition de référence. Les morceaux livrés n'en
-- ont pas.
ALTER TABLE songs ADD COLUMN fingerprint BLOB;
CREATE INDEX songs_fingerprinted ON songs (duration) WHERE fingerprint IS NOT NULL;
