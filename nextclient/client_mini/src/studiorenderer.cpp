#include "main.h"
#include "fov.h"
#include "inspect.h"
#include "hud/PostFx.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#include <ncl_perf/profiler.h>

#include <goldsrc/engine/model.h>
#include <goldsrc/entity.h>
#include <goldsrc/format/studio.h>
#include <goldsrc/studio_api.h>

namespace
{
    goldsrc::studiohdr_t* GetTextureHeader(goldsrc::model_t* model)
    {
        goldsrc::studiohdr_t* studiohdr = static_cast<goldsrc::studiohdr_t*>(IEngineStudio.Mod_Extradata(model));
        if (studiohdr == nullptr || studiohdr->textureindex != 0)
        {
            return studiohdr;
        }

        // textures are external, stored in <model name>T.mdl
        char name[64 + 2];
        size_t len = strlen(model->name);
        if (len < 4 || len + 2 > sizeof(name))
        {
            return nullptr;
        }

        strcpy(name, model->name);
        strcpy(name + len - 4, "T.mdl");

        goldsrc::model_t* texture_model = IEngineStudio.Mod_ForName(name, false);
        if (texture_model == nullptr)
        {
            return nullptr;
        }

        return static_cast<goldsrc::studiohdr_t*>(IEngineStudio.Mod_Extradata(texture_model));
    }

    // R_GLStudioDrawPoints alpha-tests masked meshes against fixed 0.5 while their fragment alpha is modulated
    // by r_blend, so renderamt < 128 discards every fragment and the mesh disappears; for non-normal rendermodes
    // the mask is dropped for the draw and transparent texels are resolved by blending instead (texel alpha is 0)
    bool ShouldUnmaskTextures(goldsrc::cl_entity_t* entity, int flags)
    {
        return (flags & goldsrc::STUDIO_RENDER) && entity->curstate.rendermode != goldsrc::kRenderNormal && entity->model != nullptr &&
               entity->model->type == goldsrc::mod_studio;
    }

    int UnmaskTextures(goldsrc::model_t* model, goldsrc::mstudiotexture_t** unmasked)
    {
        goldsrc::studiohdr_t* texturehdr = GetTextureHeader(model);
        if (texturehdr == nullptr)
        {
            return 0;
        }

        goldsrc::mstudiotexture_t* textures = reinterpret_cast<goldsrc::mstudiotexture_t*>((uint8_t*)texturehdr + texturehdr->textureindex);

        int count = 0;
        for (int i = 0; i < texturehdr->numtextures && count < goldsrc::MAXSTUDIOSKINS; i++)
        {
            if (textures[i].flags & goldsrc::STUDIO_NF_MASKED)
            {
                textures[i].flags &= ~goldsrc::STUDIO_NF_MASKED;
                unmasked[count++] = &textures[i];
            }
        }

        return count;
    }

    void RemaskTextures(goldsrc::mstudiotexture_t** unmasked, int count)
    {
        for (int i = 0; i < count; i++)
        {
            unmasked[i]->flags |= goldsrc::STUDIO_NF_MASKED;
        }
    }

    // Head, spine, two arms of two parts and two legs of two parts
    struct Part
    {
        const char* from;
        const char* to;
        float radius;
    };

    constexpr Part kParts[hud::kShadowParts] = {
        {"Bip01 Head", "Bip01 Head", 5.5f},         {"Bip01 Pelvis", "Bip01 Neck", 7.5f},
        {"Bip01 L UpperArm", "Bip01 L Forearm", 3.0f}, {"Bip01 L Forearm", "Bip01 L Hand", 2.5f},
        {"Bip01 R UpperArm", "Bip01 R Forearm", 3.0f}, {"Bip01 R Forearm", "Bip01 R Hand", 2.5f},
        {"Bip01 L Thigh", "Bip01 L Calf", 4.5f},      {"Bip01 L Calf", "Bip01 L Foot", 3.5f},
        {"Bip01 R Thigh", "Bip01 R Calf", 4.5f},      {"Bip01 R Calf", "Bip01 R Foot", 3.5f},
    };

    // The same parts for a standing body without bones: forward, left, height from the origin
    constexpr float kStanding[hud::kShadowParts][6] = {
        {0, 0, 29, 0, 0, 30},     {0, 0, 0, 0, 0, 22},       {0, 9, 20, 4, 11, 8},     {4, 11, 8, 14, 3, 12},
        {0, -9, 20, 4, -11, 8},   {4, -11, 8, 12, -3, 12},   {0, 4, -2, 1, 5, -18},    {1, 5, -18, 0, 5, -34},
        {0, -4, -2, 1, -5, -18},  {1, -5, -18, 0, -5, -34},
    };

    struct Pose
    {
        hud::ShadowBody body;
        int frame;
    };

    Pose g_Poses[33];
    int g_Frame = 1;

    // Takes the animated skeleton of the player that was just drawn
    void CapturePose(int player)
    {
        goldsrc::cl_entity_t* entity = IEngineStudio.GetCurrentEntity();
        if (player < 1 || player > 32 || entity == nullptr || entity->model == nullptr)
        {
            return;
        }

        const goldsrc::studiohdr_t* header = static_cast<goldsrc::studiohdr_t*>(IEngineStudio.Mod_Extradata(entity->model));
        const float* bones = reinterpret_cast<const float*>(IEngineStudio.StudioGetBoneTransform());
        if (header == nullptr || bones == nullptr || header->numbones > 128)
        {
            return;
        }

        const goldsrc::mstudiobone_t* names =
            reinterpret_cast<const goldsrc::mstudiobone_t*>(reinterpret_cast<const uint8_t*>(header) + header->boneindex);

        const auto find = [&](const char* name, float* out) {
            for (int i = 0; i < header->numbones; i++)
            {
                if (strcmp(names[i].name, name) == 0)
                {
                    for (int row = 0; row < 3; row++)
                    {
                        out[row] = bones[i * 12 + row * 4 + 3];
                    }
                    return true;
                }
            }
            return false;
        };

        Pose& pose = g_Poses[player];
        for (int i = 0; i < hud::kShadowParts; i++)
        {
            // A model with another skeleton falls back to the standing shape
            if (!find(kParts[i].from, pose.body.a[i]) || !find(kParts[i].to, pose.body.b[i]))
            {
                return;
            }
            pose.body.a[i][3] = kParts[i].radius;
        }
        pose.frame = g_Frame;
    }

    void StandingBody(hud::ShadowBody& body, const float* origin, float yaw, bool ducking)
    {
        const float angle = yaw * 0.01745329f;
        const float cs = std::cos(angle);
        const float sn = std::sin(angle);

        for (int i = 0; i < hud::kShadowParts; i++)
        {
            for (int end = 0; end < 2; end++)
            {
                const float* local = kStanding[i] + end * 3;
                float* out = end == 0 ? body.a[i] : body.b[i];
                out[0] = origin[0] + local[0] * cs - local[1] * sn;
                out[1] = origin[1] + local[0] * sn + local[1] * cs;
                out[2] = origin[2] + local[2] * (ducking ? 0.55f : 1.0f);
            }
            body.a[i][3] = kParts[i].radius;
        }
    }
} // namespace

int CollectShadowBodies(hud::ShadowBody* out, const float* local_origin, float yaw, bool ducking, bool local_alive)
{
    struct Found
    {
        float distance;
        int player;
    };
    Found found[32];
    int count = 0;

    goldsrc::cl_entity_t* local = gEngfuncs.GetLocalPlayer();
    const int frame = g_Frame++;
    if (local == nullptr)
    {
        return 0;
    }

    for (int i = 1; i <= gEngfuncs.GetMaxClients() && i <= 32; i++)
    {
        goldsrc::cl_entity_t* entity = gEngfuncs.GetEntityByIndex(i);
        if (i == local->index)
        {
            if (local_alive)
            {
                found[count++] = {0.0f, i};
            }
            continue;
        }
        // Only living players that the server still sends
        if (entity == nullptr || entity->model == nullptr || entity->curstate.messagenum != local->curstate.messagenum ||
            entity->curstate.solid == 0)
        {
            continue;
        }

        const float dx = entity->origin[0] - local_origin[0];
        const float dy = entity->origin[1] - local_origin[1];
        found[count++] = {dx * dx + dy * dy, i};
    }

    std::sort(found, found + count, [](const Found& a, const Found& b) { return a.distance < b.distance; });
    count = std::min(count, hud::kShadowBodies);

    for (int n = 0; n < count; n++)
    {
        const int i = found[n].player;
        hud::ShadowBody& body = out[n];

        if (g_Poses[i].frame == frame && i != local->index)
        {
            body = g_Poses[i].body;
        }
        else if (i == local->index)
        {
            StandingBody(body, local_origin, yaw, ducking);
        }
        else
        {
            goldsrc::cl_entity_t* entity = gEngfuncs.GetEntityByIndex(i);
            StandingBody(body, entity->origin, entity->angles[1], entity->curstate.usehull == 1);
        }

        for (int axis = 0; axis < 3; axis++)
        {
            body.center[axis] = body.a[1][axis];
        }
        body.center[3] = 56.0f;
    }

    return count;
}

int StudioDrawModel(int flags)
{
    NCL_PROFILE_NAMED_SCOPE("Studio client model callback");

    goldsrc::cl_entity_t* entity = IEngineStudio.GetCurrentEntity();

    if (entity == IEngineStudio.GetViewEntity())
    {
        // StudioSetRenderamt recalculates r_blend via CL_FxBlend, which returns renderamt regardless of rendermode;
        // calling it for goldsrc::kRenderNormal (renderamt 0) zeroes r_blend and alpha test discards masked meshes entirely
        if (entity->curstate.rendermode != goldsrc::kRenderNormal)
        {
            IEngineStudio.StudioSetRenderamt(entity->curstate.renderamt);
        }

        InspectThink();
    }

    if (ShouldUnmaskTextures(entity, flags))
    {
        goldsrc::mstudiotexture_t* unmasked[goldsrc::MAXSTUDIOSKINS];
        int count = UnmaskTextures(entity->model, unmasked);

        int result = g_OriginalStudio.StudioDrawModel(flags);

        RemaskTextures(unmasked, count);
        return result;
    }

    return g_OriginalStudio.StudioDrawModel(flags);
}

int StudioDrawPlayer(int flags, goldsrc::entity_state_t* pplayer)
{
    NCL_PROFILE_NAMED_SCOPE("Studio client player callback");

    goldsrc::cl_entity_t* entity = IEngineStudio.GetCurrentEntity();

    if (entity != nullptr && ShouldUnmaskTextures(entity, flags))
    {
        goldsrc::mstudiotexture_t* unmasked[goldsrc::MAXSTUDIOSKINS];
        int count = UnmaskTextures(entity->model, unmasked);

        int result = g_OriginalStudio.StudioDrawPlayer(flags, pplayer);

        RemaskTextures(unmasked, count);
        return result;
    }

    const int result = g_OriginalStudio.StudioDrawPlayer(flags, pplayer);
    if (result != 0 && (flags & goldsrc::STUDIO_RENDER) != 0 && pplayer != nullptr)
    {
        CapturePose(pplayer->number);
    }
    return result;
}
