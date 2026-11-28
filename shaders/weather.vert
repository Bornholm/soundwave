#version 450
#include "common.glsl"

// Particules de météo. pos porte la graine de la particule, de 0 à 1 sur les
// trois axes, kind un tirage de 0 à 1, uv le coin du quadrilatère : x de -1 à
// 1 en travers, y de 0 à 1 le long de la traînée.
// colorA : vitesse des particules en m/s, w côté du cube qui suit la caméra.
// colorB : vitesse de la caméra, w durée d'exposition des traînées.
// colorC : teinte, w largeur d'une particule en mètres.
layout(location = 0) in vec3 inPos;
layout(location = 1) in float inHeight;
layout(location = 2) in vec3 inNormal;
layout(location = 3) in float inKind;
layout(location = 4) in vec2 inUv;
layout(location = 5) in vec4 inColor;

layout(location = 0) out vec3 worldPos;
layout(location = 1) out vec3 normal;
layout(location = 2) out vec2 uv;
layout(location = 3) out vec4 color;
layout(location = 4) flat out float kind;

void main() {
    float box = pc.colorA.w;
    vec3 cam = g.camPos.xyz;
    // Chaque particule a sa vitesse propre, autour de celle du réglage.
    vec3 velocity = pc.colorA.xyz * (0.7 + 0.6 * inKind);
    // Position qui défile avec le temps, repliée dans le cube autour de la caméra.
    vec3 p = inPos * box + velocity * g.camPos.w;
    vec3 rel = mod(p - cam, box) - 0.5 * box;
    vec3 center = cam + rel;

    // Traînée : le chemin parcouru par rapport à la caméra pendant l'exposition.
    vec3 relVelocity = velocity - pc.colorB.xyz;
    float speed = length(relVelocity);
    vec3 dir = speed > 0.01 ? relVelocity / speed : vec3(0.0, 1.0, 0.0);
    float len = max(speed * pc.colorB.w, pc.colorC.w * 2.0);
    vec3 view = normalize(center - cam);
    vec3 side = cross(dir, view);
    side = length(side) > 1e-4 ? normalize(side) : normalize(cross(vec3(0.0, 1.0, 0.0), view));
    vec3 pos = center + side * inUv.x * pc.colorC.w - dir * inUv.y * len;

    // S'efface au bord du cube, pour ne pas surgir d'un coup, et tout près de
    // la caméra, pour ne pas lui passer dessus.
    float edge = max(max(abs(rel.x), abs(rel.y)), abs(rel.z));
    float fade = (1.0 - smoothstep(0.32 * box, 0.5 * box, edge)) * smoothstep(1.5, 6.0, length(rel));

    worldPos = pos;
    normal = -view;
    uv = vec2(inUv.x * 0.5 + 0.5, inUv.y);
    color = vec4(1.0, 1.0, 1.0, fade);
    kind = inKind;
    gl_Position = g.viewProj * vec4(pos, 1.0);
}
