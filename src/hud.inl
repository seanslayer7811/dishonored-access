// HUD speech: what the in-game HUD shows as text, read from the HUD movie (UI_HUD_SF) the same way the menus are read.
// Included by dhaccess.cpp after the menu reader's helpers (Field, Var, Exists, Speak, Log).
//
// Paths come from the HUD movie's ActionScript (research/as2dis.py on UI_HUD_SF):
//   interactions_window_mc  InteractionsWindow.SetInteractions(name, actions): _title_txt, _interactions_txt
//   interactions_txt_mc / gameMsg_mc  SetInteractions(msg) -> _txt_intMsg, SetGameMessage(msg) -> _txt_gameMsg
//   tutorialMsg_mc          SetTutorialMessage(msg) -> _txt
//   tutorialWindow_mc       SetTutorialWindow(text) -> _txt_mc.txt
//   crosshairInfosTxt_mc    SetText(msg) -> _txt
//   objectives_mc           SetObjectives(title, name, ...) -> _title_mc.txt_mc.txt, _nameLetters_mc.txt
//   targetNotification_mc   SetNotification(name, ...) -> _targetName
//   pickupLog_mc            AddLogItem(name, icon) -> _queuedItems[n].itemName

struct HudState {
    int isHud = -1;            // -1 unknown, 0 no, 1 yes
    DWORD checkedAt = 0;
    std::map<std::string, std::wstring> last;
    int pickupCount = -1;
};
static std::map<void*, HudState> huds;   // game thread only
// What the crosshair shows now ("Door, [F] Open"), and the short message under it ("Locked"), with when each was
// last seen; auto-walk uses them to open doors and pick up keys.
static std::wstring hudInteraction, hudIntMsg, hudCrosshair;    // crosshair: "Yard Walkway Key needed"
static DWORD hudInteractionAt, hudIntMsgAt, hudCrosshairAt;
static std::wstring hudHint; static DWORD hudHintAt;            // tutorial hint: "Press [C] to enter stealth mode"

static bool Visible(void* view, const std::string& clip) {
    std::string v = Var(view, clip + "._visible");
    return v.empty() || v == "true";   // a clip without the property counts as shown
}
static std::wstring FirstField(void* view, std::initializer_list<std::string> paths) {
    for (const std::string& p : paths) {
        std::wstring t = Field(view, p);
        if (!t.empty()) return t;
    }
    return std::wstring();
}
static std::wstring Join(const std::wstring& a, const std::wstring& b, const wchar_t* sep = L", ") {
    if (a.empty()) return b;
    if (b.empty() || b == a) return a;
    return a + sep + b;
}
// Says text when it changes. Empty text resets the slot so the same text is said again next time it shows.
static void HudSay(HudState& h, const char* slot, const std::wstring& text, bool interrupt) {
    std::wstring& last = h.last[slot];
    if (text == last) return;
    last = text;
    if (text.empty()) return;
    Log(std::string("HUD ") + slot + " \"" + Utf8(text) + "\"");
    Speak(text, interrupt);
}

static void HudFrame(void* view) {
    HudState& h = huds[view];
    DWORD now = GetTickCount();
    if (h.isHud < 0 || (h.isHud == 0 && now - h.checkedAt > 3000)) {
        h.checkedAt = now;
        h.isHud = Exists(view, "_root.interactions_window_mc") ? 1 : 0;
        if (h.isHud) Log("HUD movie found in view " + Hex((DWORD)view));
    }
    if (h.isHud != 1) return;

    // The object under the crosshair: its name and what can be done with it ("Door, Open").
    {
        std::string w = "_root.interactions_window_mc";
        std::wstring text;
        if (Visible(view, w) && Var(view, w + "._opened") != "false")
            text = Join(Field(view, w + "._title_txt.text"), Field(view, w + "._interactions_txt.text"));
        hudInteraction = text; hudInteractionAt = now;
        HudSay(h, "interaction", text, true);
    }
    // Short interaction messages under the crosshair ("Locked", "Requires a key").
    {
        std::wstring text;
        for (const char* clip : { "_root.interactions_txt_mc", "_root.gameMsg_mc" }) {
            std::string c = clip;
            if (!Visible(view, c) || Var(view, c + "._intMsgOpened") == "false") continue;
            text = Field(view, c + "._txt_intMsg.text");
            if (!text.empty()) break;
        }
        if (!text.empty()) { hudIntMsg = text; hudIntMsgAt = now; }
        HudSay(h, "intmsg", text, false);
    }
    // Game messages ("Saving", "You need more mana").
    HudSay(h, "gamemsg", FirstField(view, { "_root.gameMsg_mc._txt_gameMsg.text", "_root.interactions_txt_mc._txt_gameMsg.text" }), false);
    // Tutorial hints and the tutorial window.
    {
        std::wstring hint = Var(view, "_root.tutorialMsg_mc._opened") == "true" ? Field(view, "_root.tutorialMsg_mc._txt.text") : L"";
        if (!hint.empty()) { hudHint = hint; hudHintAt = now; }
        HudSay(h, "tutomsg", hint, false);
    }
    HudSay(h, "tutowin", Var(view, "_root.tutorialWindow_mc._opened") == "true" ? Field(view, "_root.tutorialWindow_mc._txt_mc.txt.text") : L"", false);
    // Text by the crosshair.
    {
        std::wstring text = Visible(view, "_root.crosshairInfosTxt_mc") ? Field(view, "_root.crosshairInfosTxt_mc._txt.text") : L"";
        if (!text.empty()) { hudCrosshair = text; hudCrosshairAt = now; }
        HudSay(h, "crosshair", text, false);
    }
    // Objective popups ("OBJECTIVE UPDATED, Eliminate High Overseer Campbell").
    {
        std::string c = "_root.objectives_mc";
        std::wstring text;
        if (Visible(view, c) && Var(view, c + "._opened") != "false")
            text = Join(Field(view, c + "._title_mc.txt_mc.txt.text"), Field(view, c + "._nameLetters_mc.txt.text"));
        HudSay(h, "objective", text, false);
    }
    // Target notifications (an assassination target dealt with).
    {
        std::string c = "_root.targetNotification_mc";
        std::wstring text;
        if (Var(view, c + "._opened") == "true") {
            std::wstring name = Field(view, c + "._targetName");
            text = Join(FirstField(view, { c + "._title_mc.txt_mc.txt.text", c + "._title_mc.txt.text", c + "._notification_mc.txt.text" }), name);
        }
        HudSay(h, "target", text, false);
    }
    // Pickups ("Whale oil", "Coins 20").
    {
        std::string q = "_root.pickupLog_mc._queuedItems";
        std::string ns = Var(view, q + ".length");
        int n = ns.empty() || ns == "undefined" ? -1 : atoi(ns.c_str());
        if (n >= 0 && h.pickupCount >= 0 && n > h.pickupCount) {
            for (int i = h.pickupCount; i < n; i++) {
                std::wstring item = Field(view, q + "." + std::to_string(i) + ".itemName");
                if (item.empty()) continue;
                Log("HUD pickup \"" + Utf8(item) + "\"");
                Speak(item, false);
            }
        }
        h.pickupCount = n;
    }
}
