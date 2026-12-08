// Dishonored Access Setup: one exe that installs the mod into a Steam copy of Dishonored.
// It finds the game through Steam's library list (or asks for the folder), copies the mod next to Dishonored.exe,
// and makes the mod's sounds from that PC's own game files: it picks the UI sounds out of the game's Wwise banks
// (the same choices as research/sounds.py) and converts them to WAV with the bundled vgmstream.
// Every question is a standard Windows message box or folder dialog, so screen readers read it.
// Run it again to update or remove the mod.
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>
#include "resource.h"

static const wchar_t* TITLE = L"Dishonored Access Setup";
static const DWORD EXE_TIMESTAMP = 0x620EAE07;

// /quiet installs or updates without questions (for testing); every message also goes to dhaccess-setup.log.
static bool quiet;
static std::wstring logPath;
static void SetupLog(const std::wstring& s) {
    if (logPath.empty()) return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, logPath.c_str(), L"a, ccs=UTF-8") == 0 && f) { fwprintf(f, L"%s\n", s.c_str()); fclose(f); }
}
static int Ask(const std::wstring& text, UINT flags) {
    SetupLog(text);
    if (quiet) { UINT t = flags & 0xF; return t == MB_YESNOCANCEL ? IDYES : t == MB_OKCANCEL ? IDOK : IDOK; }
    return MessageBoxW(nullptr, text.c_str(), TITLE, flags | MB_SETFOREGROUND);
}
static bool Exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static std::vector<BYTE> ReadAll(const std::wstring& path) {
    std::vector<BYTE> d;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return d;
    LARGE_INTEGER sz; GetFileSizeEx(f, &sz);
    d.resize((size_t)sz.QuadPart);
    DWORD got = 0; ReadFile(f, d.data(), (DWORD)d.size(), &got, nullptr); CloseHandle(f);
    d.resize(got);
    return d;
}
static bool WriteAll(const std::wstring& path, const void* data, size_t n) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD w = 0; BOOL ok = WriteFile(f, data, (DWORD)n, &w, nullptr); CloseHandle(f);
    return ok && w == n;
}
static bool WriteResource(int id, const std::wstring& path) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return false;
    HGLOBAL g = LoadResource(nullptr, r);
    return g && WriteAll(path, LockResource(g), SizeofResource(nullptr, r));
}

// ---------- finding the game ----------
static std::wstring Widen(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0'); MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n); return w;
}
static std::wstring GameDirIn(std::wstring folder) {
    // Accepts the Dishonored folder, its Binaries folder, or Binaries\Win32 itself.
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) folder.pop_back();
    for (const wchar_t* sub : { L"\\Binaries\\Win32", L"\\Win32", L"" })
        if (Exists(folder + sub + L"\\Dishonored.exe")) return folder + sub;
    return std::wstring();
}
static std::wstring FindGame() {
    std::vector<std::wstring> libs;
    wchar_t steam[MAX_PATH] = {}; DWORD n = sizeof(steam);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, steam, &n) == ERROR_SUCCESS) {
        std::wstring s = steam; for (auto& c : s) if (c == L'/') c = L'\\';
        libs.push_back(s);
        // steamapps\libraryfolders.vdf lists every Steam library: lines like "path"  "D:\\SteamLibrary"
        std::vector<BYTE> vdf = ReadAll(s + L"\\steamapps\\libraryfolders.vdf");
        std::string t(vdf.begin(), vdf.end());
        for (size_t p = t.find("\"path\""); p != std::string::npos; p = t.find("\"path\"", p + 6)) {
            size_t a = t.find('"', p + 6), b = a == std::string::npos ? a : t.find('"', a + 1);
            if (b == std::string::npos) break;
            std::string v = t.substr(a + 1, b - a - 1), u;
            for (size_t i = 0; i < v.size(); i++) { if (v[i] == '\\' && i + 1 < v.size() && v[i + 1] == '\\') i++; u += v[i]; }
            libs.push_back(Widen(u));
        }
    }
    for (const wchar_t* d : { L"C:\\Program Files (x86)\\Steam", L"C:\\Program Files\\Steam" }) libs.push_back(d);
    for (const auto& l : libs) {
        std::wstring g = GameDirIn(l + L"\\steamapps\\common\\Dishonored");
        if (!g.empty()) return g;
    }
    return std::wstring();
}
static std::wstring PickFolder() {
    BROWSEINFOW bi = {};
    bi.lpszTitle = L"Choose the Dishonored folder (the one that holds Binaries and DishonoredGame).";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&bi);
    if (!id) return std::wstring();
    wchar_t path[MAX_PATH] = {};
    SHGetPathFromIDListW(id, path); CoTaskMemFree(id);
    return path;
}
static DWORD ExeTimestamp(const std::wstring& exe) {
    std::vector<BYTE> d = ReadAll(exe);
    if (d.size() < 0x400) return 0;
    DWORD pe = *(DWORD*)&d[0x3C];
    return pe + 12 < d.size() ? *(DWORD*)&d[pe + 8] : 0;
}
static bool IsOurDll(const std::wstring& path) {
    std::vector<BYTE> d = ReadAll(path);
    const char tag[] = "Dishonored Access";
    return std::search(d.begin(), d.end(), tag, tag + sizeof(tag) - 1) != d.end();
}

// ---------- game sounds ----------
// mod sound -> bank, Wwise event, which media of the event. Keep in step with research/sounds.py.
struct SoundPick { const wchar_t* file; const wchar_t* bank; const char* event; int which; };
static const SoundPick SOUNDS[] = {
    { L"ping", L"Bank_UI.pck", "UI_Move", 0 },          { L"step", L"Bank_UI.pck", "UI_Confirmation", 0 },
    { L"corner", L"Bank_UI.pck", "UI_Change", 0 },      { L"arrive", L"Bank_UI_Objective.pck", "UI_Objective_Task_Succes", 0 },
    { L"on", L"Bank_UI.pck", "UI_J_MarkerOn", 1 },      { L"off", L"Bank_UI.pck", "UI_J_MarkerOff", 0 },
    { L"open", L"Bank_UI.pck", "UI_OpenScreen", 0 },    { L"close", L"Bank_UI.pck", "UI_CloseScreen", 0 },
    { L"adjust", L"Bank_UI.pck", "UI_ChangeSubTab", 0 }, { L"stuck", L"Bank_UI.pck", "UI_Failure", 0 },
};
static DWORD Fnv(const char* s) {     // Wwise IDs are 32-bit FNV-1 of the lowercase name
    DWORD h = 2166136261u;
    for (; *s; s++) { h *= 16777619u; h ^= (BYTE)tolower((BYTE)*s); }
    return h;
}
struct Bank {
    std::vector<BYTE> d;
    std::map<DWORD, std::pair<BYTE, std::pair<size_t, size_t>>> objs;   // id -> type, (body offset, length)
    std::map<DWORD, std::pair<size_t, size_t>> embedded;                 // media id -> (offset, length)
    DWORD U(size_t at) const { return at + 4 <= d.size() ? *(const DWORD*)&d[at] : 0; }
    size_t Find(const char* tag, size_t from) const {
        for (size_t i = from; i + 4 <= d.size(); i++) if (!memcmp(&d[i], tag, 4)) return i;
        return std::string::npos;
    }
    bool Load(const std::wstring& path) {
        d = ReadAll(path);
        if (d.size() < 16) return false;
        for (size_t i = Find("HIRC", 0); i != std::string::npos; i = Find("HIRC", i + 4)) {
            DWORD n = U(i + 8); size_t p = i + 12;
            if (n > 100000) continue;
            for (DWORD k = 0; k < n && p + 9 <= d.size(); k++) {
                BYTE t = d[p]; DWORD l = U(p + 1), id = U(p + 5);
                objs[id] = { t, { p + 9, l >= 4 ? l - 4 : 0 } };
                p += 5 + l;
            }
        }
        for (size_t i = Find("DIDX", 0); i != std::string::npos; i = Find("DIDX", i + 4)) {
            DWORD sz = U(i + 4);
            size_t j = Find("DATA", i + 8 + sz - 4);
            if (j == std::string::npos) continue;
            for (DWORD k = 0; k + 12 <= sz; k += 12) embedded[U(i + 8 + k)] = { j + 8 + U(i + 12 + k), U(i + 16 + k) };
        }
        return !objs.empty();
    }
    void Media(DWORD id, std::vector<DWORD>& out, std::map<DWORD, bool>& seen, int depth = 0) const {
        auto it = objs.find(id);
        if (it == objs.end() || seen[id] || depth > 6) return;
        seen[id] = true;
        BYTE t = it->second.first; size_t b = it->second.second.first, l = it->second.second.second;
        if (t == 3) Media(U(b + 2), out, seen, depth + 1);                       // action -> target
        else if (t == 2) out.push_back(U(b + 8));                                // sound -> source id
        else if (t == 4) { DWORD n = U(b); for (DWORD k = 0; k < n && k < 64; k++) Media(U(b + 4 + 4 * k), out, seen, depth + 1); }
        else for (size_t k = 0; k + 4 <= l; k++) {                                // containers: any child ids
            DWORD v = U(b + k);
            auto c = objs.find(v);
            if (v != id && c != objs.end() && (c->second.first == 2 || c->second.first == 5 || c->second.first == 6 || c->second.first == 7))
                Media(v, out, seen, depth + 1);
        }
    }
    bool Wem(DWORD id, std::vector<BYTE>& out) const {
        auto e = embedded.find(id);
        if (e != embedded.end() && e->second.first + e->second.second <= d.size()) {
            out.assign(d.begin() + e->second.first, d.begin() + e->second.first + e->second.second); return true;
        }
        // Streamed media: the AKPK file table holds id, block size, size, start block, language.
        size_t lim = (std::min)(d.size(), (size_t)0x40000);
        for (size_t i = 0; i + 20 <= lim; i += 4) {
            if (U(i) != id) continue;
            DWORD bs = U(i + 4), size = U(i + 8), start = U(i + 12);
            size_t off = bs ? (size_t)start * bs : start;
            if (size && off + size <= d.size() && !memcmp(&d[off], "RIFF", 4)) { out.assign(d.begin() + off, d.begin() + off + size); return true; }
        }
        return false;
    }
};
static bool Run(const std::wstring& cmd, const std::wstring& dir) {
    STARTUPINFOW si = { sizeof(si) }; si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi = {};
    std::wstring c = cmd;
    if (!CreateProcessW(nullptr, &c[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) return false;
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 1; GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
    return code == 0;
}
static const int VGM_FILES[][2] = { { IDR_VGM_CLI, 0 }, { IDR_VGM_VORBIS, 1 }, { IDR_VGM_MPG123, 2 }, { IDR_VGM_AVCODEC, 3 },
                                    { IDR_VGM_AVFORMAT, 4 }, { IDR_VGM_AVUTIL, 5 }, { IDR_VGM_CELT61, 6 }, { IDR_VGM_CELT110, 7 },
                                    { IDR_VGM_SPEEX, 8 }, { IDR_VGM_SWRESAMPLE, 9 } };
static const wchar_t* VGM_NAMES[] = { L"vgmstream-cli.exe", L"libvorbis.dll", L"libmpg123-0.dll", L"avcodec-vgmstream-63.dll",
                                      L"avformat-vgmstream-63.dll", L"avutil-vgmstream-61.dll", L"libcelt-0061.dll", L"libcelt-0110.dll",
                                      L"libspeex-1.dll", L"swresample-vgmstream-7.dll" };
// Returns how many sounds were made.
static int MakeSounds(const std::wstring& gameRoot, const std::wstring& win32) {
    wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp);
    std::wstring work = std::wstring(tmp) + L"DishonoredAccessSetup-" + std::to_wstring(GetCurrentProcessId());
    CreateDirectoryW(work.c_str(), nullptr);
    for (auto& f : VGM_FILES) WriteResource(f[0], work + L"\\" + VGM_NAMES[f[1]]);
    std::wstring out = win32 + L"\\sounds";
    CreateDirectoryW(out.c_str(), nullptr);
    std::map<std::wstring, Bank> banks;
    int made = 0;
    for (const SoundPick& s : SOUNDS) {
        Bank& b = banks[s.bank];
        if (b.d.empty() && !b.Load(gameRoot + L"\\DishonoredGame\\CookedPCConsole\\" + s.bank)) continue;
        std::vector<DWORD> ids; std::map<DWORD, bool> seen;
        b.Media(Fnv(s.event), ids, seen);
        std::vector<BYTE> wem;
        if (s.which >= (int)ids.size() || !b.Wem(ids[s.which], wem)) continue;
        std::wstring in = work + L"\\" + s.file + L".wem", wav = out + L"\\" + s.file + L".wav";
        if (!WriteAll(in, wem.data(), wem.size())) continue;
        SetupLog(std::wstring(L"Sound ") + s.file + L": " + std::to_wstring(wem.size()) + L" bytes");
        if (Run(L"\"" + work + L"\\vgmstream-cli.exe\" -o \"" + wav + L"\" \"" + in + L"\"", work) && Exists(wav)) made++;
        DeleteFileW(in.c_str());
    }
    for (auto* n : VGM_NAMES) DeleteFileW((work + L"\\" + n).c_str());
    RemoveDirectoryW(work.c_str());
    return made;
}

// ---------- install / remove ----------
static bool GameRunning() {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e = { sizeof(e) };
    bool found = false;
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e)) if (!_wcsicmp(e.szExeFile, L"Dishonored.exe")) found = true;
    CloseHandle(s);
    return found;
}
static void Remove(const std::wstring& win32) {
    DeleteFileW((win32 + L"\\dinput8.dll").c_str());
    DeleteFileW((win32 + L"\\nvdaControllerClient.dll").c_str());
    WIN32_FIND_DATAW fd; HANDLE h = FindFirstFileW((win32 + L"\\sounds\\*.wav").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) { do DeleteFileW((win32 + L"\\sounds\\" + fd.cFileName).c_str()); while (FindNextFileW(h, &fd)); FindClose(h); }
    RemoveDirectoryW((win32 + L"\\sounds").c_str());
    DeleteFileW((win32 + L"\\Dishonored Access README.txt").c_str());
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR cmd, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    quiet = cmd && wcsstr(cmd, L"/quiet");
    { wchar_t tmp[MAX_PATH]; GetTempPathW(MAX_PATH, tmp); logPath = std::wstring(tmp) + L"dhaccess-setup.log"; DeleteFileW(logPath.c_str()); }
    std::wstring win32 = FindGame();
    if (win32.empty()) {
        if (Ask(L"Setup could not find Dishonored in your Steam libraries.\n\nPress OK to choose the Dishonored folder yourself, or Cancel to quit.", MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 1;
        for (;;) {
            std::wstring pick = PickFolder();
            if (pick.empty()) return 1;
            win32 = GameDirIn(pick);
            if (!win32.empty()) break;
            if (Ask(L"That folder does not have Dishonored.exe in it.\n\nPress OK to choose again, or Cancel to quit.", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return 1;
        }
    }
    std::wstring gameRoot = win32.substr(0, win32.rfind(L"\\Binaries"));
    std::wstring dll = win32 + L"\\dinput8.dll";
    bool installed = Exists(dll) && IsOurDll(dll);
    if (installed) {
        int r = Ask(L"Dishonored Access is already installed in:\n" + win32 +
                    L"\n\nPress Yes to update it, No to remove it, or Cancel to quit.", MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL) return 0;
        if (GameRunning()) { Ask(L"Please close Dishonored first, then run Setup again.", MB_OK | MB_ICONWARNING); return 1; }
        if (r == IDNO) {
            Remove(win32);
            Ask(L"Dishonored Access has been removed. Your settings file, dhaccess.ini, was kept.", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
    } else {
        std::wstring q = L"Setup will install Dishonored Access into:\n" + win32 + L"\n\nPress OK to install, or Cancel to quit.";
        if (ExeTimestamp(win32 + L"\\Dishonored.exe") != EXE_TIMESTAMP)
            q = L"Warning: this Dishonored.exe is not the Steam version the mod was made for, so the mod will only say that the game version is not supported.\n\n" + q;
        if (Ask(q, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return 0;
        if (GameRunning()) { Ask(L"Please close Dishonored first, then run Setup again.", MB_OK | MB_ICONWARNING); return 1; }
        if (Exists(dll)) {
            if (Ask(L"Another mod's dinput8.dll is already in the game folder. Setup will rename it to dinput8.dll.bak.\n\nPress OK to continue, or Cancel to quit.", MB_OKCANCEL | MB_ICONWARNING) != IDOK) return 0;
            MoveFileExW(dll.c_str(), (dll + L".bak").c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }
    bool ok = WriteResource(IDR_MOD_DLL, dll) && WriteResource(IDR_NVDA_DLL, win32 + L"\\nvdaControllerClient.dll");
    WriteResource(IDR_README, win32 + L"\\Dishonored Access README.txt");
    if (!ok) {
        Ask(L"Setup could not copy the mod into the game folder. If Dishonored is under Program Files, right-click Setup and choose Run as administrator.", MB_OK | MB_ICONERROR);
        return 1;
    }
    int sounds = MakeSounds(gameRoot, win32);
    std::wstring done = L"Dishonored Access is installed.\n\n";
    done += sounds == 10 ? L"All 10 game sounds were made from your copy of the game."
                         : L"Only " + std::to_wstring(sounds) + L" of 10 game sounds could be made; the mod uses built-in tones for the rest.";
    done += L"\n\nStart Dishonored and you will hear \"Dishonored Access loaded\". Press F6 in the game for the mod menu. "
            L"The keys are listed in \"Dishonored Access README.txt\" in:\n" + win32;
    Ask(done, MB_OK | MB_ICONINFORMATION);
    return 0;
}
