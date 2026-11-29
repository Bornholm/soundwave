package dev.soundwave.game;

import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.provider.OpenableColumns;
import android.net.wifi.WifiManager;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;

import org.libsdl.app.SDLActivity;

/** Activité unique du jeu. Tout le reste est en C++, chargé par SDL. */
public class SoundwaveActivity extends SDLActivity {
    private WifiManager.MulticastLock multicastLock;

    @Override
    protected String[] getLibraries() {
        return new String[] {"SDL3", "main"};
    }

    /**
     * Appelé depuis le C++ quand le joueur héberge une partie. Sans ce verrou,
     * Android jette les paquets diffusés et l'hôte reste invisible.
     */
    public void acquireMulticastLock() {
        if (multicastLock != null) {
            return;
        }
        WifiManager wifi = (WifiManager) getApplicationContext().getSystemService(Context.WIFI_SERVICE);
        if (wifi == null) {
            return;
        }
        multicastLock = wifi.createMulticastLock("soundwave");
        multicastLock.setReferenceCounted(false);
        multicastLock.acquire();
    }

    /**
     * Appelé depuis le C++ : nom de fichier d'un document choisi dans le
     * sélecteur du système. Son adresse content:// ne le contient pas.
     * Renvoie une chaîne vide si le système ne le donne pas.
     */
    public String displayName(String uri) {
        try (Cursor cursor = getContentResolver().query(
                Uri.parse(uri), new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (cursor != null && cursor.moveToFirst()) {
                String name = cursor.getString(0);
                return name != null ? name : "";
            }
        } catch (Exception e) {
            // Fournisseur de documents capricieux : on fera sans le nom.
        }
        return "";
    }

    /**
     * Appelé depuis le C++, hors du fil principal : une requête HTTPS. Les
     * en-têtes vont par paires nom, valeur. Renvoie {statut, corps, erreur},
     * statut 0 si la requête n'a pas abouti.
     */
    public Object[] httpFetch(String method, String url, String[] headers, byte[] body, int timeoutMs) {
        HttpURLConnection connection = null;
        try {
            connection = (HttpURLConnection) new URL(url).openConnection();
            connection.setRequestMethod(method);
            connection.setConnectTimeout(timeoutMs);
            connection.setReadTimeout(timeoutMs);
            // Nom de client générique : rien qui désigne le joueur ou son téléphone.
            connection.setRequestProperty("User-Agent", "Soundwave");
            for (int i = 0; i + 1 < headers.length; i += 2) {
                connection.setRequestProperty(headers[i], headers[i + 1]);
            }
            if (body != null) {
                connection.setDoOutput(true);
                connection.setFixedLengthStreamingMode(body.length);
                try (OutputStream out = connection.getOutputStream()) {
                    out.write(body);
                }
            }
            int status = connection.getResponseCode();
            InputStream in = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            ByteArrayOutputStream data = new ByteArrayOutputStream();
            if (in != null) {
                try (InputStream stream = in) {
                    byte[] chunk = new byte[16384];
                    int n;
                    while ((n = stream.read(chunk)) > 0 && data.size() < (8 << 20)) {
                        data.write(chunk, 0, n);
                    }
                }
            }
            return new Object[] {status, data.toByteArray(), null};
        } catch (Exception e) {
            return new Object[] {0, null, e.getClass().getSimpleName()};
        } finally {
            if (connection != null) {
                connection.disconnect();
            }
        }
    }

    @Override
    protected void onDestroy() {
        if (multicastLock != null && multicastLock.isHeld()) {
            multicastLock.release();
        }
        super.onDestroy();
    }
}
