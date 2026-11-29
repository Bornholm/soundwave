-- Le compte vient d'un fournisseur OpenID Connect, pas seulement de Google :
-- son identifiant, préfixé par l'émetteur, s'appelle désormais « subject ».
ALTER TABLE players RENAME COLUMN google_sub TO subject;
