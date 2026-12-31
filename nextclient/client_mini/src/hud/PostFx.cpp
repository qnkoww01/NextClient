#include "hud/PostFx.h"

#include <ncl_gl/context.h>
#include <ncl_gl/loader.h>
#include <ncl_gl/program.h>

namespace
{
    const char* kVertex = R"(#version 130
out vec2 vUv;
void main()
{
    vUv = gl_Vertex.xy * 0.5 + 0.5;
    gl_Position = vec4(gl_Vertex.xy, 0.0, 1.0);
}
)";

    const char* kFragment = R"(#version 130
in vec2 vUv;
uniform sampler2D uScene;
uniform vec2 uPixel;
uniform sampler2D uDepth;

// Distance in world units, for the engine's near plane of 4
float Linear(float d)
{
    return 4.0 * 8192.0 / (8192.0 - d * (8192.0 - 4.0));
}

float Depth(vec2 offset)
{
    return texture(uDepth, vUv + offset * uPixel).r;
}

// Darkens creases and the places where things touch. Window depth is linear across a flat
// surface, so the average of two opposite samples leaves floors and walls alone.
float ContactShadow(float z)
{
    float radius = clamp(24.0 / z / uPixel.y * 0.5, 3.0, 48.0);
    float occlusion = 0.0;
    for (int i = 0; i < 8; i++)
    {
        float a = float(i) * 0.392699;
        vec2 o = vec2(cos(a), sin(a)) * radius * (0.35 + 0.65 * fract(float(i) * 0.618));
        float inside = z - Linear((Depth(o) + Depth(-o)) * 0.5);
        occlusion += smoothstep(0.3, 6.0, inside) * (1.0 - smoothstep(20.0, 48.0, inside));
    }
    return 1.0 - occlusion / 8.0 * 0.6;
}

// Streaks of light running down from bright sky
float SkyRays()
{
    vec2 toward = (vec2(0.5, 1.15) - vUv) / 24.0;
    vec2 at = vUv;
    float light = 0.0;
    for (int i = 0; i < 24; i++)
    {
        at += toward;
        if (at.y < 1.0 && texture(uDepth, at).r > 0.99999)
        {
            float luma = dot(texture(uScene, at).rgb, vec3(0.2126, 0.7152, 0.0722));
            light += max(luma - 0.55, 0.0) * (1.0 - float(i) / 24.0);
        }
    }
    return light / 12.0;
}
out vec4 oColor;

vec3 Scene(vec2 offset)
{
    return texture(uScene, vUv + offset * uPixel).rgb;
}

void main()
{
    vec3 color = Scene(vec2(0.0));

    // Sharpen
    vec3 near = (Scene(vec2(1, 0)) + Scene(vec2(-1, 0)) + Scene(vec2(0, 1)) + Scene(vec2(0, -1))) * 0.25;
    color += clamp(color - near, -0.08, 0.08) * 0.7;

    float depth = Depth(vec2(0.0));
    if (depth < 0.99999)
    {
        float z = Linear(depth);
        color *= ContactShadow(z);

        // Haze in the distance
        float haze = min(1.0 - exp(-max(z - 500.0, 0.0) / 4000.0), 0.3);
        color = mix(color, vec3(0.62, 0.68, 0.76), haze);
    }
    color += vec3(1.0, 0.9, 0.7) * SkyRays() * 0.5;

    // Soft bloom around bright areas, two rings of eight samples
    vec3 bloom = vec3(0.0);
    for (int i = 0; i < 8; i++)
    {
        float a = float(i) * 0.785398;
        vec2 dir = vec2(cos(a), sin(a));
        bloom += max(Scene(dir * 4.0) - 0.68, 0.0);
        bloom += max(Scene(dir * 10.0) - 0.68, 0.0) * 0.6;
    }
    color += bloom * 0.09;

    // Warm highlights, cool shadows
    float luma = dot(color, vec3(0.2126, 0.7152, 0.0722));
    color *= mix(vec3(0.95, 0.98, 1.06), vec3(1.05, 1.01, 0.95), smoothstep(0.15, 0.75, luma));

    // Gentle contrast and saturation
    color = mix(color, color * color * (3.0 - 2.0 * color), 0.18);
    color = mix(vec3(dot(color, vec3(0.2126, 0.7152, 0.0722))), color, 1.08);

    // Vignette
    vec2 d = vUv - 0.5;
    color *= 1.0 - dot(d, d) * 0.22;

    oColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
)";

    void* g_context = nullptr;
    GLuint g_program = 0;
    GLuint g_texture = 0;
    GLuint g_depth = 0;

    bool EnsureResources()
    {
        void* context = ncl_gl::CurrentContext();
        if (context != g_context)
        {
            // Objects of the old context went away with it
            g_context = context;
            g_program = 0;
            g_texture = 0;
            g_depth = 0;
            if (context && ncl_gl::EnsureLoaded() && GLAD_GL_VERSION_3_0)
            {
                g_program = ncl_gl::LinkProgram(kVertex, kFragment, nullptr, 0);
                if (g_program)
                {
                    glGenTextures(1, &g_texture);
                    glGenTextures(1, &g_depth);
                }
            }
        }
        return g_program != 0;
    }
} // namespace

void hud::DrawPostFx()
{
    if (!EnsureResources())
    {
        return;
    }

    // A multisampled framebuffer object cannot be copied from
    GLint framebuffer = 0;
    GLint samples = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
    if (framebuffer != 0 && samples != 0)
    {
        return;
    }

    GLint viewport[4];
    GLint previous_program = 0;
    GLint previous_active = 0;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previous_active);

    // Saves the texture bindings the engine caches, too
    glPushAttrib(GL_ALL_ATTRIB_BITS);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, viewport[0], viewport[1], viewport[2], viewport[3], 0);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, g_depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, viewport[0], viewport[1], viewport[2], viewport[3], 0);
    glActiveTexture(GL_TEXTURE0);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);

    glUseProgram(g_program);
    glUniform1i(glGetUniformLocation(g_program, "uScene"), 0);
    glUniform1i(glGetUniformLocation(g_program, "uDepth"), 1);
    glUniform2f(glGetUniformLocation(g_program, "uPixel"), 1.0f / viewport[2], 1.0f / viewport[3]);

    glBegin(GL_TRIANGLES);
    glVertex2f(-1.0f, -1.0f);
    glVertex2f(3.0f, -1.0f);
    glVertex2f(-1.0f, 3.0f);
    glEnd();

    glUseProgram(static_cast<GLuint>(previous_program));
    glPopAttrib();
    glActiveTexture(static_cast<GLenum>(previous_active));
}
