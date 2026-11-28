// Ciel procédural. Sert au fond, au reflet de la piste et à l'éclairage
// d'ambiance des vaisseaux, donc les trois restent cohérents.

float skyStars(vec3 d, float density) {
    vec3 q = d * 220.0;
    vec3 cell = floor(q);
    float star = hash21(cell.xy + cell.z * 13.7);
    return smoothstep(1.0 - density, 1.0, star) * smoothstep(0.6, 0.0, length(fract(q) - 0.5));
}

// Bruit lissé à une dimension, pour les fumées et les rais de lumière.
float skyNoise(float x) {
    float i = floor(x), f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(hash11(i), hash11(i + 1.0), f);
}

// Mer de nuit : d est la direction de la caméra vers le point, sea sa
// position sur l'eau, en mètres. Partagée par le ciel et le plan d'eau du
// décor, pour que l'un prolonge l'autre.
vec3 oceanWater(vec3 d, vec2 sea) {
    float t = g.camPos.w;
    vec3 moonDir = normalize(vec3(-0.35, 0.20, -1.0));
    vec2 q = sea * 0.045;
    float waves = sin(q.x * 1.7 + t * 1.1 + sin(q.y * 0.9 + t * 0.4) * 2.0) *
                  sin(q.y * 2.3 - t * 0.8 + sin(q.x * 1.3 - t * 0.5) * 1.6);
    float azimuth = atan(d.x, -d.z), moonAz = atan(moonDir.x, -moonDir.z);
    float down = max(-d.y, 0.0);
    float path = exp(-abs(azimuth - moonAz) * 9.0 / (0.25 + 4.0 * down));
    float glint = pow(max(waves, 0.0), 6.0);
    float far = exp(-down * 14.0); // vers l'horizon, l'eau s'éclaircit
    vec3 water = mix(vec3(0.002, 0.006, 0.016), g.skyHaze.rgb * 0.55, far);
    return water + vec3(0.95, 0.92, 0.85) * glint * path * 1.6 + CYAN * glint * 0.05 * (0.4 + g.bandsLow.x);
}

vec3 skyColor(vec3 d) {
    vec3 zenith = g.skyZenith.rgb;
    vec3 mid = g.skyMid.rgb;
    vec3 haze = g.skyHaze.rgb;
    float style = g.skyHaze.a;

    float up = max(d.y, 0.0);
    vec3 c = mix(mid, zenith, smoothstep(0.0, 0.55, up));
    c = mix(c, haze, exp(-abs(d.y) * 10.0));
    // Sous l'horizon : la brume s'éteint vers le noir.
    c *= mix(1.0, 0.12, smoothstep(0.0, -0.35, d.y));

    if (style < 0.5) {
        // Grand anneau lumineux posé sur l'horizon.
        vec3 ringDir = normalize(vec3(0.22, 0.13, -1.0));
        float ang = acos(clamp(dot(d, ringDir), -1.0, 1.0));
        float ring = exp(-abs(ang - 0.155) * 260.0);
        float side = dot(d - ringDir, vec3(1.0, 0.0, 0.0));
        vec3 ringColor = mix(MAGENTA, CYAN, smoothstep(0.02, 0.14, side));
        c += ringColor * ring * 5.0 * smoothstep(-0.01, 0.03, d.y);
        c += vec3(0.7, 0.8, 1.0) * skyStars(d, 0.008) * smoothstep(0.15, 0.6, d.y) * 0.45;
    } else if (style < 1.5) {
        // Soleil couchant strié, dégradé du jaune au rose.
        vec3 sunDir = normalize(vec3(0.12, 0.16, -1.0));
        const float radius = 0.24;
        float ang = acos(clamp(dot(d, sunDir), -1.0, 1.0));
        float y = (d.y - sunDir.y) / radius;
        float bands = y < 0.25 ? step(0.38 + 0.25 * y, fract(y * 5.5)) : 1.0;
        float disc = smoothstep(radius, radius - 0.004, ang) * bands * step(0.0, d.y);
        vec3 sunColor = mix(vec3(1.0, 0.12, 0.42), vec3(1.0, 0.80, 0.18), smoothstep(-0.9, 0.8, y));
        c = mix(c, sunColor * 2.4, disc);
        c += sunColor * 0.22 * exp(-max(ang - radius, 0.0) * 7.0) * smoothstep(-0.05, 0.1, d.y);
        c += vec3(1.0, 0.9, 0.8) * skyStars(d, 0.006) * smoothstep(0.35, 0.8, d.y) * 0.35;
    } else if (style > 5.5) {
        // Ciel glacé : étoiles fines, halo pâle sur l'horizon, et une aurore
        // permanente qui s'ajoute plus bas.
        c += vec3(0.75, 0.85, 1.0) * skyStars(d, 0.014) * smoothstep(0.1, 0.6, d.y) * 0.6;
        c += mix(CYAN, vec3(1.0), 0.5) * 0.05 * exp(-abs(d.y) * 18.0);
    } else if (style > 4.5) {
        // Océan de nuit : une lune basse, et sous l'horizon une mer sombre
        // dont les vagues scintillent, plus fort dans le sillage de la lune.
        vec3 moonDir = normalize(vec3(-0.35, 0.20, -1.0));
        float ang = acos(clamp(dot(d, moonDir), -1.0, 1.0));
        vec3 moon = vec3(0.95, 0.92, 0.85);
        c += vec3(0.8, 0.9, 1.0) * skyStars(d, 0.012) * smoothstep(0.08, 0.5, d.y) * 0.55;
        c = mix(c, moon * 1.8, smoothstep(0.055, 0.050, ang) * step(0.0, d.y));
        c += moon * 0.10 * exp(-ang * 9.0) * step(0.0, d.y);
        // Sous l'horizon, la mer, vue comme un plan 150 m sous la caméra :
        // elle défile avec elle. Elle remplace l'assombrissement général.
        if (d.y < 0.0) c = oceanWater(d, g.camPos.xz + d.xz / max(-d.y, 0.015) * 150.0);
    } else if (style > 3.5) {
        // Fonds marins : la surface miroite au zénith, des rais de lumière
        // descendent, du plancton dérive. Le tout respire avec les graves.
        float t = g.camPos.w;
        float bass = g.bandsLow.x;
        float azimuth = atan(d.x, -d.z);
        float rays = skyNoise(azimuth * 5.0 + t * 0.07) * skyNoise(azimuth * 11.0 - t * 0.05 + 7.0);
        rays = pow(rays, 1.5) * smoothstep(0.02, 0.75, d.y);
        c += mix(CYAN, vec3(0.8, 1.0, 0.95), 0.35) * rays * (0.22 + 0.5 * bass);
        // Surface : réseau de reflets qui ondule, vu de dessous.
        vec2 sv = d.xz / max(d.y, 0.08) * 1.6;
        float caustic = sin(sv.x * 3.0 + t * 0.9 + sin(sv.y * 2.3 + t * 0.6) * 1.7) *
                        sin(sv.y * 3.4 - t * 0.7 + sin(sv.x * 1.9 - t * 0.5) * 1.5);
        caustic = pow(max(caustic, 0.0), 3.0) * smoothstep(0.35, 0.95, d.y);
        c += mix(MAGENTA, CYAN, 0.5 + 0.5 * sin(sv.x + sv.y)) * caustic * (0.25 + 0.6 * bass);
        // Plancton : des points qui montent lentement.
        vec3 drift = normalize(d + vec3(0.0, -fract(t * 0.004), 0.0) * 0.6);
        c += CYAN * skyStars(drift, 0.02) * smoothstep(-0.05, 0.4, d.y) * 0.8;
    } else if (style > 2.5) {
        // Fournaise : une bouche de four rougeoie sur l'horizon derrière des
        // barres de métal, la fumée monte en colonnes, des braises volent.
        float t = g.camPos.w;
        float bass = g.bandsLow.x;
        // La bouche : un large rectangle derrière une grille de barreaux verticaux.
        vec3 mouthDir = normalize(vec3(0.10, 0.0, -1.0));
        vec3 side = normalize(cross(mouthDir, vec3(0.0, 1.0, 0.0)));
        float behind = step(0.0, dot(d, mouthDir));
        float lx = dot(d, side) / 0.42, ly = (d.y - 0.11) / 0.13;
        float edge = max(abs(lx), abs(ly));
        float grate = step(0.28, fract(lx * 5.5 + 0.14));
        float mouth = smoothstep(1.0, 0.97, edge) * grate * behind;
        vec3 hot = mix(haze * 1.6, vec3(1.0, 0.75, 0.35), smoothstep(1.0, -0.8, ly));
        c = mix(c, hot * (0.9 + 1.3 * bass), mouth);
        c += haze * (0.10 + 0.22 * bass) * exp(-max(edge - 1.0, 0.0) * 2.2) * smoothstep(-0.05, 0.1, d.y) * behind;
        // Colonnes de fumée : elles mangent la lueur de l'horizon par endroits.
        float azimuth = atan(d.x, -d.z);
        float smoke = skyNoise(azimuth * 6.0 + d.y * 3.0 - t * 0.03) * skyNoise(azimuth * 14.0 - d.y * 9.0 + t * 0.05);
        c *= 1.0 - 0.75 * smoothstep(0.18, 0.55, smoke) * smoothstep(0.0, 0.12, d.y) * smoothstep(0.75, 0.2, d.y);
        // Braises : des points chauds qui montent.
        vec3 rise = normalize(d - vec3(0.0, fract(t * 0.02), 0.0) * 0.5);
        c += vec3(1.0, 0.55, 0.15) * skyStars(rise, 0.012) * smoothstep(0.0, 0.1, d.y) * smoothstep(0.7, 0.15, d.y) * 1.4;
    } else {
        // Planète géante dont on ne voit que le limbe, et champ d'étoiles dense.
        vec3 planetDir = normalize(vec3(-0.75, -0.30, -1.0));
        const float radius = 0.95;
        float ang = acos(clamp(dot(d, planetDir), -1.0, 1.0));
        float inside = smoothstep(radius, radius - 0.01, ang);
        float limb = exp(-abs(ang - radius) * 34.0);
        float lit = smoothstep(-0.2, 0.9, dot(normalize(d - planetDir), normalize(vec3(0.6, 0.8, 0.2))));
        vec3 body = vec3(0.004, 0.012, 0.022) + CYAN * 0.020 * (0.5 + 0.5 * sin(d.y * 60.0 + d.x * 9.0));
        c = mix(c + vec3(0.8, 0.9, 1.0) * skyStars(d, 0.022) * 0.7, body, inside);
        c += mix(MAGENTA, CYAN, lit) * limb * (0.5 + 1.8 * lit);
        // Aurore lente en altitude.
        float aurora = smoothstep(0.25, 0.7, d.y) *
                       (0.5 + 0.5 * sin(d.x * 7.0 + sin(d.z * 5.0 + g.camPos.w * 0.15) * 2.0));
        c += CYAN * aurora * 0.035 * (1.0 - inside);
    }

    // Aurore : des rideaux de lumière aux couleurs du circuit, qui ondulent
    // et s'avivent avec les aigus.
    float auroraForce = max(g.skyFx.x, style > 5.5 ? 0.9 : 0.0);
    if (auroraForce > 0.0 && d.y > 0.0) {
        float t = g.camPos.w;
        float azimuth = atan(d.x, -d.z);
        float crest = 0.30 + 0.10 * sin(azimuth * 2.3 + t * 0.06) + 0.05 * sin(azimuth * 5.1 - t * 0.09);
        float curtain = exp(-max(crest - d.y, 0.0) * 22.0) * smoothstep(crest + 0.28, crest, d.y);
        float folds = 0.45 + 0.55 * skyNoise(azimuth * 18.0 + skyNoise(azimuth * 3.0 + t * 0.05) * 4.0 + t * 0.12);
        float patches = smoothstep(0.25, 0.75, skyNoise(azimuth * 2.0 - t * 0.03 + 3.0));
        vec3 tint = mix(CYAN, MAGENTA, smoothstep(crest, crest + 0.22, d.y));
        c += tint * curtain * folds * patches * auroraForce * (0.55 + 0.7 * g.bandsHigh.x) * 0.6;
    }

    // Éclair : le ciel s'illumine et un trait brisé tombe vers l'horizon.
    if (g.skyFx.y > 0.0) {
        float f = g.skyFx.y;
        c += mix(haze, vec3(0.75, 0.8, 1.0), 0.6) * f * 0.5 * smoothstep(-0.1, 0.35, d.y);
        float azimuth = atan(d.x, -d.z);
        float x = azimuth - g.skyFx.z;
        x -= 6.2831853 * floor(x / 6.2831853 + 0.5);
        float seed = g.skyFx.w;
        float zig = (skyNoise(d.y * 16.0 + seed * 13.0) - 0.5) * 0.10 + (skyNoise(d.y * 55.0 + seed * 7.0) - 0.5) * 0.03;
        float top = 0.42 + 0.12 * hash11(seed);
        float bolt = exp(-abs(x - zig) * 420.0) * smoothstep(top, top - 0.06, d.y) * step(0.0, d.y);
        // Une branche qui part de la moitié haute.
        float branch = exp(-abs(x - zig - (top * 0.7 - d.y) * 0.6) * 520.0) *
                       step(top * 0.35, d.y) * step(d.y, top * 0.7);
        c += vec3(0.85, 0.9, 1.0) * (bolt + 0.6 * branch) * f * 7.0;
    }
    return c;
}
