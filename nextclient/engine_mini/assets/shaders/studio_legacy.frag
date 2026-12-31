#version 330 compatibility

#include "studio_fog.glsl"

in vec2 vUv;
in vec3 vColor;
in vec3 vViewPos;
in vec3 vViewNormal;
in float vSkyFacing;
in float vLit;

uniform sampler2D uTexture;

// Multiplies the texture's alpha exactly as the engine's per vertex alpha does, which
// is also what the masked alpha test then compares against.
#ifdef STUDIO_RIGID_INSTANCING
flat in float vInstanceBlend;
#else
uniform float uBlend;
#endif

out vec4 oColor;

void main()
{
    // Matches the fixed function path: per vertex studio lighting modulating the skin,
    // with the texture alpha left alone for the alpha test on masked textures.
    vec4 texel = texture(uTexture, vUv);

#ifdef STUDIO_RIGID_INSTANCING
    float blend = vInstanceBlend;
#else
    float blend = uBlend;
#endif

    vec3 color = texel.rgb * vColor;

    if (vLit > 0.5)
    {
        vec3 normal = normalize(vViewNormal);
        float facing = abs(dot(normal, normalize(-vViewPos)));

        // Surfaces facing the sky are brighter, those facing the floor are in shade
        color *= mix(0.72, 1.18, clamp(vSkyFacing * 0.5 + 0.5, 0.0, 1.0));

        // Soft shading towards the silhouette, then a thin rim light on its edge
        color *= mix(0.82, 1.0, facing);
        color += vColor * pow(1.0 - facing, 4.0) * 0.25;
    }

    oColor = Studio_ApplyFog(vec4(color, texel.a * blend));
}
