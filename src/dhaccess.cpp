// Dishonored Access: a screen reader mod for Dishonored (Steam, Dishonored.exe build 9411 / CL 334700).
// Loaded as a dinput8.dll proxy next to Dishonored.exe. Speaks through NVDA, or the Windows voice when NVDA
// is not running. Logging, speech and the proxy come from Dark Souls Access.
//
// How menus are read:
// Every menu is a Scaleform GFx 3 (ActionScript 2) movie. The game keeps its GFx engine in a global
// (GGFxEngine, 01458F54); the engine's open movies are a TArray at +10 (count at +14). Each movie leads to
// its GFxMovieView (the Flash player). Once a view is found, the mod replaces the view class's Advance slot
// (vtable +94), so it runs on the game thread right after each movie's frame. There it asks Flash for
// Selection.getFocus() (view vtable +5C, Invoke) and reads the focused element's label with GetVariable
// (view vtable +44). A focus change is spoken at once.
#include <windows.h>
#include <sapi.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#define VERSION "0.2"

static HMODULE self;
static std::wstring dllDir, dataDir;
static std::mutex lock;
static HANDLE wake;

// ---------- logging ----------
static std::mutex logLock;
static void Log(const std::string& line) {
    std::lock_guard<std::mutex> guard(logLock);
    HANDLE f = CreateFileW((dataDir + L"dhaccess.log").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char stamp[32]; wsprintfA(stamp, "%010u ", (unsigned)GetTickCount());
    std::string s = stamp + line + "\r\n"; DWORD w; WriteFile(f, s.data(), (DWORD)s.size(), &w, nullptr); CloseHandle(f);
}
static void RotateLogs() {
    std::wstring cur = dataDir + L"dhaccess.log", p1 = dataDir + L"dhaccess-previous.log";
    MoveFileExW(cur.c_str(), p1.c_str(), MOVEFILE_REPLACE_EXISTING);
}
static LPTOP_LEVEL_EXCEPTION_FILTER previousFilter;
static LONG WINAPI CrashFilter(EXCEPTION_POINTERS* e) {
    static volatile LONG once; if (InterlockedExchange(&once, 1)) return previousFilter ? previousFilter(e) : EXCEPTION_CONTINUE_SEARCH;
    void* at = e->ExceptionRecord->ExceptionAddress; HMODULE m = nullptr; char mod[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)at, &m) && m) {
        GetModuleFileNameA(m, mod, MAX_PATH); char* slash = strrchr(mod, '\\'); if (slash) memmove(mod, slash + 1, strlen(slash));
    }
    char s[400]; wsprintfA(s, "CRASH code=%08X at %08X (%s+%X) thread=%u", e->ExceptionRecord->ExceptionCode, (DWORD)at, mod, (DWORD)at - (DWORD)m, GetCurrentThreadId());
    Log(s);
    return previousFilter ? previousFilter(e) : EXCEPTION_CONTINUE_SEARCH;
}
static std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w;
}
static std::string Utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string u(n, '\0'); WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &u[0], n, nullptr, nullptr); return u;
}
static std::string Hex(DWORD v) { char b[16]; wsprintfA(b, "%08X", v); return b; }

// ---------- speech ----------
static std::wstring pendingSpeech;
static bool pendingInterrupt;
static volatile LONG voiceVolume = 100, voiceRate = 0;   // Windows voice settings from the mod menu
static volatile LONG nvdaVolume = 100, nvdaRate = 100;   // NVDA volume and speed for the mod's speech, percent of NVDA's own
static std::wstring XmlEscape(const std::wstring& s) {
    std::wstring o;
    for (wchar_t c : s) {
        if (c == L'&') o += L"&amp;"; else if (c == L'<') o += L"&lt;"; else if (c == L'>') o += L"&gt;";
        else if (c == L'"') o += L"&quot;"; else o += c;
    }
    return o;
}
static void Speak(const std::wstring& text, bool interrupt = true) {
    if (text.empty()) return;
    { std::lock_guard<std::mutex> guard(lock);
      if (interrupt || pendingSpeech.empty()) { pendingSpeech = text; pendingInterrupt = interrupt; }
      else { wchar_t last = pendingSpeech.back(); pendingSpeech += (last == L'.' || last == L'?' || last == L'!' ? L" " : L". ") + text; } }
    SetEvent(wake);
}
static DWORD WINAPI SpeechWorker(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HMODULE nvda = LoadLibraryW((dllDir + L"nvdaControllerClient.dll").c_str());
    using SpeakFn = long(WINAPI*)(const wchar_t*); using VoidFn = long(WINAPI*)();
    auto speak = nvda ? (SpeakFn)GetProcAddress(nvda, "nvdaController_speakText") : nullptr;
    auto cancel = nvda ? (VoidFn)GetProcAddress(nvda, "nvdaController_cancelSpeech") : nullptr;
    auto running = nvda ? (VoidFn)GetProcAddress(nvda, "nvdaController_testIfRunning") : nullptr;
    // NVDA 2024.1 and later take SSML; <prosody> scales NVDA's own volume and rate for this speech only.
    using SsmlFn = long(WINAPI*)(const wchar_t*, int symbolLevel, int priority, int async);
    auto speakSsml = nvda ? (SsmlFn)GetProcAddress(nvda, "nvdaController_speakSsml") : nullptr;
    bool ssmlFailed = false;
    ISpVoice* voice = nullptr;
    CoCreateInstance(CLSID_SpVoice, nullptr, CLSCTX_ALL, IID_ISpVoice, (void**)&voice);
    Log(speak ? "NVDA client loaded" : "NVDA client missing, Windows voice only");
    for (;;) {
        WaitForSingleObject(wake, INFINITE);
        std::wstring text; bool interrupt;
        { std::lock_guard<std::mutex> guard(lock); text.swap(pendingSpeech); interrupt = pendingInterrupt; }
        if (text.empty()) continue;
        Log(std::string("SPOKEN") + (interrupt ? "! " : " ") + Utf8(text));
        if (speak && (!running || running() == 0)) {
            if (interrupt && cancel) cancel();
            if (speakSsml && !ssmlFailed && (nvdaVolume != 100 || nvdaRate != 100)) {
                wchar_t head[96];
                swprintf_s(head, L"<speak><prosody volume=\"%d%%\" rate=\"%d%%\">", (int)nvdaVolume, (int)nvdaRate);
                std::wstring ssml = head + XmlEscape(text) + L"</prosody></speak>";
                if (speakSsml(ssml.c_str(), -1 /* symbol level unchanged */, 0 /* normal priority */, 1) == 0) continue;
                ssmlFailed = true;      // older NVDA: speak plainly from now on
                Log("NVDA SSML not supported; NVDA volume and speed settings are ignored");
            }
            if (speak(text.c_str()) == 0) continue;
        }
        if (voice) { voice->SetVolume((USHORT)voiceVolume); voice->SetRate(voiceRate); }
        if (voice) voice->Speak(text.c_str(), SPF_ASYNC | SPF_IS_NOT_XML | (interrupt ? SPF_PURGEBEFORESPEAK : 0), nullptr);
    }
}

// ---------- safe memory reads ----------
static bool Rd(DWORD addr, void* out, size_t n) {
    if (addr < 0x10000) return false;
    __try { memcpy(out, (const void*)addr, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static DWORD U32(DWORD addr) { DWORD v = 0; Rd(addr, &v, 4); return v; }

// ---------- game layout (Dishonored.exe, timestamp 620EAE07) ----------
static const DWORD EXE_TIMESTAMP = 0x620EAE07;
static const DWORD G_GFX_ENGINE = 0x01458F54;      // FGFxEngine*
static const DWORD GFX_RELEASE = 0x00DA7D70;       // GFxValue::ObjectInterface::ObjectRelease(GFxValue*, void*), thiscall
static const DWORD VIEW_GETVARIABLE = 0x44 / 4;    // bool GetVariable(GFxValue* out, const char* path) const
static const DWORD VIEW_INVOKE = 0x5C / 4;         // bool Invoke(const char* method, GFxValue* result, const GFxValue* args, UInt n)
static const DWORD VIEW_ADVANCE = 0x94 / 4;        // Float Advance(Float deltaT, UInt frameCatchUpCount)
static DWORD exeLo, exeHi;
static bool InExe(DWORD a) { return a >= exeLo && a < exeHi; }

struct GFxValue {
    void* iface; unsigned type;
    union { double n; bool b; const char* s; const wchar_t* ws; void* data; };
};
enum { GV_UNDEFINED = 0, GV_NULL = 1, GV_BOOL = 2, GV_NUMBER = 3, GV_STRING = 4, GV_STRINGW = 5, GV_OBJECT = 6,
       GV_ARRAY = 7, GV_DISPLAYOBJECT = 8, GV_MANAGED = 0x40, GV_CONVERT = 0x80 };

using GetVariableFn = bool(__thiscall*)(void* view, GFxValue* out, const char* path);
using InvokeFn = bool(__thiscall*)(void* view, const char* method, GFxValue* result, const GFxValue* args, unsigned n);
using AdvanceFn = float(__thiscall*)(void* view, float dt, unsigned catchUp);
using ReleaseFn = void(__thiscall*)(void* iface, GFxValue* v, void* data);

static void Release(GFxValue& v) {
    if ((v.type & GV_MANAGED) && v.iface) ((ReleaseFn)GFX_RELEASE)(v.iface, &v, v.data);
    v.iface = nullptr; v.type = 0; v.data = nullptr;
}
static void* Fn(void* view, DWORD index) { return (void*)U32(U32((DWORD)view) + index * 4); }

// The Flash calls are guarded: -1 means the call faulted.
static int SafeGetVariable(void* view, GFxValue* v, const char* path) {
    __try { return ((GetVariableFn)Fn(view, VIEW_GETVARIABLE))(view, v, path) ? 1 : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static int SafeInvokeArgs(void* view, const char* method, GFxValue* r, const GFxValue* args, unsigned n) {
    __try { return ((InvokeFn)Fn(view, VIEW_INVOKE))(view, method, r, args, n) ? 1 : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static int SafeInvoke(void* view, const char* method, GFxValue* r) { return SafeInvokeArgs(view, method, r, nullptr, 0); }

// Reads a Flash variable as text ("" when missing). Runs on the game thread inside Advance.
static bool GetText(void* view, const std::string& path, std::wstring& out) {
    GFxValue v{}; v.type = GV_CONVERT | GV_STRINGW;
    int r = SafeGetVariable(view, &v, path.c_str());
    if (r < 0) { Log("GetVariable faulted: " + path); return false; }
    bool ok = r == 1;
    out.clear();
    if (ok) {
        unsigned t = v.type & 0x0F;
        if (t == GV_STRINGW && v.ws) out = v.ws;
        else if (t == GV_STRING && v.s) out = Wide((v.type & GV_MANAGED) ? *(const char**)v.s : v.s);
        else ok = false;
    }
    Release(v);
    return ok;
}
// Calls a Flash function with no arguments and returns its string result.
static bool InvokeString(void* view, const char* method, std::string& out) {
    GFxValue r{};
    int res = SafeInvoke(view, method, &r);
    if (res < 0) { Log(std::string("Invoke faulted: ") + method); return false; }
    bool ok = res == 1;
    out.clear();
    unsigned t = r.type & 0x0F;
    if (ok && t == GV_STRING && r.s) out = (r.type & GV_MANAGED) ? *(const char**)r.s : r.s;
    else if (ok && t == GV_STRINGW && r.ws) out = Utf8(r.ws);
    Release(r);
    return ok && !out.empty();
}

// ---------- reading ----------
static std::wstring Clean(std::wstring s) {
    // Flash labels may carry HTML (htmlText), line breaks or padding.
    std::wstring o; bool tag = false;
    for (wchar_t c : s) {
        if (c == L'<') { tag = true; continue; }
        if (c == L'>') { tag = false; continue; }
        if (tag) continue;
        if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
        if (c == L' ' && (o.empty() || o.back() == L' ')) continue;
        o += c;
    }
    while (!o.empty() && o.back() == L' ') o.pop_back();
    return o;
}

static AdvanceFn realAdvance;
static volatile LONG advanceCalls;

static std::string Narrow(const std::wstring& w) { return Utf8(w); }
static std::string Var(void* view, const std::string& path) {
    std::wstring w; return GetText(view, path, w) ? Narrow(w) : std::string();
}
static bool Exists(void* view, const std::string& path) {
    std::wstring w; return GetText(view, path, w) && w != L"undefined" && w != L"null";
}
// Identity of the Flash object at a path (its internal pointer), 0 when it is not an object.
static DWORD ObjectId(void* view, const std::string& path) {
    GFxValue v{};
    int r = SafeGetVariable(view, &v, path.c_str());
    DWORD id = 0;
    unsigned t = v.type & 0x0F;
    if (r == 1 && (t == GV_OBJECT || t == GV_ARRAY || t == GV_DISPLAYOBJECT)) id = (DWORD)v.data;
    if (r >= 0) Release(v);
    return id;
}

// Text fields the menus' element clips write to (from the movies' ActionScript), read in this order.
static const char* ELEMENT_TEXTS[] = {
    "_txt_mc.txt", "txt_mc.txt", "_txt_mc.txt_mc.txt", "tab_mc.txt_mc.txt", "_title_mc.txt", "title_txt", "_name_txt",
    "name_txt", "txt_mc.name_txt", "txt_mc.chapter_txt", "txt_mc.date_txt", "txt_mc.size_txt", "txt_mc.action_txt",
    "_nameBkgd_mc.txt_mc.txt", "_missionNumber_mc.txt", "_date_mc.txt_mc.txt", "txt", "_txt", "status_txt", "slot.txt",
    "widget_mc.txt_mc.txt", "_txtValue_mc.txt", "_quantity_mc.anim_mc.txt_mc.txt", "mc.quantity.txt", "_cost_mc.txt",
};

static std::wstring ElementText(void* view, const std::string& elem, std::string& found) {
    std::vector<std::wstring> parts;
    for (const char* f : ELEMENT_TEXTS) {
        std::wstring t;
        if (!GetText(view, elem + "." + f + ".text", t)) continue;
        t = Clean(t);
        if (t.empty() || t == L"undefined" || t == L"null") continue;
        if (std::find(parts.begin(), parts.end(), t) != parts.end()) continue;
        parts.push_back(t);
        found += std::string(" ") + f + "=\"" + Utf8(t) + "\"";
    }
    std::wstring all;
    for (auto& p : parts) { if (!all.empty()) all += L", "; all += p; }
    return all;
}

// Text of one field, cleaned; "" when missing.
static std::wstring Field(void* view, const std::string& path) {
    std::wstring t;
    if (!GetText(view, path, t)) return std::wstring();
    t = Clean(t);
    return (t == L"undefined" || t == L"null") ? std::wstring() : t;
}

// Value of an options line's widget (stepper, on/off, slider, drop-down); "" for lines without one.
// Flash numbers come back as doubles (2.2000000476837): say at most two decimals. Other text is unchanged.
static std::wstring Rounded(const std::wstring& s) {
    if (s.empty()) return s;
    wchar_t* end = nullptr;
    double d = wcstod(s.c_str(), &end);
    if (!end || *end) return s;
    wchar_t buf[32]; swprintf_s(buf, L"%.2f", d);
    std::wstring n = buf;
    while (n.back() == L'0') n.pop_back();
    if (n.back() == L'.') n.pop_back();
    return n;
}
static std::wstring WidgetValueOf(void* view, const std::string& w);
static std::wstring WidgetValue(void* view, const std::string& elem) {
    std::string w = elem + "._widget_mc";
    if (!Exists(view, w)) return std::wstring();
    return WidgetValueOf(view, w);
}
static std::wstring WidgetValueOf(void* view, const std::string& w) {
    std::wstring v = Field(view, w + "._txt_mc.txt_mc.txt.text");                    // stepper / drop-down
    if (!v.empty()) return v;
    std::string slider = Var(view, w + "._selectedValue");                           // slider
    if (!slider.empty() && slider != "undefined") {
        std::wstring shown = Field(view, w + "._thumb_mc.txt.text");
        return Rounded(shown.empty() ? Wide(slider) : shown);
    }
    std::string idx = Var(view, w + "._selectedIdx");                                // on/off buttons
    if (!idx.empty() && idx != "undefined") {
        for (const char* f : { ".txt.text", ".txt_mc.txt.text", "._txt_mc.txt.text", ".label.text" }) {
            v = Field(view, w + ".btn" + idx + f);
            if (!v.empty()) return v;
        }
        return idx == "0" ? L"off" : L"on";
    }
    return Field(view, w + "._txt_mc.txt.text");
}

struct ViewState {
    bool hasInputs = false;
    bool overlay = false;              // a menu, note or tutorial window over the game (not the HUD or Global movie)
    DWORD lastFrame = 0;
    DWORD handler = 0;                 // Flash object id of the list being read
    std::string selection;             // its _curSelection
    std::string elemPath;              // the selected element
    std::wstring value;                // its widget value
    std::string descOwner;             // list owner whose description panel is being watched
    int descFrames = 0;
    std::wstring description;          // last description said
    int startKey = -2;                 // index of the "Start" key entry
    DWORD prompt = 0;                  // owner of Start/A when no list is active
    DWORD tabs[2] = {};                // tab bars (LB/RB, LT/RT): object id ...
    std::string tabIdx[2];             // ... and selected tab
    DWORD frames = 0;
};
static std::map<void*, ViewState> views;   // game thread only
// A window over the game that takes the keys (pause menu, journal, a note or tutorial), still being drawn.
static bool OverlayOpen() {
    DWORD now = GetTickCount();
    for (auto& v : views) if (v.second.overlay && v.second.hasInputs && now - v.second.lastFrame < 300) return true;
    return false;
}

// _root.inputs.InputsArray order, from InputsManager.InitInputs.
enum { KEY_UP = 0, KEY_DOWN = 1, KEY_LEFT = 2, KEY_RIGHT = 3, KEY_A = 4, KEY_LB = 8, KEY_LT = 10 };
static std::string KeyEntry(int key) { return "_root.inputs.InputsArray." + std::to_string(key); }
static bool KeyEnabled(void* view, int key) { return Var(view, KeyEntry(key) + ".inputEnabled") == "true"; }

// The list that owns the key: the input target's selection handler, or the target itself.
static std::string HandlerOf(void* view, const std::string& target) {
    static const char* members[] = { ".sel", "", "._selectionHandler", "._list.sel", "._list_mc.sel" };
    for (const char* m : members) {
        std::string p = target + m;
        if (Exists(view, p + "._curSelection") && Exists(view, p + "._elementID")) return p;
    }
    for (const char* m : members) {
        std::string p = target + m;
        if (Exists(view, p + "._curSelection")) return p;
    }
    return std::string();
}

// Announces a tab change on the LB/RB or LT/RT tab bar. Returns true when something was said.
static bool CheckTabs(void* view, ViewState& s, int slot, int key, bool interrupt) {
    std::string t = KeyEntry(key) + ".targetMc";
    if (!KeyEnabled(view, key) || !Exists(view, t + "._selTabIdx")) { s.tabs[slot] = 0; return false; }
    DWORD id = ObjectId(view, t);
    std::string idx = Var(view, t + "._selTabIdx");
    if (id == s.tabs[slot] && idx == s.tabIdx[slot]) return false;
    s.tabs[slot] = id; s.tabIdx[slot] = idx;
    std::string tab = t + "._tabs_mc." + Var(view, t + "._tabPrefixName") + idx;
    std::wstring name = Field(view, tab + ".tab_mc.txt_mc.txt.text");
    if (name.empty()) name = Field(view, tab + ".txt_mc.txt.text");
    Log("TAB " + Hex((DWORD)view) + " " + t + " idx=" + idx + " \"" + Utf8(name) + "\"");
    if (name.empty()) return false;
    Speak(name + L" tab", interrupt);
    return true;
}

// ---------- hotkeys ----------
// PC menus only switch tabs with the mouse. These keys send the gamepad shoulder buttons instead.
enum { HK_PREV_TAB, HK_NEXT_TAB, HK_PREV_SUBTAB, HK_NEXT_SUBTAB, HK_COUNT };
static volatile LONG hotkeyPending[HK_COUNT];
static const char* HOTKEY_INPUT[HK_COUNT] = { "LB", "RB", "LT", "RT" };   // InputsManager.InputDelegate key ids
static const int HOTKEY_VK[HK_COUNT] = { VK_OEM_4 /* [ */, VK_OEM_6 /* ] */, VK_OEM_MINUS, VK_OEM_PLUS };
static DWORD gamePid;

static bool GameInFront() {
    DWORD pid = 0; GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == gamePid;
}
static DWORD WINAPI HotkeyWatcher(void*) {
    bool down[HK_COUNT] = {};
    for (;;) {
        Sleep(15);
        bool front = GameInFront();
        for (int i = 0; i < HK_COUNT; i++) {
            bool now = front && (GetAsyncKeyState(HOTKEY_VK[i]) & 0x8000);
            if (now && !down[i]) InterlockedExchange(&hotkeyPending[i], (LONG)(GetTickCount() | 1));
            down[i] = now;
        }
    }
}

// Runs pending hotkeys on the movie whose tab bar is active.
static void RunHotkeys(void* view) {
    for (int i = 0; i < HK_COUNT; i++) {
        if (!hotkeyPending[i]) continue;
        // Kept a moment so a press during a tab's opening animation still lands once the bar takes input.
        if (GetTickCount() - (DWORD)hotkeyPending[i] > 1500) { InterlockedExchange(&hotkeyPending[i], 0); continue; }
        int key = i < 2 ? KEY_LB : KEY_LT;
        if (!KeyEnabled(view, key) || !Exists(view, KeyEntry(key) + ".targetMc._selTabIdx")) continue;
        InterlockedExchange(&hotkeyPending[i], 0);
        // Press then release, as InputsManager does for a key: InputDelegate(keyID, isDown).
        int res[2];
        for (int down = 1; down >= 0; down--) {
            GFxValue args[2] = {}, r{};
            args[0].type = GV_STRING; args[0].s = HOTKEY_INPUT[i];
            args[1].type = GV_BOOL; args[1].b = down != 0;
            res[1 - down] = SafeInvokeArgs(view, "_root.inputs.InputDelegate", &r, args, 2);
            if (res[1 - down] >= 0) Release(r);
        }
        Log(std::string("HOTKEY ") + HOTKEY_INPUT[i] + " -> " + std::to_string(res[0]) + "," + std::to_string(res[1]));
    }
}

#include "hud.inl"     // in-game HUD text (interactions, messages, objective popups)
#include "world.inl"   // player position, nearby things, objective beacons

static void CheckDescription(void* view, ViewState& s);
static void OnFrame(void* view) {
    ViewState& s = views[view];
    s.lastFrame = GetTickCount();
    WorldFrame();                                     // once per 40 ms across all movies
    if (++s.frames % 2) return;                       // every other frame is plenty and keeps the cost low
    HudFrame(view);
    if (!s.hasInputs || s.frames % 120 == 0) {
        bool has = Exists(view, "_root.inputs.InputsArray");
        if (has != s.hasInputs) {
            std::string url = Var(view, "_root._url");
            // Only note and tutorial windows hold up auto-walk: the pause menu pauses the game anyway, and the main
            // menu's movie can stay alive (and drawing) under a loaded level.
            s.overlay = url.find("UI%5FNote") != std::string::npos;
            Log("View " + Hex((DWORD)view) + " url=" + url + (has ? " has inputs" : " no inputs"));
        }
        s.hasInputs = has;
        if (!has) return;
    }
    RunHotkeys(view);
    CheckDescription(view, s);
    bool saidTab = CheckTabs(view, s, 0, KEY_LB, true);
    saidTab = CheckTabs(view, s, 1, KEY_LT, !saidTab) || saidTab;

    std::string handler;
    for (int key : { KEY_DOWN, KEY_RIGHT }) {
        if (!KeyEnabled(view, key)) continue;
        handler = HandlerOf(view, KeyEntry(key) + ".targetMc");
        if (!handler.empty()) break;
    }
    if (handler.empty() && KeyEnabled(view, KEY_RIGHT)) {
        // A lone widget (the brightness slider) owns left/right without a list around it.
        std::string w = KeyEntry(KEY_RIGHT) + ".targetMc";
        if (Exists(view, w + "._selectedValue") || Exists(view, w + "._selectedIdx")) {
            DWORD id = ObjectId(view, w);
            std::wstring v = WidgetValueOf(view, w);
            if (id != s.handler) {
                s.handler = id; s.selection.clear(); s.elemPath.clear(); s.value = v;
                std::wstring text;
                for (const std::string& o : { w + "._parent", w + "._parent._parent" }) {
                    std::wstring title = Field(view, o + "._title_txt.text"), desc = Field(view, o + "._desc_txt.text");
                    if (title.empty() && desc.empty()) continue;
                    text = title + (title.empty() || desc.empty() ? L"" : L". ") + desc;
                    break;
                }
                text += (text.empty() ? L"" : L". ") + v;
                Log("WIDGET " + w + " \"" + Utf8(text) + "\"");
                Speak(text, !saidTab);
            } else if (v != s.value) {
                s.value = v;
                if (!v.empty()) Speak(v);
            }
            return;
        }
    }
    if (handler.empty()) {
        s.handler = 0; s.selection.clear(); s.elemPath.clear();
        // No list: a prompt screen (press any key, message) owns Start or A. Say its text once.
        if (s.startKey == -2) {
            s.startKey = -1;
            int n = atoi(Var(view, "_root.inputs.InputsArray.length").c_str());
            for (int i = 0; i < n && i < 64; i++)
                if (Var(view, KeyEntry(i) + ".keyID") == "Start") { s.startKey = i; break; }
        }
        DWORD promptId = 0; std::wstring promptText;
        for (int key : { s.startKey, (int)KEY_A }) {
            if (key < 0 || !KeyEnabled(view, key)) continue;
            std::string t = KeyEntry(key) + ".targetMc";
            DWORD id = ObjectId(view, t);
            if (!id) continue;
            promptId = id;
            std::string found;
            promptText = ElementText(view, t, found);
            if (!promptText.empty()) break;
        }
        // Screens the PC version drives from the engine rather than through inputs (press any key).
        if (!promptId) {
            for (const char* clip : { "_root.startScreen_mc" }) {
                std::string c = clip;
                if (Var(view, c + "._visible") != "true" || atof(Var(view, c + "._alpha").c_str()) < 99) continue;
                if (atof(Var(view, c + "._txt_mc._alpha").c_str()) < 50) continue;
                std::string found;
                std::wstring t = ElementText(view, c, found);
                if (t.empty()) continue;
                promptId = ObjectId(view, c); promptText = t;
                break;
            }
        }
        if (promptId != s.prompt) {
            s.prompt = promptId;
            if (!promptText.empty()) { Log("PROMPT " + Hex((DWORD)view) + " " + Utf8(promptText)); Speak(promptText, !saidTab); }
        }
        return;
    }
    s.prompt = 0;
    DWORD id = ObjectId(view, handler);
    std::string sel = Var(view, handler + "._curSelection");
    if (id == s.handler && sel == s.selection) {
        // Same line: speak its value when it changes (left/right on an option).
        if (s.elemPath.empty()) return;
        std::wstring v = WidgetValue(view, s.elemPath);
        if (v != s.value) { s.value = v; if (!v.empty()) Speak(v); }
        return;
    }
    bool newList = id != s.handler;
    s.handler = id; s.selection = sel;

    std::string elementId = Var(view, handler + "._elementID");
    std::string container = Exists(view, handler + "._elementContainer") ? handler + "._elementContainer" : handler + "._targetMc";
    std::string elem = container + "." + elementId + sel;
    s.elemPath = elem;
    std::string found;
    std::wstring text = ElementText(view, elem, found);
    s.value = WidgetValue(view, elem);
    if (!s.value.empty() && text.find(s.value) == std::wstring::npos) text += L", " + s.value;
    std::string owner = handler.size() > 4 && handler.compare(handler.size() - 4, 4, ".sel") == 0
                            ? handler.substr(0, handler.size() - 4) : handler;
    {
        // Locked entries: buttons keep _isLocked; menus like Missions keep lockState in their content array.
        std::string lockState = Var(view, owner + "._menuContent." + sel + ".lockState");
        bool locked = Var(view, elem + "._isLocked") == "true" || lockState == "true" ||
                      (!lockState.empty() && lockState != "false" && lockState != "undefined" && lockState != "null" && atof(lockState.c_str()) != 0);
        if (locked) text += L", locked";
    }
    if (Var(view, owner + "._bIsEmpty") == "true") {
        // Empty lists (no saves, nothing in a journal tab) keep one ghost item; say the list's empty text.
        text = Field(view, owner + "._empty_mc.txt.text");
        if (text.empty()) text = Field(view, owner + "._empty_txt.text");
        if (text.empty()) text = L"Empty";
    }
    if (newList) {
        // A dialog or titled list says its message/title first (the message box keeps it in _txt_mc).
        bool done = false;
        for (const std::string& o : { owner, handler + "._targetMc" }) {
            for (const char* f : { "._txt_mc.txt.text", "._title_mc.txt.text", "._title_txt.text", "._title_mc.txt_mc.txt.text" }) {
                std::wstring h = Field(view, o + f);
                if (h.empty() || h == text) continue;
                Log("HEADING " + o + f + " \"" + Utf8(h) + "\"");
                wchar_t last = h.back();
                text = h + (last == L'.' || last == L'?' || last == L'!' || last == L':' ? L" " : L". ") + text;
                done = true;
                break;
            }
            if (done) break;
        }
    }
    Log("SELECT " + Hex((DWORD)view) + " " + handler + " id=" + Hex(id) + " sel=" + sel + " elem=" + elem + found +
        " value=\"" + Utf8(s.value) + "\"" + (newList ? " (new list)" : ""));
    if (text.empty()) text = Wide(elementId + sel);
    Speak(text, !saidTab);
    s.descOwner = owner; s.descFrames = 20;   // the description panel fills in during the next frames
}

// Description shown beside the selection (difficulty, option help, item details), said after the item.
static const char* DESCRIPTION_FIELDS[] = { "._description_mc.txt.text", "._desc_txt.text", "._desc_mc.txt.text",
                                            "._description_txt.text", "._details_mc._desc_txt.text" };
static void CheckDescription(void* view, ViewState& s) {
    if (s.descFrames <= 0) return;
    s.descFrames--;
    for (const std::string& o : { s.descOwner, s.descOwner + "._parent" }) {
        for (const char* f : DESCRIPTION_FIELDS) {
            std::wstring d = Field(view, o + f);
            if (d.empty()) continue;
            if (d != s.description) {
                s.description = d;
                Log("DESC " + o + f + " \"" + Utf8(d) + "\"");
                Speak(d, false);
            }
            s.descFrames = 0;
            return;
        }
    }
}

static bool SafeOnFrame(void* view) {
    __try { OnFrame(view); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static float __fastcall AdvanceHook(void* view, void*, float dt, unsigned catchUp) {
    float r = realAdvance(view, dt, catchUp);
    InterlockedIncrement(&advanceCalls);
    if (!SafeOnFrame(view)) Log("OnFrame faulted");
    return r;
}

static bool PatchSlot(DWORD vtable, DWORD index, void* hook, void** original) {
    DWORD* slot = (DWORD*)(vtable + index * 4), old;
    if (!VirtualProtect(slot, 4, PAGE_EXECUTE_READWRITE, &old)) return false;
    *original = (void*)*slot; *slot = (DWORD)hook;
    VirtualProtect(slot, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), slot, 4);
    return true;
}

// Finds a GFxMovieView among the engine's open movies. The list element may be the UGFxMoviePlayer
// (movie at +38, view at movie+34) or the FGFxMovie itself (view at +34), so both are tried.
static DWORD ViewFromEntry(DWORD e) {
    DWORD cands[] = { U32(U32(e + 0x38) + 0x34), U32(e + 0x34) };
    for (DWORD v : cands) {
        DWORD vt = U32(v);
        if (vt && InExe(vt) && InExe(U32(vt + VIEW_GETVARIABLE * 4)) && InExe(U32(vt + VIEW_INVOKE * 4))) return v;
    }
    return 0;
}

static DWORD WINAPI Watcher(void*) {
    Log("Watcher started");
    DWORD hookedVtable = 0, lastCount = (DWORD)-1;
    for (;;) {
        Sleep(hookedVtable ? 2000 : 250);
        DWORD engine = U32(G_GFX_ENGINE);
        if (!engine) continue;
        DWORD data = U32(engine + 0x10), count = U32(engine + 0x14);
        if (count != lastCount) {
            lastCount = count;
            Log("Engine " + Hex(engine) + " movies=" + std::to_string(count) + " advance calls=" + std::to_string(advanceCalls));
        }
        if (!hookedVtable) {
            for (DWORD i = 0; i < count && i < 32; i++) {
                DWORD v = ViewFromEntry(U32(data + i * 4));
                if (!v) continue;
                DWORD vt = U32(v);
                if (PatchSlot(vt, VIEW_ADVANCE, (void*)&AdvanceHook, (void**)&realAdvance)) {
                    hookedVtable = vt;
                    Log("Hooked view Advance in vtable " + Hex(vt) + " (was " + Hex((DWORD)realAdvance) + ")");
                }
                break;
            }
        }
    }
}

static void Start() {
    wchar_t path[MAX_PATH]; GetModuleFileNameW(self, path, MAX_PATH);
    dllDir = path; dllDir = dllDir.substr(0, dllDir.find_last_of(L'\\') + 1);
    dataDir = dllDir;
    RotateLogs();
    previousFilter = SetUnhandledExceptionFilter(CrashFilter);
    Log("Dishonored Access " VERSION " starting");
    HMODULE exe = GetModuleHandleW(nullptr);
    auto nt = (IMAGE_NT_HEADERS*)((BYTE*)exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew);
    exeLo = (DWORD)exe; exeHi = exeLo + nt->OptionalHeader.SizeOfImage;
    if (nt->FileHeader.TimeDateStamp != EXE_TIMESTAMP) {
        Log("Unknown Dishonored.exe (timestamp " + Hex(nt->FileHeader.TimeDateStamp) + "); menus will not be read");
        wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        CloseHandle(CreateThread(nullptr, 0, SpeechWorker, nullptr, 0, nullptr));
        Speak(L"Dishonored Access: this game version is not supported.");
        return;
    }
    wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    CloseHandle(CreateThread(nullptr, 0, SpeechWorker, nullptr, 0, nullptr));
    CloseHandle(CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr));
    gamePid = GetCurrentProcessId();
    CloseHandle(CreateThread(nullptr, 0, HotkeyWatcher, nullptr, 0, nullptr));
    StartWorld();
    Speak(L"Dishonored Access loaded");
}

// ---------- dinput8 proxy ----------
using DI8Create = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
extern "C" HRESULT WINAPI DirectInput8Create(HINSTANCE inst, DWORD ver, REFIID riid, LPVOID* out, LPUNKNOWN outer) {
    static DI8Create real = [] {
        wchar_t sys[MAX_PATH]; GetSystemDirectoryW(sys, MAX_PATH);
        HMODULE m = LoadLibraryW((std::wstring(sys) + L"\\dinput8.dll").c_str());
        return m ? (DI8Create)GetProcAddress(m, "DirectInput8Create") : nullptr;
    }();
    return real ? real(inst, ver, riid, out, outer) : E_FAIL;
}

BOOL WINAPI DllMain(HINSTANCE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        self = h; DisableThreadLibraryCalls(h);
        { HMODULE pinned = nullptr; GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCWSTR)&DllMain, &pinned); }
        Start();
    }
    return TRUE;
}
