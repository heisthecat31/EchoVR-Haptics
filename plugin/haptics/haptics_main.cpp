// EchoVR-Haptics.dll: the haptics-only build of EchoTablet (build_haptics.bat). Haptic strength, FOV width / height
// and desktop eye, with their HAPTICS & VIEW page in Echo's settings (patches.cpp, desktop_eye.cpp), and none of
// the tablet (no MUSIC / TOOLS pages, personal disc, per-player volume or tablet package).
//
//  * Plugin loader: plugins\EchoVR-Haptics.dll, started from DllMain.
//  * nEVR (HAPTICS_NEVR): exports NvrPluginGetInfo / NvrPluginInit and starts from init.
//
// It is one or the other with EchoTablet.dll (which has the same haptics built in): if EchoTablet.dll is already
// loaded this one stays off, and EchoTablet.dll skips its haptics when this one is loaded first.
#include <windows.h>
#include "patches.h"

static void Start() {
    if (GetModuleHandleW(L"EchoTablet.dll")) return;     // EchoTablet has the same haptics: don't hook twice
    InitializeHaptics();
}

#ifdef HAPTICS_NEVR
#define NEVR_PLUGIN_EXPORTS
#include <nevr/plugin_interface.h>

NEVR_PLUGIN_API NvrPluginInfo NvrPluginGetInfo(void) {
    return { "EchoVR-Haptics", "Haptic strength, FOV and desktop eye, with their settings page (no tablet)", 1, 0, 2 };
}
NEVR_PLUGIN_API uint32_t NvrPluginGetApiVersion(void) { return NEVR_PLUGIN_API_VERSION; }
NEVR_PLUGIN_API uint32_t NvrPluginGetCapabilities(void) {
    return NEVR_PLUGIN_CAP_COSMETIC | NEVR_PLUGIN_CAP_HOOKS_ENGINE;
}
NEVR_PLUGIN_API int NvrPluginInit(const NvrGameContext *ctx) {
    if (ctx && (ctx->flags & (NEVR_HOST_IS_SERVER | NEVR_HOST_IS_HEADLESS | NEVR_HOST_PLATFORM_QUEST))) return 0;
    static bool started = false;
    if (started) return 0;
    started = true;
    HMODULE pinned = nullptr;                    // hooks point in here: never unload
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&NvrPluginGetInfo), &pinned);
    Start();
    return 0;
}

BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(self);
    return TRUE;
}
#else
BOOL WINAPI DllMain(HMODULE self, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        HMODULE pinned;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(DllMain), &pinned);
        Start();
    }
    return TRUE;
}
#endif
