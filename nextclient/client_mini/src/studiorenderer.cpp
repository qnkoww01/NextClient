#include "main.h"
#include "fov.h"
#include "inspect.h"
#include "hud/PostFx.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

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

    // Adds the mesh of the player, as posed right now, to this frame's shadow casters
    void AddShadowMesh(int player)
    {
        goldsrc::cl_entity_t* entity = IEngineStudio.GetCurrentEntity();
        if (player < 1 || player > 32 || entity == nullptr)
        {
            return;
        }

        // The model the player is drawn with, which may differ from entity->model
        goldsrc::model_t* model = IEngineStudio.SetupPlayerModel(player - 1);
        if (model == nullptr)
        {
            model = entity->model;
        }
        if (model == nullptr || model->type != goldsrc::mod_studio)
        {
            return;
        }

        const uint8_t* data = static_cast<const uint8_t*>(IEngineStudio.Mod_Extradata(model));
        const float* bones = reinterpret_cast<const float*>(IEngineStudio.StudioGetBoneTransform());
        if (data == nullptr || bones == nullptr)
        {
            return;
        }

        const auto* header = reinterpret_cast<const goldsrc::studiohdr_t*>(data);
        std::vector<float>& out = hud::ShadowCasters();
        const auto* bodyparts = reinterpret_cast<const goldsrc::mstudiobodyparts_t*>(data + header->bodypartindex);

        static float world[2048][3];
        for (int part = 0; part < header->numbodyparts; part++)
        {
            const goldsrc::mstudiobodyparts_t& bodypart = bodyparts[part];
            if (bodypart.nummodels <= 0 || bodypart.base <= 0)
            {
                continue;
            }

            const int index = (std::max(entity->curstate.body, 0) / bodypart.base) % bodypart.nummodels;
            const auto& submodel = reinterpret_cast<const goldsrc::mstudiomodel_t*>(data + bodypart.modelindex)[index];
            if (submodel.numverts <= 0 || submodel.numverts > 2048)
            {
                continue;
            }

            const uint8_t* vert_bone = data + submodel.vertinfoindex;
            const float* local = reinterpret_cast<const float*>(data + submodel.vertindex);
            for (int i = 0; i < submodel.numverts; i++)
            {
                const float* m = bones + vert_bone[i] * 12;
                const float* v = local + i * 3;
                for (int row = 0; row < 3; row++)
                {
                    world[i][row] = m[row * 4] * v[0] + m[row * 4 + 1] * v[1] + m[row * 4 + 2] * v[2] + m[row * 4 + 3];
                }
            }

            const auto* meshes = reinterpret_cast<const goldsrc::mstudiomesh_t*>(data + submodel.meshindex);
            for (int mesh = 0; mesh < submodel.nummesh; mesh++)
            {
                const short* commands = reinterpret_cast<const short*>(data + meshes[mesh].triindex);
                for (int count = *commands++; count != 0; count = *commands++)
                {
                    const bool fan = count < 0;
                    count = fan ? -count : count;
                    for (int i = 2; i < count; i++)
                    {
                        const int corners[3] = {fan ? 0 : i - 2, i - 1, i};
                        for (int corner : corners)
                        {
                            const int vertex = commands[corner * 4];
                            if (vertex < 0 || vertex >= submodel.numverts)
                            {
                                out.resize(out.size() - out.size() % 9);
                                return;
                            }
                            out.insert(out.end(), world[vertex], world[vertex] + 3);
                        }
                    }
                    commands += count * 4;
                }
            }
        }
    }
} // namespace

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

    if ((flags & goldsrc::STUDIO_RENDER) != 0 && entity != nullptr && pplayer != nullptr &&
        gEngfuncs.pfnGetCvarFloat("cyber_ultra") != 0.0f && gEngfuncs.pfnGetCvarFloat("ncl_postfx") != 0.0f && gEngfuncs.pfnGetCvarFloat("cyber_shadows") != 0.0f)
    {
        // Pose the body only: drawing the weapon afterwards overwrites the bones
        const int weapon = pplayer->weaponmodel;
        pplayer->weaponmodel = 0;
        if (g_OriginalStudio.StudioDrawPlayer(0, pplayer) != 0)
        {
            AddShadowMesh(pplayer->number);
        }
        pplayer->weaponmodel = weapon;
    }

    return g_OriginalStudio.StudioDrawPlayer(flags, pplayer);
}
