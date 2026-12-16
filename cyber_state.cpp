// CYBER: writes <gamedir>\cyber_state.txt for the launcher (Discord status).
// Call CyberState_Frame(&gEngfuncs) once per frame from HUD_Frame.
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "wrect.h"
#include "cdll_int.h"
#include "net_api.h"
#include "netadr.h"

void CyberState_Frame(cl_enginefunc_t* eng)
{
    static DWORD last = 0;
    static char prev[512] = "";

    DWORD now = GetTickCount();
    if (!eng || !eng->pNetAPI || now - last < 1000) return;
    last = now;

    net_status_t st;
    memset(&st, 0, sizeof(st));
    eng->pNetAPI->Status(&st);

    int connected = 0, players = 0, maxPlayers = 0;
    char ip[64] = "";
    char map[64] = "";

    if (st.connected && st.remote_address.type == NA_IP)
    {
        const unsigned char* a = (const unsigned char*)st.remote_address.ip;
        const unsigned char* p = (const unsigned char*)&st.remote_address.port; // network byte order
        _snprintf_s(ip, sizeof(ip), _TRUNCATE, "%u.%u.%u.%u:%u",
                    a[0], a[1], a[2], a[3], (p[0] << 8) | p[1]);
        connected = 1;

        const char* level = eng->pfnGetLevelName();   // "maps/de_dust2.bsp"
        if (level && *level)
        {
            const char* slash = strrchr(level, '/');
            strncpy_s(map, sizeof(map), slash ? slash + 1 : level, _TRUNCATE);
            char* dot = strrchr(map, '.');
            if (dot) *dot = 0;
        }

        maxPlayers = eng->GetMaxClients();
        for (int i = 1; i <= maxPlayers && i <= 32; i++)
        {
            hud_player_info_t info;
            memset(&info, 0, sizeof(info));
            eng->pfnGetPlayerInfo(i, &info);
            if (info.name && info.name[0]) players++;
        }
    }

    char text[512];
    _snprintf_s(text, sizeof(text), _TRUNCATE,
                "connected=%d\nip=%s\nmap=%s\nplayers=%d\nmax=%d\n",
                connected, ip, map, players, maxPlayers);
    if (strcmp(text, prev) == 0) return;   // nothing changed

    char path[MAX_PATH], tmp[MAX_PATH];
    _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\cyber_state.txt", eng->pfnGetGameDirectory());
    _snprintf_s(tmp, sizeof(tmp), _TRUNCATE, "%s.tmp", path);

    FILE* f = NULL;
    if (fopen_s(&f, tmp, "w") != 0 || !f) return;
    fputs(text, f);
    fclose(f);
    if (MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING))
        strcpy_s(prev, sizeof(prev), text);
}
