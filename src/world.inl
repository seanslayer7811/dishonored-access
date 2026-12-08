// World reading: where the player is, nearby objects and people, objective targets, and audio beacons toward them.
// Included by dhaccess.cpp. Runs on the game thread from the movie Advance hook (WorldFrame), like the menu reader.
//
// The game's Unreal objects are found through its global object and name tables, and every field is looked up by
// name through the class reflection data, so only the table addresses and the core layout below are tied to the
// exe build (timestamp 620EAE07). They were read from the running game at the main menu:
//   GNames   01435674  TArray<FNameEntry*>, name text (ANSI) at +10
//   GObjects 01423630  TArray<UObject*>
//   UObject  +04 index, +24 Outer, +28 Name (FName index), +30 Class
//   UField   +38 Next;  UStruct +44 SuperField, +48 Children
//   UProperty +40 ElementSize, +5C Offset, +6C Struct / PropertyClass / Inner / bool mask
// Unreal units are centimetres (the player's collision cylinder is 175 tall).
#include <cmath>
#include <functional>
#include <memory>
#include <mmsystem.h>
#include <unordered_map>
#pragma comment(lib, "winmm.lib")

static const DWORD G_NAMES = 0x01435674, G_OBJECTS = 0x01423630;
enum : DWORD { OBJ_OUTER = 0x24, OBJ_NAME = 0x28, OBJ_CLASS = 0x30, FIELD_NEXT = 0x38, STRUCT_SUPER = 0x44,
               STRUCT_CHILDREN = 0x48, PROP_ELEMSIZE = 0x40, PROP_OFFSET = 0x5C, PROP_INNER = 0x6C, NAMEENTRY_TEXT = 0x10 };

// ---------- names, classes, properties ----------
static std::unordered_map<DWORD, std::string> nameCache;
static const std::string& NameOf(DWORD idx) {
    auto it = nameCache.find(idx);
    if (it != nameCache.end()) return it->second;
    std::string s;
    DWORD data = U32(G_NAMES), n = U32(G_NAMES + 4);
    if (idx < n) {
        DWORD e = U32(data + idx * 4);
        char b[17];
        for (DWORD at = e + NAMEENTRY_TEXT; e && s.size() < 128; at += 16) {
            if (!Rd(at, b, 16)) break;
            b[16] = 0; size_t l = strlen(b); s.append(b, l);
            if (l < 16) break;
        }
    }
    return nameCache[idx] = s;
}
static const std::string& ObjName(DWORD o) { static const std::string none; return o ? NameOf(U32(o + OBJ_NAME)) : none; }
static DWORD ClassOf(DWORD o) { return U32(o + OBJ_CLASS); }
static DWORD ObjCount() { return U32(G_OBJECTS + 4); }
static DWORD ObjAt(DWORD i) { return U32(U32(G_OBJECTS) + i * 4); }
static bool IsA(DWORD o, DWORD cls) {
    if (!o || !cls) return false;
    for (DWORD c = ClassOf(o), n = 0; c && n < 64; c = U32(c + STRUCT_SUPER), n++) if (c == cls) return true;
    return false;
}

static std::map<std::string, DWORD> classCache;
static DWORD classClass;    // Core.Class
// Finds a script class by name (classes stay loaded, so the answer is kept).
static DWORD FindClass(const std::string& name) {
    auto it = classCache.find(name);
    if (it != classCache.end() && it->second) return it->second;
    if (!classClass) {
        for (DWORD i = 0, n = ObjCount(); i < n && i < 4096; i++) {
            DWORD o = ObjAt(i);
            if (o && ObjName(o) == "Object" && ObjName(ClassOf(o)) == "Class") { classClass = ClassOf(o); break; }
        }
        if (!classClass) return 0;
    }
    DWORD found = 0;
    for (DWORD i = 0, n = ObjCount(); i < n; i++) {
        DWORD o = ObjAt(i);
        if (o && ClassOf(o) == classClass && ObjName(o) == name) { found = o; break; }
    }
    classCache[name] = found;
    if (!found) Log("Class not found: " + name);
    return found;
}

struct Prop { DWORD off = 0, inner = 0, size = 0; bool ok = false; };
static std::map<std::pair<DWORD, std::string>, Prop> propCache;
static Prop FindProp(DWORD cls, const std::string& name) {
    auto key = std::make_pair(cls, name);
    auto it = propCache.find(key);
    if (it != propCache.end()) return it->second;
    Prop p;
    for (DWORD c = cls, depth = 0; c && !p.ok && depth < 64; c = U32(c + STRUCT_SUPER), depth++) {
        for (DWORD f = U32(c + STRUCT_CHILDREN), k = 0; f && k < 4096; f = U32(f + FIELD_NEXT), k++) {
            if (ObjName(f) != name) continue;
            const std::string& kind = ObjName(ClassOf(f));
            if (kind.size() < 8 || kind.compare(kind.size() - 8, 8, "Property") != 0) continue;
            p.off = U32(f + PROP_OFFSET); p.inner = U32(f + PROP_INNER); p.size = U32(f + PROP_ELEMSIZE); p.ok = true;
            break;
        }
    }
    propCache[key] = p;
    return p;
}
static Prop PropOf(DWORD obj, const char* name) { return FindProp(ClassOf(obj), name); }
static DWORD ObjField(DWORD obj, const char* name) { Prop p = PropOf(obj, name); return p.ok ? U32(obj + p.off) : 0; }
static bool BoolField(DWORD obj, const char* name) { Prop p = PropOf(obj, name); return p.ok && (U32(obj + p.off) & p.inner); }
static int IntField(DWORD obj, const char* name) { Prop p = PropOf(obj, name); return p.ok ? (int)U32(obj + p.off) : 0; }
static BYTE ByteField(DWORD obj, const char* name) { Prop p = PropOf(obj, name); BYTE b = 0; if (p.ok) Rd(obj + p.off, &b, 1); return b; }
static std::wstring FString(DWORD at) {
    DWORD data = U32(at), n = U32(at + 4);
    if (!data || n < 2 || n > 1024) return std::wstring();
    std::wstring s(n, L'\0');
    if (!Rd(data, &s[0], n * 2)) return std::wstring();
    s.resize(wcsnlen(s.c_str(), n));
    return s;
}
static std::wstring StrField(DWORD obj, const char* name) { Prop p = PropOf(obj, name); return p.ok ? FString(obj + p.off) : std::wstring(); }

struct Vec { float x = 0, y = 0, z = 0; };
static Vec VecAt(DWORD at) { Vec v; Rd(at, &v, 12); return v; }
static float Dist2D(const Vec& a, const Vec& b) { return sqrtf((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y)); }
static float Dist3D(const Vec& a, const Vec& b) { float d = Dist2D(a, b); return sqrtf(d * d + (a.z - b.z) * (a.z - b.z)); }

#include "nav.inl"     // walkable paths on the navigation mesh

// ---------- the player ----------
struct Player {
    DWORD pc = 0, pawn = 0, world = 0;
    DWORD ownPawn = 0;      // Corvo's own body; pawn differs while possessing a rat, fish or person
    Vec pos; int yaw = 0;
    bool ok = false, paused = false;
    bool jumped = false;    // possession started or ended, or a blink or fall moved the player far at once
};
static Player player;
static DWORD cLevel, cActor, cPawn, cPC, cPickup, cPylon, pylonMeshOff;
static DWORD actorLocation;                // Actor.Location offset

static bool InLevel(DWORD o) { DWORD outer = U32(o + OBJ_OUTER); return outer && ClassOf(outer) == cLevel; }
static bool Alive(DWORD o, DWORD cls) {
    DWORD i = U32(o + 4);
    return i < ObjCount() && ObjAt(i) == o && IsA(o, cls);
}
static bool LoadClasses() {
    if (cActor) return true;
    cLevel = FindClass("Level"); cPawn = FindClass("Pawn"); cPC = FindClass("DishonoredPlayerController");
    cPickup = FindClass("DisPickup_Base");
    cPylon = FindClass("Pylon");
    if (cPylon) { Prop m = FindProp(cPylon, "NavMeshPtr"); pylonMeshOff = m.ok ? m.off : 0; }
    DWORD a = FindClass("Actor");
    if (!cLevel || !cPawn || !cPC || !a) return false;
    Prop loc = FindProp(a, "Location");
    if (!loc.ok) return false;
    actorLocation = loc.off;
    cActor = a;
    Log("World classes found: Actor.Location at " + Hex(actorLocation));
    return true;
}
static Vec ActorPos(DWORD a) { return VecAt(a + actorLocation); }

static DWORD lastPlayerSearch;
static void UpdatePlayer() {
    if (player.pc && !(Alive(player.pc, cPC) && InLevel(player.pc))) player.pc = 0;
    if (!player.pc && GetTickCount() - lastPlayerSearch > 1000) {
        lastPlayerSearch = GetTickCount();
        for (DWORD i = 0, n = ObjCount(); i < n; i++) {
            DWORD o = ObjAt(i);
            if (o && IsA(o, cPC) && InLevel(o) && ObjField(o, "Pawn")) { player.pc = o; player.ownPawn = 0; Log("Player controller " + Hex(o)); break; }
        }
    }
    player.ok = false;
    if (!player.pc) return;
    DWORD lastPawn = player.pawn;
    Vec lastPos = player.pos;
    player.pawn = ObjField(player.pc, "Pawn");
    if (!player.pawn) return;
    player.world = ObjField(player.pc, "WorldInfo");
    player.paused = player.world && ObjField(player.world, "Pauser") != 0;
    player.pos = ActorPos(player.pawn);
    if (!player.ownPawn || !Alive(player.ownPawn, cPawn)) player.ownPawn = player.pawn;
    if (player.pawn != lastPawn) {
        Log("Player pawn " + Hex(player.pawn) + " " + ObjName(ClassOf(player.pawn)) + (player.pawn != player.ownPawn ? " (possessing)" : ""));
        player.jumped = true;
    } else if (Dist3D(player.pos, lastPos) > 500) {
        Log("Player moved " + std::to_string((int)(Dist3D(player.pos, lastPos) / 100)) + " m at once");
        player.jumped = true;
    }
    Prop rot = PropOf(player.pc, "Rotation");
    if (rot.ok) player.yaw = (int)U32(player.pc + rot.off + 4);   // Rotator: Pitch, Yaw, Roll
    player.ok = true;
}

// ---------- directions ----------
static const float PI = 3.14159265f;
// Angle of a point relative to where the player faces: 0 ahead, positive to the right (Unreal's Y axis is right).
static float RelAngle(const Vec& to) {
    float a = atan2f(to.y - player.pos.y, to.x - player.pos.x) - player.yaw * (2 * PI / 65536.0f);
    while (a > PI) a -= 2 * PI;
    while (a < -PI) a += 2 * PI;
    return a;
}
static std::wstring Meters(float cm) {
    int m = (int)floorf(cm / 100.0f + 0.5f);
    return m == 1 ? L"1 meter" : std::to_wstring(m) + L" meters";
}
// "12 meters, 2 o'clock, 3 meters up"
static std::wstring Where(const Vec& to) {
    int clock = (int)floorf(RelAngle(to) / (PI / 6) + 0.5f);
    if (clock <= 0) clock += 12;
    std::wstring s = Meters(Dist2D(player.pos, to)) + L", " + std::to_wstring(clock) + L" o'clock";
    float dz = to.z - player.pos.z;
    if (fabsf(dz) >= 250) s += L", " + Meters(fabsf(dz)) + (dz > 0 ? L" up" : L" down");
    return s;
}

// ---------- names of interactable things ----------
// Interactable actors keep a "tweaks" object (their tuning archetype); the tweaks, or the interactable tweaks it
// points to (DisTweaks_InteractableInterface), hold the localized name the HUD shows ("Door", "Elixir").
struct ClassInfo { bool actor = false, pawn = false, pickup = false, pylon = false; std::vector<DWORD> tweakOffs; DWORD nameOff = 0; };
static std::unordered_map<DWORD, ClassInfo> classInfo;
static const ClassInfo& InfoOf(DWORD cls) {
    auto it = classInfo.find(cls);
    if (it != classInfo.end()) return it->second;
    ClassInfo ci;
    for (DWORD c = cls, depth = 0; c && depth < 64; c = U32(c + STRUCT_SUPER), depth++) {
        if (c == cActor) ci.actor = true;
        if (c == cPawn) ci.pawn = true;
        if (c == cPickup) ci.pickup = true;
        if (c == cPylon) ci.pylon = true;
    }
    if (ci.actor) {
        for (DWORD c = cls, depth = 0; c && depth < 64; c = U32(c + STRUCT_SUPER), depth++) {
            for (DWORD f = U32(c + STRUCT_CHILDREN), k = 0; f && k < 4096; f = U32(f + FIELD_NEXT), k++) {
                const std::string& kind = ObjName(ClassOf(f));
                const std::string& n = ObjName(f);
                if (kind == "ObjectProperty" && n.find("Tweaks") != std::string::npos) ci.tweakOffs.push_back(U32(f + PROP_OFFSET));
                else if (kind == "StrProperty" && (n == "m_Name" || n == "m_InteractableNameOverride") && !ci.nameOff) ci.nameOff = U32(f + PROP_OFFSET);
            }
        }
    }
    return classInfo[cls] = ci;
}
static std::unordered_map<DWORD, std::wstring> tweakNames;
static std::wstring TweakName(DWORD t, int depth = 0) {
    if (!t || depth > 3) return std::wstring();
    auto it = tweakNames.find(t);
    if (it != tweakNames.end()) return it->second;
    std::wstring n = StrField(t, "m_Name");
    if (n.empty()) n = TweakName(ObjField(t, "m_pInteractableTweaks"), depth + 1);
    return tweakNames[t] = n;
}
// Some names are only a text token for an icon (coins are "`i"): drop the tokens.
static std::wstring NoTokens(const std::wstring& s) {
    std::wstring o;
    for (size_t i = 0; i < s.size(); i++) { if (s[i] == L'`') { i++; continue; } o += s[i]; }
    return Clean(o);
}
// NPCs have no display name; their faction or pawn archetype says what they are ("Faction_Guard_Default").
static std::wstring PersonLabel(DWORD pawn) {
    static const struct { const char* key; const wchar_t* label; } kinds[] = {
        { "WolfHound", L"Wolfhound" }, { "Tallboy", L"Tallboy" }, { "Weeper", L"Weeper" }, { "Guard", L"Guard" },
        { "Overseer", L"Overseer" }, { "Assassin", L"Assassin" }, { "Slackjaw", L"Thug" }, { "SlackJaw", L"Thug" },
        { "Thug", L"Thug" }, { "Witch", L"Witch" }, { "Civilian", L"Civilian" }, { "Sokolov", L"Sokolov" },
        { "Conspiracy", L"Loyalist" },
    };
    for (const char* field : { "m_pPawnTweaks", "m_pCurFactionTweak" }) {
        const std::string& n = ObjName(ObjField(pawn, field));
        for (auto& k : kinds) if (n.find(k.key) != std::string::npos) return k.label;
    }
    return L"Person";
}
static std::wstring ActorName(DWORD a, const ClassInfo& ci) {
    std::wstring n;
    if (ci.nameOff) n = NoTokens(FString(a + ci.nameOff));
    for (DWORD off : ci.tweakOffs) {
        if (!n.empty()) break;
        std::wstring raw = TweakName(U32(a + off));
        n = NoTokens(raw);
        if (n.empty() && !raw.empty()) n = L"Valuables";
    }
    if (n.empty() && ci.pawn) n = PersonLabel(a);
    return n;
}

// ---------- scanning the level ----------
struct Thing { DWORD obj; std::wstring name; bool pawn, pickup; };
static std::vector<Thing> things, scanning;       // finished scan, scan in progress
static DWORD scanIndex;
static DWORD bHiddenOff, bHiddenMask, bDeleteOff, bDeleteMask;
static bool Gone(DWORD a) {
    return (bHiddenMask && (U32(a + bHiddenOff) & bHiddenMask)) || (bDeleteMask && (U32(a + bDeleteOff) & bDeleteMask));
}
// Walks the object table a slice per frame so a big level never stalls a frame.
static void ScanStep() {
    if (!bHiddenMask) {
        Prop h = FindProp(cActor, "bHidden"), d = FindProp(cActor, "bDeleteMe");
        bHiddenOff = h.off; bHiddenMask = h.inner; bDeleteOff = d.off; bDeleteMask = d.inner;
    }
    DWORD n = ObjCount();
    for (int k = 0; k < 20000 && scanIndex < n; k++, scanIndex++) {
        DWORD o = ObjAt(scanIndex);
        if (!o) continue;
        const ClassInfo& ci = InfoOf(ClassOf(o));
        if (ci.pylon && pylonMeshOff && InLevel(o)) { NavSeen(U32(o + pylonMeshOff)); continue; }
        if (!ci.actor || (!ci.pawn && ci.tweakOffs.empty() && !ci.nameOff)) continue;
        if (o == player.pawn || !InLevel(o)) continue;
        std::wstring name = ActorName(o, ci);
        if (name.empty() && !ci.pawn) continue;
        scanning.push_back({ o, name, ci.pawn, ci.pickup });
    }
    if (scanIndex >= n) {
        things.swap(scanning); scanning.clear(); scanIndex = 0;
        NavScanDone();
    }
}
static bool Usable(const Thing& t) {
    if (!Alive(t.obj, cActor) || Gone(t.obj)) return false;
    if (t.obj == player.pawn || t.obj == player.ownPawn) return false;      // the body you are in, or left behind
    if (ObjField(t.obj, "Base") == player.pawn || ObjField(t.obj, "Owner") == player.pawn) return false;   // carried by the player
    if (t.pawn && IntField(t.obj, "Health") <= 0) return false;
    return true;
}

static void SayNearby(bool people) {
    struct Hit { float d; const Thing* t; };
    std::vector<Hit> hits;
    float range = people ? 3000.0f : 1500.0f;
    for (const Thing& t : things) {
        if (t.pawn != people || !Usable(t)) continue;
        float d = Dist3D(player.pos, ActorPos(t.obj));
        if (d <= range) hits.push_back({ d, &t });
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.d < b.d; });
    std::wstring text;
    std::set<std::wstring> said;
    int count = 0;
    for (const Hit& h : hits) {
        std::wstring item = h.t->name + L", " + Where(ActorPos(h.t->obj));
        if (said.count(item)) continue;
        said.insert(item);
        text += (text.empty() ? L"" : L". ") + item;
        if (++count >= 8) break;
    }
    if (text.empty()) text = people ? L"Nobody within 30 meters" : L"Nothing within 15 meters";
    Speak(text);
}

// Pickups are said once as the player comes within 3 meters of them.
static std::unordered_map<DWORD, DWORD> announced;   // object -> time it was said
static void AnnounceClose() {
    DWORD now = GetTickCount();
    for (const Thing& t : things) {
        if (!t.pickup || t.name.empty()) continue;
        Vec at = ActorPos(t.obj);
        float d = Dist3D(player.pos, at);
        if (d > 300) {
            auto it = announced.find(t.obj);
            if (it != announced.end() && d > 600 && now - it->second > 5000) announced.erase(it);
            continue;
        }
        if (announced.count(t.obj) || !Usable(t)) continue;
        announced[t.obj] = now;
        Speak(t.name + L" nearby, " + Where(at), false);
    }
}

// ---------- objectives ----------
struct Target { DWORD actor; std::wstring task; };
static std::vector<Target> targets;
static DWORD selectedTarget;     // quest target actor
static void UpdateTargets() {
    targets.clear();
    DWORD comp = ObjField(player.pc, "m_pObjectivesComponent");
    if (!comp) return;
    Prop objs = PropOf(comp, "m_Objectives");
    if (!objs.ok) return;
    DWORD od = U32(comp + objs.off), on = U32(comp + objs.off + 4);
    for (DWORD i = 0; i < on && i < 64; i++) {
        DWORD ob = U32(od + i * 4);
        if (!ob || ByteField(ob, "m_ObjectiveState") != 0 || BoolField(ob, "m_bIsHidden")) continue;   // DOS_Active
        Prop tasks = PropOf(ob, "m_Tasks");
        if (!tasks.ok) continue;
        DWORD td = U32(ob + tasks.off), tn = U32(ob + tasks.off + 4);
        for (DWORD j = 0; j < tn && j < 64; j++) {
            DWORD task = U32(td + j * 4);
            if (!task || ByteField(task, "m_TaskState") != 1 || BoolField(task, "m_bHidden")) continue;   // DTS_Active
            std::wstring desc = Clean(StrField(task, "m_Description"));
            if (desc.empty()) desc = Clean(StrField(ob, "m_Description"));
            Prop tg = PropOf(task, "m_Targets");
            if (!tg.ok) continue;
            DWORD elem = tg.inner ? U32(tg.inner + PROP_ELEMSIZE) : 0x24;
            DWORD gd = U32(task + tg.off), gn = U32(task + tg.off + 4);
            for (DWORD k = 0; k < gn && k < 32; k++) {
                DWORD a = U32(gd + k * elem);              // DisTaskTarget.m_pActor is first
                if (a && Alive(a, cActor)) targets.push_back({ a, desc });
            }
        }
    }
}
static const Target* QuestTarget() {
    for (const Target& t : targets) if (t.actor == selectedTarget) return &t;
    return nullptr;
}

// ---------- categories and the selected target ----------
// Shift+Page Up/Down picks a category, Page Up/Down a thing in it (closest first). The selection is what the
// beacons and auto-walk lead to; with nothing selected they lead to the quest target.
enum { CAT_QUEST, CAT_ITEMS, CAT_OBJECTS, CAT_ENEMIES, CAT_PEOPLE, CAT_COUNT };
static const wchar_t* CAT_NAME[CAT_COUNT] = { L"Quest", L"Items", L"Objects", L"Enemies", L"People" };
struct Entry { DWORD actor; std::wstring name; };
static int category = CAT_QUEST, entryIndex = -1;
static std::vector<Entry> entries;
static DWORD entriesAt;
static DWORD goalActor;          // 0: follow the quest target
static std::wstring goalName;

static bool Friendly(const std::wstring& label) {
    return label == L"Civilian" || label == L"Person" || label == L"Loyalist" || label == L"Sokolov";
}
static int CategoryOf(const Thing& t) {
    if (t.pawn) return Friendly(t.name) ? CAT_PEOPLE : CAT_ENEMIES;
    return t.pickup ? CAT_ITEMS : CAT_OBJECTS;
}
static void BuildEntries() {
    struct Hit { float d; Entry e; };
    std::vector<Hit> hits;
    if (category == CAT_QUEST) {
        for (const Target& t : targets) hits.push_back({ Dist3D(player.pos, ActorPos(t.actor)), { t.actor, t.task } });
    } else {
        for (const Thing& t : things) {
            if (CategoryOf(t) != category || !Usable(t)) continue;
            float d = Dist3D(player.pos, ActorPos(t.obj));
            if (d <= 8000) hits.push_back({ d, { t.obj, t.name } });
        }
    }
    std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.d < b.d; });
    entries.clear();
    for (const Hit& h : hits) { entries.push_back(h.e); if (entries.size() >= 40) break; }
    entriesAt = GetTickCount();
}
static std::wstring EntryText(const Entry& e) { return e.name + L", " + Where(ActorPos(e.actor)); }
static void ChangeCategory(int step) {
    category = (category + step + CAT_COUNT) % CAT_COUNT;
    BuildEntries();
    entryIndex = entries.empty() ? -1 : 0;
    std::wstring text = std::wstring(CAT_NAME[category]) + L", " + std::to_wstring(entries.size());
    if (entryIndex >= 0) {
        goalActor = entries[0].actor; goalName = entries[0].name;
        text += L". " + EntryText(entries[0]);
    } else text += L". Nothing found";
    Speak(text);
}
static void ChangeEntry(int step) {
    if (entries.empty() || GetTickCount() - entriesAt > 15000) { BuildEntries(); entryIndex = -1; }
    if (entries.empty()) { Speak(std::wstring(CAT_NAME[category]) + L": nothing found"); return; }
    entryIndex = entryIndex < 0 ? 0 : (entryIndex + step + (int)entries.size()) % (int)entries.size();
    const Entry& e = entries[entryIndex];
    goalActor = e.actor; goalName = e.name;
    Speak(EntryText(e) + L", " + std::to_wstring(entryIndex + 1) + L" of " + std::to_wstring(entries.size()));
}
// The actor everything leads to, and its name.
static DWORD Goal(std::wstring* name = nullptr) {
    // Quest targets are often hidden marker actors, so only a picked thing is "gone" when hidden.
    bool quest = false;
    for (const Target& t : targets) if (t.actor == goalActor) quest = true;
    if (goalActor && (!Alive(goalActor, cActor) || (!quest && Gone(goalActor)))) {
        Speak(goalName + L" is gone. Back to the quest target", false);
        goalActor = 0; category = CAT_QUEST; entries.clear();
    }
    if (goalActor) { if (name) *name = goalName; return goalActor; }
    const Target* t = QuestTarget();
    if (t && name) *name = t->task;
    return t ? t->actor : 0;
}
static void SayGoal() {
    std::wstring name;
    DWORD g = Goal(&name);
    if (!g) { Speak(L"No target. Use Shift+Page Up or Page Down to pick a category"); return; }
    Speak(name + L". " + Where(ActorPos(g)));
}

// ---------- settings ----------
// Saved in dhaccess.ini next to the DLL; changed in the mod menu (F6, modmenu.inl).
struct Settings { int beaconVol = 70, effectsVol = 70, nvdaVol = 100, nvdaRate = 100, voiceVol = 100, voiceRate = 0; bool pickupNotes = true; };
static Settings settings;
static std::wstring IniPath() { return dllDir + L"dhaccess.ini"; }
static void LoadSettings() {
    std::wstring ini = IniPath();
    settings.beaconVol = GetPrivateProfileIntW(L"Audio", L"BeaconVolume", 70, ini.c_str());
    settings.effectsVol = GetPrivateProfileIntW(L"Audio", L"EffectsVolume", 70, ini.c_str());
    settings.nvdaVol = GetPrivateProfileIntW(L"Speech", L"NVDAVolume", 100, ini.c_str());
    settings.nvdaRate = GetPrivateProfileIntW(L"Speech", L"NVDASpeed", 100, ini.c_str());
    settings.voiceVol = GetPrivateProfileIntW(L"Speech", L"VoiceVolume", 100, ini.c_str());
    settings.voiceRate = (int)GetPrivateProfileIntW(L"Speech", L"VoiceRate", 0, ini.c_str());
    settings.pickupNotes = GetPrivateProfileIntW(L"Announce", L"NearbyPickups", 1, ini.c_str()) != 0;
}
static void SaveSettings() {
    std::wstring ini = IniPath();
    WritePrivateProfileStringW(L"Audio", L"BeaconVolume", std::to_wstring(settings.beaconVol).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Audio", L"EffectsVolume", std::to_wstring(settings.effectsVol).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Speech", L"NVDAVolume", std::to_wstring(settings.nvdaVol).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Speech", L"NVDASpeed", std::to_wstring(settings.nvdaRate).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Speech", L"VoiceVolume", std::to_wstring(settings.voiceVol).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Speech", L"VoiceRate", std::to_wstring(settings.voiceRate).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"Announce", L"NearbyPickups", settings.pickupNotes ? L"1" : L"0", ini.c_str());
}

// ---------- sound ----------
// The mod's sounds are the game's own UI sounds, made into WAV files in the "sounds" folder next to the DLL by
// extract-sounds.cmd (research/sounds.py). A missing file falls back to a built-in tone.
// The beacon is a short ping from the direction of the next beacon: panned left/right, played higher when the
// beacon is above and lower when below, muffled when it is behind, and repeated quicker as it gets close.
enum { SFX_NONE, SFX_STEP, SFX_ARRIVE, SFX_ON, SFX_OFF, SFX_CORNER, SFX_OPEN, SFX_CLOSE, SFX_ADJUST, SFX_STUCK, SFX_PING, SFX_COUNT };
static const wchar_t* SFX_FILE[SFX_COUNT] = { L"", L"step", L"arrive", L"on", L"off", L"corner", L"open", L"close", L"adjust", L"stuck", L"ping" };
static const int RATE = 44100;
static std::vector<float> sfx[SFX_COUNT];      // mono samples at 44.1 kHz; empty: use a tone
static bool LoadWav(const std::wstring& path, std::vector<float>& out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD size = GetFileSize(f, nullptr), got = 0;
    std::vector<BYTE> d(size);
    ReadFile(f, d.data(), size, &got, nullptr); CloseHandle(f);
    if (got < 44 || memcmp(d.data(), "RIFF", 4) || memcmp(d.data() + 8, "WAVE", 4)) return false;
    WORD fmt = 0, ch = 0, bits = 0; DWORD rate = 0; const BYTE* pcm = nullptr; DWORD pcmLen = 0;
    for (DWORD p = 12; p + 8 <= got;) {
        DWORD len = *(DWORD*)(d.data() + p + 4);
        if (!memcmp(d.data() + p, "fmt ", 4) && len >= 16) {
            fmt = *(WORD*)(d.data() + p + 8); ch = *(WORD*)(d.data() + p + 10); rate = *(DWORD*)(d.data() + p + 12); bits = *(WORD*)(d.data() + p + 22);
        } else if (!memcmp(d.data() + p, "data", 4)) { pcm = d.data() + p + 8; pcmLen = (std::min)(len, got - p - 8); }
        p += 8 + len + (len & 1);
    }
    if (fmt != 1 || bits != 16 || !ch || !rate || !pcm) return false;
    size_t frames = pcmLen / (2 * ch);
    const short* s = (const short*)pcm;
    double step = (double)rate / RATE;
    out.clear();
    for (double t = 0; t < frames - 1; t += step) {
        size_t i = (size_t)t; double fr = t - i, v = 0;
        for (int c = 0; c < ch; c++) v += s[i * ch + c] * (1 - fr) + s[(i + 1) * ch + c] * fr;
        out.push_back((float)(v / ch / 32768.0));
    }
    return !out.empty();
}
static void LoadSounds() {
    int n = 0;
    for (int i = 1; i < SFX_COUNT; i++) if (LoadWav(dllDir + L"sounds\\" + SFX_FILE[i] + L".wav", sfx[i])) n++;
    Log("Game sounds loaded: " + std::to_string(n) + " of " + std::to_string(SFX_COUNT - 1));
}

struct Tone { bool on = false; float pan = 0, pitch = 1, interval = 1.0f; bool behind = false; };
static std::mutex audioLock;
static Tone tone;
static std::vector<int> sfxQueue;
static void PlaySfx(int id) { std::lock_guard<std::mutex> g(audioLock); sfxQueue.push_back(id); }

struct Voice { const std::vector<float>* smp; double pos, rate; float gain, l, r; bool muffle; double lp; };
// Built-in fallbacks: a short sine chord per effect.
static std::vector<float> MakeTone(std::initializer_list<std::pair<double, double>> parts) {
    std::vector<float> v;
    for (auto& p : parts) {
        int n = (int)(p.second * RATE);
        for (int i = 0; i < n; i++) { double t = (double)i / RATE; v.push_back((float)(sin(2 * PI * p.first * t) * exp(-t * 18) * 0.6)); }
    }
    return v;
}
static std::vector<float> fallback[SFX_COUNT];
static DWORD WINAPI AudioWorker(void*) {
    const int N = RATE / 20;   // 50 ms buffers
    fallback[SFX_STEP] = MakeTone({ { 880, 0.09 }, { 1320, 0.14 } });
    fallback[SFX_ARRIVE] = MakeTone({ { 660, 0.12 }, { 880, 0.12 }, { 1320, 0.3 } });
    fallback[SFX_ON] = MakeTone({ { 660, 0.08 }, { 990, 0.1 } });
    fallback[SFX_OFF] = MakeTone({ { 990, 0.08 }, { 660, 0.1 } });
    fallback[SFX_CORNER] = MakeTone({ { 1100, 0.07 } });
    fallback[SFX_OPEN] = MakeTone({ { 520, 0.06 }, { 780, 0.08 } });
    fallback[SFX_CLOSE] = MakeTone({ { 780, 0.06 }, { 520, 0.08 } });
    fallback[SFX_ADJUST] = MakeTone({ { 990, 0.05 } });
    fallback[SFX_STUCK] = MakeTone({ { 300, 0.2 } });
    fallback[SFX_PING] = MakeTone({ { 520, 0.16 } });
    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0 };
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT out;
    if (waveOutOpen(&out, WAVE_MAPPER, &wf, (DWORD_PTR)done, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { Log("Mod audio could not open"); return 0; }
    static short buf[4][N * 2];
    WAVEHDR hdr[4] = {};
    for (int i = 0; i < 4; i++) { hdr[i].lpData = (LPSTR)buf[i]; hdr[i].dwBufferLength = sizeof(buf[i]); waveOutPrepareHeader(out, &hdr[i], sizeof(WAVEHDR)); hdr[i].dwFlags |= WHDR_DONE; }
    std::vector<Voice> voices;
    double sincePing = 1e9;
    auto start = [&](int id, float gain, float pan, double rate, bool muffle) {
        const std::vector<float>* s = sfx[id].empty() ? &fallback[id] : &sfx[id];
        if (s->empty() || gain <= 0) return;
        Voice v{ s, 0, rate, gain, cosf((pan + 1) * PI / 4) * 1.41f, sinf((pan + 1) * PI / 4) * 1.41f, muffle, 0 };
        voices.push_back(v);
    };
    for (;;) {
        for (int b = 0; b < 4; b++) {
            if (!(hdr[b].dwFlags & WHDR_DONE)) continue;
            Tone t; std::vector<int> q;
            { std::lock_guard<std::mutex> g(audioLock); t = tone; q.swap(sfxQueue); }
            float fx = settings.effectsVol / 100.0f, bv = settings.beaconVol / 100.0f;
            for (int id : q) {
                if (id < 0) start(-id, bv * 0.7f, 0, 1.0, false);    // a beacon ping preview from the menu
                else start(id, fx * 0.8f, 0, 1.0, false);
            }
            for (int i = 0; i < N; i++) {
                if (t.on) {
                    if (sincePing >= t.interval) {
                        sincePing = 0;   // a new ping cuts the tail of the last one, so close beacons stay clear
                        voices.erase(std::remove_if(voices.begin(), voices.end(), [](const Voice& v) { return v.smp == (sfx[SFX_PING].empty() ? &fallback[SFX_PING] : &sfx[SFX_PING]); }), voices.end());
                        start(SFX_PING, bv * (t.behind ? 0.9f : 0.7f), t.pan, t.pitch, t.behind); }
                    sincePing += 1.0 / RATE;
                } else sincePing = 1e9;
                double L = 0, R = 0;
                for (Voice& v : voices) {
                    size_t k = (size_t)v.pos;
                    if (k + 1 >= v.smp->size()) continue;
                    double fr = v.pos - k, s = ((*v.smp)[k] * (1 - fr) + (*v.smp)[k + 1] * fr) * v.gain;
                    if (v.muffle) { v.lp += (s - v.lp) * 0.12; s = v.lp; }
                    L += s * v.l; R += s * v.r;
                    v.pos += v.rate;
                }
                buf[b][i * 2] = (short)((std::max)(-1.0, (std::min)(1.0, L)) * 32000);
                buf[b][i * 2 + 1] = (short)((std::max)(-1.0, (std::min)(1.0, R)) * 32000);
            }
            voices.erase(std::remove_if(voices.begin(), voices.end(), [](const Voice& v) { return (size_t)v.pos + 1 >= v.smp->size(); }), voices.end());
            waveOutWrite(out, &hdr[b], sizeof(WAVEHDR));
        }
        WaitForSingleObject(done, 100);
    }
}

#include "modmenu.inl"   // F6 settings menu

// ---------- route and beacons ----------
// The route is the walkable path on the navigation mesh (nav.inl), or a straight line when there is none.
// Beacons are placed at every turn of the path and every 10 meters along it. Reaching one (within 1.5 meters, or
// rounding it onto the next stretch) chimes and moves on to the next; straying 4 meters off the route, or the
// target moving, plans again. The beacon ping is off until Alt+Home (or /) turns it on for walking by hand;
// auto-walk uses the same route silently, with only the chimes.
static const float BEACON_STEP = 1000, BEACON_REACH = 150, ROUTE_LOST = 400, BEHIND = 110;
struct Beacon { Vec at; bool corner; PathMark mark; };   // mark: reached by a climb or a drop (nav.inl)
static DWORD jumpAt; static size_t jumpIdx = (size_t)-1; static int jumpTries;   // climbing or dropping to route[jumpIdx]
static bool routePartial;          // no way reaches the target: the route ends as close as the floor goes
static DWORD routeActorPlanned;    // the goal the last plan was for (to say "no full way" once per goal)
static bool routeOffMesh;          // planned from off the walkable floor: straight for the target until back on it
static bool beaconsOn = false, routeDone, routeStraight;
static DWORD routeActor, routeAt, lastSaidLeft;
static Vec routeGoal, routeFrom, routeEnd;
static std::wstring routeGap;      // what is left after the walkable route ends, said on arrival
static std::vector<Beacon> route;
static size_t routeNext;
enum { WALK_GOTO, WALK_TAKEDOWN, WALK_PICKPOCKET };   // pickpocket: sneak behind like a takedown, then take a key
static int walkMode;
static bool walking;

static float SegDist2D(const Vec& p, const Vec& a, const Vec& b) {
    float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    float t = l2 > 0 ? (std::max)(0.0f, (std::min)(1.0f, ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2)) : 0;
    Vec q{ a.x + dx * t, a.y + dy * t, 0 };
    return sqrtf((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y));
}
static float RouteLeft() {
    if (routeNext >= route.size()) return 0;
    float d = Dist3D(player.pos, route[routeNext].at);
    for (size_t i = routeNext + 1; i < route.size(); i++) d += Dist3D(route[i - 1].at, route[i].at);
    return d;
}
static float YawOf(DWORD a) { Prop r = PropOf(a, "Rotation"); return r.ok ? (int)U32(a + r.off + 4) * (2 * PI / 65536.0f) : 0; }
// Where the route leads: the target itself, or for a takedown the spot just behind the person.
static Vec GoalPos(DWORD g) {
    Vec p = ActorPos(g);
    if (walking && walkMode != WALK_GOTO && g == goalActor) {
        float y = YawOf(g);
        p.x -= cosf(y) * BEHIND; p.y -= sinf(y) * BEHIND;
    }
    return p;
}
// For a takedown, ground in front of an enemy costs more, the closer and the more squarely in front the more, so
// the route goes around their sight and comes up from behind.
struct Watcher { Vec at; float fx, fy; };
static std::vector<Watcher> watchers;
static float SightCost(const Vec& m) {
    float cost = 0;
    for (const Watcher& w : watchers) {
        float dx = m.x - w.at.x, dy = m.y - w.at.y, d = sqrtf(dx * dx + dy * dy);
        if (d > 1500 || d < 1 || fabsf(m.z - w.at.z) > 400) continue;
        float c = (w.fx * dx + w.fy * dy) / d;
        if (c > 0.4f) cost += (1500 - d) * 2 * c;
    }
    return cost;
}
static void PlanRoute(const Vec& goal) {
    std::vector<Vec> path;
    std::string why;
    DWORD t0 = GetTickCount();
    watchers.clear();
    if (walking && walkMode != WALK_GOTO) {
        for (const Thing& t : things) {
            if (!t.pawn || CategoryOf(t) != CAT_ENEMIES || !Usable(t) || IntField(t.obj, "Health") <= 0) continue;
            Vec at = ActorPos(t.obj);
            if (Dist3D(at, player.pos) > 6000) continue;
            float y = YawOf(t.obj);
            watchers.push_back({ at, cosf(y), sinf(y) });
        }
    }
    std::vector<PathMark> marks;
    bool wasPartial = routePartial && routeActor == routeActorPlanned;
    // Up off the mesh (climbed onto crates, a pipe, the top of a cell): a path from the nearest floor would lead
    // back down through whatever is in between, so head straight for the target and let the snag handling (slide,
    // crouch, jump) get over and through things, until there is walkable floor underfoot again.
    routeOffMesh = walking && !NavUnderfoot(player.pos);
    if (routeOffMesh) why = "off the walkable floor, heading straight for the target";
    routeStraight = routeOffMesh || !NavPath(player.pos, goal, path, why, watchers.empty() ? nullptr : SightCost, &marks, &routePartial);
    if (routeStraight) { path.clear(); path.push_back(player.pos); path.push_back(goal); routePartial = false; }
    marks.resize(path.size());
    int climbs = 0, drops = 0;
    for (auto& m : marks) { if (m.jump == 1) climbs++; else if (m.jump == 2) drops++; }
    Log("Route " + std::string(routeStraight ? "straight (" + why + ")" : routePartial ? "partial (" + why + ")" : "on navmesh") + ", " +
        std::to_string(path.size()) + " points, " + std::to_string(climbs) + " climbs, " + std::to_string(drops) + " drops, " +
        std::to_string(watchers.size()) + " watchers, " + std::to_string(GetTickCount() - t0) + " ms");
    if (walking && routePartial && !wasPartial) Speak(L"No full way found. Going as close as the floor goes", false);
    routeActorPlanned = routeActor;
    jumpIdx = (size_t)-1; jumpTries = 0;
    if (walking) {                           // the turns, in metres, so a snag can be found on the map
        std::string pts;
        for (size_t i = 0; i < path.size() && i < 24; i++)
            pts += " (" + std::to_string((int)(path[i].x / 100)) + "," + std::to_string((int)(path[i].y / 100)) + "," + std::to_string((int)(path[i].z / 100)) + ")";
        Log("Route points:" + pts);
    }
    route.clear();
    for (size_t i = 1; i < path.size(); i++) {
        const Vec& a = path[i - 1]; const Vec& b = path[i];
        float len = Dist3D(a, b);
        for (float s = BEACON_STEP; s < len - 300; s += BEACON_STEP) {
            float f = s / len;
            route.push_back({ { a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, a.z + (b.z - a.z) * f }, false });
        }
        route.push_back({ b, i + 1 < path.size(), marks[i] });
    }
    routeNext = 0;
    while (routeNext + 1 < route.size() && Dist2D(player.pos, route[routeNext].at) < BEACON_REACH) routeNext++;
    routeFrom = player.pos; routeGoal = goal; routeAt = GetTickCount(); routeDone = false;
    // Where the walkable route stops short of the target (a marker on a ledge, under water, across a gap), arrival
    // says what is left: "4 meters up" means climb or blink, "down" means drop or dive.
    routeEnd = path.back();
    routeGap.clear();
    float dz = goal.z - routeEnd.z, flat = Dist2D(goal, routeEnd);
    if (!routeStraight) {
        std::wstring gap;
        if (dz >= 250) gap = L"Target is " + Meters(dz) + L" up";
        else if (dz <= -250) gap = L"Target is " + Meters(-dz) + L" down";
        if (flat >= 250) gap += (gap.empty() ? L"Target is " : L", ") + Meters(flat) + (routePartial ? L" away" : L" beyond the walkable floor");
        routeGap = routePartial ? L"No way found further. " + gap : gap;
        if (!routeGap.empty()) Log("Route ends short of the target: " + Utf8(routeGap));
    }
}
static void Beacons(bool active) {
    Tone t;
    std::wstring name;
    DWORD g = Goal(&name);
    if (active && beaconsOn && g) {
        Vec goal = GoalPos(g);
        DWORD now = GetTickCount();
        bool takedown = walking && walkMode != WALK_GOTO;      // a takedown or pickpocket: following a person
        bool replan = g != routeActor || Dist3D(goal, routeGoal) > (takedown ? 150 : 300);
        if (replan && takedown && g == routeActor && now - routeAt < 500) replan = false;   // a turning guard: not every tick
        if (!replan && routeDone && Dist3D(player.pos, routeEnd) > 600) replan = true;
        if (!replan && !routeDone && routeNext < route.size()) {
            Vec from = routeNext ? route[routeNext - 1].at : routeFrom;
            if (SegDist2D(player.pos, from, route[routeNext].at) > ROUTE_LOST) replan = true;
        }
        if (!replan && routeStraight && now - routeAt > 5000) replan = true;   // the navmesh may be ready now
        if (replan) { routeActor = g; PlanRoute(goal); }
        if (!routeDone && routeNext < route.size()) {
            const Beacon& b = route[routeNext];
            bool reached = Dist2D(player.pos, b.at) < BEACON_REACH && fabsf(player.pos.z - b.at.z) < 300;
            // Rounded the corner onto the next stretch without touching the beacon: that counts too.
            if (!reached && routeNext + 1 < route.size() && Dist2D(player.pos, b.at) < 400 && fabsf(player.pos.z - b.at.z) < 300 &&
                SegDist2D(player.pos, b.at, route[routeNext + 1].at) < 80)
                reached = true;
            if (reached) {
                routeNext++;
                if (routeNext >= route.size()) {
                    routeDone = true;
                    static DWORD arrivedActor, arrivedAt;   // once per target, not again after a climb try
                    if (!takedown && !(g == arrivedActor && now - arrivedAt < 8000)) {
                        PlaySfx(SFX_ARRIVE); Speak(L"Arrived. " + name + (routeGap.empty() ? L"" : L". " + routeGap), false);
                    }
                    arrivedActor = g; arrivedAt = now;
                } else {
                    PlaySfx(b.corner ? SFX_CORNER : SFX_STEP);
                    if (!b.corner || now - lastSaidLeft > 6000) { lastSaidLeft = now; Speak(Meters(RouteLeft()) + L" to go", false); }
                }
            }
        }
        if (!routeDone && routeNext < route.size()) {
            const Vec& at = route[routeNext].at;
            float a = RelAngle(at), d = Dist3D(player.pos, at), dz = at.z - player.pos.z;
            t.on = true;
            t.pan = sinf(a);
            t.behind = cosf(a) < -0.2f;
            t.pitch = 1.0f + (std::max)(-0.4f, (std::min)(0.6f, dz / 800.0f));
            t.interval = 0.3f + 0.9f * (std::min)(d, BEACON_STEP) / BEACON_STEP;
        }
    } else if (!g) routeActor = 0;
    std::lock_guard<std::mutex> lk(audioLock);
    tone = t;
}

// ---------- auto-walk ----------
// Shift+Home walks to the target along the route; Ctrl+Home sneaks up behind a person and takes them down. The
// forward key (W) is held while the view is steered every frame (Steer) toward a point a little way along the
// route, so turns are smooth curves instead of 25 Hz jumps. The 40 ms tick (Walk) handles stopping, being stuck,
// arrival and the takedown itself. Moving yourself (A, S or D) or pressing the same keys again stops it.
static bool walkKeyDown;
static DWORD aimActor, aimStart;    // aim on arrival, below
static DWORD walkCheckAt; static Vec walkCheckPos; static int walkStuck;
static DWORD crouchTapAt, strikeAt;
static int crouchTaps;
static bool strikeDown;
// Whether the player is sneaking. The pawn's own crouch flag is found by name once (logged with every crouch or
// sneak flag the class has, so a wrong guess shows in the log).
static bool Sneaking() {
    static DWORD cls, off, mask;
    DWORD c = ClassOf(player.pawn);
    if (c != cls) {
        cls = c; off = mask = 0;
        std::string seen;
        for (DWORD k = c, depth = 0; k && depth < 64; k = U32(k + STRUCT_SUPER), depth++)
            for (DWORD f = U32(k + STRUCT_CHILDREN), n = 0; f && n < 4096; f = U32(f + FIELD_NEXT), n++) {
                const std::string& name = ObjName(f);
                if (ObjName(ClassOf(f)) != "BoolProperty") continue;
                std::string low = name; for (char& ch : low) ch = (char)tolower(ch);
                if (low.find("crouch") == std::string::npos && low.find("sneak") == std::string::npos && low.find("stealth") == std::string::npos) continue;
                DWORD o = U32(f + PROP_OFFSET), m = U32(f + PROP_INNER);
                seen += " " + name + "=" + ((U32(player.pawn + o) & m) ? "1" : "0");
                // Dishonored's own sneak mode (C) is m_bSneakModeToggled; bIsCrouched stays 0 while sneaking.
                if (name == "m_bSneakModeToggled") { off = o; mask = m; }
            }
        Log("Sneak flags of " + ObjName(c) + ":" + seen);
    }
    return mask && (U32(player.pawn + off) & mask);
}
static bool SneakKnown() { Sneaking(); return PropOf(player.pawn, "m_bSneakModeToggled").ok; }
// Logs an object's simple fields whose names contain any of `keys` (lower case), for working out the game.
static std::string FieldsLike(DWORD obj, std::initializer_list<const char*> keys) {
    std::string out;
    if (!obj) return out;
    for (DWORD k = ClassOf(obj), depth = 0; k && depth < 64; k = U32(k + STRUCT_SUPER), depth++)
        for (DWORD f = U32(k + STRUCT_CHILDREN), n = 0; f && n < 4096; f = U32(f + FIELD_NEXT), n++) {
            const std::string& kind = ObjName(ClassOf(f));
            if (kind != "BoolProperty" && kind != "ByteProperty" && kind != "IntProperty" && kind != "FloatProperty" && kind != "ObjectProperty") continue;
            std::string low = ObjName(f); for (char& ch : low) ch = (char)tolower(ch);
            bool hit = false;
            for (const char* key : keys) if (low.find(key) != std::string::npos) hit = true;
            if (!hit) continue;
            DWORD o = U32(f + PROP_OFFSET), v = U32(obj + o);
            std::string val;
            if (kind == "BoolProperty") val = (v & U32(f + PROP_INNER)) ? "1" : "0";
            else if (kind == "ByteProperty") val = std::to_string(v & 0xFF);
            else if (kind == "IntProperty") val = std::to_string((int)v);
            else if (kind == "FloatProperty") { float x; memcpy(&x, &v, 4); val = std::to_string((int)(x * 100) / 100.0f); }
            else val = v ? ObjName(v) : "none";
            out += " " + ObjName(f) + "=" + val;
        }
    return out;
}
static void LogAwareness(DWORD npc, const char* when) {
    static const std::initializer_list<const char*> keys = { "alert", "aware", "combat", "detect", "suspic", "hostil", "investig", "target", "enemy", "sees", "seen", "unaware", "state" };
    Log(std::string("Takedown ") + when + " NPC:" + FieldsLike(npc, keys));
    Log(std::string("Takedown ") + when + " AI:" + FieldsLike(ObjField(npc, "Controller"), keys));
}
static void SendKey(WORD scan, bool down) {
    INPUT in = {}; in.type = INPUT_KEYBOARD; in.ki.wScan = scan; in.ki.dwFlags = KEYEVENTF_SCANCODE | (down ? 0 : KEYEVENTF_KEYUP);
    SendInput(1, &in, sizeof(in));
}
static void SendLeftButton(bool down) {
    INPUT in = {}; in.type = INPUT_MOUSE; in.mi.dwFlags = down ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
    SendInput(1, &in, sizeof(in));
}
static DWORD walkKeyDownAt;               // when W went down
static bool walkBlocked;                  // Steer saw W held with the body hardly moving
static DWORD slideUntil; static WORD slideKey; static int slides;   // A or D held with W, to slide past a snag
static void HoldForward(bool down) {
    if (down != walkKeyDown) { walkKeyDown = down; SendKey(0x11 /* W */, down); if (down) walkKeyDownAt = GetTickCount(); }
}
// A tap is held for 0.1 s: the game reads keys once a frame, so a press and release sent together is missed
// (well under the half second that turns F into "Hold [F] Keyhole"). Released by ReleaseTaps, every frame.
struct PendingUp { WORD scan; DWORD at; };
static PendingUp pendingUps[8];
static void Tap(WORD scan) {
    for (auto& p : pendingUps) if (p.scan == scan) return;        // already down
    for (auto& p : pendingUps) if (!p.scan) { p.scan = scan; p.at = GetTickCount() + 100; SendKey(scan, true); return; }
}
static void ReleaseTaps(bool all) {
    DWORD now = GetTickCount();
    for (auto& p : pendingUps) if (p.scan && (all || (int)(now - p.at) >= 0)) { SendKey(p.scan, false); p.scan = 0; }
}
enum : WORD { SC_F = 0x21, SC_SPACE = 0x39, SC_C = 0x2E };

// ---------- doors, ledges and keys on the way ----------
// Doors: a door within reach ahead whose crosshair text offers "Open" is opened with the use key (F), and the walk
// waits a moment for it to swing. A locked door sends the walk to the nearest key first (picked up, or pickpocketed
// from the person carrying it), then back to the door and on. Ledges: being stuck holds Space, which jumps and
// mantles; a route that ends below the target (up to 3 m) climbs it, one that ends above a short drop steps off.
static DWORD pauseUntil;                  // W up and the view still until then (a door swinging open)
static DWORD doorUsedAt, doorTried;       // the door pressed last, and when
static DWORD spaceUpAt;                   // Space is held until then
static DWORD sideUntil; static WORD sideKey;   // S and A or D held until then, to step off a snag
static DWORD walkHpPawn; static int walkHp;    // health when last checked: a drop means you are under attack
static DWORD doorOpenSeenAt;                    // the crosshair last offered to close a door (one standing open)
static DWORD flipDoor, flipAt; static int flipStage;   // closing and reopening a door that blocks the way
static DWORD flippedDoor;                       // the last door tried that way (each door once per walk)
static DWORD climbUntil; static float climbStartZ; static int climbTries; static Vec climbTo;
static int exploreTries, exploreClimbs; static bool exploring;   // trying climbs where the floor runs out
static Vec climbStartPos;
static DWORD exploreStartAt;               // exploring gives up after a minute
static DWORD keyActor, keyDoor;           // the key being fetched, for which door
static DWORD resumeGoal; static std::wstring resumeName;
static DWORD pickAt;                      // F pressed on the key at
static DWORD lootFrom;                    // the person carrying the key: taken down, then looted
static bool HasText(const std::wstring& s, const wchar_t* t) {
    std::wstring a = s, b = t;
    for (auto& c : a) c = towlower(c);
    for (auto& c : b) c = towlower(c);
    return a.find(b) != std::wstring::npos;
}
static void HoldSpace(DWORD ms) { if (!spaceUpAt) SendKey(SC_SPACE, true); spaceUpAt = GetTickCount() + ms; }
static void ReleaseSpace() { if (spaceUpAt) { spaceUpAt = 0; SendKey(SC_SPACE, false); } }
static void ReleaseSide() { if (sideKey) { SendKey(0x1F, false); SendKey(sideKey, false); sideKey = 0; } }

static void StopWalking(const wchar_t* why) {
    if (strikeDown) { strikeDown = false; SendLeftButton(false); }
    ReleaseSpace(); ReleaseSide(); ReleaseTaps(true);
    if (slideKey) { SendKey(slideKey, false); slideKey = 0; }
    walkBlocked = false;
    climbUntil = 0; pauseUntil = 0; sideUntil = 0;
    if (keyActor) { keyActor = 0; lootFrom = 0; goalActor = resumeGoal; goalName = resumeName; walkMode = WALK_GOTO; }   // back to the real target
    if (!walking) return;
    walking = false; HoldForward(false);
    if (why) Speak(why, false);
    Log("Auto-walk stopped");
}
// Key-ups for every key the mod presses (W A S D C F Space). If the game was closed mid-step, Windows still thinks
// the mod's keys are down, and a "held" A, S or D stops every walk the moment it starts.
static void ReleaseModKeys() {
    for (WORD sc : { (WORD)0x11, (WORD)0x1E, (WORD)0x1F, (WORD)0x20, (WORD)SC_C, (WORD)SC_F, (WORD)SC_SPACE }) SendKey(sc, false);
    walkKeyDown = false;
}
static void BeginWalk() {
    ReleaseModKeys();
    walking = true; walkStuck = 0; walkCheckAt = GetTickCount(); walkCheckPos = player.pos; aimActor = 0;
    strikeAt = 0; crouchTapAt = GetTickCount() - 1000; crouchTaps = 0;
    climbTries = 0; climbUntil = 0; pauseUntil = 0; pickAt = 0; keyActor = 0; keyDoor = 0; doorTried = 0; flipDoor = 0; flippedDoor = 0; slides = 0;
    exploreTries = 0; exploreClimbs = 0; exploring = false; exploreStartAt = 0;
    walkHpPawn = player.pawn; walkHp = IntField(player.pawn, "Health");
    routeActor = 0;      // plan fresh from here
}
static void StartWalking() {
    if (!Goal()) { Speak(L"No target to walk to"); return; }
    walkMode = WALK_GOTO;
    BeginWalk();
    Speak(L"Auto walk");
    Log("Auto-walk started");
}
// Possessing a rat, fish or person: the controller's pawn is not Corvo's own.
static bool Possessing() { return player.pawn && player.ownPawn && player.pawn != player.ownPawn; }
static bool PawnAlive(DWORD p) { return p && Alive(p, cPawn) && !Gone(p) && IntField(p, "Health") > 0; }
// Ctrl+Home: the selected person, else the closest enemy within 50 meters.
static void StartTakedown() {
    if (Possessing()) { Speak(L"Not while possessing"); return; }
    DWORD t = 0; std::wstring name;
    if (goalActor && IsA(goalActor, cPawn) && PawnAlive(goalActor)) { t = goalActor; name = goalName; }
    if (!t) {
        float best = 5000;
        for (const Thing& th : things) {
            if (!th.pawn || CategoryOf(th) != CAT_ENEMIES || !Usable(th) || !PawnAlive(th.obj)) continue;
            float d = Dist3D(player.pos, ActorPos(th.obj));
            if (d < best) { best = d; t = th.obj; name = th.name; }
        }
    }
    if (!t) { Speak(L"No enemy within 50 meters"); return; }
    goalActor = t; goalName = name;
    walkMode = WALK_TAKEDOWN;
    BeginWalk();
    Speak(L"Takedown. " + name + L", " + Where(ActorPos(t)));
    Log("Takedown started on " + Hex(t) + " " + ObjName(ClassOf(t)));
    LogAwareness(t, "start");
}

// ---------- aim on arrival ----------
// When auto-walk arrives, the view turns to the target itself, up or down as well as sideways, so the crosshair is
// on it and the HUD names it with its action ("Door, Open"). The aim point is the middle of the target's collision
// bounds (PrimitiveComponent.Bounds.Origin), else its location; the eye is the pawn's location plus EyeHeight.
static float FloatField(DWORD obj, const char* name, float def) {
    Prop p = PropOf(obj, name); float f = def;
    if (p.ok) Rd(obj + p.off, &f, 4);
    return f;
}
static Vec AimPoint(DWORD a) {
    Vec loc = ActorPos(a);
    DWORD cc = ObjField(a, "CollisionComponent");
    if (cc) {
        Prop b = PropOf(cc, "Bounds");      // BoxSphereBounds: Origin first
        if (b.ok) {
            Vec o = VecAt(cc + b.off);
            if (Dist3D(o, loc) < 300 && (o.x || o.y || o.z)) return o;
        }
    }
    return loc;
}
static void StartAim(DWORD a) { aimActor = a; aimStart = GetTickCount(); }
static void StopAim() { aimActor = 0; }
static void AimTick(bool active) {
    if (!aimActor) return;
    if (!active || walking || GetTickCount() - aimStart > 2500) { StopAim(); return; }
    for (int vk : { 'W', 'A', 'S', 'D' }) if (GetAsyncKeyState(vk) & 0x8000) { StopAim(); return; }
}

// The closest door or gate within `range` cm ahead of the player (within about 40 degrees of where they face).
static bool IsDoorName(const std::wstring& n) { return HasText(n, L"door") || HasText(n, L"gate") || HasText(n, L"hatch"); }
static DWORD DoorAhead(float range) {
    DWORD best = 0; float bestD = range;
    for (const Thing& t : things) {
        if (t.pawn || t.pickup || !IsDoorName(t.name) || !Usable(t)) continue;
        Vec at = AimPoint(t.obj);
        float d = Dist2D(player.pos, at);
        if (d >= bestD || fabsf(at.z - player.pos.z) > 200 || fabsf(RelAngle(at)) > 0.7f) continue;
        bestD = d; best = t.obj;
    }
    return best;
}
// The closest door or gate within `range` cm, on any side.
static DWORD DoorNear(float range) {
    DWORD best = 0; float bestD = range;
    for (const Thing& t : things) {
        if (t.pawn || t.pickup || !IsDoorName(t.name) || !Usable(t)) continue;
        Vec at = AimPoint(t.obj);
        float d = Dist2D(player.pos, at);
        if (d >= bestD || fabsf(at.z - player.pos.z) > 200) continue;
        bestD = d; best = t.obj;
    }
    return best;
}
// Closing and reopening a door in the way: turn to it (Steer), F to close, F to open, then walk on.
static bool FlipStep(DWORD now) {
    if (!flipDoor) return false;
    HoldForward(false); walkCheckAt = now; walkCheckPos = player.pos;
    bool fresh = now - hudInteractionAt < 300;
    if (flipStage == 1 && now - flipAt > 500) {
        if (fresh && HasText(hudInteraction, L"close")) { Tap(SC_F); flipStage = 2; flipAt = now; Log("Door flip: closed"); }
        else if (fresh && HasText(hudInteraction, L"open")) {      // it was shut after all: just open it
            Tap(SC_F); flipStage = 3; flipAt = now; doorUsedAt = now; doorTried = flipDoor; Log("Door flip: opened");
        }
        else if (now - flipAt > 1800) { Log("Door flip: could not reach the door"); flipDoor = 0; }
    } else if (flipStage == 2 && now - flipAt > 900) {
        if (fresh && HasText(hudInteraction, L"open")) { Tap(SC_F); flipStage = 3; flipAt = now; doorUsedAt = now; doorTried = flipDoor; Log("Door flip: opened again"); }
        else if (now - flipAt > 2000) { Log("Door flip: no Open offered"); flipDoor = 0; }
    } else if (flipStage == 3 && now - flipAt > 900) flipDoor = 0;
    return true;
}
// Held up next to a door (each door once per walk): turn to it and open it, or close it and open it again so it
// swings away (FlipStep). True when it started.
static std::wstring ThingName(DWORD a);
static bool TryDoor(DWORD now) {
    DWORD door = DoorNear(250);
    if (!door || door == flippedDoor) return false;
    flippedDoor = door;
    flipDoor = door; flipStage = 1; flipAt = now;
    HoldForward(false);
    Log("Held up at a door (" + Utf8(ThingName(door)) + "): turning to it to open it, or to close and reopen it");
    walkCheckAt = now; walkCheckPos = player.pos;
    return true;
}
static std::wstring ThingName(DWORD a) {
    for (const Thing& t : things) if (t.obj == a) return t.name;
    return L"";
}
static void LogDoor(DWORD door, const char* why) {
    Log(std::string("Door ") + why + " " + Hex(door) + " " + ObjName(ClassOf(door)) + ":" +
        FieldsLike(door, { "lock", "key", "open", "state", "clos", "block" }));
}
// A locked door: go and get the nearest key (logged with every key in the level), then come back.
// `want` is the key the game names ("Yard Walkway Key needed"); without a name, the nearest key.
static std::wstring keyTaken;             // the last key fetched, so a door that stays locked stops the walk
static void FetchKey(DWORD door, DWORD now, const std::wstring& want) {
    if (door) LogDoor(door, "locked");
    Log("Locked: wants \"" + Utf8(want) + "\"");
    if ((door && keyDoor == door) || (!want.empty() && keyTaken == want)) {
        PlaySfx(SFX_STUCK); StopWalking(L"Door is still locked. Auto walk stopped"); return;
    }
    DWORD key = 0; float best = 1e30f; std::wstring kname; std::string seen;
    for (const Thing& t : things) {
        if (t.pawn || !HasText(t.name, L"key") || !Alive(t.obj, cActor) || Gone(t.obj)) continue;
        DWORD base = ObjField(t.obj, "Base"), owner = ObjField(t.obj, "Owner");
        if (base == player.pawn || owner == player.pawn) continue;          // already carried
        Vec at = ActorPos(t.obj);
        float d = Dist3D(player.pos, at);
        seen += " " + Utf8(t.name) + "@" + std::to_string((int)(d / 100)) + "m" + (base ? "(on " + ObjName(ClassOf(base)) + ")" : "");
        if (!want.empty() && HasText(t.name, want.c_str())) d -= 1e6f;   // the key the door names beats any nearer key
        if (d < best) { best = d; key = t.obj; kname = t.name; }
    }
    Log("Keys in the level:" + (seen.empty() ? std::string(" none") : seen));
    if (!key) {
        // No key anywhere (often a door the story keeps shut: "Cannot be opened at this time"): treat it as a
        // wall and find another way; only stop if the way still leads here.
        Vec at = door ? AimPoint(door) : player.pos;
        if (NavSpotBlocked(at)) {
            PlaySfx(SFX_STUCK);
            std::wstring msg = want.empty() ? L"Door locked, no key, and no other way. Auto walk stopped"
                                            : L"Locked. " + want + L" needed, not found, and no other way. Auto walk stopped";
            StopWalking(msg.c_str());
            return;
        }
        NavBlockSpot(at);
        Log("Locked door with no key: blocked off at " + std::to_string((int)at.x) + "," + std::to_string((int)at.y));
        Speak(L"Door locked. Finding another way", false);
        routeActor = 0;
        return;
    }
    resumeGoal = goalActor; resumeName = goalName;
    keyActor = key; keyDoor = door; pickAt = 0;
    // Carried by someone: pickpocketing proved unreliable (no prompt, and they turn round within seconds), while a
    // stealth takedown works, so take them down from behind and loot the key from the body.
    DWORD holder = ObjField(key, "Base");
    bool onPerson = holder && IsA(holder, cPawn);
    bool alive = onPerson && PawnAlive(holder);
    lootFrom = onPerson ? holder : 0;
    goalActor = onPerson ? holder : key; goalName = kname;
    walkMode = alive ? WALK_TAKEDOWN : WALK_GOTO;
    routeActor = 0; strikeAt = 0; crouchTaps = 0; crouchTapAt = now - 1000;
    Speak(L"Door locked. " + kname + (alive ? L" is on " + ThingName(holder) + L". Taking them down for it" : L"") + L", " + Where(ActorPos(key)), false);
}
// Climbs and drops on the route: near the takeoff, hold Space (jump, and mantle onto the ledge) or just walk off.
// If the landing isn't reached in 3.5 s, a climb is tried once more, then the link is marked as not working and
// the route planned around it.
static void JumpStep(DWORD now) {
    if (routeDone || routeNext >= route.size()) return;
    const Beacon& b = route[routeNext];
    if (!b.mark.jump) return;
    if (jumpIdx != routeNext) { jumpIdx = routeNext; jumpTries = 0; jumpAt = 0; }
    float flat = Dist2D(player.pos, b.at);
    if (flat > 300 && !jumpAt) return;
    walkCheckAt = now; walkCheckPos = player.pos;      // trying a climb is not being stuck
    if (!jumpAt && flat < (b.mark.jump == 1 ? 220.0f : 260.0f)) {
        jumpAt = now; jumpTries++;
        if (b.mark.jump == 1) HoldSpace(900);
        Log(std::string(b.mark.jump == 1 ? "Climbing up " : "Dropping down ") + std::to_string((int)fabsf(b.at.z - player.pos.z)) + " cm");
    }
    if (jumpAt && now - jumpAt > 3500) {
        if (b.mark.jump == 1 && jumpTries < 2) { jumpAt = 0; return; }
        NavFailJump(b.mark.from, b.mark.to);
        Log("Climb or drop did not work: planning around it");
        routeActor = 0; jumpIdx = (size_t)-1;
    }
}
// Opens doors on the way; true while it is busy with one (the walk waits).
static bool DoorStep(DWORD now) {
    if (now < pauseUntil) { HoldForward(false); walkCheckAt = now; walkCheckPos = player.pos; return true; }
    // A locked door says so by the crosshair, naming the key it wants: "Yard Walkway Key needed".
    if (!keyActor && now - hudCrosshairAt < 400 && (HasText(hudCrosshair, L"needed") || HasText(hudCrosshair, L"locked"))) {
        std::wstring want = hudCrosshair;
        size_t p = want.find(L" needed");
        want = p == std::wstring::npos ? L"" : want.substr(0, p);
        HoldForward(false);
        FetchKey(DoorAhead(350), now, want);
        return true;
    }
    DWORD door = DoorAhead(230);
    if (!door || now - hudInteractionAt > 300) return false;
    const std::wstring& hi = hudInteraction;
    bool locked = HasText(hi, L"locked") || HasText(hi, L"requires");
    // After pressing F, "Locked" may show only as the message under the crosshair.
    if (!locked && doorTried == door && now - doorUsedAt < 1500 && now - hudIntMsgAt < 1500 &&
        (HasText(hudIntMsg, L"locked") || HasText(hudIntMsg, L"key"))) locked = true;
    if (locked && !keyActor && IsDoorName(hi.substr(0, hi.find(L',')))) { FetchKey(door, now, L""); return true; }
    if (!IsDoorName(hi.substr(0, hi.find(L','))) || !HasText(hi, L"open") || now - doorUsedAt < 1500) return false;
    // Three tries at the same door and it still offers Open: leave it to the stuck handling (slide, flip, replan).
    static DWORD pressedDoor; static int presses;
    if (door != pressedDoor) { pressedDoor = door; presses = 0; }
    if (++presses > 3) return false;
    HoldForward(false);
    Tap(SC_F);
    doorUsedAt = now; doorTried = door; pauseUntil = now + 900;
    Log("Door: opening \"" + Utf8(hi) + "\"");
    LogDoor(door, "open");
    return true;
}
// At the end of the route, a key gets picked up; the walk then goes back to the door and on.
static void PickUpKey(DWORD now) {
    DWORD base = ObjField(keyActor, "Base"), owner = ObjField(keyActor, "Owner");
    bool got = !Alive(keyActor, cActor) || Gone(keyActor) || base == player.pawn || owner == player.pawn;
    if (got) {
        std::wstring kname = goalName;
        Log("Key picked up: " + Utf8(kname));
        keyTaken = kname; lootFrom = 0;
        keyActor = 0; goalActor = resumeGoal; goalName = resumeName; walkMode = WALK_GOTO;
        routeActor = 0; routeDone = false; pickAt = 0; doorTried = 0;
        Speak(L"Got the " + kname + L". Back to the door", false);
        return;
    }
    // The person walked on: follow again.
    if (walkMode == WALK_PICKPOCKET && pickAt && goalActor && Dist2D(player.pos, ActorPos(goalActor)) > 160) {
        pickAt = 0; routeActor = 0; Log("Pickpocket: they moved off, following"); return;
    }
    if (!pickAt) { pickAt = now; HoldForward(false); }
    // Facing it (Steer turns to it): press F when the crosshair offers to take it, or after a second anyway.
    bool offered = now - hudInteractionAt < 300 && HasText(hudInteraction, L"key") &&
                   (HasText(hudInteraction, L"pick") || HasText(hudInteraction, L"take") || HasText(hudInteraction, L"steal") || HasText(hudInteraction, L"pocket"));
    static DWORD pressedAt;
    if ((offered || now - pickAt > 1000) && now - pressedAt > 700) {
        pressedAt = now; Tap(SC_F);
        Log("Key: pressed F on \"" + Utf8(hudInteraction) + "\"");
    }
    if (now - pickAt > 4000) { PlaySfx(SFX_STUCK); StopWalking(L"Could not take the key. Auto walk stopped"); }
}
// The route ended short of the target: climb up to it, or step down to it.
// Up: a ledge 1 to 3.3 m above (objective markers often float about that high, so one try unless the route itself
// ended short of the target). Down: only when the route ended above the target, up to 4.5 m.
static bool StartClimb(const Vec& target) {
    float dz = target.z - player.pos.z, flat = Dist2D(player.pos, target);
    bool gapUp = HasText(routeGap, L" up"), gapDown = HasText(routeGap, L" down");
    if (flat > 350) return false;
    if (dz > 100 && dz < 330) { if (climbTries >= (gapUp ? 2 : 1)) return false; }
    else if (dz < -60 && dz > -450 && gapDown) { if (climbTries >= 1) return false; }
    else return false;
    climbTries++;
    climbTo = target; climbStartZ = player.pos.z; climbUntil = GetTickCount() + (dz > 0 ? 1600 : 1500);
    if (dz > 0) HoldSpace(1200);         // hold Space at the ledge: Dishonored's mantle
    Speak(dz > 0 ? L"Climbing" : L"Dropping down", false);
    Log("Climb " + std::string(dz > 0 ? "up " : "down ") + std::to_string((int)dz) + " cm, " + std::to_string((int)flat) + " cm away");
    return true;
}
static bool ClimbStep(DWORD now) {
    if (!climbUntil) return false;
    if (now < climbUntil) { walkCheckAt = now; walkCheckPos = player.pos; return true; }
    climbUntil = 0; ReleaseSpace(); HoldForward(false);
    float moved = player.pos.z - climbStartZ;
    Log("Climb done, height changed " + std::to_string((int)moved) + " cm");
    float across = Dist2D(player.pos, climbStartPos);
    if (fabsf(moved) < 50) climbTries = 9;   // nothing to climb here: don't keep jumping at it
    if (exploring && (fabsf(moved) >= 50 || across > 200)) {
        exploreClimbs++; exploreTries = 0;
        Speak(moved >= 50 ? L"Climbed up" : moved <= -50 ? L"Dropped down" : L"Got through", false);
    }
    exploring = false;
    routeActor = 0; routeDone = false;   // plan again from up (or down) here
    return true;
}
// No floor leads on (the way is a climb the mesh doesn't know: crates, pipes, the top of a cell): try mantling
// toward the target, then 45 and 90 degrees either side, then behind. Each climb that gains height plans again from
// up there and starts the directions over; at most 4 climbs and 6 tries per spot.
static bool Explore(DWORD now) {
    if (exploreTries >= 12 || exploreClimbs >= 5 || !routeActor) return false;
    if (!exploreStartAt) exploreStartAt = now;
    if (now - exploreStartAt > 60000) { Log("Explore: a minute without finding the way, giving up"); return false; }
    // Each direction twice: first crouched without jumping (a crawlspace or vent: a jump would stand you up), then
    // jumping and mantling (a ledge, a crate).
    static const float offs[6] = { 0, 0.8f, -0.8f, 1.6f, -1.6f, 3.14f };
    Vec g = AimPoint(routeActor);
    int k = exploreTries;
    bool crawl = (k % 2) == 0;
    float a = atan2f(g.y - player.pos.y, g.x - player.pos.x) + offs[k / 2];
    if (k == 0 && exploreClimbs == 0) Speak(L"Looking for a way: crawling and climbing", false);
    exploreTries++;
    exploring = true;
    climbTo = { player.pos.x + cosf(a) * 300, player.pos.y + sinf(a) * 300, player.pos.z };
    climbStartZ = player.pos.z; climbStartPos = player.pos; climbUntil = now + (crawl ? 2000 : 1500);
    if (crawl) { if (!Sneaking()) Tap(SC_C); }
    else HoldSpace(1200);
    Log(std::string("Explore: ") + (crawl ? "crawl" : "climb") + " try at " + std::to_string((int)(offs[k / 2] * 57)) + " degrees from the target");
    return true;
}

// ---------- steering, every frame ----------
// The point `ahead` cm further along the route from where the player is now (the route runs from routeFrom through
// every beacon). Steering at it rounds the corners a little and carries straight through beacons.
static Vec LookAhead(const Vec& p, float ahead) {
    size_t i = routeNext;
    Vec a = i ? route[i - 1].at : routeFrom, b = route[i].at;
    float dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
    float t = l2 > 0 ? (std::max)(0.0f, (std::min)(1.0f, ((p.x - a.x) * dx + (p.y - a.y) * dy) / l2)) : 1;
    Vec q{ a.x + dx * t, a.y + dy * t, a.z + (b.z - a.z) * t };
    for (;;) {
        float seg = Dist2D(q, b);
        if (seg >= ahead && seg > 0) { float f = ahead / seg; return { q.x + (b.x - q.x) * f, q.y + (b.y - q.y) * f, q.z + (b.z - q.z) * f }; }
        ahead -= seg;
        if (++i >= route.size()) return b;
        q = b; b = route[i].at;
    }
}
// The NPC's facing (Rotation yaw) and whether `p` is behind them (within about 65 degrees of straight behind).
static Vec Facing(DWORD pawn) {
    Prop r = PropOf(pawn, "Rotation");
    float y = r.ok ? (int)U32(pawn + r.off + 4) * (2 * PI / 65536.0f) : 0;
    return { cosf(y), sinf(y), 0 };
}
static bool Behind(DWORD pawn, const Vec& p) {
    Vec n = ActorPos(pawn), f = Facing(pawn);
    float dx = p.x - n.x, dy = p.y - n.y, l = sqrtf(dx * dx + dy * dy);
    return l > 1 && (f.x * dx + f.y * dy) / l < -0.4f;
}
static LARGE_INTEGER steerAt, qpf;
// Turns the view toward `to` (and the pitch toward `pitchTo` radians, up-positive), easing in over about a tenth
// of a second and at most 400 degrees a second. Returns the yaw still to go, in radians.
static float TurnToward(const Vec& eye, const Vec& to, float pitchTo, float dt, float* pitchLeft) {
    Prop rot = PropOf(player.pc, "Rotation");
    if (!rot.ok) return 0;
    DWORD at = player.pc + rot.off;
    int yawNow = (int)U32(at + 4);
    float a = 0;
    if (Dist2D(eye, to) > 30) {
        a = atan2f(to.y - eye.y, to.x - eye.x) - yawNow * (2 * PI / 65536.0f);
        while (a > PI) a -= 2 * PI;
        while (a < -PI) a += 2 * PI;
    }
    float ease = (std::min)(1.0f, dt * 12), cap = 7.0f * dt;
    float turn = (std::max)(-cap, (std::min)(cap, a * ease));
    if (fabsf(a) < 0.004f) turn = a;
    int yaw = yawNow + (int)lroundf(turn * 65536 / (2 * PI));
    *(int*)(at + 4) = yaw;
    player.yaw = yaw;
    int cur = (int)U32(at) & 0xFFFF; if (cur > 32767) cur -= 65536;
    float p = pitchTo - cur * (2 * PI / 65536.0f);
    float pturn = (std::max)(-cap, (std::min)(cap, p * ease));
    if (fabsf(p) < 0.004f) pturn = p;
    *(int*)at = (cur + (int)lroundf(pturn * 65536 / (2 * PI))) & 0xFFFF;
    if (pitchLeft) *pitchLeft = p - pturn;
    return a - turn;
}
static void Steer() {
    if (!walking && !aimActor) return;
    if (OverlayOpen()) return;               // a tutorial or note window: hold still until it closes
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    if (!qpf.QuadPart) QueryPerformanceFrequency(&qpf);
    float dt = steerAt.QuadPart ? (float)(now.QuadPart - steerAt.QuadPart) / qpf.QuadPart : 0.016f;
    if (dt < 0.004f) return;                 // several movies advance per frame: steer once
    steerAt = now;
    dt = (std::min)(dt, 0.1f);
    if (!player.ok || !Alive(player.pc, cPC) || player.pawn != ObjField(player.pc, "Pawn")) return;
    Vec pos = ActorPos(player.pawn);
    Vec eye = pos; eye.z += FloatField(player.pawn, "EyeHeight", FloatField(player.pawn, "BaseEyeHeight", 64));
    if (aimActor && !walking) {
        if (!Alive(aimActor, cActor)) { StopAim(); return; }
        Vec to = AimPoint(aimActor);
        float flat = Dist2D(eye, to);
        float want = (std::max)(-1.4f, (std::min)(1.4f, atan2f(to.z - eye.z, (std::max)(flat, 1.0f))));
        float pl = 0, yl = TurnToward(eye, to, want, dt, &pl);
        if (fabsf(yl) < 0.02f && fabsf(pl) < 0.02f) {
            Log("Aimed at " + Hex(aimActor) + " (" + std::to_string((int)flat) + " cm away, " + std::to_string((int)(to.z - eye.z)) + " cm up)");
            StopAim();
        }
        return;
    }
    if (!walking || strikeAt) return;
    if (GetTickCount() < pauseUntil) { HoldForward(false); return; }     // a door swinging open
    if (flipDoor) {                          // a door standing open in the way: look at it to close and reopen it
        Vec to = AimPoint(flipDoor);
        TurnToward(eye, to, 0, dt, nullptr);
        HoldForward(false);
        return;
    }
    if (climbUntil) {                        // at a ledge or a drop: face it and keep walking into it
        TurnToward(eye, climbTo, 0, dt, nullptr);
        HoldForward(true);
        return;
    }
    if (keyActor && pickAt) {                // taking a key: look at it, feet still
        // On a person, look at their hips (where the belt is and the game offers "Pickpocket"); the key actor's own
        // location is not on the body.
        Vec to = lootFrom && Alive(lootFrom, cActor) ? AimPoint(lootFrom) : walkMode == WALK_PICKPOCKET && goalActor ? ActorPos(goalActor) : AimPoint(keyActor);
        if (walkMode == WALK_PICKPOCKET) to.z -= 15;
        float flat = Dist2D(eye, to);
        TurnToward(eye, to, (std::max)(-1.4f, (std::min)(1.4f, atan2f(to.z - eye.z, (std::max)(flat, 1.0f)))), dt, nullptr);
        HoldForward(false);
        return;
    }
    // Close behind the person to take down: go straight at them.
    if (walkMode != WALK_GOTO && goalActor && Dist2D(pos, ActorPos(goalActor)) < 300 && fabsf(ActorPos(goalActor).z - pos.z) < 150 &&
        Behind(goalActor, pos)) {
        float left = TurnToward(eye, ActorPos(goalActor), 0, dt, nullptr);
        HoldForward(fabsf(left) < 1.0f);
        return;
    }
    if (routeDone || routeNext >= route.size()) return;
    DWORD tick = GetTickCount();
    if (tick < sideUntil) { HoldForward(false); return; }     // stepping back and aside from a snag
    // 70 cm ahead: enough to round corners smoothly without the body catching the wall at them. Walls within 70 cm
    // (the mesh's outer edges) push the heading away, so the walk keeps off them and down the middle of doorways.
    Vec to = LookAhead(pos, 70);
    float dx = to.x - pos.x, dy = to.y - pos.y, dl = sqrtf(dx * dx + dy * dy);
    // Heading for a climb or a drop: go straight at the edge (no push off it, and pressing against a ledge while
    // mantling is not being blocked).
    bool nearJump = route[routeNext].mark.jump && Dist2D(pos, route[routeNext].at) < 300;
    if (nearJump) to = route[routeNext].at;
    else if (dl > 1) {
        dx /= dl; dy /= dl;
        Vec push = NavWallPush(pos, 70);
        dx += push.x * 0.9f; dy += push.y * 0.9f;
        float l2 = sqrtf(dx * dx + dy * dy);
        if (l2 > 0.05f) { to.x = pos.x + dx / l2 * 100; to.y = pos.y + dy / l2 * 100; }
    }
    float left = TurnToward(eye, to, 0, dt, nullptr);
    HoldForward(fabsf(left) < 1.6f);         // only a turn-around stops the feet
    // Walking into something the mesh doesn't know (a crate, a door leaf, a person): W held but hardly moving.
    static Prop velProp; static DWORD velCls, slowSince;
    if (ClassOf(player.pawn) != velCls) { velCls = ClassOf(player.pawn); velProp = PropOf(player.pawn, "Velocity"); }
    if (velProp.ok && walkKeyDown && tick - walkKeyDownAt > 600 && !slideKey && !nearJump) {
        Vec v = VecAt(player.pawn + velProp.off);
        if (sqrtf(v.x * v.x + v.y * v.y) < 50) { if (!slowSince) slowSince = tick; else if (tick - slowSince > 350) { walkBlocked = true; slowSince = 0; } }
        else slowSince = 0;
    } else slowSince = 0;
}
static void SafeSteer() { ReleaseTaps(false); __try { Steer(); } __except (EXCEPTION_EXECUTE_HANDLER) { HoldForward(false); } }

// ---------- the 40 ms tick ----------
static void Takedown(DWORD now) {
    DWORD t = goalActor;
    if (strikeAt) {
        if (strikeDown && now - strikeAt > 120) { strikeDown = false; SendLeftButton(false); }
        if (!PawnAlive(t)) {
            if (keyActor && lootFrom == t) {     // down: now loot the key from the body
                if (strikeDown) { strikeDown = false; SendLeftButton(false); }
                strikeAt = 0; walkMode = WALK_GOTO; goalActor = keyActor; routeDone = true; routeActor = t; pickAt = 0;
                Speak(L"Taken down. Looting the key", false);
                return;
            }
            PlaySfx(SFX_ARRIVE); StopWalking(L"Takedown done"); goalActor = 0; return;
        }
        if (now - strikeAt > 2500) { StopWalking(L"Takedown failed, still standing"); return; }
        return;
    }
    if (!PawnAlive(t)) {
        if (keyActor && lootFrom == t) { walkMode = WALK_GOTO; goalActor = keyActor; routeActor = 0; return; }   // already down: walk to the body
        StopWalking(L"Target is down. Takedown stopped"); return;
    }
    // Log the person's awareness whenever it changes, to learn which fields mean "spotted".
    {
        static std::string lastSnap;
        static const std::initializer_list<const char*> keys = { "alert", "aware", "combat", "threat", "target", "enemy", "attack", "hostil", "state", "mode", "investig", "suspic", "detect" };
        std::string snap = FieldsLike(t, keys) + " | AI:" + FieldsLike(ObjField(t, "Controller"), keys);
        if (snap != lastSnap) { lastSnap = snap; Log("Awareness:" + snap.substr(0, 1500)); }
    }
    // Seen: the guard's AI has the player as its Enemy. A takedown is no longer silent then.
    DWORD enemy = ObjField(ObjField(t, "Controller"), "Enemy");
    if (enemy && (enemy == player.pawn || enemy == player.ownPawn)) {
        LogAwareness(t, "spotted");
        PlaySfx(SFX_STUCK); StopWalking(L"Spotted. Takedown stopped"); return;
    }
    // Sneak: Dishonored's sneak key (C) toggles it, so tap it only while not sneaking, and at most twice.
    if (!Sneaking() && now - crouchTapAt > 1200 && crouchTaps < (SneakKnown() ? 2 : 1)) {
        crouchTapAt = now; crouchTaps++; Tap(SC_C);
        Log("Takedown: sneak key pressed");
    }
    Vec pos = player.pos, at = ActorPos(t);
    if (walkMode == WALK_PICKPOCKET && keyActor && (pickAt || (Dist2D(pos, at) < 120 && fabsf(pos.z - at.z) < 150 && Behind(t, pos)))) {
        PickUpKey(now);                       // close behind them: take the key off their belt
        return;
    }
    if (walkMode == WALK_TAKEDOWN && Dist2D(pos, at) < 150 && fabsf(pos.z - at.z) < 150 && Behind(t, pos)) {
        HoldForward(false);
        strikeAt = now; strikeDown = true; SendLeftButton(true);
        Log("Takedown strike at " + std::to_string((int)Dist2D(pos, at)) + " cm");
        LogAwareness(t, "strike");
        return;
    }
    if (routeDone && now - routeAt > 400) routeActor = 0;   // reached the spot behind them but they moved: plan again
}
static void Walk(bool active) {
    if (!walking) return;
    if (!active) { StopWalking(walkMode == WALK_TAKEDOWN ? L"Takedown stopped" : L"Auto walk stopped"); return; }
    DWORD now = GetTickCount();
    if (sideKey && now >= sideUntil) { ReleaseSide(); walkCheckAt = now; walkCheckPos = player.pos; }
    if (slideKey && now >= slideUntil) { SendKey(slideKey, false); slideKey = 0; }
    // Your own A, S or D stops it (not the mod's own step aside or slide, which hold them for a moment).
    if (!sideKey && !slideKey && now - sideUntil > 300 && now - slideUntil > 300)
        for (int vk : { 'A', 'S', 'D' }) if (GetAsyncKeyState(vk) & 0x8000) {
            StopWalking(walkMode == WALK_TAKEDOWN ? L"Takedown stopped" : L"Auto walk stopped"); return;
        }
    if (sideKey) return;
    // Blocked by something the mesh doesn't know: keep walking and slide sideways past it for 0.4 s, to the side
    // with more room (fewer walls near), leaning to where the route turns; the other side the next time.
    if (walkBlocked) {
        walkBlocked = false;
        if (!flipDoor && TryDoor(now)) return;      // a door right there: open it, or close and reopen it
        if (!slideKey && !climbUntil && !flipDoor && now >= pauseUntil && routeNext < route.size()) {
            static DWORD lastSlideAt; static bool lastRight;
            float y = player.yaw * (2 * PI / 65536.0f), rx = -sinf(y), ry = cosf(y);
            Vec pr{ player.pos.x + rx * 60, player.pos.y + ry * 60, player.pos.z }, pl{ player.pos.x - rx * 60, player.pos.y - ry * 60, player.pos.z };
            Vec wr = NavWallPush(pr, 70), wl = NavWallPush(pl, 70);
            float roomR = -sqrtf(wr.x * wr.x + wr.y * wr.y), roomL = -sqrtf(wl.x * wl.x + wl.y * wl.y);
            float turn = RelAngle(LookAhead(player.pos, 250));
            bool right = roomR + (turn > 0 ? 0.3f : 0) >= roomL + (turn < 0 ? 0.3f : 0);
            if (now - lastSlideAt < 2500) right = !lastRight;       // the same snag again: try the other side
            lastSlideAt = now; lastRight = right;
            slideKey = right ? 0x20 /* D */ : 0x1E /* A */;
            SendKey(slideKey, true); slideUntil = now + 400; slides++;
            Log(std::string("Blocked: sliding ") + (right ? "right" : "left"));
        }
    }
    // Hurt: someone has found you and is fighting (guards' awareness fields stay quiet even then). Walking on would
    // only take you through them, so stop and say so.
    {
        int hp = IntField(player.pawn, "Health");
        if (player.pawn != walkHpPawn) { walkHpPawn = player.pawn; walkHp = hp; }
        if (hp < walkHp) {
            walkHp = hp;
            PlaySfx(SFX_STUCK);
            StopWalking(walkMode == WALK_PICKPOCKET ? L"Taking damage. Pickpocket stopped" :
                        walkMode == WALK_TAKEDOWN ? L"Taking damage. Takedown stopped" : L"Taking damage. Auto walk stopped");
            return;
        }
        walkHp = hp;
    }
    if (spaceUpAt && now >= spaceUpAt) ReleaseSpace();
    // The game's own hint to crouch ("Press [C] to enter stealth mode"), shown at a crawlspace, in the last few
    // seconds: crouch (not while jumping, which would stand you up again).
    if (walkMode == WALK_GOTO && !spaceUpAt && now - hudHintAt < 5000 && HasText(hudHint, L"[c]") && !Sneaking()) {
        static DWORD hintCrouchAt;
        if (now - hintCrouchAt > 3000) { hintCrouchAt = now; Tap(SC_C); Log("Crouching, as the game hints"); }
    }
    if (walkMode != WALK_GOTO) {
        Takedown(now);
        if (!walking || strikeAt || (walkMode == WALK_PICKPOCKET && pickAt)) return;
    } else if (ClimbStep(now)) return;
    else if (routeDone) {
        if (keyActor) { PickUpKey(now); return; }
        if (routeActor && StartClimb(AimPoint(routeActor))) return;
        if (routePartial && Explore(now)) return;
        if (routePartial && exploreTries) Speak(L"No way found. You may need to climb, swim or blink there yourself", false);
        StopWalking(nullptr); if (routeActor) StartAim(routeActor); return;
    }
    if (now - hudInteractionAt < 300 && HasText(hudInteraction, L"close") && IsDoorName(hudInteraction.substr(0, hudInteraction.find(L','))))
        doorOpenSeenAt = now;
    if (FlipStep(now)) return;
    JumpStep(now);
    // Heading straight while off the mesh: back on walkable floor, plan a proper route again.
    if (routeOffMesh && now - routeAt > 800 && NavUnderfoot(player.pos)) { Log("Back on walkable floor"); routeActor = 0; }
    if (DoorStep(now) || !walking) return;
    if (routeNext >= route.size()) { HoldForward(false); return; }
    if (now - walkCheckAt > 2000) {
        // Stuck: less than half a metre nearer the end of the route in 2 seconds (stepping aside doesn't count).
        static float lastLeft; static DWORD lastPlan;
        float left = RouteLeft();
        bool replanned = routeAt != lastPlan && !routeOffMesh;   // the off-mesh line is re-drawn often: not a new way
        bool stuck = !replanned && walkKeyDown && lastLeft - left < 50;
        lastLeft = left; lastPlan = routeAt;
        // An open door whose leaf is in the way: close it and open it again, and it swings away from you (doors
        // open away from whoever opens them). The crosshair offered "Close" on a door in the last few seconds.
        if (stuck && TryDoor(now)) return;
        // Off the mesh and stuck: pushing straight on won't find the gap, so try climbs and hops in turn toward the
        // target, either side and behind (Explore); a height change, or floor underfoot, starts planning again.
        if (stuck && routeOffMesh && walkMode == WALK_GOTO) {
            if (Explore(now)) { walkCheckAt = now; walkCheckPos = player.pos; return; }
            PlaySfx(SFX_STUCK);
            StopWalking(L"Could not find a way on from here. You may need to climb, crouch or blink yourself");
            return;
        }
        if (stuck) {
            // First step back and to the side the route turns to (off a corner or a doorframe), then the other
            // side, then jump (holding Space also climbs a ledge), then plan again. A jump is noisy, so a
            // takedown skips it.
            ++walkStuck;
            Log("Auto-walk stuck at " + std::to_string((int)player.pos.x) + "," + std::to_string((int)player.pos.y) + "," +
                std::to_string((int)player.pos.z) + ", next beacon " + (routeNext < route.size() ?
                std::to_string((int)route[routeNext].at.x) + "," + std::to_string((int)route[routeNext].at.y) + "," + std::to_string((int)route[routeNext].at.z) : "none"));
            if (walkStuck <= 2) {
                // The side the route turns to first, the other side on the second try.
                static bool firstRight;
                if (walkStuck == 1) firstRight = routeNext >= route.size() || RelAngle(LookAhead(player.pos, 250)) >= 0;
                bool right = walkStuck == 1 ? firstRight : !firstRight;
                sideKey = right ? 0x20 /* D */ : 0x1E /* A */;
                SendKey(0x1F /* S */, true); SendKey(sideKey, true);
                sideUntil = now + 450;
                Log(std::string("Auto-walk stuck, stepping back and ") + (right ? "right" : "left"));
            }
            else if (walkStuck == 3 && walkMode == WALK_GOTO) { HoldSpace(500); Log("Auto-walk stuck, jumping"); }
            else if (walkStuck == 4 && !Sneaking()) { Tap(SC_C); Log("Auto-walk stuck, crouching (a low gap)"); }
            else if (walkStuck <= 5) { routeActor = 0; Log("Auto-walk stuck, planning again"); }
            else { PlaySfx(SFX_STUCK); StopWalking(L"Stuck. Auto walk stopped"); return; }
        } else walkStuck = 0;
        walkCheckAt = now; walkCheckPos = player.pos;
    }
}

// ---------- keys ----------
enum { WK_NEARBY, WK_PEOPLE, WK_OBJECTIVE, WK_NEXT_TARGET, WK_BEACONS, WK_PAGEUP, WK_PAGEDOWN, WK_HOME, WK_COUNT };
static const int WORLD_VK[WK_COUNT] = { VK_OEM_1 /* ; */, VK_OEM_COMMA, VK_OEM_7 /* ' */, VK_OEM_5 /* \ */, VK_OEM_2 /* / */, VK_PRIOR, VK_NEXT, VK_HOME };
enum { KM_NONE, KM_PLAIN, KM_SHIFT, KM_CTRL, KM_ALT };
static volatile LONG worldKey[WK_COUNT];    // KM_*: pressed, and with which modifier
static DWORD WINAPI WorldKeyWatcher(void*) {
    bool down[WK_COUNT] = {};
    for (;;) {
        Sleep(15);
        bool front = GameInFront();
        bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
        for (int i = 0; i < WK_COUNT; i++) {
            bool now = front && (GetAsyncKeyState(WORLD_VK[i]) & 0x8000);
            if (now && !down[i]) InterlockedExchange(&worldKey[i], shift ? KM_SHIFT : ctrl ? KM_CTRL : alt ? KM_ALT : KM_PLAIN);
            down[i] = now;
        }
    }
}
static int TakeKey(int k) { return (int)InterlockedExchange(&worldKey[k], 0); }

static void StartWorld() {
    ReleaseModKeys();
    LoadSettings();
    ApplyVoice();
    LoadSounds();
    CloseHandle(CreateThread(nullptr, 0, AudioWorker, nullptr, 0, nullptr));
    CloseHandle(CreateThread(nullptr, 0, MenuKeyWatcher, nullptr, 0, nullptr));
    CloseHandle(CreateThread(nullptr, 0, WorldKeyWatcher, nullptr, 0, nullptr));
}

// ---------- per frame ----------
static DWORD lastWorldTick, lastTargetTick;
static bool hadPlayer;
static void WorldTick() {
    DWORD now = GetTickCount();
    if (now - lastWorldTick < 40) return;
    lastWorldTick = now;
    if (MenuFrame()) {             // the mod menu has the keys while it is open; beacons and auto-walk wait
        StopWalking(nullptr);
        for (int k = 0; k < WK_COUNT; k++) TakeKey(k);
        std::lock_guard<std::mutex> lk(audioLock); tone = Tone();
        return;
    }
    if (U32(G_GFX_ENGINE) == 0 || ObjCount() == 0 || !LoadClasses()) return;
    UpdatePlayer();
    if (!player.ok) {
        if (hadPlayer) {
            hadPlayer = false; things.clear(); scanning.clear(); scanIndex = 0; targets.clear(); announced.clear();
            routeActor = 0; goalActor = 0; entries.clear(); category = CAT_QUEST; NavReset();
        }
        StopWalking(nullptr);
        for (int k = 0; k < WK_COUNT; k++) TakeKey(k);
        Beacons(false);
        return;
    }
    hadPlayer = true;
    if (player.jumped) {           // possession or a blink: plan from the new place, and don't count it as stuck
        player.jumped = false;
        routeActor = 0; walkCheckPos = player.pos; walkCheckAt = now; walkStuck = 0;
        if (walking && walkMode == WALK_TAKEDOWN && Possessing()) StopWalking(L"Takedown stopped");
    }
    ScanStep();
    if (now - lastTargetTick > 500) {
        lastTargetTick = now;
        UpdateTargets();
        if (!QuestTarget()) {
            selectedTarget = targets.empty() ? 0 : targets[0].actor;
            if (selectedTarget) Log("Objective target " + Hex(selectedTarget) + " \"" + Utf8(targets[0].task) + "\"");
        }
    }
    bool overlay = OverlayOpen();
    bool active = !player.paused && GameInFront() && !overlay;
    if (active && settings.pickupNotes) AnnounceClose();

    if (TakeKey(WK_NEARBY)) SayNearby(false);
    if (TakeKey(WK_PEOPLE)) SayNearby(true);
    if (TakeKey(WK_OBJECTIVE)) SayGoal();
    if (TakeKey(WK_NEXT_TARGET)) {
        if (targets.empty()) Speak(L"No marked objective");
        else {
            size_t i = 0;
            while (i < targets.size() && targets[i].actor != selectedTarget) i++;
            i = goalActor ? (i < targets.size() ? i : 0) : (i + 1) % targets.size();
            selectedTarget = targets[i].actor; goalActor = 0; category = CAT_QUEST; entries.clear();
            Speak(L"Quest target " + std::to_wstring(i + 1) + L" of " + std::to_wstring(targets.size()) + L": " +
                  targets[i].task + L". " + Where(ActorPos(targets[i].actor)));
        }
    }
    auto toggleNav = [] {
        beaconsOn = !beaconsOn;
        PlaySfx(beaconsOn ? SFX_ON : SFX_OFF);
        Speak(beaconsOn ? L"Navigation sound on" : L"Navigation sound off");
        routeActor = 0;
    };
    if (TakeKey(WK_BEACONS)) toggleNav();
    if (int k = TakeKey(WK_PAGEUP)) { if (k == KM_SHIFT) ChangeCategory(-1); else ChangeEntry(-1); }
    if (int k = TakeKey(WK_PAGEDOWN)) { if (k == KM_SHIFT) ChangeCategory(1); else ChangeEntry(1); }
    if (int k = TakeKey(WK_HOME)) {
        if ((k == KM_SHIFT || k == KM_CTRL) && walking)
            StopWalking(walkMode == WALK_TAKEDOWN ? L"Takedown stopped" : L"Auto walk stopped");
        else if (k == KM_SHIFT) StartWalking();
        else if (k == KM_CTRL) StartTakedown();
        else if (k == KM_ALT) toggleNav();
        else SayGoal();
    }
    // Auto-walk needs the beacons' route even when the beacon sound is off.
    bool on = beaconsOn;
    if (walking) beaconsOn = true;
    Beacons(active);
    beaconsOn = on;
    if (walking && !on) { std::lock_guard<std::mutex> lk(audioLock); tone.on = false; }
    if (walking && overlay && !player.paused && GameInFront()) {
        // A tutorial or note window opened on the way: wait for it to close, then carry on.
        HoldForward(false); walkCheckAt = now; walkCheckPos = player.pos;
    } else Walk(active);
    AimTick(active);
}
static bool SafeWorldTick() {
    __try { WorldTick(); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void WorldFrame() {
    static int faults;
    if (faults > 20) return;
    if (!SafeWorldTick() && ++faults) { Log("World reading faulted (" + std::to_string(faults) + ")"); StopWalking(nullptr); }
    SafeSteer();                   // every frame, between the 40 ms ticks
}
