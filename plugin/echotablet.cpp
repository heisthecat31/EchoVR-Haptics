// EchoTablet.dll: the arm tablet's extra pages, plus haptics / FOV / desktop eye, as one plugin (bin\win10\plugins).
//
// The runtime of Doom-on-EchoVR's EchoTabletTrainer (PersonalDiscTrainer/native/runtime.cpp: TOOLS page with
// the Personal Disc toggle and the Goalie trainer, and the left tab as MUSIC) without its script-wrapper install.
//
//  * MUSIC: a remote for whatever app is playing (Spotify, YouTube Music, Apple Music, ...) through Windows'
//    media controls. The WinRT side runs in MusicWorker.exe (RCDATA 302), unpacked beside the tablet cache and
//    started when the tab is opened, so no WinRT/COM call happens inside Echo (plugin/music/).
//  * Haptics, FOV and desktop eye (plugin/haptics/, from EchoVR-Haptics): settings on Echo's own settings page.
//
//  * Tablet resources: tools/build_tablet.py -> assets/echotablet.pak (RCDATA 301). Unpacked to
//    %LOCALAPPDATA%\EchoTablet\cache\<H>, the engine's FileExists / FileOpen of manifests\<H> and
//    packages\<H>_N redirected there, AddManifestPackage at the first level load: mounted after the main
//    package, its five resources replace the stock tablet canvases / touch boxes. No game file changes.
//  * Scripts: the trainer needs Personal Disc v3.0.1's two scripts (351c49438bd38225, 38965d90a823f03f) and
//    the tablet loader (156208a7bf6bcfec). Where the old install replaced them with wrappers, this hooks each
//    one's setup_bindings export as it loads (LdrRegisterDllNotification) and binds after the original ran.
//
//  * Per-player volume: the player page (lobby list -> a player) gets a VOLUME option tile in the first free
//    grid slot; pressed, the grid becomes QUIETER / LOUDER for that player (0..200%, 10% steps). Levels are kept by
//    player name in EchoTablet.ini [volume] beside the DLL and applied to that player's decoded voice
//    (VoipDecoded hook). Only what you hear changes.
//
// Logs only when built with ECHOCOMBAT_LOG (<game>\_local\echoCombatBetaLogs\EchoTablet.log).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winternl.h>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <array>
#include <map>
#include <set>
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <algorithm>
#include <detours.h>
#include "logdir.h"
#include "echotablet/policy.h"
#include "echotablet/cut_redirect.h"
#include "music/client.h"
#include "haptics/patches.h"

using U = uint64_t; using P = unsigned char *;
template<class T> T &at(void *p, size_t n) { return *reinterpret_cast<T *>(static_cast<P>(p) + n); }
template<class T> T fn(void *p, size_t n) { return reinterpret_cast<T>(static_cast<P>(p) + n); }
template<class T> T virt(void *p, size_t n) { return at<T>(at<void *>(p, 0), n); }
constexpr U NONE = ~U(0), TAB = 0x998a2aa21c569965, GOALIE = 0xaca450182e7e67b1, DISC = 0x3f3f0d98078a6755;
#include "echotablet/tablet_tab.h"
constexpr U PRESS = 0xfdb213d9dc5e4826, RELEASE = 0x0d7ded077f321f69b;
static P exe;
static HMODULE self_module;
static std::recursive_mutex mutex;
static std::atomic<bool> fault{false}, discOn{true};
static bool initialized = false;
static Session session;
static const char *reason = "ARENA ONLY | 60 SECOND SESSIONS";

#ifdef ECHOCOMBAT_LOG
static char log_path[MAX_PATH];
static void log(const char *message) {
    static FILE *f = nullptr;
    if (!f && log_path[0]) f = _fsopen(log_path, "a", _SH_DENYNO);
    if (f) { fprintf(f, "%llu %s\n", GetTickCount64(), message); fflush(f); }
}
#else
static void log(const char *) {}
#endif
static void fail(const char *message) { fault = true; session.stop(); reason = "TABLET ERROR"; log(message); }

struct Shot { Vec start, velocity; float seconds; unsigned bounces; };
struct CutShot { Vec start, point, target; float speed; };
#include "echotablet/shots.h"
#include "echotablet/cuts.h"
#include "echotablet/bindings.h"

using Show = U(*)(void *, unsigned, int);
using Text = U(*)(void *, unsigned, const char *);
using Alpha = U(*)(void *, float);
using Mask = void(*)(void *, U, unsigned short);
using Dispatch = void(*)(void *, U, U, U, int);
static Show show; static Text text; static Alpha alpha;
static Mask enable, disable; static Dispatch dispatchOriginal;
using CanvasCall = U(*)(void *, U, U, U);
using UnloadCall = void(*)(void *, U, U, U);
static CanvasCall loadedOriginal; static UnloadCall unloadOriginal;
static void(*buttonOriginal)(void *);

// --- MUSIC: MusicWorker.exe (plugin/music) drives Windows' media controls; the tab shows and steers it ------
static MusicClient music;
// Indexed by MUSIC_BUTTONS; tools/build_tablet.py emits that array in this order.
static constexpr LONG MUSIC_COMMANDS[] = { MC_PREV, MC_PLAYPAUSE, MC_NEXT, MC_VOLDOWN, MC_VOLUP, MC_SOURCE };
static_assert(std::size(MUSIC_COMMANDS) == std::size(MUSIC_BUTTONS), "rerun tools/build_tablet.py");
static int musicButton(U name) {
    for (unsigned i = 0; i < std::size(MUSIC_BUTTONS); i++) if (MUSIC_BUTTONS[i] == name) return int(i);
    return -1;
}

struct View { void *p = nullptr; bool saved = false; float opacity = 0; std::array<bool, 3> visible{}; };
// Volume: the player page (view 4, ui_ar_mp_user_actions) with its option grid turned into volume controls;
// the rest of the tablet stays stock, so it is not one of the "active" pages that fade the stock ones.
enum class Page { Stock, Tools, Music, Volume };
// views: 0 root, 1 navigation, 2 tools page, 3..5 the stock pages faded under ours, 6 (unused: Doom), 7 music
struct Context { Page page = Page::Stock; std::array<View, 8> views{}; std::set<unsigned> masked; int musicBar = -1, musicVolume = -1; void *musicCanvas = nullptr;
                 bool uaLive = false;                    // the player page is up (its option touch boxes are live)
                 int openSlot = -1;                      // the grid slot VOLUME takes: the first the game leaves free
                 unsigned slotLog = ~0u;                 // (logging: last slot state written)
                 bool uaSaved = false; std::array<bool, std::size(UA_HIDE)> uaVisible{};   // stock grid before volume mode
                 std::string target; };                  // the player the volume page is for
static std::map<void *, Context> contexts;
static std::map<void *, std::pair<void *, unsigned>> canvases;
static std::set<void *> pending;
static std::set<std::array<U, 3>> held;
static const U content[] = { 0x5071f3ac46630320, 0x645c2234c519a275, 0x645c2234c519a276, 0x645c2234c519a277,
    0x6567539d25efbdc0, 0xfc4ee470b38fb49d, 0xfc4ee470b38fb49e, 0xfc4ee470b38fb49f,
    0x2755735736742790, 0x2755735736742791, 0x2755735736742792, 0x2755735736742793,
    0x2755735736742794, 0x2755735736742795, 0x2755735736742796, 0x2755735736742797 };
static bool stock(U n) { return n >= 0x275876572b742791 && n <= 0x275876572b742794; }
static bool isContent(U n) { return std::find(std::begin(content), std::end(content), n) != std::end(content); }
static void remember(void *p, unsigned depth = 0) {
    if (!p || depth > 8 || canvases.count(p)) return;
    U n = at<U>(p, 0xc0); auto elements = at<P>(p, 0x90);
    // kind 6 (Doom) never matches: count 0
    const unsigned counts[] = { 11, 11, TOOLS_ELEMENTS, 24, UA_ELEMENTS, 7, 0, MUSIC_ELEMENTS }, indices[] = { 7, 9, 1, 0, 0, 0, 0, 0 };
    const U markers[] = { 0xe1c7bcf6b87ef759, 0xcca1f4ca7df27d97, 0x2e30b3b1c63a9307,
        0x41d2cf3808220b1a, 0x2fd5888f5f7a5286, 0xf79f5459a0f0cf34, 0, MUSIC_MARKER };
    for (unsigned kind = 0; kind < 8; kind++) {
        if (!counts[kind] || n != counts[kind] || !elements || at<U>(elements, indices[kind] * 224) != markers[kind]) continue;
        auto cs = at<void *>(p, 0x370);
        if (!cs) { pending.insert(p); return; }
        pending.erase(p);
        auto gs = at<void *>(cs, 0x80);
        contexts[gs].views[kind] = View{ p }; canvases[p] = { gs, kind };
        char line[120]; sprintf_s(line, "canvas kind=%u gs=%p ptr=%p", kind, gs, p); log(line);
        remember(at<void *>(p, 0x378), depth + 1);
        return;
    }
}
static void musicLabel(void *page, unsigned element, unsigned capacity, unsigned display, const char *value) {
    char line[MUSIC_TEXT + 4];
    musicClamp(line, sizeof(line), capacity, display, value);
    text(page, element, line);
}
static void renderMusic(Context &c) {
    auto page = c.views[7].p; if (!page) return;
    if (page != c.musicCanvas) { c.musicCanvas = page; c.musicBar = -1; c.musicVolume = -1; }
    music.shown();
    auto &s = music.snapshot();
    bool live = music.running() && s.updates > 0;
    musicLabel(page, MUSIC_SOURCE_TEXT, MUSIC_LINE_CAP, 18, !music.running() ? "NO WORKER" : s.updates == 0 ? "CONNECTING" : s.source);
    musicLabel(page, MUSIC_TITLE_TEXT, MUSIC_TITLE_CAP, 34, !live ? "" : s.title[0] ? s.title : "NOTHING PLAYING");
    musicLabel(page, MUSIC_ARTIST_TEXT, MUSIC_ARTIST_CAP, 58, live ? s.artist : "");
    text(page, MUSIC_PLAY_TEXT, s.playback == MP_PLAYING ? "PAUSE" : "PLAY");
    char elapsed[16] = "", total[16] = "";
    if (live && s.duration > 0) {
        auto clock = [](char *out, size_t n, LONG seconds) {
            if (seconds < 0) strcpy_s(out, n, "--:--");
            else sprintf_s(out, n, "%ld:%02ld", seconds / 60, seconds % 60);
        };
        clock(elapsed, sizeof(elapsed), s.position);
        clock(total, sizeof(total), s.duration);
    }
    text(page, MUSIC_ELAPSED_TEXT, elapsed);
    text(page, MUSIC_TOTAL_TEXT, total);
    int filled = live ? musicFilled(s.position, s.duration, MUSIC_BAR_COUNT) : 0;
    if (filled != c.musicBar) {
        for (unsigned i = 0; i < MUSIC_BAR_COUNT; i++) show(page, MUSIC_BAR_FIRST + i, int(i) < filled);
        c.musicBar = filled;
    }
    // The meter stays dark when no audio session matched, rather than lying.
    int level = live && s.volume >= 0 ? musicFilled(s.volume, 100, MUSIC_VOL_COUNT) : 0;
    if (level != c.musicVolume) {
        for (unsigned i = 0; i < MUSIC_VOL_COUNT; i++) show(page, MUSIC_VOL_FIRST + i, int(i) < level);
        c.musicVolume = level;
    }
}
// --- per-player volume: levels by player name, in EchoTablet.ini [volume] beside the DLL ------------------
// A line per player not at 100% / unmuted: <name>=<percent>,<muted>. Read by the voice hook on the game's
// audio thread (shared lock), changed from the tablet (exclusive), written out on each change.
struct Level { int percent = 100; bool muted = false; };
static std::map<std::string, Level> levels;            // key: lower-case name
static SRWLOCK levelLock = SRWLOCK_INIT;
static char iniPath[MAX_PATH];
static std::string lowered(const char *s) { std::string k(s ? s : ""); for (char &ch : k) ch = (char)tolower((unsigned char)ch); return k; }
// INI keys can't hold '=' / ';' / '[' / ']' or edge spaces: those characters (and '%') are written as %XX.
static std::string iniKey(const std::string &name) {
    std::string out;
    for (size_t i = 0; i < name.size(); i++) {
        unsigned char ch = (unsigned char)name[i];
        bool edge = (i == 0 || i + 1 == name.size()) && ch == ' ';
        if (ch < 0x20 || ch == '=' || ch == ';' || ch == '[' || ch == ']' || ch == '%' || edge) { char hex[4]; sprintf_s(hex, "%%%02X", ch); out += hex; }
        else out += (char)ch;
    }
    return out;
}
static std::string fromIniKey(const char *key) {
    std::string out;
    for (const char *p = key; *p; p++) {
        unsigned v;
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) && sscanf_s(p + 1, "%2x", &v) == 1) { out += (char)v; p += 2; }
        else out += *p;
    }
    return out;
}
static void loadLevels() {
    static char section[32768];
    DWORD n = GetPrivateProfileSectionA("volume", section, sizeof section, iniPath);
    AcquireSRWLockExclusive(&levelLock);
    for (const char *line = section; n && *line; line += strlen(line) + 1) {
        const char *eq = strchr(line, '=');
        if (!eq) continue;
        std::string key(line, eq - line);
        int percent = 100, muted = 0;
        if (sscanf_s(eq + 1, "%d,%d", &percent, &muted) < 1) continue;
        levels[lowered(fromIniKey(key.c_str()).c_str())] = { std::clamp(percent / 10 * 10, 0, int(VOLUME_STEPS) * 10), muted != 0 };
    }
    ReleaseSRWLockExclusive(&levelLock);
}
static Level levelFor(const std::string &name) {
    AcquireSRWLockShared(&levelLock);
    auto it = levels.find(lowered(name.c_str()));
    Level l = it == levels.end() ? Level{} : it->second;
    ReleaseSRWLockShared(&levelLock);
    return l;
}
static void setLevel(const std::string &name, Level l) {
    if (name.empty()) return;
    std::string key = lowered(name.c_str());
    AcquireSRWLockExclusive(&levelLock);
    if (l.percent == 100 && !l.muted) levels.erase(key); else levels[key] = l;
    ReleaseSRWLockExclusive(&levelLock);
    char value[32]; sprintf_s(value, "%d,%d", l.percent, l.muted ? 1 : 0);
    WritePrivateProfileStringA("volume", iniKey(name).c_str(), l.percent == 100 && !l.muted ? nullptr : value, iniPath);
    char line[160]; sprintf_s(line, "volume: %s -> %d%%%s", name.c_str(), l.percent, l.muted ? " (muted)" : ""); log(line);
}
// The text a canvas instance shows in a text element (SetText 0x140727f10's own lookup: element +0x90 is the
// slot in the instance's string table at +0x268: offsets array, base pointer at +0x38).
static bool canvasTextRaw(void *p, unsigned element, char *out, size_t size) {   // (no unwinding inside __try)
    __try {
        if (element >= at<U>(p, 0xc0)) return false;
        auto row = at<P>(p, 0x90) + element * 224;
        if (at<unsigned>(row, 8) != 1) return false;
        auto table = static_cast<P>(p) + 0x268;
        unsigned slot = at<unsigned>(row, 0x90), capacity = at<unsigned>(row, 0x94);
        auto s = reinterpret_cast<const char *>(at<unsigned>(at<P>(table, 0), slot * 4) + at<U>(table, 0x38));
        size_t n = strnlen(s, std::min<size_t>(capacity, size - 1));
        memcpy(out, s, n); out[n] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static std::string canvasText(void *p, unsigned element) {
    char buffer[128];
    return canvasTextRaw(p, element, buffer, sizeof buffer) ? std::string(buffer) : std::string();
}
static int openSlotOf(U name) {
    for (unsigned i = 0; i < std::size(VOLUME_OPENS); i++) if (VOLUME_OPENS[i] == name) return int(i);
    return -1;
}
static int stockSlotOf(U name) {
    for (unsigned i = 0; i < std::size(UA_SLOT_BUTTONS); i++) if (UA_SLOT_BUTTONS[i] == name) return int(i);
    return -1;
}
static int volumeButton(U name) {
    for (unsigned i = 0; i < std::size(VOLUME_BUTTONS); i++) if (VOLUME_BUTTONS[i] == name) return int(i);
    return -1;
}
static void volumePress(Context &c, int which) {
    Level l = levelFor(c.target);
    if (which == 0) l.percent = std::max(0, l.percent - 10);
    else if (which == 1) l.percent = std::min(int(VOLUME_STEPS) * 10, l.percent + 10);
    else return;
    l.muted = false;
    setLevel(c.target, l);
}
// The player page in and out of volume mode: the stock option grid is hidden (and put back as it was) and our
// controls, in the same slots, shown. The VOLUME tile sits in the first free grid slot.
static void renderPlayerPage(Context &c) {
    auto ua = c.views[4].p; if (!ua) return;
    bool volume = c.page == Page::Volume && !fault;
    for (int slot = 0; slot < 8; slot++) {                       // VOLUME, in its slot only
        bool on = !fault && c.page == Page::Stock && slot == c.openSlot;
        for (unsigned k = 0; k < 3; k++) show(ua, UA_OPEN_FIRST + slot * 3 + k, on);
    }
    if (volume) {
        auto rows = at<P>(ua, 0x90);
        if (!c.uaSaved) {
            for (size_t i = 0; i < std::size(UA_HIDE); i++) c.uaVisible[i] = at<unsigned>(rows, UA_HIDE[i] * 224 + 0x10) == 0;
            c.uaSaved = true;
        }
        for (auto i : UA_HIDE) show(ua, i, 0);
        Level l = levelFor(c.target);
        for (unsigned i = VOL_FIRST; i <= VOL_LAST; i++)
            if (i < VOL_METER_FIRST || i >= VOL_METER_FIRST + VOLUME_STEPS)
                show(ua, i, 1);                              // (each set once a frame: a flip marks the canvas dirty)
        for (unsigned i = 0; i < VOLUME_STEPS; i++) show(ua, VOL_METER_FIRST + i, !l.muted && int(i) < l.percent / 10);
        char line[16]; sprintf_s(line, "%d%%", l.percent);
        text(ua, VOL_LEVEL_TEXT, l.muted ? "MUTED" : line);
    } else {
        for (unsigned i = VOL_FIRST; i <= VOL_LAST; i++) show(ua, i, 0);
        if (c.uaSaved) { for (size_t i = 0; i < std::size(UA_HIDE); i++) show(ua, UA_HIDE[i], c.uaVisible[i]); c.uaSaved = false; }
    }
}
static void render(Context &c) {
    renderPlayerPage(c);
    bool active = (c.page == Page::Tools || c.page == Page::Music) && !fault;
    for (unsigned i = 3; i < 6; i++) {
        auto &v = c.views[i]; if (!v.p) continue;
        if (active) { if (!v.saved) { v.opacity = at<float>(v.p, 0x358); v.saved = true; } alpha(v.p, 0); }
        else if (v.saved) { alpha(v.p, v.opacity); v.saved = false; }
    }
    auto &root = c.views[0];
    if (root.p) {
        const unsigned hide[] = { 0, 1, 3 };
        if (active && !root.saved) {
            auto rows = at<P>(root.p, 0x90);
            for (unsigned i = 0; i < 3; i++) root.visible[i] = at<unsigned>(rows, hide[i] * 224 + 0x10) == 0;
            root.saved = true;
        }
        if (active) for (auto i : hide) show(root.p, i, 0);
        else if (root.saved) { for (unsigned i = 0; i < 3; i++) show(root.p, hide[i], root.visible[i]); root.saved = false; }
        show(root.p, 7, active && c.page == Page::Tools);
        for (unsigned i = 8; i <= 9; i++) show(root.p, i, active);
        show(root.p, 10, active && c.page == Page::Music);     // element 10: the page child our package added
        text(root.p, 9, c.page == Page::Music ? "MUSIC" : "TOOLS");
    }
    if (c.views[1].p) {
        text(c.views[1].p, 9, active && c.page == Page::Tools ? "TOOLS*" : "TOOLS");
        show(c.views[1].p, 10, true);
    }
    if (active && c.page == Page::Music) renderMusic(c);
    if (c.views[2].p) {
        char line[64];
        if (session.active) sprintf_s(line, "GOALIE TRAINER: ON (%us)", session.seconds(GetTickCount64()));
        else strcpy_s(line, "GOALIE TRAINER: OFF");
        text(c.views[2].p, 4, line);
        text(c.views[2].p, 6, discOn ? "PERSONAL DISC: ON" : "PERSONAL DISC: OFF");
        text(c.views[2].p, 7, reason);
    }
}
struct Button { U name; unsigned handle; unsigned short reasons; };
static void gate(Context &c, void *cs) {
    auto resource = at<void *>(cs, 0xd0); if (!resource) return;
    auto rows = at<P>(resource, 0); U count = at<U>(resource, 0x30);
    unsigned n = at<unsigned short>(cs, 0x10a);
    if (count > 8192 || n > count) { fail("Unexpected native button pool layout"); return; }
    std::vector<Button> buttons;
    auto instances = at<P>(cs, 0x110), inverse = at<P>(cs, 0xf0), handles = at<P>(cs, 0xe0), masks = at<P>(cs, 0xf8);
    for (unsigned i = 0; i < n; i++) {
        unsigned row = at<unsigned short>(instances, i * 400);
        if (row >= count) { fail("Invalid button row"); return; }
        U name = at<U>(rows, row * 296);
        bool ours = openSlotOf(name) >= 0 || volumeButton(name) >= 0;        // on the player page's actor
        if (name != TAB && name != MUSIC_TAB && name != GOALIE && name != DISC && musicButton(name) < 0 && !isContent(name) && !ours) continue;
        if (!isContent(name) && at<U>(rows, row * 296 + 8) != (ours ? UA_ACTOR : 0x6c1f6ff04e070923)) continue;
        unsigned slot = at<unsigned short>(inverse, i * 2);
        if (slot >= count) { fail("Invalid button handle slot"); return; }
        unsigned h = slot | (unsigned(at<unsigned short>(handles, slot * 4 + 2)) << 16);
        buttons.push_back({ name, h, at<unsigned short>(masks, i * 2) });
    }
    std::set<unsigned> live; for (auto b : buttons) live.insert(b.handle);
    for (auto it = c.masked.begin(); it != c.masked.end();) if (!live.count(*it)) it = c.masked.erase(it); else ++it;
    // The player page is up while the game keeps any of its option touch boxes enabled (ignoring our own mask,
    // which volume mode puts on them). When it goes (BACK, the tablet closed), volume mode ends with it.
    bool uaLive = false;
    for (auto b : buttons)
        if (b.name >= 0x2755735736742790 && b.name <= 0x2755735736742797 && !(b.reasons & ~0x8000)) uaLive = true;
    if (uaLive != c.uaLive) { c.uaLive = uaLive; log(uaLive ? "player page up" : "player page gone"); }
    if (c.page == Page::Volume && !uaLive) { c.page = Page::Stock; log("volume: page closed"); }
    // VOLUME's slot: the first whose stock option box the game has switched off, or whose tile it hid.
    // (While in volume mode the slot stays put: we hide the stock grid then ourselves.)
    if (c.page == Page::Stock) {
        unsigned boxLive = 0, tileShown = 0;
        for (auto b : buttons) { int n = stockSlotOf(b.name); if (n >= 0 && !(b.reasons & ~0x8000)) boxLive |= 1u << n; }
        if (auto ua = c.views[4].p)
            for (unsigned n = 0; n < 8; n++) if (at<unsigned>(at<P>(ua, 0x90), (4 + 2 * n) * 224 + 0x10) == 0) tileShown |= 1u << n;
        int slot = -1;
        if (uaLive) for (int n = 0; n < 8 && slot < 0; n++) if (!(boxLive & tileShown & (1u << n))) slot = n;
        c.openSlot = slot;
        unsigned state = boxLive | tileShown << 8 | unsigned(slot + 1) << 16 | (c.views[4].p ? 1u << 24 : 0);
        if (state != c.slotLog) {
            c.slotLog = state;
            char line[160]; sprintf_s(line, "player page: option boxes live %02x, tiles shown %02x, VOLUME slot %d, page alpha %.2f",
                                      boxLive, tileShown, slot, c.views[4].p ? at<float>(c.views[4].p, 0x358) : -1.f);
            log(line);
        }
    }
    for (auto b : buttons) {
        bool hide = openSlotOf(b.name) >= 0 ? fault || c.page != Page::Stock || openSlotOf(b.name) != c.openSlot :
            // a stock option box under VOLUME (its tile hidden) is switched off so the press is only ours
            stockSlotOf(b.name) >= 0 && c.page == Page::Stock && stockSlotOf(b.name) == c.openSlot ? !fault :
            volumeButton(b.name) >= 0 ? fault || c.page != Page::Volume :
            !fault && (musicButton(b.name) >= 0 ? c.page != Page::Music :
            (b.name == GOALIE || b.name == DISC) ? c.page != Page::Tools :
            // (in volume mode only the stock option boxes go: BACK and the rest of the player page stay)
            isContent(b.name) ? (c.page == Page::Volume ? stockSlotOf(b.name) >= 0 : c.page != Page::Stock) :
            !(c.views[0].p && c.views[1].p && c.views[b.name == MUSIC_TAB ? 7 : 2].p));
        if (hide && !c.masked.count(b.handle)) {
            if (b.reasons & 0x8000) { fail("Button disable bit 0x8000 already owned"); return; }
            disable(cs, b.handle, 0x8000); c.masked.insert(b.handle);
        } else if (!hide && c.masked.count(b.handle)) { enable(cs, b.handle, 0x8000); c.masked.erase(b.handle); }
        // The player page's script disables every option box on its actor (reason 0x1) and enables only the
        // stock options a player has, by name: ours it never enables, so we clear 0x1 on ours while they're live.
        // (0x2, the page being hidden, stays the game's; our own off state is 0x8000.)
        if (!hide && (b.reasons & 0x1) && (openSlotOf(b.name) >= 0 || volumeButton(b.name) >= 0)) enable(cs, b.handle, 0x1);
    }
}

// --- Personal Disc + Goalie trainer (runtime.cpp, unchanged) -----------------------------------
using ScriptUpdate = int(*)(void *); using ScriptDestroy = void(*)(void *);
using Allowed = int(*)(U *);
struct Script { P module = nullptr; ScriptUpdate update = nullptr; ScriptDestroy destroy = nullptr; Allowed allowed = nullptr; };
static Script scripts[3];
using Getter = void(*)(void *, unsigned, void *);
static Getter arenaGetter = nullptr;
static unsigned arenaSlot = 0;
static std::set<void *> controllers, discs;
static void *trainingController = nullptr;
static void *trainingDisc = nullptr;
static U phaseUntil = 0;
static unsigned phase = 0, shotIndex = 0;
static bool cutShot = false;
static unsigned cutIndex = 0;
static CutRedirect redirect;
static unsigned randomState = 0x147381ab;
static unsigned random32() { randomState ^= randomState << 13; randomState ^= randomState >> 17; randomState ^= randomState << 5; return randomState; }
static void *gamespace(void *ctx) {
    auto csref = at<void *>(ctx, 0x30);
    auto cs = csref ? at<void *>(csref, 0) : nullptr;
    return cs ? at<void *>(cs, 0x80) : nullptr;
}
static std::array<U, 28> nodeFor(void *ctx) {
    std::array<U, 28> n{}; n[0] = reinterpret_cast<U>(ctx);
    n[4] = n[5] = n[6] = at<U>(ctx, 0x58);
    n[8] = n[9] = NONE; n[0x17] = at<U>(ctx, 0x48); n[0x18] = at<U>(ctx, 0x50); n[0x1a] = NONE;
    return n;
}
static void emptyInput(void *, U, unsigned, void *) {}
static std::pair<bool, bool> matchKind(void *ctx) {
    auto m = scripts[0].module;
    auto expr = at<void(*)(void *, void *, void *, void *)>(m, 0xa090);
    auto getter = at<void(*)(void *, unsigned, void *)>(m, 0xa0b8);
    if (!expr || !getter || !arenaGetter) return { true, false };
    auto n = nodeFor(ctx); U input[49] = {}, scratch[100] = {}; unsigned char social = 1, arena = 0;
    input[0] = reinterpret_cast<U>(n.data());
    expr(n.data(), scratch, input, reinterpret_cast<void *>(emptyInput));
    getter(scratch, at<unsigned>(m, 0xa110), &social);
    arenaGetter(scratch, arenaSlot, &arena);
    return { social != 0, arena != 0 };
}
static bool eligible(void *ctx) {
    if (fault || !discOn || !scripts[0].allowed || !scripts[1].allowed || !ctx || !controllers.count(ctx)) return false;
    auto gs = gamespace(ctx); if (!gs) return false;
    auto kind = matchKind(ctx); if (kind.first || !kind.second) return false;
    auto n = nodeFor(ctx);
    return scripts[0].allowed(n.data()) != 0;
}
static void stop(const char *why) {
    if (session.active || trainingController) log(why);
    session.stop(); phase = 0; trainingDisc = nullptr; trainingController = nullptr;
    redirect.armed = false;
    reason = why;
}
static int controllerAllowed(U *n) { return discOn && !fault && scripts[1].allowed ? scripts[0].allowed(n) : 0; }
static int discAllowed(U *n) { return discOn && !fault && scripts[0].allowed ? scripts[1].allowed(n) : 0; }

struct Body { void *p = nullptr; void *touch = nullptr; unsigned touchHandle = 0; };
static Body bodyFor(void *ctx) {
    auto state = at<P>(ctx, 0x68); auto gs = gamespace(ctx);
    if (!gs || !state || !at<unsigned char>(state, 0xa7)) return {};
    U self = at<U>(state, 0xb8); if (self == NONE) return {};
    auto physics = at<void *>(gs, 0xc78); if (!physics) return {};
    unsigned handle = 0xffffffff;
    virt<void *(*)(void *, unsigned *, U, U)>(physics, 0x1a8)(physics, &handle, self, NONE);
    if (!virt<int(*)(void *, unsigned)>(physics, 0x1c8)(physics, handle)) return {};
    U h[3] = { NONE, NONE, NONE };
    fn<void *(*)(void *, void *, unsigned short)>(exe, 0x44cc40)(physics, h, (unsigned short)handle);
    auto body = fn<void *(*)(void *)>(exe, 0x638830)(h);
    if (!body || !at<U>(body, 0x438) || at<U>(body, 0x438) > 4096) return {};
    auto findCS = fn<void *(*)(void *, U)>(exe, 0x105510);
    auto touch = findCS(gs, 0x2e40131422f7b1fc);
    unsigned th = 0xffffffff;
    if (!touch) return {};
    virt<void *(*)(void *, unsigned *, U, U)>(touch, 0x1a8)(touch, &th, self, NONE);
    if (!virt<int(*)(void *, unsigned)>(touch, 0x1c8)(touch, th)) return {};
    return { body, touch, th };
}
static bool caught(Body b) { return fn<bool(*)(void *, unsigned short)>(exe, 0x75fd80)(b.touch, (unsigned short)b.touchHandle); }
static void setVelocity(Body b, Vec v) {
    if (!b.p || (at<unsigned>(b.p, 0xbc) & 4) || caught(b)) return;
    fn<void(*)(void *, Vec *, int)>(exe, 0x6320e0)(b.p, &v, 0);
}
static void requestDisc(void *controller) {
    auto gs = gamespace(controller);
    if (gs) dispatchOriginal(gs, 0x59aeeb3e03192a1b, 0xffffffffffffULL, NONE, 1);
}
static void trainerTick(void *ctx) {
    U now = GetTickCount64();
    if (!session.active || ctx != trainingController) return;
    if (!session.tick(now, eligible(ctx))) { stop("SESSION ENDED | PRESS GOALIE TO START"); return; }
    if (phase == 0) {
        requestDisc(ctx); phase = 1; phaseUntil = now + 2500;
        reason = "PREPARING SHOT | 60 SECOND SESSION";
        return;
    }
    if (phase == 1) {
        void *match = nullptr;
        for (auto d : discs) {
            auto state = at<P>(d, 0x68);
            if (state && at<unsigned char>(state, 0xa7) && bodyFor(d).p) {
                if (match) { stop("MULTIPLE LOCAL DISCS"); return; }
                match = d;
            }
        }
        if (!match) { if (now >= phaseUntil) stop("DISC NOT FOUND"); return; }
        trainingDisc = match;
        auto body = bodyFor(match);
        if (caught(body)) { if (now >= phaseUntil) stop("RELEASE DISC THEN START GOALIE"); return; }
        auto kind = shotKind(random32() % 100);
        cutShot = kind == ShotKind::Cut;
        unsigned count = 0;
        for (auto &shot : SHOTS) if (bool(shot.bounces) == (kind == ShotKind::Bounce)) count++;
        unsigned pick = random32() % count;
        for (unsigned i = 0; i < std::size(SHOTS); i++) {
            if (bool(SHOTS[i].bounces) != (kind == ShotKind::Bounce)) continue;
            if (pick-- == 0) { shotIndex = i; break; }
        }
        cutIndex = random32() % unsigned(std::size(CUTS));
        redirect.armed = false;
        phase = 2; phaseUntil = now + 6000;
    }
    if (!trainingDisc || !discs.count(trainingDisc)) { phase = 0; trainingDisc = nullptr; return; }
    auto body = bodyFor(trainingDisc);
    if (!body.p) { phase = 0; return; }
    if (phase == 2) {
        if (caught(body)) { reason = "RELEASE DISC TO CONTINUE"; if (now >= phaseUntil) stop("RELEASE DISC THEN START GOALIE"); return; }
        auto pos = at<Vec>(body.p, 0x8f8);
        if (!std::isfinite(pos.x + pos.y + pos.z)) { stop("INVALID DISC POSITION"); return; }
        Vec delta = (cutShot ? CUTS[cutIndex].start : SHOTS[shotIndex].start) - pos; float distance = length(delta);
        if (distance < .04f) {
            if (cutShot) {
                auto &cut = CUTS[cutIndex]; Vec toPoint = cut.point - pos;
                Vec velocity = toPoint * (cut.speed / length(toPoint));
                setVelocity(body, velocity); redirect.begin(cut.point, velocity);
                phase = 5; phaseUntil = now + U((length(toPoint) / cut.speed + .75f) * 1000);
                reason = "CUT PASS | SLAP NEAR GOAL"; return;
            }
            setVelocity(body, SHOTS[shotIndex].velocity);
            phase = 3; phaseUntil = now + U((SHOTS[shotIndex].seconds + 1.25f) * 1000);
            reason = SHOTS[shotIndex].bounces ? "BOUNCE SHOT | NATURAL FLIGHT" : "DIRECT SHOT | NATURAL FLIGHT";
            return;
        }
        if (now >= phaseUntil) { setVelocity(body, { 0, 0, 0 }); stop("CANNOT STAGE DISC: TRY AGAIN"); return; }
        float speed = std::min(18.f, distance * 6.f);
        setVelocity(body, delta * (speed / std::max(distance, .001f)));
    } else if (phase == 5) {
        auto result = redirect.update(at<Vec>(body.p, 0x8f8), at<Vec>(body.p, 0x910), caught(body));
        if (result == CutRedirect::Cancel || now >= phaseUntil) {
            redirect.armed = false; phase = 4; phaseUntil = now + 1000;
            reason = "PASS ENDED | NEXT SHOT"; return;
        }
        if (result == CutRedirect::Slap) {
            auto &cut = CUTS[cutIndex]; Vec delta = cut.target - at<Vec>(body.p, 0x8f8);
            float distance = length(delta);
            if (distance < 1 || !std::isfinite(distance)) { stop("INVALID SLAP POSITION"); return; }
            setVelocity(body, delta * (cut.speed / distance));
            phase = 3; phaseUntil = now + U((distance / cut.speed + 1.25f) * 1000);
            reason = "SLAP SHOT | NATURAL FLIGHT";
        }
    } else if (phase == 3 && (caught(body) || now >= phaseUntil)) {
        phase = 4; phaseUntil = now + 1000; reason = "NEXT SHOT";
    } else if (phase == 4 && now >= phaseUntil) phase = 0;
}

static void updateScript(unsigned kind, void *ctx) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (kind == 0) { controllers.insert(ctx); trainerTick(ctx); }
    else if (kind == 1) discs.insert(ctx);
}
static void safeUpdate(unsigned kind, void *ctx) {
    __try { updateScript(kind, ctx); } __except (EXCEPTION_EXECUTE_HANDLER) { fail("access fault in script update; trainer disabled"); }
}
template<unsigned K> static int scriptUpdate(void *ctx) {
    int busy = scripts[K].update(ctx); safeUpdate(K, ctx); return std::max(busy, 1);
}
template<unsigned K> static void scriptDestroy(void *ctx) {
    { std::lock_guard<std::recursive_mutex> lock(mutex);
      controllers.erase(ctx); discs.erase(ctx);
      if (ctx == trainingController || ctx == trainingDisc) stop("MAP CHANGED | GOALIE OFF"); }
    scripts[K].destroy(ctx);
}
static U loaded(void *p, U a, U b, U c) {
    U r = loadedOriginal(p, a, b, c);
    if (r == 0) { std::lock_guard<std::recursive_mutex> lock(mutex); remember(p); } return r;
}
static void unload(void *p, U a, U b, U c) {
    { std::lock_guard<std::recursive_mutex> lock(mutex);
      pending.erase(p); auto it = canvases.find(p);
      if (it != canvases.end()) {
          auto &ctx = contexts[it->second.first]; unsigned kind = it->second.second;
          if (ctx.views[kind].p == p) ctx.views[kind] = View{};
          if (kind == 7) { ctx.musicCanvas = nullptr; ctx.musicBar = -1; ctx.musicVolume = -1; }
          if (kind == 0) { ctx.page = Page::Stock; held.clear(); music.blur(); stop("MAP CHANGED | GOALIE OFF"); }
          if (kind == 4) { ctx.uaSaved = false; if (ctx.page == Page::Volume) ctx.page = Page::Stock; }
          canvases.erase(it);
      } }
    unloadOriginal(p, a, b, c);
}
static void button(void *cs) {
    { std::lock_guard<std::recursive_mutex> lock(mutex);
      std::vector<void *> retry(pending.begin(), pending.end()); for (auto p : retry) remember(p);
      auto &ctx = contexts[at<void *>(cs, 0x80)]; gate(ctx, cs); render(ctx); }
    buttonOriginal(cs);
    { std::lock_guard<std::recursive_mutex> lock(mutex);
      auto &ctx = contexts[at<void *>(cs, 0x80)]; gate(ctx, cs); render(ctx); }
}
static void dispatch(void *gs, U event, U actor, U component, int arg) {
#ifdef ECHOCOMBAT_LOG
    if (event == PRESS) {                                         // (every touch press: they're rare)
        char line[160]; sprintf_s(line, "press: actor %llx component %llx arg %d", actor, component, arg); log(line);
    }
#endif
    { std::lock_guard<std::recursive_mutex> lock(mutex);
      if (!fault && (event == PRESS || event == RELEASE) && (component == TAB || component == MUSIC_TAB || component == GOALIE ||
          component == DISC || musicButton(component) >= 0 || stock(component) ||
          openSlotOf(component) >= 0 || volumeButton(component) >= 0)) {
          auto it = contexts.find(gs);
          bool volumeSide = openSlotOf(component) >= 0 || volumeButton(component) >= 0;   // the player page: no root needed
          if (it != contexts.end() && (it->second.views[0].p || (volumeSide && it->second.views[4].p))) {
              std::array<U, 3> key = { reinterpret_cast<U>(gs), actor, component };
              if (event == RELEASE) held.erase(key);
              else if (held.insert(key).second) {
                  auto &c = it->second;
                  if (stock(component)) { c.page = Page::Stock; music.blur(); }
                  else if (component == TAB) { c.page = Page::Tools; music.blur(); }
                  else if (component == MUSIC_TAB) {
                      c.page = Page::Music;
                      log(music.start() ? "Music tab: media worker started / running" : "Music tab: media worker missing or launch failed");
                  }
                  else if (openSlotOf(component) >= 0) {
                      if (c.page == Page::Stock && c.views[4].p) {
                          c.target = canvasText(c.views[4].p, UA_TITLE);         // the player's name, as the page shows it
                          c.page = Page::Volume;
                          char line[160]; sprintf_s(line, "volume: page for \"%s\"", c.target.c_str()); log(line);
                      }
                  }
                  else if (c.page == Page::Volume && volumeButton(component) >= 0) volumePress(c, volumeButton(component));
                  else if (c.page == Page::Music && musicButton(component) >= 0) music.command(MUSIC_COMMANDS[musicButton(component)]);
                  else if (c.page == Page::Tools && component == DISC) { discOn = !discOn; if (!discOn) stop("PERSONAL DISC OFF | GOALIE OFF"); }
                  else if (c.page == Page::Tools && component == GOALIE) {
                      if (session.active) stop("GOALIE STOPPED");
                      else {
                          void *controller = nullptr;
                          for (auto p : controllers) if (eligible(p)) { if (controller) { controller = nullptr; break; } controller = p; }
                          if (session.toggle(GetTickCount64(), controller != nullptr)) {
                              trainingController = controller; phase = 0; reason = "STARTING 60 SECOND SESSION";
                          } else reason = (scripts[0].module && !scripts[0].allowed) || (scripts[1].module && !scripts[1].allowed)
                                              ? "NEEDS PERSONAL DISC V3.0.1"
                                              : discOn ? "ARENA ONLY | WAIT FOR ROUND TO END" : "TURN PERSONAL DISC ON FIRST";
                      }
                  }
              }
          }
      } }
    dispatchOriginal(gs, event, actor, component, arg);
}
static bool hook(void *address, void *detour, void **original) {
    *original = address;
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(original, detour);
    LONG rc = DetourTransactionCommit();
    if (rc != NO_ERROR) { char line[80]; sprintf_s(line, "hook at %p failed: %ld", address, rc); fail(line); return false; }
    return true;
}
static bool initialize() {
    if (initialized) return !fault;
    initialized = true;
    log("EchoTablet: initializing (tools, personal disc, goalie, music, volume)");
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(exe + at<unsigned>(exe, 0x3c));
    if (nt->OptionalHeader.SizeOfImage != 35852288 || nt->FileHeader.TimeDateStamp != EXE_TIMESTAMP) { fail("Unsupported Echo executable version"); return false; }
    for (auto s : signatures)
        if (memcmp(exe + s.rva, s.bytes, 16) != 0 && exe[s.rva] != 0xE9) {    // stock, or another plugin's jmp
            char line[120]; sprintf_s(line, "Native signature mismatch at %x", s.rva); fail(line); return false;
        }
    show = fn<Show>(exe, 0x71c820); text = fn<Text>(exe, 0x727f10); alpha = fn<Alpha>(exe, 0x726f00);
    enable = fn<Mask>(exe, 0x92bd10); disable = fn<Mask>(exe, 0x92b9e0);
    return hook(exe + 0x71fc90, reinterpret_cast<void *>(loaded), reinterpret_cast<void **>(&loadedOriginal)) &&
        hook(exe + 0x7287b0, reinterpret_cast<void *>(unload), reinterpret_cast<void **>(&unloadOriginal)) &&
        hook(exe + 0x510060, reinterpret_cast<void *>(dispatch), reinterpret_cast<void **>(&dispatchOriginal)) &&
        hook(exe + 0x92f3f0, reinterpret_cast<void *>(button), reinterpret_cast<void **>(&buttonOriginal));
}
static void bindScript(unsigned kind, void *table, HMODULE module) {
    std::lock_guard<std::recursive_mutex> lock(mutex);
    if (kind > 2 || !initialize()) return;
    auto &script = scripts[kind];
    if (script.module) return;
    script.module = reinterpret_cast<P>(module);
    if (kind < 2) {
        unsigned rva = kind ? 0x20000 : 0xd000;
        // Stock scripts (no Personal Disc v3.0.1, e.g. a launcher / nEVR install): only the personal-disc trainer
        // stays off (scripts[].allowed stays null). The TOOLS / MUSIC pages work without it.
        auto snt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(script.module + at<unsigned>(script.module, 0x3c));
        if (snt->OptionalHeader.SizeOfImage < rva + 16 || memcmp(script.module + rva, guardSignatures[kind], 16) != 0) { log("Personal Disc v3.0.1 not installed: personal disc / goalie off"); return; }
        if (!hook(script.module + rva, reinterpret_cast<void *>(kind ? discAllowed : controllerAllowed), reinterpret_cast<void **>(&script.allowed))) return;
        if (kind == 0) at<void(*)(U, const char *, unsigned, unsigned *, Getter *)>(table, 0x18)(0x993e022a8336e85a, "matchisarena", 4, &arenaSlot, &arenaGetter);
        auto update = at<ScriptUpdate>(table, 0x58); auto destroy = at<ScriptDestroy>(table, 0x50);
        if (!hook(reinterpret_cast<void *>(update), reinterpret_cast<void *>(kind ? scriptUpdate<1> : scriptUpdate<0>), reinterpret_cast<void **>(&script.update))) return;
        if (!hook(reinterpret_cast<void *>(destroy), reinterpret_cast<void *>(kind ? scriptDestroy<1> : scriptDestroy<0>), reinterpret_cast<void **>(&script.destroy))) return;
    }
    log(kind == 0 ? "Controller native gate ready" : kind == 1 ? "Personal-disc actor native gate ready" : "Tablet loader script seen");
}

// --- the scripts: hook setup_bindings as each one loads -------------------------------------------
using Setup = void(*)(void *);
static const wchar_t *SCRIPT_NAMES[3] = { L"351c49438bd38225.dll", L"38965d90a823f03f.dll", L"156208a7bf6bcfec.dll" };
static Setup setupOriginal[3];
static HMODULE scriptModule[3];
template<unsigned K> static void setupHook(void *table) {
    setupOriginal[K](table);
    bindScript(K, table, scriptModule[K]);
}
static void (*const SETUP_HOOKS[3])(void *) = { setupHook<0>, setupHook<1>, setupHook<2> };
static void attachScript(HMODULE m, const wchar_t *base) {
    for (unsigned k = 0; k < 3; k++) {
        if (_wcsicmp(base, SCRIPT_NAMES[k]) || setupOriginal[k]) continue;
        auto setup = reinterpret_cast<Setup>(GetProcAddress(m, "setup_bindings"));
        if (!setup) return;
        scriptModule[k] = m;
        setupOriginal[k] = setup;
        DetourTransactionBegin();
        DetourAttach(reinterpret_cast<void **>(&setupOriginal[k]), reinterpret_cast<void *>(SETUP_HOOKS[k]));
        if (DetourTransactionCommit() != NO_ERROR) { setupOriginal[k] = nullptr; log("script hook failed"); }
    }
}
struct DllNotify { ULONG flags; PCUNICODE_STRING full, base; PVOID dll_base; ULONG size; };
using LdrCallback = VOID(CALLBACK *)(ULONG, const DllNotify *, PVOID);
using LdrRegister = NTSTATUS(NTAPI *)(ULONG, LdrCallback, PVOID, PVOID *);
static VOID CALLBACK onDll(ULONG reason_, const DllNotify *d, PVOID) {
    if (reason_ != 1 || !d || !d->base || !d->base->Buffer) return;          // 1 = loaded
    wchar_t name[64];
    size_t n = std::min<size_t>(d->base->Length / 2, 63);
    wmemcpy(name, d->base->Buffer, n); name[n] = 0;
    attachScript(reinterpret_cast<HMODULE>(d->dll_base), name);
}

// --- the tablet package (mounted under our own key) ------------------------------------------------
constexpr uintptr_t FILE_EXISTS_RVA = 0xE0CD0, FILE_OPEN_RVA = 0xE15E0, LEVEL_LOAD_RVA = 0x4FE050,
                    ADD_PACKAGE_RVA = 0xFA1680, AGGREGATOR_RVA = 0x20A2AB8;
const uint8_t FILE_EXISTS_BYTES[] = { 0x48, 0x81, 0xEC, 0x28, 0x04, 0x00, 0x00 };
const uint8_t FILE_OPEN_BYTES[] = { 0x40, 0x53, 0x57, 0x41, 0x54, 0x41, 0x55 };
const uint8_t LEVEL_LOAD_BYTES[] = { 0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x08 };
const uint8_t ADD_PACKAGE_BYTES[] = { 0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10, 0x57, 0x48 };
using FileExists = bool(__fastcall *)(const char *);
using FileOpen = __int64(__fastcall *)(const void *, int, void *);
using LevelLoad = __int64(__fastcall *)(void *, uint64_t, void *);
using AddPackageFn = __int64(__fastcall *)(void *, uint64_t, uint64_t, void *, void *, void *);
static FileExists Real_FileExists; static FileOpen Real_FileOpen; static LevelLoad Real_LevelLoad; static AddPackageFn AddPackage;
static std::string pack_dir;
static char pack_hex[17];
static std::atomic<bool> mounted{false};

static bool Hookable(uintptr_t rva, const uint8_t *bytes, size_t n) { return exe[rva] == 0xE9 || !memcmp(exe + rva, bytes, n); }

static bool Unpack(const uint8_t *data, size_t size, const std::string &cache) {
    struct Reader { const uint8_t *p; size_t left;
        bool Read(void *dst, uint64_t n) { if (n > left) return false; memcpy(dst, p, (size_t)n); p += n; left -= (size_t)n; return true; } };
    Reader h = { data, size };
    char magic[8]; uint64_t package = 0, level = 0; uint32_t count = 0, nkeys = 0;
    if (!(h.Read(magic, 8) && !memcmp(magic, "ETPAK\x02\0\0", 8) && h.Read(&package, 8) && h.Read(&level, 8) &&
          h.Read(&count, 4) && count < 64 && package == TABLET_PACKAGE))
        return false;
    struct Entry { std::string name; uint64_t size; };
    std::vector<Entry> entries;
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t n = 0; char nm[256]; uint64_t sz = 0;
        if (!(h.Read(&n, 2) && n < sizeof nm && h.Read(nm, n) && h.Read(&sz, 8))) return false;
        nm[n] = 0;
        for (char *c = nm; *c; ++c) if (*c == '/') *c = '\\';
        if (strstr(nm, "..") || (strncmp(nm, "manifests\\", 10) && strncmp(nm, "packages\\", 9))) return false;
        entries.push_back({ nm, sz });
    }
    if (!(h.Read(&nkeys, 4) && (uint64_t)nkeys * 16 <= h.left)) return false;
    h.p += (size_t)nkeys * 16; h.left -= (size_t)nkeys * 16;
    snprintf(pack_hex, sizeof pack_hex, "%016llx", (unsigned long long)package);
    pack_dir = cache + "\\" + pack_hex;
    CreateDirectoryA(cache.c_str(), nullptr);
    CreateDirectoryA(pack_dir.c_str(), nullptr);
    CreateDirectoryA((pack_dir + "\\manifests").c_str(), nullptr);
    CreateDirectoryA((pack_dir + "\\packages").c_str(), nullptr);
    for (auto &e : entries) {
        if (e.size > h.left) return false;
        const uint8_t *bytes = h.p; h.p += e.size; h.left -= (size_t)e.size;
        std::string out = pack_dir + "\\" + e.name;
        HANDLE o = CreateFileA(out.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);   // always: small, may change
        DWORD wrote = 0;
        bool ok = o != INVALID_HANDLE_VALUE && WriteFile(o, bytes, (DWORD)e.size, &wrote, nullptr) && wrote == e.size;
        if (o != INVALID_HANDLE_VALUE) CloseHandle(o);
        if (!ok) return false;
    }
    return true;
}
static bool Redirect(const char *path, std::string *out) {
    if (!path || pack_dir.empty()) return false;
    const char *last = nullptr, *prev = nullptr;
    for (const char *c = path; *c; ++c) if (*c == '\\' || *c == '/') { prev = last; last = c; }
    if (!last || !prev) return false;
    size_t kind = (size_t)(last - prev - 1);
    const char *sub = kind == 9 && !_strnicmp(prev + 1, "manifests", 9) ? "manifests" :
                      kind == 8 && !_strnicmp(prev + 1, "packages", 8) ? "packages" : nullptr;
    const char *file = last + 1;
    if (!sub || _strnicmp(file, pack_hex, 16) || (file[16] && file[16] != '_')) return false;
    *out = pack_dir + "\\" + sub + "\\" + file;
    for (char &c : *out) if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
    return GetFileAttributesA(out->c_str()) != INVALID_FILE_ATTRIBUTES;
}
static bool __fastcall Hooked_FileExists(const char *path) { std::string r; return Real_FileExists(Redirect(path, &r) ? r.c_str() : path); }
static __int64 __fastcall Hooked_FileOpen(const void *path, int mode, void *out) {
    std::string r;
    if (Redirect((const char *)path, &r)) return Real_FileOpen(r.c_str(), mode, out);
    return Real_FileOpen(path, mode, out);
}
static __int64 __fastcall Hooked_LevelLoad(void *a1, uint64_t level, void *a3) {
    if (!mounted.exchange(true)) {
        void *aggr = *(void **)(exe + AGGREGATOR_RVA);
        if (!aggr) mounted = false;
        else {
            __int64 rc = AddPackage(aggr, TABLET_PACKAGE, 0, nullptr, nullptr, nullptr);
            char line[120]; sprintf_s(line, "tablet package %s mounted: AddManifestPackage=%lld", pack_hex, (long long)rc); log(line);
        }
    }
    return Real_LevelLoad(a1, level, a3);
}
static void mountPackage() {
    if (!Hookable(FILE_EXISTS_RVA, FILE_EXISTS_BYTES, sizeof FILE_EXISTS_BYTES) ||
        !Hookable(FILE_OPEN_RVA, FILE_OPEN_BYTES, sizeof FILE_OPEN_BYTES) ||
        !Hookable(LEVEL_LOAD_RVA, LEVEL_LOAD_BYTES, sizeof LEVEL_LOAD_BYTES) ||
        !Hookable(ADD_PACKAGE_RVA, ADD_PACKAGE_BYTES, sizeof ADD_PACKAGE_BYTES)) { log("package hooks: not the build we know: stock tablet"); return; }
    char local[MAX_PATH];
    DWORD ln = GetEnvironmentVariableA("LOCALAPPDATA", local, MAX_PATH);
    if (!ln || ln >= MAX_PATH) return;
    std::string cache = std::string(local) + "\\EchoTablet";
    CreateDirectoryA(cache.c_str(), nullptr);
    cache += "\\cache";
    HRSRC r = FindResourceW(self_module, MAKEINTRESOURCEW(301), MAKEINTRESOURCEW(10));
    HGLOBAL hg = r ? LoadResource(self_module, r) : nullptr;
    const uint8_t *data = hg ? (const uint8_t *)LockResource(hg) : nullptr;
    if (!data || !Unpack(data, SizeofResource(self_module, r), cache)) { log("tablet package missing or damaged: stock tablet"); return; }
    AddPackage = reinterpret_cast<AddPackageFn>(exe + ADD_PACKAGE_RVA);
    Real_FileExists = reinterpret_cast<FileExists>(exe + FILE_EXISTS_RVA);
    Real_FileOpen = reinterpret_cast<FileOpen>(exe + FILE_OPEN_RVA);
    Real_LevelLoad = reinterpret_cast<LevelLoad>(exe + LEVEL_LOAD_RVA);
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(reinterpret_cast<void **>(&Real_FileExists), reinterpret_cast<void *>(Hooked_FileExists));
    DetourAttach(reinterpret_cast<void **>(&Real_FileOpen), reinterpret_cast<void *>(Hooked_FileOpen));
    DetourAttach(reinterpret_cast<void **>(&Real_LevelLoad), reinterpret_cast<void *>(Hooked_LevelLoad));
    LONG rc = DetourTransactionCommit();
    char line[160]; sprintf_s(line, "tablet package %s ready in %s (hooks %ld)", pack_hex, pack_dir.c_str(), rc); log(line);
}

// --- the voice hook: each remote player's decoded voice, scaled by their level before the game queues it ------
// VoipDecoded (0x140d8b1b0: receiver CS, decoder instance, {int16 pcm, samples}, mono 48 kHz) runs the game's
// own limiter over the same buffer in place and then copies it into the player's playback ring (+0x38), so
// whatever is in the buffer when it starts is what is heard. The speaker is the instance's packed player id
// (+0x20), resolved to a name the way SetPlayerInfo (0x1401b0a00) does: netgame = CS+0xb8, GetUserName
// 0x1401c98c0. Above 100% the game's limiter still caps loud speech, so a boost mostly lifts quiet players.
constexpr uintptr_t VOIP_DECODED_RVA = 0xd8b1b0, USER_NAME_RVA = 0x1c98c0;
const uint8_t VOIP_DECODED_BYTES[] = { 0x48, 0x8b, 0xc4, 0x48, 0x89, 0x50, 0x10, 0x55, 0x53, 0x56, 0x57 };
const uint8_t USER_NAME_BYTES[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x20, 0x0f, 0xb7, 0xfa };
struct PcmSpan { int16_t *pcm; uint64_t count; };
using Decoded = void(*)(P cs, P inst, PcmSpan *span);
using UserName = const char *(*)(P netgame, uint16_t index);
static Decoded Real_Decoded; static UserName userName;
static bool speakerName(P cs, P inst, char *out, size_t size) {
    __try {
        auto ng = at<P>(cs, 0xb8);
        unsigned packed = at<unsigned>(inst, 0x20);
        unsigned short slot = (unsigned short)packed, gen = (unsigned short)(packed >> 16);
        if (!ng || slot >= 0x10 || gen == 0xffff || at<unsigned short>(ng, 0x13a + slot * 4) != gen) return false;
        unsigned short index = at<unsigned short>(ng, 0x138 + slot * 4);
        if (index == 0xffff) return false;
        const char *n = userName(ng, index);
        if (!n) return false;
        strncpy_s(out, size, n, _TRUNCATE);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void Hooked_Decoded(P cs, P inst, PcmSpan *span) {
    char name[64];
    if (span && span->pcm && span->count && span->count < 48000 && speakerName(cs, inst, name, sizeof name)) {
#ifdef ECHOCOMBAT_LOG
        static std::set<std::string> seen;                       // (audio thread only) each voice once, by name
        if (seen.insert(name).second) { char line[120]; sprintf_s(line, "voice heard: \"%s\"", name); log(line); }
#endif
        Level l = levelFor(name);
        if (l.muted || l.percent != 100) {
            float gain = l.muted ? 0.f : l.percent / 100.f;
            for (uint64_t i = 0; i < span->count; i++)
                span->pcm[i] = (int16_t)std::clamp(int(span->pcm[i] * gain), -32768, 32767);
        }
    }
    Real_Decoded(cs, inst, span);
}
static void hookVoice() {
    if (!Hookable(VOIP_DECODED_RVA, VOIP_DECODED_BYTES, sizeof VOIP_DECODED_BYTES) ||
        memcmp(exe + USER_NAME_RVA, USER_NAME_BYTES, sizeof USER_NAME_BYTES)) { log("voice hook: not the build we know: no per-player volume"); return; }
    userName = reinterpret_cast<UserName>(exe + USER_NAME_RVA);
    Real_Decoded = reinterpret_cast<Decoded>(exe + VOIP_DECODED_RVA);
    DetourTransactionBegin();
    DetourUpdateThread(GetCurrentThread());
    DetourAttach(reinterpret_cast<void **>(&Real_Decoded), reinterpret_cast<void *>(Hooked_Decoded));
    LONG rc = DetourTransactionCommit();
    char line[200]; sprintf_s(line, "voice hook %s; levels in %s", rc == NO_ERROR ? "ready" : "FAILED", iniPath); log(line);
}

static void start(HMODULE self) {
    self_module = self;
    exe = reinterpret_cast<P>(GetModuleHandleW(nullptr));
#ifdef ECHOCOMBAT_LOG
#ifdef ECHOTABLET_NEVR
    // nEVR: <nevr\echovr>\plugins\EchoTablet.dll -> <nevr\echovr>\_local\echoCombatBetaLogs\EchoTablet.log
    // (3 folders up would land in %LOCALAPPDATA% itself)
    EchoCombatLogPath(self, 1, "EchoTablet.log", log_path, sizeof log_path);
#else
    EchoCombatLogPath(self, 3, "EchoTablet.log", log_path, sizeof log_path);
#endif
#endif
    if (GetModuleHandleW(L"EchoTabletTrainer.dll")) { log("EchoTabletTrainer.dll is loaded too: EchoTablet stays off"); return; }
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64 *>(exe + at<unsigned>(exe, 0x3c));
    if (nt->OptionalHeader.SizeOfImage != 35852288 || nt->FileHeader.TimeDateStamp != EXE_TIMESTAMP) { log("not the echovr.exe build we know: off"); return; }
    if (!GetModuleHandleW(L"EchoVR-Haptics.dll")) InitializeHaptics();         // haptics, FOV, desktop eye
    else log("EchoVR-Haptics.dll is loaded: its haptics run, EchoTablet's stay off");
    music.attach(self);
    mountPackage();
    DWORD ln = GetModuleFileNameA(self, iniPath, MAX_PATH);                       // <plugins>\EchoTablet.ini
    if (ln && ln < MAX_PATH) { if (char *dot = strrchr(iniPath, '.')) strcpy_s(dot, MAX_PATH - (dot - iniPath), ".ini"); }
    loadLevels();
    hookVoice();
    { std::lock_guard<std::recursive_mutex> lock(mutex); if (!initialize()) return; }   // tablet hooks before any canvas loads
    for (unsigned k = 0; k < 3; k++)                                          // (none is loaded this early, normally)
        if (HMODULE m = GetModuleHandleW(SCRIPT_NAMES[k])) attachScript(m, SCRIPT_NAMES[k]);
    auto reg = reinterpret_cast<LdrRegister>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "LdrRegisterDllNotification"));
    PVOID cookie = nullptr;
    if (!reg || reg(0, onDll, nullptr, &cookie) != 0) log("no DLL notifications: personal disc / goalie / tablet off");
    else log("EchoTablet: waiting for the tablet and personal-disc scripts");
}

#ifdef ECHOTABLET_NEVR
// --- nevr-runtime plugin (build_echotablet_nevr.bat) -----------------------------------------------------
// Loaded by nevr from %LOCALAPPDATA%\nevr\echovr\plugins when config.yaml lists it, with `early: true` so the
// tablet package is mounted before the game reads its data. Init does what the plugin-loader build does in
// DllMain; on a server, headless host or Quest it does nothing at all.
#define NEVR_PLUGIN_EXPORTS
#include <nevr/plugin_interface.h>

NEVR_PLUGIN_API NvrPluginInfo NvrPluginGetInfo(void) {
    return { "EchoTablet", "Arm tablet MUSIC / TOOLS pages, per-player volume, haptics, FOV and desktop eye", 1, 0, 2 };
}
NEVR_PLUGIN_API uint32_t NvrPluginGetApiVersion(void) { return NEVR_PLUGIN_API_VERSION; }
NEVR_PLUGIN_API uint32_t NvrPluginGetCapabilities(void) {
    return NEVR_PLUGIN_CAP_COSMETIC | NEVR_PLUGIN_CAP_ALTERS_GAMEPLAY | NEVR_PLUGIN_CAP_HOOKS_ENGINE;
}
NEVR_PLUGIN_API int NvrPluginInit(const NvrGameContext *ctx) {
    if (ctx && (ctx->flags & (NEVR_HOST_IS_SERVER | NEVR_HOST_IS_HEADLESS | NEVR_HOST_PLATFORM_QUEST))) return 0;
    static bool started = false;
    if (started) return 0;
    started = true;
    HMODULE self = nullptr, pinned = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&NvrPluginGetInfo), &self);
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                       reinterpret_cast<LPCWSTR>(&NvrPluginGetInfo), &pinned);   // hooks point in here: never unload
    start(self);
    return 0;
}

BOOL WINAPI DllMain(HMODULE self, DWORD reason_, LPVOID) {
    if (reason_ == DLL_PROCESS_ATTACH) DisableThreadLibraryCalls(self);
    return TRUE;
}
#else
BOOL WINAPI DllMain(HMODULE self, DWORD reason_, LPVOID) {
    if (reason_ == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(self);
        HMODULE pinned;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(DllMain), &pinned);
        start(self);
    }
    return TRUE;
}
#endif
