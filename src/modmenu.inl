// The mod menu: F6 (or L3 + R3 on a controller) opens and closes it. Up and Down pick a setting, Left and Right change it. Settings are saved
// to dhaccess.ini at once. Included by world.inl after the sound code.
//
// F6 and the arrow keys are free in Dishonored's default bindings (the arrows only drive the debug menu, which the
// retail game does not have).
enum { MI_BEACON, MI_EFFECTS, MI_NVDA_VOL, MI_NVDA_RATE, MI_VOICE_VOL, MI_VOICE_RATE, MI_PICKUPS, MI_COUNT };
enum { MK_TOGGLE, MK_UP, MK_DOWN, MK_LEFT, MK_RIGHT, MK_COUNT };
static const int MENU_VK[MK_COUNT] = { VK_F6, VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT };
static volatile LONG menuKey[MK_COUNT];
static bool menuOpen;
static int menuItem;

// ---------- controller ----------
// The menu also works with an Xbox controller: click both sticks together (L3 + R3) to open or close it, the D-pad
// moves and changes settings, and B closes it. While the menu is open the game gets no controller input, so the
// D-pad does not also pick powers. The game reads the pad through XInputGetState (xinput1_3.dll, ordinal 2); its
// import slot is pointed at XInputHook, which passes the pad through unless the menu is open or both sticks are
// clicked.
enum : WORD { PAD_UP = 0x0001, PAD_DOWN = 0x0002, PAD_LEFT = 0x0004, PAD_RIGHT = 0x0008, PAD_L3 = 0x0040, PAD_R3 = 0x0080, PAD_B = 0x2000 };
struct PadState { DWORD packet; WORD buttons; BYTE lt, rt; SHORT lx, ly, rx, ry; };
using XGetStateFn = DWORD(WINAPI*)(DWORD user, PadState* s);
static XGetStateFn realXGetState;
static const DWORD IAT_XINPUT_GETSTATE = 0x00F946C4;   // Dishonored.exe import slot for XINPUT1_3 ordinal 2
static DWORD WINAPI XInputHook(DWORD user, PadState* s) {
    DWORD r = realXGetState(user, s);
    if (r == 0 && s) {
        bool both = (s->buttons & (PAD_L3 | PAD_R3)) == (PAD_L3 | PAD_R3);
        if (menuOpen) { DWORD p = s->packet; memset(s, 0, sizeof(*s)); s->packet = p; }
        else if (both) s->buttons &= ~(PAD_L3 | PAD_R3);
    }
    return r;
}
static void HookXInput() {
    HMODULE x = GetModuleHandleW(L"xinput1_3.dll");
    if (!x) x = LoadLibraryW(L"xinput1_3.dll");
    XGetStateFn real = x ? (XGetStateFn)GetProcAddress(x, (LPCSTR)2) : nullptr;
    if (!real) { Log("XInput not found; the mod menu works from the keyboard only"); return; }
    DWORD* slot = (DWORD*)IAT_XINPUT_GETSTATE, cur = U32((DWORD)slot);
    if (cur == (DWORD)&XInputHook) return;
    if (cur != (DWORD)real) { Log("XInput import slot holds " + Hex(cur) + ", not hooking it"); realXGetState = real; return; }
    realXGetState = real;
    DWORD old;
    if (VirtualProtect(slot, 4, PAGE_READWRITE, &old)) { *slot = (DWORD)&XInputHook; VirtualProtect(slot, 4, old, &old); Log("XInput hooked"); }
}
static WORD PadButtons() {
    PadState s = {};
    for (DWORD u = 0; realXGetState && u < 4; u++) if (realXGetState(u, &s) == 0) return s.buttons;
    return 0;
}

static DWORD WINAPI MenuKeyWatcher(void*) {
    bool down[MK_COUNT] = {};
    DWORD repeatAt[MK_COUNT] = {};
    HookXInput();
    for (;;) {
        Sleep(15);
        bool front = GameInFront();
        WORD pad = front ? PadButtons() : 0;
        bool padNow[MK_COUNT] = {
            (pad & (PAD_L3 | PAD_R3)) == (PAD_L3 | PAD_R3) || (menuOpen && (pad & PAD_B)),
            (pad & PAD_UP) != 0, (pad & PAD_DOWN) != 0, (pad & PAD_LEFT) != 0, (pad & PAD_RIGHT) != 0 };
        for (int i = 0; i < MK_COUNT; i++) {
            bool now = padNow[i] || (front && (GetAsyncKeyState(MENU_VK[i]) & 0x8000));
            DWORD t = GetTickCount();
            if (now && !down[i]) { InterlockedExchange(&menuKey[i], 1); repeatAt[i] = t + 450; }
            else if (now && i >= MK_LEFT && t >= repeatAt[i]) { InterlockedExchange(&menuKey[i], 1); repeatAt[i] = t + 120; }   // held Left/Right repeats
            down[i] = now;
        }
    }
}static bool TakeMenuKey(int k) { return InterlockedExchange(&menuKey[k], 0) != 0; }

static void ApplyVoice() {
    InterlockedExchange(&nvdaVolume, settings.nvdaVol);
    InterlockedExchange(&nvdaRate, settings.nvdaRate);
    InterlockedExchange(&voiceVolume, settings.voiceVol);
    InterlockedExchange(&voiceRate, settings.voiceRate);
}
static std::wstring MenuValue(int item) {
    switch (item) {
    case MI_BEACON: return std::to_wstring(settings.beaconVol) + L" percent";
    case MI_EFFECTS: return std::to_wstring(settings.effectsVol) + L" percent";
    case MI_NVDA_VOL: return std::to_wstring(settings.nvdaVol) + L" percent";
    case MI_NVDA_RATE: return std::to_wstring(settings.nvdaRate) + L" percent";
    case MI_VOICE_VOL: return std::to_wstring(settings.voiceVol) + L" percent";
    case MI_VOICE_RATE: return std::to_wstring(settings.voiceRate);
    case MI_PICKUPS: return settings.pickupNotes ? L"on" : L"off";
    }
    return std::wstring();
}
static std::wstring MenuLine(int item) {
    static const wchar_t* names[MI_COUNT] = { L"Beacon volume", L"Sound effects volume", L"NVDA volume", L"NVDA speed", L"Windows voice volume",
                                              L"Windows voice speed", L"Nearby pickup announcements" };
    std::wstring kind = item == MI_PICKUPS ? L"toggle" : L"slider";
    return std::wstring(names[item]) + L", " + MenuValue(item) + L", " + kind + L", " + std::to_wstring(item + 1) +
           L" of " + std::to_wstring(MI_COUNT);
}
static void MenuAdjust(int dir) {
    auto step = [&](int& v, int lo, int hi, int by) { v = (std::max)(lo, (std::min)(hi, v + dir * by)); };
    switch (menuItem) {
    case MI_BEACON: step(settings.beaconVol, 0, 100, 10); break;
    case MI_EFFECTS: step(settings.effectsVol, 0, 100, 10); break;
    case MI_NVDA_VOL: step(settings.nvdaVol, 10, 100, 10); break;
    case MI_NVDA_RATE: step(settings.nvdaRate, 50, 200, 10); break;
    case MI_VOICE_VOL: step(settings.voiceVol, 0, 100, 10); break;
    case MI_VOICE_RATE: step(settings.voiceRate, -10, 10, 1); break;
    case MI_PICKUPS: settings.pickupNotes = !settings.pickupNotes; break;
    }
    SaveSettings();
    ApplyVoice();
    // Let the change be heard: the beacon slider plays a ping at the new volume, the others the adjust sound.
    if (menuItem == MI_BEACON) { std::lock_guard<std::mutex> g(audioLock); sfxQueue.push_back(-SFX_PING); }
    else PlaySfx(SFX_ADJUST);
    Speak(MenuValue(menuItem));
}
// Runs on the game thread each world tick. True while the menu is open.
static bool MenuFrame() {
    if (TakeMenuKey(MK_TOGGLE)) {
        menuOpen = !menuOpen;
        for (int k = 1; k < MK_COUNT; k++) TakeMenuKey(k);
        PlaySfx(menuOpen ? SFX_OPEN : SFX_CLOSE);
        if (menuOpen) Speak(L"Dishonored Access menu. " + MenuLine(menuItem));
        else Speak(L"Menu closed");
        Log(menuOpen ? "Mod menu opened" : "Mod menu closed");
    }
    if (!menuOpen) { for (int k = 1; k < MK_COUNT; k++) TakeMenuKey(k); return false; }
    if (!GameInFront()) return true;
    if (TakeMenuKey(MK_UP)) { menuItem = (menuItem + MI_COUNT - 1) % MI_COUNT; PlaySfx(SFX_ADJUST); Speak(MenuLine(menuItem)); }
    if (TakeMenuKey(MK_DOWN)) { menuItem = (menuItem + 1) % MI_COUNT; PlaySfx(SFX_ADJUST); Speak(MenuLine(menuItem)); }
    if (TakeMenuKey(MK_LEFT)) MenuAdjust(-1);
    if (TakeMenuKey(MK_RIGHT)) MenuAdjust(1);
    return true;
}
