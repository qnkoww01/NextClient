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

out vec4 oColor;

// Sun shadows of players, on whatever is behind them: floor, walls, props. All in view space.
uniform vec3 uSun; // towards the sun
uniform int uBodies;
uniform vec4 uCenter[8];
uniform vec4 uPartA[80];
uniform vec4 uPartB[80];

// Closest distance between the ray from p towards the sun and the segment a-b
float RaySegment(vec3 p, vec3 a, vec3 b)
{
    vec3 v = b - a;
    vec3 w = p - a;
    float vv = max(dot(v, v), 0.001);
    float uv = dot(uSun, v);
    float uw = dot(uSun, w);
    float vw = dot(v, w);
    float denom = vv - uv * uv;
    float t = denom > 0.001 ? clamp((vw - uv * uw) / denom, 0.0, 1.0) : 0.0;
    float s = max(t * uv - uw, 0.0);
    t = clamp((vw + s * uv) / vv, 0.0, 1.0);
    return length(w + uSun * s - v * t);
}

float PointSegment(vec3 p, vec3 a, vec3 b)
{
    vec3 v = b - a;
    float t = clamp(dot(p - a, v) / max(dot(v, v), 0.001), 0.0, 1.0);
    return length(p - a - v * t);
}

float SunShadow(vec3 p)
{
    float shadow = 0.0;
    for (int i = 0; i < uBodies; i++)
    {
        // Skip bodies the ray cannot reach; 400 units is the longest shadow
        vec3 to = uCenter[i].xyz - p;
        float along = clamp(dot(to, uSun), 0.0, 400.0);
        if (length(to - uSun * along) > uCenter[i].w)
        {
            continue;
        }

        float cover = 0.0;
        bool own = false;
        for (int j = i * 10; j < i * 10 + 10; j++)
        {
            float radius = uPartA[j].w;
            // The body does not shade itself
            own = own || PointSegment(p, uPartA[j].xyz, uPartB[j].xyz) < radius + 2.0;
            float gap = RaySegment(p, uPartA[j].xyz, uPartB[j].xyz);
            cover = max(cover, 1.0 - smoothstep(radius * 0.7, radius * 1.3, gap));
        }
        if (!own)
        {
            shadow = max(shadow, cover * (1.0 - smoothstep(250.0, 400.0, along)));
        }
    }
    return shadow;
}

vec3 Scene(vec2 offset)
{
    return texture(uScene, vUv + offset * uPixel).rgb;
}

// Glossy floor: screen space reflections on surfaces that face up
uniform mat4 uProjection;
uniform vec3 uUp;
uniform float uFloor;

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
    vec3 normal = normalize(cross(Edge(p, vec2(uPixel.x, 0.0)), Edge(p, vec2(0.0, uPixel.y))));
    float flatness = smoothstep(0.93, 0.98, dot(normal, uUp));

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

    // Nothing hit: only the sky may be reflected
    if (!found && texture(uDepth, uv).r <= 0.99999)
    {
        return color;
    }

    vec3 reflected = texture(uScene, uv).rgb * 0.4;
    reflected += texture(uScene, uv + vec2(1.5, 0.0) * uPixel).rgb * 0.15;
    reflected += texture(uScene, uv - vec2(1.5, 0.0) * uPixel).rgb * 0.15;
    reflected += texture(uScene, uv + vec2(0.0, 2.5) * uPixel).rgb * 0.15;
    reflected += texture(uScene, uv - vec2(0.0, 2.5) * uPixel).rgb * 0.15;

    // Weak looking straight down, strong at a low angle
    float amount = mix(0.12, 0.75, pow(1.0 - facing, 3.0));
    vec2 border = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(0.0), vec2(0.08), 1.0 - uv);

    return mix(color, reflected, clamp(amount * uFloor, 0.0, 1.0) * flatness * border.x * border.y);
}

void main()
{
    vec3 color = Scene(vec2(0.0));

    // Sharpen
    vec3 near = (Scene(vec2(1, 0)) + Scene(vec2(-1, 0)) + Scene(vec2(0, 1)) + Scene(vec2(0, -1))) * 0.25;
    color += clamp(color - near, -0.08, 0.08) * 0.7;

    float depth = Depth(vec2(0.0));
    if (uFloor > 0.0 && depth > 0.3 && depth < 0.99999)
    {
        color = FloorReflection(color);
    }
    if (depth < 0.99999)
    {
        float z = Linear(depth);
        color *= ContactShadow(z);
        if (depth > 0.3 && uBodies > 0)
        {
            color *= 1.0 - SunShadow(ViewPos(vUv)) * 0.5;
        }
    }

    oColor = vec4(clamp(color, 0.0, 1.0), 1.0);
}
)";

    void* g_context = nullptr;
    GLuint g_program = 0;
    GLuint g_texture = 0;
    GLuint g_depth = 0;

    GLfloat g_projection[16];
    GLfloat g_modelview[16];
    bool g_view_captured = false;

    // World to camera; w = 0 for directions
    void ToView(const float* in, float w, float* out)
    {
        for (int row = 0; row < 3; row++)
        {
            out[row] = g_modelview[row] * in[0] + g_modelview[4 + row] * in[1] + g_modelview[8 + row] * in[2] + g_modelview[12 + row] * w;
        }
    }

    void UploadShadows(const hud::ShadowBody* bodies, int count, const float* sun)
    {
        static float a[hud::kShadowBodies * hud::kShadowParts][4];
        static float b[hud::kShadowBodies * hud::kShadowParts][4];
        static float center[hud::kShadowBodies][4];

        for (int i = 0; i < count; i++)
        {
            ToView(bodies[i].center, 1.0f, center[i]);
            center[i][3] = bodies[i].center[3];
            for (int j = 0; j < hud::kShadowParts; j++)
            {
                const int k = i * hud::kShadowParts + j;
                ToView(bodies[i].a[j], 1.0f, a[k]);
                ToView(bodies[i].b[j], 1.0f, b[k]);
                a[k][3] = bodies[i].a[j][3];
                b[k][3] = 0.0f;
            }
        }

        const float back[3] = {-sun[0], -sun[1], -sun[2]};
        float view_sun[3];
        ToView(back, 0.0f, view_sun);

        glUniform3fv(glGetUniformLocation(g_program, "uSun"), 1, view_sun);
        glUniform1i(glGetUniformLocation(g_program, "uBodies"), count);
        if (count > 0)
        {
            glUniform4fv(glGetUniformLocation(g_program, "uCenter"), count, &center[0][0]);
            glUniform4fv(glGetUniformLocation(g_program, "uPartA"), count * hud::kShadowParts, &a[0][0]);
            glUniform4fv(glGetUniformLocation(g_program, "uPartB"), count * hud::kShadowParts, &b[0][0]);
        }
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

void hud::CaptureView()
{
    glGetFloatv(GL_PROJECTION_MATRIX, g_projection);
    glGetFloatv(GL_MODELVIEW_MATRIX, g_modelview);
    g_view_captured = true;
}

void hud::DrawPostFx(float floor_gloss, const ShadowBody* bodies, int body_count, const float* sun)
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

    // Third column of the view matrix is the world's up axis seen from the camera
    glUniformMatrix4fv(glGetUniformLocation(g_program, "uProjection"), 1, GL_FALSE, g_projection);
    glUniform3f(glGetUniformLocation(g_program, "uUp"), g_modelview[8], g_modelview[9], g_modelview[10]);
    glUniform1f(glGetUniformLocation(g_program, "uFloor"), g_view_captured ? floor_gloss : 0.0f);
    UploadShadows(bodies, g_view_captured ? body_count : 0, sun);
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
