#include "sdw_classes.h"

u16 g_texCount;
Mesh *g_texObjects[512];
uptr g_texKeys[512];

/* the cached mesh built for a model resource, or 0. */
void *Texture_FindByResource(Model *model)
{
    u32 i = 0;
    do {
        if (g_texKeys[i] == (uptr)model)
            return g_texObjects[i];
        i++;
    } while (i < g_texCount);
    return 0;
}

/* registers alias as another key of resource's mesh (a mod's private scaled model renders the same mesh) */
bool Texture_AliasResource(Model *resource, Model *alias)
{
    Mesh *mesh = (Mesh *)Texture_FindByResource(resource);

    if (mesh == 0 || g_texCount >= 512)
        return false;
    g_texKeys[g_texCount] = (uptr)alias;
    g_texObjects[g_texCount] = mesh;
    g_texCount++;
    return true;
}
