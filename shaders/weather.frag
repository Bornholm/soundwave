#version 450
#include "common.glsl"

// Particules de météo, en additif : une traînée douce, plus vive au centre.
layout(location = 0) in vec3 worldPos;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 uv;
layout(location = 3) in vec4 color;
layout(location = 4) flat in float kind;

layout(location = 0) out vec4 outColor;

void main() {
    float across = clamp(1.0 - abs(uv.x * 2.0 - 1.0), 0.0, 1.0);
    float along = clamp(1.0 - uv.y, 0.0, 1.0);
    float twinkle = 0.65 + 0.35 * sin(g.camPos.w * 7.0 + kind * 60.0);
    float visible = exp(-length(worldPos - g.camPos.xyz) * g.fog.a);
    vec3 c = pc.colorC.rgb * across * across * along * color.a * twinkle * visible;
    outColor = vec4(safe(c), 1.0);
}
