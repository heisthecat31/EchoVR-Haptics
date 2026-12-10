#include "patches.h"
#include "desktop_eye.h"
#include "detours.h"
#include <windows.h>
#include <atomic>
#include <thread>
#include <chrono>
#include <fstream>
#include <sstream>
#include <string>
#include <cstdlib>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <mutex>


// =============================================================
// SETTINGS
// The values are edited from a page we add to the in-game settings menu (menu_settings.json).
// The game only saves the settings its own code knows (settings_mp_v2.json is written field by
// field from a fixed struct), so we catch the menu's values when the game reads its "game"
// section and save them to a file of our own, echovr_haptics.json beside the game's settings.
// =============================================================
struct Setting {
    const char* key;    // menu path game|<key>, and the key in echovr_haptics.json
    float defaultValue, minValue, maxValue;
};

enum { S_HAPTIC, S_FOV_WIDTH, S_FOV_HEIGHT, S_DESKTOP_EYE, S_COUNT };
static const Setting SETTINGS[S_COUNT] = {
    { "hapticstrength", 1.4f, 0.0f, 5.0f },
    { "fovwidth",       1.0f, 0.5f, 2.0f },
    { "fovheight",      1.0f, 0.5f, 2.0f },
    { "desktopeye",     0.0f, 0.0f, 1.0f },   // 0 Left, 1 Right
};
static std::atomic<float> g_Values[S_COUNT];

static float Value(int s) { return g_Values[s].load(); }

// Markers our menu page is found by (current, and the first version's).
static const char* MENU_MARKER = "\"game|hapticstrength\"";
static const char* OLD_MENU_MARKER = "\"haptics|strength\"";

static std::string RealRow(const char* key, const char* name, float value, float lo, float hi, float step, const char* format) {
    char buf[512];
    snprintf(buf, sizeof(buf),
        "                {\n"
        "                    \"path\": \"game|%s\",\n"
        "                    \"name\": \"%s\",\n"
        "                    \"value\": %.2f,\n"
        "                    \"type\": \"REAL\",\n"
        "                    \"min\": %.2f,\n"
        "                    \"max\": %.2f,\n"
        "                    \"step\": %.2f,\n"
        "                    \"format\": \"%s\"\n"
        "                }", key, name, value, lo, hi, step, format);
    return buf;
}

static std::string ChoiceRow(const char* key, const char* name, int index, const char* valuesJson) {
    char buf[512];
    snprintf(buf, sizeof(buf),
        "                {\n"
        "                    \"path\": \"game|%s\",\n"
        "                    \"name\": \"%s\",\n"
        "                    \"idx\": %d,\n"
        "                    \"type\": \"STRING ARRAY\",\n"
        "                    \"values\": %s,\n"
        "                    \"wrap\": true\n"
        "                }", key, name, index, valuesJson);
    return buf;
}

static std::string MenuPage() {
    return std::string(
        "        {\n"
        "            \"name\": \"HAPTICS & VIEW\",\n"
        "            \"rows\": [\n")
        + RealRow("hapticstrength", "Haptic Strength", Value(S_HAPTIC), 0.0f, 5.0f, 0.1f, "%0.1f") + ",\n"
        + RealRow("fovwidth", "FOV Width (Restart)", Value(S_FOV_WIDTH), 0.5f, 2.0f, 0.05f, "%0.2f") + ",\n"
        + RealRow("fovheight", "FOV Height (Restart)", Value(S_FOV_HEIGHT), 0.5f, 2.0f, 0.05f, "%0.2f") + ",\n"
        + ChoiceRow("desktopeye", "Desktop Eye", (int)Value(S_DESKTOP_EYE), "[\"Left\", \"Right\"]") + "\n"
        + "            ]\n"
          "        }";
}

static std::wstring DirOf(HMODULE module) {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(module, buf, MAX_PATH);
    std::wstring p(buf, n);
    size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : p.substr(0, slash);
}

static std::wstring ExeDir() { return DirOf(nullptr); }

static std::wstring DllDir() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)&DllDir, &self);
    return DirOf(self);
}

// <game>\bin\win10\echovr.exe -> <game>\sourcedb\...\menu_settings.json
static std::wstring MenuSettingsPath() {
    return ExeDir() + L"\\..\\..\\sourcedb\\rad15\\json\\r14\\config\\uisettings\\menu_settings.json";
}

static std::wstring OurSettingsPath() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return L"";
    return std::wstring(buf) + L"\\rad\\loneecho\\echovr_haptics.json";
}

static std::mutex g_LogMutex;
static std::wstring g_LogPath;
#ifdef HAPTICS_ONLY
static void InitLogPath() { g_LogPath = DllDir() + L"\\EchoVR-Haptics.log"; }        // EchoVR-Haptics.dll
#else
static void InitLogPath() { g_LogPath = DllDir() + L"\\EchoTablet-Haptics.log"; }
#endif
void LogMessage(const char* fmt, ...) {
    char msg[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::lock_guard<std::mutex> lock(g_LogMutex);
    if (g_LogPath.empty()) return;
    std::ofstream f(g_LogPath, std::ios::app);
    if (f.is_open()) {
        char stamp[32];
        snprintf(stamp, sizeof(stamp), "%02d:%02d:%02d ", t.wHour, t.wMinute, t.wSecond);
        f << stamp << msg << "\n";
    }
}
#define Log LogMessage

static bool ReadFileText(const std::wstring& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

static bool WriteFileText(const std::wstring& path, const std::string& text) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return false;
    f << text;
    return f.good();
}

// Index of the bracket that closes the one at `open` ('{' or '['), skipping strings. npos if unbalanced.
static size_t MatchBracket(const std::string& s, size_t open) {
    char o = s[open], c = (o == '{') ? '}' : ']';
    int depth = 0;
    bool inStr = false;
    for (size_t i = open; i < s.size(); ++i) {
        char ch = s[i];
        if (inStr) {
            if (ch == '\\') ++i;
            else if (ch == '"') inStr = false;
            continue;
        }
        if (ch == '"') inStr = true;
        else if (ch == o) ++depth;
        else if (ch == c && --depth == 0) return i;
    }
    return std::string::npos;
}

// Position just after `"key"` and its ':' within [from, to), or npos.
static size_t FindKeyValue(const std::string& s, const std::string& key, size_t from, size_t to) {
    std::string quoted = "\"" + key + "\"";
    for (size_t p = s.find(quoted, from); p != std::string::npos && p < to; p = s.find(quoted, p + 1)) {
        size_t i = p + quoted.size();
        while (i < to && isspace((unsigned char)s[i])) ++i;
        if (i < to && s[i] == ':') {
            ++i;
            while (i < to && isspace((unsigned char)s[i])) ++i;
            return i;
        }
    }
    return std::string::npos;
}

static bool ReadNumber(const std::string& s, const std::string& key, float& out) {
    size_t v = FindKeyValue(s, key, 0, s.size());
    if (v == std::string::npos) return false;
    char* end = nullptr;
    double d = strtod(s.c_str() + v, &end);
    if (end == s.c_str() + v) return false;
    out = (float)d;
    return true;
}

static float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Choice settings hold an index; everything else is a slider value.
static float Normalise(int s, float v) {
    v = Clamp(v, SETTINGS[s].minValue, SETTINGS[s].maxValue);
    if (s == S_DESKTOP_EYE) v = (float)(int)(v + 0.5f);
    return v;
}

static void ApplySideEffects() {
    DesktopEye_SetMode((int)Value(S_DESKTOP_EYE));
}

void LoadConfig() {
    std::string text;
    bool have = ReadFileText(OurSettingsPath(), text);
    // The first version saved one FOV value, "fovmultiplier": it starts both width and height.
    float oldFov = 1.0f;
    bool haveOldFov = have && ReadNumber(text, "fovmultiplier", oldFov);
    for (int s = 0; s < S_COUNT; ++s) {
        float v = SETTINGS[s].defaultValue;
        if (haveOldFov && (s == S_FOV_WIDTH || s == S_FOV_HEIGHT)) v = oldFov;
        if (have) ReadNumber(text, SETTINGS[s].key, v);
        g_Values[s] = Normalise(s, v);
    }
    ApplySideEffects();
}

static bool SaveConfig() {
    std::string out = "{\n";
    for (int s = 0; s < S_COUNT; ++s) {
        char line[96];
        if (s == S_DESKTOP_EYE) snprintf(line, sizeof(line), "    \"%s\": %d", SETTINGS[s].key, (int)Value(s));
        else snprintf(line, sizeof(line), "    \"%s\": %.2f", SETTINGS[s].key, Value(s));
        out += line;
        out += (s + 1 < S_COUNT) ? ",\n" : "\n";
    }
    out += "}\n";
    return WriteFileText(OurSettingsPath(), out);
}

static std::string Describe() {
    char buf[160];
    snprintf(buf, sizeof(buf), "hapticstrength=%.2f fovwidth=%.2f fovheight=%.2f desktopeye=%d",
             Value(S_HAPTIC), Value(S_FOV_WIDTH), Value(S_FOV_HEIGHT), (int)Value(S_DESKTOP_EYE));
    return buf;
}

// Put our page in the in-game settings menu, showing the saved values. Runs before the game reads
// the file. The page is always rebuilt from the untouched original (menu_settings.json.bak).
static void InstallMenuPage() {
    std::wstring path = MenuSettingsPath();
    std::wstring backup = path + L".bak";
    std::string current, text;
    if (!ReadFileText(path, current)) { Log("menu: menu_settings.json not found"); return; }

    bool ours = current.find(MENU_MARKER) != std::string::npos || current.find(OLD_MENU_MARKER) != std::string::npos;
    if (ours) {
        if (!ReadFileText(backup, text) || text.find(MENU_MARKER) != std::string::npos ||
            text.find(OLD_MENU_MARKER) != std::string::npos) {
            Log("menu: backup missing or not the original, page left as it is");
            return;
        }
    } else {
        text = current;
        if (!WriteFileText(backup, text)) { Log("menu: couldn't write backup"); return; }
    }

    size_t pages = FindKeyValue(text, "pages", 0, text.size());
    if (pages == std::string::npos || text[pages] != '[') { Log("menu: no pages array"); return; }
    size_t close = MatchBracket(text, pages);
    if (close == std::string::npos) { Log("menu: pages array not closed"); return; }

    size_t last = close;
    while (last > pages + 1 && isspace((unsigned char)text[last - 1])) --last;
    bool empty = (last == pages + 1);

    std::string insert = std::string(empty ? "\n" : ",\n") + MenuPage() + "\n    ";
    text.replace(last, close - last, insert);
    if (text != current) {
        Log(WriteFileText(path, text) ? "menu: page written" : "menu: couldn't write menu_settings.json");
    }
}

// =============================================================
// GAME HOOK: echovr.exe (build timestamp 0x6452dff6)
// ReadSettingsSection(struct*, CJson* root, const char* section, int flags) reads one section of a
// settings document into the game's struct: at boot from settings_mp_v2.json and, after a menu
// change, from the menu's document. When it reads "game" we read our keys from the same root
// with the game's own CJson float getter.
// =============================================================
const uintptr_t RVA_READ_SETTINGS_SECTION = 0xC35120;
const uintptr_t RVA_CJSON_GET_FLOAT       = 0x5FCA60;
static const unsigned char PROLOGUE_READ_SETTINGS_SECTION[] =
    { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x18,0x55,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56 };
static const unsigned char PROLOGUE_CJSON_GET_FLOAT[] =
    { 0x48,0x83,0xec,0x28,0xf3,0x0f,0x5a,0xd2,0xe8,0x23,0x9f,0xff,0xff,0xf2,0x0f,0x5a };

typedef int(__fastcall* pf_ReadSettingsSection)(void* settings, void* root, const char* section, int flags);
typedef float(__fastcall* pf_CJsonGetFloat)(void* root, const char* path, float defaultValue, int required);

pf_ReadSettingsSection Real_ReadSettingsSection = nullptr;
pf_CJsonGetFloat CJsonGetFloat = nullptr;

const float MISSING = -12345.0f;

int __fastcall Hooked_ReadSettingsSection(void* settings, void* root, const char* section, int flags) {
    int result = Real_ReadSettingsSection(settings, root, section, flags);
    if (root && section && strcmp(section, "game") == 0) {
        bool changed = false, any = false;
        std::string seen;
        for (int s = 0; s < S_COUNT; ++s) {
            std::string path = std::string("game|") + SETTINGS[s].key;
            float v = CJsonGetFloat(root, path.c_str(), MISSING, 0);
            if (!seen.empty()) seen += " ";
            seen += SETTINGS[s].key;
            seen += "=";
            seen += v == MISSING ? "missing" : std::to_string(v);
            if (v == MISSING) continue;
            any = true;
            v = Normalise(s, v);
            if (v != Value(s)) { g_Values[s] = v; changed = true; }
        }
        // The game re-reads its own settings file (which never has our keys) now and then: only
        // menu reads, which carry our keys, are worth a line.
        if (any) Log("game settings read: %s", seen.c_str());
        if (changed) {
            ApplySideEffects();
            Log(SaveConfig() ? "saved echovr_haptics.json" : "couldn't write echovr_haptics.json");
        }
    }
    return result;
}

// =============================================================
// OVR STRUCTURES
// =============================================================
typedef int ovrResult;
typedef void* ovrSession;
typedef int ovrControllerType;
typedef int ovrHmdType;

struct ovrSizei { int w, h; };
struct ovrFovPort { float UpTan; float DownTan; float LeftTan; float RightTan; };

struct ovrHapticsBuffer {
    const void* Samples;
    int SamplesCount;
    int SubmitMode;
};

struct ovrHmdDesc {
    ovrHmdType Type;
    char _pad0[4];
    char ProductName[64];
    char Manufacturer[64];
    short VendorId;
    short ProductId;
    char SerialNumber[24];
    short FirmwareMajor;
    short FirmwareMinor;
    unsigned int AvailableHmdCaps;
    unsigned int DefaultHmdCaps;
    unsigned int AvailableTrackingCaps;
    unsigned int DefaultTrackingCaps;
    ovrFovPort DefaultEyeFov[2];
    ovrFovPort MaxEyeFov[2];
    ovrSizei Resolution;
    float DisplayRefreshRate;
    char _pad1[4];
};

typedef ovrResult(__cdecl* pf_SetControllerVibration)(ovrSession, ovrControllerType, float, float);
typedef ovrResult(__cdecl* pf_SubmitControllerVibration)(ovrSession, ovrControllerType, const ovrHapticsBuffer*);
typedef ovrHmdDesc(__cdecl* pf_GetHmdDesc)(ovrSession);

pf_SetControllerVibration Real_SetControllerVibration = nullptr;
pf_SubmitControllerVibration Real_SubmitControllerVibration = nullptr;
pf_GetHmdDesc Real_GetHmdDesc = nullptr;

static std::atomic<bool> g_SawSubmitVibration{ false }, g_SawSetVibration{ false };

// =============================================================
// OVR HOOKS
// =============================================================
static float ScaleAmplitude(float amp) {
    amp *= Value(S_HAPTIC);
    return amp > 1.0f ? 1.0f : amp;
}

// Buffered haptics: replaced by a constant vibration at the buffer's average strength, scaled.
ovrResult __cdecl Hooked_SubmitControllerVibration(ovrSession session, ovrControllerType type, const ovrHapticsBuffer* buffer) {
    if (!g_SawSubmitVibration.exchange(true)) Log("haptics: game uses ovr_SubmitControllerVibration");
    if (!Real_SetControllerVibration) return Real_SubmitControllerVibration(session, type, buffer);

    float amp = 0.0f;
    if (buffer && buffer->SamplesCount > 0) {
        const unsigned char* samples = (const unsigned char*)buffer->Samples;
        long total = 0;
        for (int i = 0; i < buffer->SamplesCount; i++) total += samples[i];
        amp = ((float)total / buffer->SamplesCount) / 255.0f;
    }
    // Real_SetControllerVibration is the original (unhooked) function, so this isn't scaled twice.
    if (amp > 0.01f) Real_SetControllerVibration(session, type, 1.0f, ScaleAmplitude(amp));
    else Real_SetControllerVibration(session, type, 0.0f, 0.0f);
    return 0;
}

// Simple haptics.
ovrResult __cdecl Hooked_SetControllerVibration(ovrSession session, ovrControllerType type, float frequency, float amplitude) {
    if (!g_SawSetVibration.exchange(true)) Log("haptics: game uses ovr_SetControllerVibration");
    return Real_SetControllerVibration(session, type, frequency, amplitude > 0.0f ? ScaleAmplitude(amplitude) : amplitude);
}

ovrHmdDesc __cdecl Hooked_GetHmdDesc(ovrSession session) {
    ovrHmdDesc desc = Real_GetHmdDesc(session);
    float w = Value(S_FOV_WIDTH), h = Value(S_FOV_HEIGHT);
    for (int i = 0; i < 2; ++i) {
        desc.DefaultEyeFov[i].UpTan    *= h;
        desc.DefaultEyeFov[i].DownTan  *= h;
        desc.DefaultEyeFov[i].LeftTan  *= w;
        desc.DefaultEyeFov[i].RightTan *= w;
    }
    float tans[2][4];
    for (int i = 0; i < 2; ++i) {
        tans[i][0] = desc.DefaultEyeFov[i].UpTan;
        tans[i][1] = desc.DefaultEyeFov[i].DownTan;
        tans[i][2] = desc.DefaultEyeFov[i].LeftTan;
        tans[i][3] = desc.DefaultEyeFov[i].RightTan;
    }
    DesktopEye_SetEyeFov(tans);
    Log("FOV: ovr_GetHmdDesc called, width x%.2f height x%.2f (left eye tangents L%.3f R%.3f U%.3f D%.3f)",
        w, h, tans[0][2], tans[0][3], tans[0][0], tans[0][1]);
    return desc;
}

// All our Detours transactions go through this lock, one at a time. Nothing that takes the loader
// lock runs while it's held (Log's path is worked out once at startup).
static std::mutex g_DetourMutex;

static void InstallSettingsHook() {
    unsigned char* base = (unsigned char*)GetModuleHandleW(nullptr);
    unsigned char* readSection = base + RVA_READ_SETTINGS_SECTION;
    unsigned char* getFloat = base + RVA_CJSON_GET_FLOAT;
    // CJson_GetFloat is only called, never hooked by us: nEVR (arena rules override) detours it, so its
    // first bytes may be a jmp (E9 rel32 / FF 25 abs) instead of the stock prologue. Calling through
    // that detour is fine (it only changes arena-rule reads).
    bool getFloatStock = memcmp(getFloat, PROLOGUE_CJSON_GET_FLOAT, sizeof(PROLOGUE_CJSON_GET_FLOAT)) == 0;
    bool getFloatDetoured = getFloat[0] == 0xE9 || (getFloat[0] == 0xFF && getFloat[1] == 0x25);
    if (memcmp(readSection, PROLOGUE_READ_SETTINGS_SECTION, sizeof(PROLOGUE_READ_SETTINGS_SECTION)) != 0 ||
        !(getFloatStock || getFloatDetoured)) {
        Log("echovr.exe isn't the expected build: settings hook skipped, menu changes won't be saved "
            "(ReadSettingsSection %s, CJson_GetFloat %s)",
            memcmp(readSection, PROLOGUE_READ_SETTINGS_SECTION, sizeof(PROLOGUE_READ_SETTINGS_SECTION)) ? "differs" : "ok",
            getFloatStock ? "ok" : getFloatDetoured ? "detoured" : "differs");
        return;
    }
    if (getFloatDetoured) Log("CJson_GetFloat is detoured by another module (nEVR): calling through it");
    LONG rc;
    {
        std::lock_guard<std::mutex> lock(g_DetourMutex);
        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        Real_ReadSettingsSection = (pf_ReadSettingsSection)readSection;
        CJsonGetFloat = (pf_CJsonGetFloat)getFloat;
        DetourAttach(&(PVOID&)Real_ReadSettingsSection, Hooked_ReadSettingsSection);
        rc = DetourTransactionCommit();
    }
    Log(rc == NO_ERROR ? "settings hook attached" : "settings hook: DetourTransactionCommit failed");
}

static void InstallPresentHook() {
    if (!DesktopEye_FindPresent()) return;
    LONG rc;
    {
        std::lock_guard<std::mutex> lock(g_DetourMutex);
        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        DesktopEye_AttachPresent();
        rc = DetourTransactionCommit();
    }
    Log(rc == NO_ERROR ? "desktop eye: Present hook attached" : "desktop eye: Present hook commit failed");
}

// Hooks LibOVR. Runs the moment the runtime DLL is loaded (before the game can call into it), or
// at startup if it is already loaded.
static std::atomic<bool> g_OvrHooked{ false };
static void HookOvr(HMODULE lib, bool fromLoadNotification) {
    if (g_OvrHooked.exchange(true)) return;
    Real_SubmitControllerVibration = (pf_SubmitControllerVibration)GetProcAddress(lib, "ovr_SubmitControllerVibration");
    Real_SetControllerVibration = (pf_SetControllerVibration)GetProcAddress(lib, "ovr_SetControllerVibration");
    Real_GetHmdDesc = (pf_GetHmdDesc)GetProcAddress(lib, "ovr_GetHmdDesc");
    LONG rc;
    {
        std::lock_guard<std::mutex> lock(g_DetourMutex);
        DetourTransactionBegin();
        DetourUpdateThread(GetCurrentThread());
        if (Real_SubmitControllerVibration) DetourAttach(&(PVOID&)Real_SubmitControllerVibration, Hooked_SubmitControllerVibration);
        if (Real_SetControllerVibration) DetourAttach(&(PVOID&)Real_SetControllerVibration, Hooked_SetControllerVibration);
        if (Real_GetHmdDesc) DetourAttach(&(PVOID&)Real_GetHmdDesc, Hooked_GetHmdDesc);
        DesktopEye_AttachOvr(lib);
        rc = DetourTransactionCommit();
    }
    Log("LibOVR (%s) %s%s", Real_GetHmdDesc ? "functions found" : "functions NOT found", fromLoadNotification ? "hooked as it loaded" : "hooked after loading (FOV may already have been read)",
        rc == NO_ERROR ? "" : " - DetourTransactionCommit FAILED");
    // The Present hook makes a throwaway D3D11 device: never inside the loader lock.
    std::thread(InstallPresentHook).detach();
}

// ---- DLL load notification (ntdll) ----
struct UNICODE_STR { USHORT Length; USHORT MaximumLength; PWSTR Buffer; };
struct LDR_DLL_NOTIFICATION_DATA { ULONG Flags; const UNICODE_STR* FullDllName; const UNICODE_STR* BaseDllName; PVOID DllBase; ULONG SizeOfImage; };
typedef VOID(CALLBACK* pf_LdrDllNotification)(ULONG reason, const LDR_DLL_NOTIFICATION_DATA* data, PVOID context);
typedef LONG(NTAPI* pf_LdrRegisterDllNotification)(ULONG flags, pf_LdrDllNotification callback, PVOID context, PVOID* cookie);
const ULONG LDR_DLL_NOTIFICATION_REASON_LOADED = 1;
static PVOID g_NotificationCookie = nullptr;

// The Oculus runtime's LibOVRRT64_1.dll only forwards every ovr_ function to LibOVRRTImpl64_1.dll,
// which is where the game's calls land, so that is the module we hook. A runtime without the Impl
// DLL gets the front DLL hooked instead, a moment after it loads (outside the loader lock, so
// GetProcAddress can resolve whatever it needs).
static const char* OVR_IMPL = "LibOVRRTImpl64_1.dll";
static const char* OVR_FRONT = "LibOVRRT64_1.dll";

static void HookFrontLater() {
    std::this_thread::sleep_for(std::chrono::seconds(2));
    if (g_OvrHooked.load()) return;
    HMODULE impl = GetModuleHandleA(OVR_IMPL);
    HMODULE front = GetModuleHandleA(OVR_FRONT);
    if (impl) HookOvr(impl, false);
    else if (front) HookOvr(front, false);
}

static VOID CALLBACK OnDllNotification(ULONG reason, const LDR_DLL_NOTIFICATION_DATA* data, PVOID) {
    if (reason != LDR_DLL_NOTIFICATION_REASON_LOADED || !data || !data->BaseDllName || !data->BaseDllName->Buffer) return;
    std::wstring name(data->BaseDllName->Buffer, data->BaseDllName->Length / sizeof(wchar_t));
    if (_wcsicmp(name.c_str(), L"LibOVRRTImpl64_1.dll") == 0) HookOvr((HMODULE)data->DllBase, true);
    else if (_wcsicmp(name.c_str(), L"LibOVRRT64_1.dll") == 0) std::thread(HookFrontLater).detach();
}

static void WatchForOvr() {
    auto reg = (pf_LdrRegisterDllNotification)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification");
    if (!reg || reg(0, OnDllNotification, nullptr, &g_NotificationCookie) != 0)
        Log("couldn't watch for LibOVR loading");
    // Already loaded (before we were, or between the registration and now).
    HMODULE impl = GetModuleHandleA(OVR_IMPL);
    if (impl) HookOvr(impl, false);
    else if (GetModuleHandleA(OVR_FRONT)) std::thread(HookFrontLater).detach();
}

// Applies edits made to echovr_haptics.json while the game runs (our own saves change nothing).
static void WatchConfigFile() {
    std::wstring path = OurSettingsPath();
    FILETIME last = {};
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info)) last = info.ftLastWriteTime;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) ||
            CompareFileTime(&info.ftLastWriteTime, &last) == 0) continue;
        last = info.ftLastWriteTime;
        // Skip a file caught half-written (every key must be there).
        std::string text;
        bool complete = ReadFileText(path, text);
        for (int s = 0; complete && s < S_COUNT; ++s)
            complete = FindKeyValue(text, SETTINGS[s].key, 0, text.size()) != std::string::npos;
        if (!complete) { last = {}; continue; }
        std::string before = Describe();
        LoadConfig();
        std::string after = Describe();
        if (after != before) Log("echovr_haptics.json edited: %s", after.c_str());
    }
}

void InitializeHaptics() {
    InitLogPath();
    LoadConfig();
    Log("start: %s", Describe().c_str());
    InstallMenuPage();
    WatchForOvr();
    std::thread(InstallSettingsHook).detach();
    std::thread(WatchConfigFile).detach();
}
