#include "hud/PostFx.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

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

out vec4 oColor;

vec3 Scene(vec2 offset)
{
    return texture(uScene, vUv + offset * uPixel).rgb;
}

// Glossy floor: screen space reflections on surfaces that face up
uniform mat4 uProjection;
uniform vec3 uUp;
uniform float uFloor;
uniform vec3 uSunView; // towards the sun

vec3 ViewPos(vec2 uv)
{
    float dist = uProjection[3][2] / (texture(uDepth, uv).r * 2.0 - 1.0 + uProjection[2][2]);
    vec2 ndc = uv * 2.0 - 1.0;
    return vec3((ndc + vec2(uProjection[2][0], uProjection[2][1])) * dist / vec2(uProjection[0][0], uProjection[1][1]), -dist);
}

vec2 ScreenUv(vec3 p)
{
    vec2 ndc = vec2(uProjection[0][0], uProjection[1][1]) * p.xy / -p.z - vec2(uProjection[2][0], uProjection[2][1]);
    return ndc * 0.5 + 0.5;
}

// The difference to the closer neighbour, so edges do not bend the normal
vec3 Edge(vec3 p, vec2 step)
{
    vec3 a = ViewPos(vUv + step) - p;
    vec3 b = p - ViewPos(vUv - step);
    return abs(a.z) < abs(b.z) ? a : b;
}

vec3 FloorReflection(vec3 color)
{
    vec3 p = ViewPos(vUv);
    vec3 normal = normalize(cross(Edge(p, vec2(uPixel.x * 2.0, 0.0)), Edge(p, vec2(0.0, uPixel.y * 2.0))));
    float flatness = smoothstep(0.85, 0.94, dot(normal, uUp));

    // Only floors under the camera
    if (flatness <= 0.0 || dot(p, uUp) >= 0.0)
    {
        return color;
    }

    vec3 view = normalize(p);
    vec3 ray = reflect(view, uUp);
    float facing = clamp(dot(-view, uUp), 0.0, 1.0);

    float travelled = 0.0;
    float stride = 4.0;
    vec2 uv = vUv;
    bool found = false;

    for (int i = 0; i < 48; i++)
    {
        float next = travelled + stride;
        vec3 at = p + ray * next;
        if (at.z > -4.0)
        {
            break;
        }
        vec2 sampleUv = ScreenUv(at);
        if (any(lessThan(sampleUv, vec2(0.0))) || any(greaterThan(sampleUv, vec2(1.0))))
        {
            break;
        }
        uv = sampleUv;
        float depth = texture(uDepth, uv).r;
        float behind = ViewPos(uv).z - at.z;

        // Depth under 0.3 is the weapon in the hands
        if (depth > 0.3 && depth < 0.99999 && behind > 0.0 && behind < stride * 1.5 + 8.0)
        {
            // Narrow down to where the ray goes in
            float low = travelled;
            float high = next;
            for (int j = 0; j < 5; j++)
            {
                float middle = (low + high) * 0.5;
                vec3 m = p + ray * middle;
                if (ViewPos(ScreenUv(m)).z > m.z)
                {
                    high = middle;
                }
                else
                {
                    low = middle;
                }
            }
            uv = ScreenUv(p + ray * high);
            found = true;
            break;
        }
        travelled = next;
        stride *= 1.08;
    }

    // Rough polish: the further the ray travels, the softer the image
    float spread = clamp(2.0 + travelled / 60.0, 2.0, 10.0);
    vec3 reflected = vec3(0.0);
    for (int x = -2; x <= 2; x++)
    {
        for (int y = -2; y <= 2; y++)
        {
            reflected += texture(uScene, uv + vec2(x, y * 2) * spread * 0.5 * uPixel).rgb;
        }
    }
    reflected /= 25.0;

    // Where nothing on screen is hit the floor keeps only a soft sheen of its own, never a wrong picture.
    // Hits fade out towards the screen edges, so nothing pops while moving.
    float edge = min(min(uv.x, 1.0 - uv.x), min(uv.y, 1.0 - uv.y));
    float seen = found ? smoothstep(0.0, 0.12, edge) : 0.0;
    reflected = mix(color * 1.25 + vec3(0.02), reflected, seen);

    // A reflection only lights the floor up: what is dark above it never paints a big shadow
    reflected = max(reflected, color);

    float gloss = min(uFloor, 2.0) * flatness;

    float amount = mix(0.2, 0.4, pow(1.0 - facing, 2.0));
    vec3 glossy = mix(color, reflected, clamp(amount * gloss, 0.0, 1.0));

    // The shine of the sun
    glossy += vec3(1.0, 0.95, 0.85) * pow(max(dot(ray, uSunView), 0.0), 80.0) * 0.12 * min(gloss, 1.0);

    return glossy;
}

// Sun shadows: the depth of the player models as the sun sees them
uniform sampler2D uShadow;
uniform mat4 uViewToLight;
uniform float uShadows;

// The engine draws the sky as a cube around the camera. It is not a wall of the map: the contact
// shadow would outline its edges and the floor gloss would mirror its bottom face.
uniform mat3 uViewRotation;
uniform float uSkyDistance;

// Offset of this pixel from the camera, along the map's axes
vec3 WorldOffset()
{
    return ViewPos(vUv) * uViewRotation;
}

bool IsSky()
{
    if (uSkyDistance <= 0.0)
    {
        return false;
    }
    vec3 world = abs(WorldOffset());
    return max(world.x, max(world.y, world.z)) > uSkyDistance;
}

// Atmosphere, drawn over the map's own sky picture
uniform float uAtmosphere;
uniform vec3 uSunWorld; // towards the sun
uniform float uTime;

float Hash(vec2 p)
{
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float Noise(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash(i), Hash(i + vec2(1, 0)), f.x), mix(Hash(i + vec2(0, 1)), Hash(i + vec2(1, 1)), f.x), f.y);
}

float Clouds(vec2 p)
{
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 5; i++)
    {
        sum += Noise(p) * amplitude;
        p = mat2(1.6, 1.2, -1.2, 1.6) * p + 17.0;
        amplitude *= 0.5;
    }
    return sum;
}

// A dark sky picture means a night map: no bright haze or white clouds there
float Daylight(vec3 color)
{
    return smoothstep(0.08, 0.45, dot(color, vec3(0.299, 0.587, 0.114)));
}

vec3 HazeColor(vec3 dir, float day)
{
    float toSun = pow(max(dot(dir, uSunWorld), 0.0), 4.0);
    vec3 haze = mix(vec3(0.10, 0.12, 0.17), vec3(0.72, 0.79, 0.87), day);
    return mix(haze, vec3(1.0, 0.86, 0.66), toSun * 0.6 * day);
}

vec3 Sky(vec3 base, vec3 dir)
{
    float day = Daylight(base);
    float up = clamp(dir.z, 0.0, 1.0);

    // Deeper blue overhead
    vec3 color = base * mix(vec3(1.0), vec3(0.76, 0.87, 1.08), up * day);

    // Two layers of drifting clouds on a flat ceiling, lit from the sun's side
    vec2 plane = dir.xy / (max(dir.z, 0.0) + 0.16);
    vec2 drift = vec2(uTime * 0.008, uTime * 0.003);
    float body = Clouds(plane * 2.6 + drift);
    float cover = smoothstep(0.43, 0.70, body) * smoothstep(0.015, 0.16, dir.z);
    float toward = Clouds((plane + uSunWorld.xy * 0.06) * 2.6 + drift);
    float lit = clamp(0.55 + (body - toward) * 3.5, 0.0, 1.0);
    vec3 cloud = mix(mix(vec3(0.06, 0.07, 0.11), vec3(0.62, 0.67, 0.76), day), mix(vec3(0.16, 0.18, 0.24), vec3(1.0, 0.97, 0.92), day), lit);
    float wisps = smoothstep(0.55, 0.9, Clouds(plane * vec2(0.7, 2.6) - drift * 1.7)) * smoothstep(0.1, 0.4, dir.z);
    color = mix(color, cloud, wisps * 0.25);
    color = mix(color, cloud, cover * 0.88);

    // Sun: a disc, a tight glow and a wide one, dimmed behind clouds
    float s = max(dot(dir, uSunWorld), 0.0);
    float open = 1.0 - cover * 0.85;
    vec3 sunColor = vec3(1.0, 0.93, 0.78);
    color += sunColor * day * open * (smoothstep(0.99965, 0.99988, s) + pow(s, 900.0) * 0.28 + pow(s, 14.0) * 0.07);

    // Thick air along the horizon, which also hides the corners of the sky cube
    float haze = pow(1.0 - up, 6.0);
    color = mix(color, HazeColor(dir, day), haze * 0.6);

    // Breaks up color bands
    return color + (Hash(gl_FragCoord.xy) - 0.5) / 255.0;
}

float SunShadow(vec3 p)
{
    vec3 s = (uViewToLight * vec4(p, 1.0)).xyz * 0.5 + 0.5;
    if (any(lessThan(s, vec3(0.0))) || any(greaterThan(s, vec3(1.0))))
    {
        return 0.0;
    }

    float shadow = 0.0;
    for (int x = -2; x <= 2; x++)
    {
        for (int y = -2; y <= 2; y++)
        {
            float caster = texture(uShadow, s.xy + vec2(x, y) * (0.8 / 2048.0)).r;
            // World units between the surface and what hides the sun from it
            float behind = (s.z - caster) * 4096.0;
            // The far limit keeps a shadow from passing through a floor to the one below
            shadow += step(4.0, behind) * (1.0 - smoothstep(160.0, 240.0, behind));
        }
    }
    return shadow / 25.0;
}

void main()
{
    vec3 color = Scene(vec2(0.0));

    // Sharpen
    vec3 near = (Scene(vec2(1, 0)) + Scene(vec2(-1, 0)) + Scene(vec2(0, 1)) + Scene(vec2(0, -1))) * 0.25;
    color += clamp(color - near, -0.08, 0.08) * 0.7;

    bool sky = IsSky();
    float depth = sky ? 1.0 : Depth(vec2(0.0));
    if (uFloor > 0.0 && depth > 0.3 && depth < 0.99999)
    {
        color = FloorReflection(color);
    }
    if (depth < 0.99999)
    {
        float z = Linear(depth);
        color *= ContactShadow(z);
        if (depth > 0.3 && uShadows > 0.0)
        {
            color *= 1.0 - SunShadow(ViewPos(vUv)) * 0.5;
        }
    }

    if (uAtmosphere > 0.0)
    {
        if (sky)
        {
            color = Sky(color, normalize(WorldOffset()));
        }
        else if (depth > 0.3 && depth < 0.99999)
        {
            // The same air in front of far walls, so they sit under this sky
            vec3 world = WorldOffset();
            float far = smoothstep(700.0, 3200.0, length(world));
            color = mix(color, HazeColor(normalize(world), Daylight(color * 1.5)), far * 0.22);
        }
    }

    oColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
)";

    void* g_context = nullptr;
    GLuint g_program = 0;
    GLuint g_texture = 0;
    GLuint g_depth = 0;
    GLuint g_shadow_map = 0;
    GLuint g_shadow_fbo = 0;
    constexpr int kShadowSize = 2048;
    std::vector<float> g_casters;

    GLfloat g_projection[16];
    GLfloat g_modelview[16];
    bool g_view_captured = false;

    // World to the sun's clip space: an orthographic box around origin, column-major
    void LightMatrix(const float* origin, const float* sun, float* out)
    {
        constexpr float kExtent = 1024.0f;
        constexpr float kRange = 2048.0f;

        // right = sun x up, up = right x sun
        float right[3] = {sun[1], -sun[0], 0.0f};
        const float length = std::sqrt(right[0] * right[0] + right[1] * right[1]);
        right[0] /= length;
        right[1] /= length;
        const float up[3] = {
            right[1] * sun[2] - right[2] * sun[1],
            right[2] * sun[0] - right[0] * sun[2],
            right[0] * sun[1] - right[1] * sun[0],
        };

        const float* axis[3] = {right, up, sun};
        const float scale[3] = {1.0f / kExtent, 1.0f / kExtent, 1.0f / kRange};
        for (int row = 0; row < 3; row++)
        {
            float offset = 0.0f;
            for (int col = 0; col < 3; col++)
            {
                out[col * 4 + row] = axis[row][col] * scale[row];
                offset -= axis[row][col] * origin[col] * scale[row];
            }
            out[12 + row] = offset;
        }
        out[3] = out[7] = out[11] = 0.0f;
        out[15] = 1.0f;
    }

    // out = light * inverse(view); the view matrix is only a rotation and a translation
    void ViewToLight(const float* light, float* out)
    {
        float inverse[16] = {};
        for (int row = 0; row < 3; row++)
        {
            for (int col = 0; col < 3; col++)
            {
                inverse[col * 4 + row] = g_modelview[row * 4 + col];
                inverse[12 + row] -= g_modelview[row * 4 + col] * g_modelview[12 + col];
            }
        }
        inverse[15] = 1.0f;

        for (int col = 0; col < 4; col++)
        {
            for (int row = 0; row < 4; row++)
            {
                out[col * 4 + row] = 0.0f;
                for (int k = 0; k < 4; k++)
                {
                    out[col * 4 + row] += light[k * 4 + row] * inverse[col * 4 + k];
                }
            }
        }
    }

    // Draws the casters into the shadow map. Call inside glPushAttrib.
    bool DrawShadowMap(const float* light)
    {
        GLint previous_draw = 0;
        GLint previous_read = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous_draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous_read);

        glBindFramebuffer(GL_FRAMEBUFFER, g_shadow_fbo);
        const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (complete)
        {
            glUseProgram(0);
            glViewport(0, 0, kShadowSize, kShadowSize);
            glDisable(GL_BLEND);
            glDisable(GL_ALPHA_TEST);
            glDisable(GL_CULL_FACE);
            glDisable(GL_SCISSOR_TEST);
            glDisable(GL_STENCIL_TEST);
            glDisable(GL_FOG);
            glDisable(GL_POLYGON_OFFSET_FILL);
            glEnable(GL_DEPTH_TEST);
            glDepthFunc(GL_LESS);
            glDepthRange(0.0, 1.0);
            glDepthMask(GL_TRUE);
            glClearDepth(1.0);
            glClear(GL_DEPTH_BUFFER_BIT);

            glMatrixMode(GL_PROJECTION);
            glPushMatrix();
            glLoadMatrixf(light);
            glMatrixMode(GL_MODELVIEW);
            glPushMatrix();
            glLoadIdentity();

            glBegin(GL_TRIANGLES);
            for (size_t i = 0; i + 2 < g_casters.size(); i += 3)
            {
                glVertex3fv(&g_casters[i]);
            }
            glEnd();

            glPopMatrix();
            glMatrixMode(GL_PROJECTION);
            glPopMatrix();
        }

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previous_draw));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previous_read));
        return complete;
    }

    void CreateShadowMap()
    {
        GLint previous_texture = 0;
        GLint previous_draw = 0;
        GLint previous_read = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous_texture);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &previous_draw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous_read);

        glGenTextures(1, &g_shadow_map);
        glBindTexture(GL_TEXTURE_2D, g_shadow_map);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, kShadowSize, kShadowSize, 0, GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);

        glGenFramebuffers(1, &g_shadow_fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, g_shadow_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, g_shadow_map, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(previous_draw));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(previous_read));
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(previous_texture));
    }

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
            g_shadow_map = 0;
            g_shadow_fbo = 0;
            if (context && ncl_gl::EnsureLoaded() && GLAD_GL_VERSION_3_0)
            {
                g_program = ncl_gl::LinkProgram(kVertex, kFragment, nullptr, 0);
                if (g_program)
                {
                    glGenTextures(1, &g_texture);
                    glGenTextures(1, &g_depth);
                    CreateShadowMap();
                }
            }
        }
        return g_program != 0;
    }
} // namespace

std::vector<float>& hud::ShadowCasters()
{
    return g_casters;
}

void hud::CaptureView()
{
    // This runs before anything else may have loaded OpenGL: the pointers are null until then
    if (!ncl_gl::EnsureLoaded())
    {
        return;
    }

    glGetFloatv(GL_PROJECTION_MATRIX, g_projection);
    glGetFloatv(GL_MODELVIEW_MATRIX, g_modelview);
    g_view_captured = true;
}

namespace
{
    void LogState(const char* state, int camera)
    {
        static char last[96];
        char now[96];
        std::snprintf(now, sizeof(now), "%s camera=%d", state, camera);
        if (std::strcmp(now, last) == 0)
        {
            return;
        }
        std::strcpy(last, now);

        if (FILE* f = std::fopen("cyber_gfx.txt", "a"))
        {
            std::fprintf(f, "%lds %s\n", static_cast<long>(std::clock() / CLOCKS_PER_SEC), now);
            std::fclose(f);
        }
    }
} // namespace

void hud::DrawPostFx(float floor_gloss, bool shadows, bool sky, const float* origin, const float* sun)
{
    if (!EnsureResources())
    {
        LogState("no shader", g_view_captured);
        g_casters.clear();
        return;
    }

    // A multisampled framebuffer object cannot be copied from
    GLint framebuffer = 0;
    GLint samples = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &framebuffer);
    glGetIntegerv(GL_SAMPLE_BUFFERS, &samples);
    if (framebuffer != 0 && samples != 0)
    {
        LogState("multisampled framebuffer", g_view_captured);
        g_casters.clear();
        return;
    }

    GLint viewport[4];
    GLint previous_program = 0;
    GLint previous_active = 0;
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &previous_active);

    LogState("drawing", g_view_captured);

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

    float view_to_light[16] = {};
    bool shadowed = false;
    if (shadows && g_view_captured && !g_casters.empty())
    {
        float light[16];
        LightMatrix(origin, sun, light);
        ViewToLight(light, view_to_light);
        shadowed = DrawShadowMap(light);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
    }
    g_casters.clear();

    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, g_shadow_map);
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

    // Third column of the view matrix is the world's up axis seen from the camera
    glUniformMatrix4fv(glGetUniformLocation(g_program, "uProjection"), 1, GL_FALSE, g_projection);
    glUniform3f(glGetUniformLocation(g_program, "uUp"), g_modelview[8], g_modelview[9], g_modelview[10]);
    glUniform1f(glGetUniformLocation(g_program, "uFloor"), g_view_captured ? floor_gloss : 0.0f);
    glUniform1i(glGetUniformLocation(g_program, "uShadow"), 2);
    glUniform1f(glGetUniformLocation(g_program, "uShadows"), shadowed ? 1.0f : 0.0f);
    glUniformMatrix4fv(glGetUniformLocation(g_program, "uViewToLight"), 1, GL_FALSE, view_to_light);

    // The sky cube sits at about 0.57 of the far plane (the map's zmax) on every axis
    const float far_plane = g_projection[14] / (g_projection[10] + 1.0f);
    const float sky_distance = std::isfinite(far_plane) && far_plane > 0.0f ? far_plane * 0.5f : 0.0f;
    const float view_rotation[9] = {
        g_modelview[0], g_modelview[1], g_modelview[2],
        g_modelview[4], g_modelview[5], g_modelview[6],
        g_modelview[8], g_modelview[9], g_modelview[10],
    };
    glUniformMatrix3fv(glGetUniformLocation(g_program, "uViewRotation"), 1, GL_FALSE, view_rotation);
    glUniform1f(glGetUniformLocation(g_program, "uSkyDistance"), sky_distance);

    glUniform1f(glGetUniformLocation(g_program, "uAtmosphere"), sky && sky_distance > 0.0f ? 1.0f : 0.0f);
    glUniform3f(glGetUniformLocation(g_program, "uSunWorld"), -sun[0], -sun[1], -sun[2]);
    // Wrapped so that the cloud noise keeps its precision
    glUniform1f(glGetUniformLocation(g_program, "uTime"), static_cast<float>(std::fmod(static_cast<double>(std::clock()) / CLOCKS_PER_SEC, 3600.0)));

    float view_sun[3];
    for (int row = 0; row < 3; row++)
    {
        view_sun[row] = -(g_modelview[row] * sun[0] + g_modelview[4 + row] * sun[1] + g_modelview[8 + row] * sun[2]);
    }
    glUniform3fv(glGetUniformLocation(g_program, "uSunView"), 1, view_sun);
    g_view_captured = false;

    glBegin(GL_TRIANGLES);
    glVertex2f(-1.0f, -1.0f);
    glVertex2f(3.0f, -1.0f);
    glVertex2f(-1.0f, 3.0f);
    glEnd();

    glUseProgram(static_cast<GLuint>(previous_program));
    glPopAttrib();
    glActiveTexture(static_cast<GLenum>(previous_active));
}
