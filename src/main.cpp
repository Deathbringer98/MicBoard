// MicBoard: a soundboard that plays clips into your microphone through a virtual cable.
#include "audio.h"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace {

enum {
    kMicCombo = 100, kCableCombo, kMonCombo, kHearCheck, kSoundVol, kMicVol, kList,
    kAdd, kRemove, kPlay, kStopBtn, kSoundKey, kStopKey, kMeter, kStatus,
    kStopHotkeyId = 9000, kTimer = 1
};

struct Sound {
    std::wstring path, name;
    WORD hotkey = 0;     // low byte = key, high byte = HOTKEYF_ flags
    bool hotkeyOk = true;
    Pcm pcm;
};

HWND g_wnd, g_mic, g_cable, g_mon, g_hear, g_soundVol, g_micVol, g_list, g_soundKey, g_stopKey,
     g_meter, g_status;
HWND g_labels[7];
HWND g_buttons[4];
HFONT g_font;
int g_dpi = 96;
Engine g_engine;
std::vector<Sound> g_sounds;
std::vector<DeviceInfo> g_micDevs, g_cableDevs, g_monDevs;  // match combo rows after the first
WORD g_stopHotkey = 0;
bool g_settingKey = false;  // true while the code (not the user) changes a hotkey box
std::wstring g_cfgMic, g_cfgCable, g_cfgMon;

int S(int v) { return MulDiv(v, g_dpi, 96); }

std::wstring ExeDir() {
    wchar_t p[MAX_PATH];
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    std::wstring s = p;
    return s.substr(0, s.find_last_of(L'\\') + 1);
}

std::string Utf8(const std::wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring Wide(const std::string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

bool Contains(const std::wstring& s, const wchar_t* part) { return s.find(part) != std::wstring::npos; }

// Playback side of a virtual cable (what we send to).
bool IsCableInput(const std::wstring& name) {
    return Contains(name, L"Steam Streaming Microphone") || Contains(name, L"CABLE Input") ||
           Contains(name, L"VoiceMeeter Input");
}
// Recording side of a virtual cable (never use it as our microphone: it would loop).
bool IsCableOutput(const std::wstring& name) {
    return Contains(name, L"Steam Streaming Microphone") || Contains(name, L"CABLE Output") ||
           Contains(name, L"VoiceMeeter Output");
}

void SetStatus(const std::wstring& s) { SetWindowTextW(g_status, s.c_str()); }

std::wstring HotkeyText(WORD hk) {
    BYTE vk = LOBYTE(hk), f = HIBYTE(hk);
    if (!vk) return L"";
    std::wstring s;
    if (f & HOTKEYF_CONTROL) s += L"Ctrl+";
    if (f & HOTKEYF_SHIFT) s += L"Shift+";
    if (f & HOTKEYF_ALT) s += L"Alt+";
    LONG lp = (LONG)(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16);
    if (f & HOTKEYF_EXT) lp |= 1 << 24;
    wchar_t n[64];
    if (GetKeyNameTextW(lp, n, 64)) s += n;
    else s += L"Key " + std::to_wstring(vk);
    return s;
}

bool RegisterKey(int id, WORD hk) {
    BYTE vk = LOBYTE(hk), f = HIBYTE(hk);
    if (!vk) return true;
    UINT mods = MOD_NOREPEAT;
    if (f & HOTKEYF_CONTROL) mods |= MOD_CONTROL;
    if (f & HOTKEYF_SHIFT) mods |= MOD_SHIFT;
    if (f & HOTKEYF_ALT) mods |= MOD_ALT;
    return RegisterHotKey(g_wnd, id, mods, vk) != 0;
}

void RefreshRow(int i) {
    const Sound& s = g_sounds[i];
    std::wstring key = HotkeyText(s.hotkey);
    if (!s.hotkeyOk) key += L" (already in use)";
    std::wstring len = L"missing";
    if (s.pcm) {
        int sec = (int)(s.pcm->size() / 2 / kRate);
        wchar_t b[32];
        swprintf(b, 32, L"%d:%02d", sec / 60, sec % 60);
        len = b;
    }
    ListView_SetItemText(g_list, i, 0, (LPWSTR)s.name.c_str());
    ListView_SetItemText(g_list, i, 1, (LPWSTR)key.c_str());
    ListView_SetItemText(g_list, i, 2, (LPWSTR)len.c_str());
}

void RebuildList() {
    ListView_DeleteAllItems(g_list);
    for (int i = 0; i < (int)g_sounds.size(); i++) {
        LVITEMW it = {};
        it.mask = LVIF_TEXT;
        it.iItem = i;
        it.pszText = (LPWSTR)L"";
        ListView_InsertItem(g_list, &it);
        RefreshRow(i);
    }
}

void RegisterAllKeys() {
    static int registered = 0;
    for (int i = 0; i < registered; i++) UnregisterHotKey(g_wnd, i + 1);
    UnregisterHotKey(g_wnd, kStopHotkeyId);
    for (int i = 0; i < (int)g_sounds.size(); i++) {
        g_sounds[i].hotkeyOk = RegisterKey(i + 1, g_sounds[i].hotkey);
        RefreshRow(i);
    }
    registered = (int)g_sounds.size();
    if (!RegisterKey(kStopHotkeyId, g_stopHotkey)) SetStatus(L"The Stop hotkey is already used by another program.");
}

int Selected() { return ListView_GetNextItem(g_list, -1, LVNI_SELECTED); }

std::wstring ComboId(HWND combo, const std::vector<DeviceInfo>& devs) {
    int i = (int)SendMessageW(combo, CB_GETCURSEL, 0, 0);
    return i >= 1 && i <= (int)devs.size() ? devs[i - 1].id : L"";
}

void SaveConfig() {
    std::ofstream f((ExeDir() + L"MicBoard.cfg").c_str(), std::ios::binary | std::ios::trunc);
    if (!f) return;
    auto line = [&](const char* key, const std::wstring& v) { f << key << '=' << Utf8(v) << '\n'; };
    int micSel = (int)SendMessageW(g_mic, CB_GETCURSEL, 0, 0);
    int cableSel = (int)SendMessageW(g_cable, CB_GETCURSEL, 0, 0);
    line("mic", micSel == 0 ? L"none" : ComboId(g_mic, g_micDevs));
    line("cable", cableSel == 0 ? L"none" : ComboId(g_cable, g_cableDevs));
    line("monitor", ComboId(g_mon, g_monDevs));
    f << "hear=" << (g_engine.hearMyself ? 1 : 0) << '\n';
    f << "soundvol=" << SendMessageW(g_soundVol, TBM_GETPOS, 0, 0) << '\n';
    f << "micvol=" << SendMessageW(g_micVol, TBM_GETPOS, 0, 0) << '\n';
    f << "stopkey=" << g_stopHotkey << '\n';
    for (auto& s : g_sounds) f << "sound=" << s.hotkey << '|' << Utf8(s.path) << '\n';
}

void AddSound(const std::wstring& path, WORD hotkey, std::wstring* errOut) {
    Sound s;
    s.path = path;
    size_t slash = path.find_last_of(L"\\/");
    s.name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    size_t dot = s.name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) s.name = s.name.substr(0, dot);
    s.hotkey = hotkey;
    auto data = std::make_shared<std::vector<float>>();
    std::wstring err;
    if (DecodeFile(path, *data, err)) s.pcm = data;
    else if (errOut) *errOut = s.name + L": " + err;
    g_sounds.push_back(s);
}

void LoadConfig() {
    std::ifstream f((ExeDir() + L"MicBoard.cfg").c_str(), std::ios::binary);
    std::string ln;
    while (std::getline(f, ln)) {
        if (!ln.empty() && ln.back() == '\r') ln.pop_back();
        size_t eq = ln.find('=');
        if (eq == std::string::npos) continue;
        std::string k = ln.substr(0, eq), v = ln.substr(eq + 1);
        if (k == "mic") g_cfgMic = Wide(v);
        else if (k == "cable") g_cfgCable = Wide(v);
        else if (k == "monitor") g_cfgMon = Wide(v);
        else if (k == "hear") g_engine.hearMyself = v != "0";
        else if (k == "soundvol") SendMessageW(g_soundVol, TBM_SETPOS, TRUE, atoi(v.c_str()));
        else if (k == "micvol") SendMessageW(g_micVol, TBM_SETPOS, TRUE, atoi(v.c_str()));
        else if (k == "stopkey") g_stopHotkey = (WORD)atoi(v.c_str());
        else if (k == "sound") {
            size_t bar = v.find('|');
            if (bar != std::string::npos)
                AddSound(Wide(v.substr(bar + 1)), (WORD)atoi(v.substr(0, bar).c_str()), nullptr);
        }
    }
}

// Fills the three device boxes, keeping the saved (or sensible default) choices.
void FillDevices() {
    std::wstring defMic;
    g_micDevs.clear();
    for (auto& d : ListDevices(true, &defMic))
        if (!IsCableOutput(d.name)) g_micDevs.push_back(d);
    g_cableDevs = ListDevices(false);
    g_monDevs.clear();
    for (auto& d : g_cableDevs)
        if (!IsCableInput(d.name)) g_monDevs.push_back(d);

    auto fill = [](HWND combo, const wchar_t* first, const std::vector<DeviceInfo>& devs) {
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)first);
        for (auto& d : devs) SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)d.name.c_str());
    };
    fill(g_mic, L"(No microphone, sounds only)", g_micDevs);
    fill(g_cable, L"(None)", g_cableDevs);
    fill(g_mon, L"(Default speakers)", g_monDevs);

    auto find = [](const std::vector<DeviceInfo>& devs, const std::wstring& id) {
        for (int i = 0; i < (int)devs.size(); i++)
            if (devs[i].id == id) return i + 1;
        return 0;
    };
    int mic = 0;
    if (g_cfgMic != L"none") {
        mic = find(g_micDevs, g_cfgMic.empty() ? defMic : g_cfgMic);
        if (!mic && !g_micDevs.empty()) mic = 1;
    }
    int cable = 0;
    if (g_cfgCable != L"none") {
        cable = find(g_cableDevs, g_cfgCable);
        for (int i = 0; !cable && i < (int)g_cableDevs.size(); i++)  // VB-Cable first
            if (Contains(g_cableDevs[i].name, L"CABLE Input")) cable = i + 1;
        for (int i = 0; !cable && i < (int)g_cableDevs.size(); i++)
            if (IsCableInput(g_cableDevs[i].name)) cable = i + 1;
    }
    SendMessageW(g_mic, CB_SETCURSEL, mic, 0);
    SendMessageW(g_cable, CB_SETCURSEL, cable, 0);
    SendMessageW(g_mon, CB_SETCURSEL, find(g_monDevs, g_cfgMon), 0);
}

void UpdateVolumes() {
    g_engine.soundVol = SendMessageW(g_soundVol, TBM_GETPOS, 0, 0) / 100.0f;
    g_engine.micVol = SendMessageW(g_micVol, TBM_GETPOS, 0, 0) / 100.0f;
}

void RestartEngine() {
    EngineConfig c;
    int micSel = (int)SendMessageW(g_mic, CB_GETCURSEL, 0, 0);
    int cableSel = (int)SendMessageW(g_cable, CB_GETCURSEL, 0, 0);
    c.useMic = micSel > 0 && cableSel > 0;  // the mic only matters when there is a cable to send it to
    c.micId = ComboId(g_mic, g_micDevs);
    c.useCable = cableSel > 0;
    c.cableId = ComboId(g_cable, g_cableDevs);
    c.useMonitor = true;
    c.monitorId = ComboId(g_mon, g_monDevs);
    UpdateVolumes();
    std::wstring err;
    if (!g_engine.Start(c, err)) {
        SetStatus(err);
    } else if (!c.useCable) {
        SetStatus(L"No virtual cable selected: sounds play on your speakers only.");
    } else {
        std::wstring cableName = g_cableDevs[cableSel - 1].name;
        // Some virtual cables pass samples through untouched, so both ends must be
        // set to the same format or everything comes out at the wrong speed.
        size_t open = cableName.find(L'(');
        std::wstring family = open == std::wstring::npos ? cableName : cableName.substr(open);
        for (auto& d : ListDevices(true)) {
            int c1, r1, c2, r2;
            if (!IsCableOutput(d.name) || !Contains(d.name, family.c_str())) continue;
            if (GetDeviceFormat(false, c.cableId, c1, r1) && GetDeviceFormat(true, d.id, c2, r2) &&
                (c1 != c2 || r1 != r2)) {
                wchar_t b[400];
                swprintf(b, 400, L"Warning: \"%ls\" is set to %d channel %d Hz but \"%ls\" is %d channel %d Hz. "
                         L"Set both the same in Windows sound settings.",
                         cableName.c_str(), c1, r1, d.name.c_str(), c2, r2);
                SetStatus(b);
                return;
            }
        }
        SetStatus(L"Ready. In Discord or your game, pick the microphone that matches \"" + cableName + L"\".");
    }
}

void PlayIndex(int i) {
    if (i < 0 || i >= (int)g_sounds.size()) return;
    if (!g_sounds[i].pcm) { SetStatus(L"That sound file is missing or could not be read."); return; }
    g_engine.Play(g_sounds[i].pcm);
}

void AddFiles(const std::vector<std::wstring>& paths) {
    std::wstring err;
    HCURSOR old = SetCursor(LoadCursor(nullptr, IDC_WAIT));
    for (auto& p : paths) AddSound(p, 0, &err);
    SetCursor(old);
    RebuildList();
    RegisterAllKeys();
    SaveConfig();
    if (!err.empty()) SetStatus(err);
}

void BrowseForSounds() {
    std::vector<wchar_t> buf(32768, 0);
    OPENFILENAMEW o = {};
    o.lStructSize = sizeof(o);
    o.hwndOwner = g_wnd;
    o.lpstrFilter = L"Audio files\0*.mp3;*.wav;*.m4a;*.aac;*.flac;*.wma;*.mp4\0All files\0*.*\0";
    o.lpstrFile = buf.data();
    o.nMaxFile = (DWORD)buf.size();
    o.Flags = OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&o)) return;
    std::vector<std::wstring> paths;
    std::wstring first = buf.data();
    const wchar_t* p = buf.data() + first.size() + 1;
    if (!*p) paths.push_back(first);  // one file
    for (; *p; p += wcslen(p) + 1) paths.push_back(first + L"\\" + p);
    AddFiles(paths);
}

void RemoveSelected() {
    int i = Selected();
    if (i < 0) return;
    g_sounds.erase(g_sounds.begin() + i);
    RebuildList();
    RegisterAllKeys();
    SaveConfig();
}

void ShowSelectedKey() {
    int i = Selected();
    g_settingKey = true;
    SendMessageW(g_soundKey, HKM_SETHOTKEY, i >= 0 ? g_sounds[i].hotkey : 0, 0);
    g_settingKey = false;
    EnableWindow(g_soundKey, i >= 0);
}

HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD ex = 0) {
    return CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style, 0, 0, 10, 10, g_wnd,
                           (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
}

void CreateControls() {
    const wchar_t* labels[7] = {L"Microphone:", L"Send to (virtual cable):", L"Hear sounds on:",
                                L"Sound volume:", L"Mic volume:", L"Hotkey for selected sound:",
                                L"Stop-all hotkey:"};
    for (int i = 0; i < 7; i++) g_labels[i] = Make(L"STATIC", labels[i], SS_LEFT | SS_CENTERIMAGE, 0);
    const DWORD combo = CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP;
    g_mic = Make(L"COMBOBOX", L"", combo, kMicCombo);
    g_cable = Make(L"COMBOBOX", L"", combo, kCableCombo);
    g_mon = Make(L"COMBOBOX", L"", combo, kMonCombo);
    g_hear = Make(L"BUTTON", L"Hear sounds myself", BS_AUTOCHECKBOX | WS_TABSTOP, kHearCheck);
    g_soundVol = Make(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, kSoundVol);
    g_micVol = Make(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, kMicVol);
    SendMessageW(g_soundVol, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(g_micVol, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(g_soundVol, TBM_SETPOS, TRUE, 80);
    SendMessageW(g_micVol, TBM_SETPOS, TRUE, 100);
    g_list = Make(WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP,
                  kList, WS_EX_CLIENTEDGE);
    ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    const wchar_t* cols[3] = {L"Sound", L"Hotkey", L"Length"};
    const int widths[3] = {330, 190, 70};
    for (int i = 0; i < 3; i++) {
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH;
        c.pszText = (LPWSTR)cols[i];
        c.cx = S(widths[i]);
        ListView_InsertColumn(g_list, i, &c);
    }
    const wchar_t* btn[4] = {L"Add sounds...", L"Remove", L"Play", L"Stop all"};
    for (int i = 0; i < 4; i++) g_buttons[i] = Make(L"BUTTON", btn[i], BS_PUSHBUTTON | WS_TABSTOP, kAdd + i);
    g_soundKey = Make(HOTKEY_CLASSW, L"", WS_TABSTOP, kSoundKey, WS_EX_CLIENTEDGE);
    g_stopKey = Make(HOTKEY_CLASSW, L"", WS_TABSTOP, kStopKey, WS_EX_CLIENTEDGE);
    g_meter = Make(PROGRESS_CLASSW, L"", PBS_SMOOTH, kMeter);
    SendMessageW(g_meter, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    g_status = Make(L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS, kStatus);

    NONCLIENTMETRICSW m = {};
    m.cbSize = sizeof(m);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(m), &m, 0);
    g_font = CreateFontIndirectW(&m.lfMessageFont);
    EnumChildWindows(g_wnd, [](HWND h, LPARAM) -> BOOL {
        SendMessageW(h, WM_SETFONT, (WPARAM)g_font, TRUE);
        return TRUE;
    }, 0);
}

void Layout() {
    RECT r;
    GetClientRect(g_wnd, &r);
    int w = r.right, h = r.bottom, m = S(10), row = S(24), gap = S(6), lw = S(150);
    int y = m;
    HWND combos[3] = {g_mic, g_cable, g_mon};
    for (int i = 0; i < 3; i++) {
        int cw = w - m * 2 - lw - (i == 2 ? S(150) : 0);
        MoveWindow(g_labels[i], m, y, lw, row, TRUE);
        MoveWindow(combos[i], m + lw, y, cw, S(300), TRUE);
        if (i == 2) MoveWindow(g_hear, w - m - S(140), y, S(140), row, TRUE);
        y += row + gap;
    }
    int half = (w - m * 2) / 2;
    MoveWindow(g_labels[3], m, y, S(90), row, TRUE);
    MoveWindow(g_soundVol, m + S(90), y, half - S(100), row, TRUE);
    MoveWindow(g_labels[4], m + half, y, S(80), row, TRUE);
    MoveWindow(g_micVol, m + half + S(80), y, half - S(80), row, TRUE);
    y += row + gap;

    int bottom = h - m - row;                 // status row
    int keyRow = bottom - gap - row;          // hotkey row
    int btnRow = keyRow - gap - S(28);        // button row
    MoveWindow(g_list, m, y, w - m * 2, btnRow - gap - y, TRUE);
    int bx = m;
    const int bw[4] = {110, 80, 80, 80};
    for (int i = 0; i < 4; i++) {
        MoveWindow(g_buttons[i], bx, btnRow, S(bw[i]), S(28), TRUE);
        bx += S(bw[i]) + gap;
    }
    MoveWindow(g_labels[5], m, keyRow, S(160), row, TRUE);
    MoveWindow(g_soundKey, m + S(160), keyRow, S(150), row, TRUE);
    MoveWindow(g_labels[6], m + S(330), keyRow, S(100), row, TRUE);
    MoveWindow(g_stopKey, m + S(430), keyRow, S(150), row, TRUE);
    MoveWindow(g_status, m, bottom, w - m * 2 - S(130), row, TRUE);
    MoveWindow(g_meter, w - m - S(120), bottom + S(5), S(120), row - S(10), TRUE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g_wnd = hwnd;
        CreateControls();
        LoadConfig();
        FillDevices();
        SendMessageW(g_hear, BM_SETCHECK, g_engine.hearMyself ? BST_CHECKED : BST_UNCHECKED, 0);
        g_settingKey = true;
        SendMessageW(g_stopKey, HKM_SETHOTKEY, g_stopHotkey, 0);
        g_settingKey = false;
        RebuildList();
        RegisterAllKeys();
        ShowSelectedKey();
        RestartEngine();
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, kTimer, 50, nullptr);
        return 0;
    case WM_SIZE:
        Layout();
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO*)lp)->ptMinTrackSize = {S(640), S(400)};
        return 0;
    case WM_TIMER: {
        float p = g_engine.peak;
        int db = p > 0.001f ? (int)(100 + 20 * std::log10(p) * 100 / 60) : 0;  // 60 dB range
        SendMessageW(g_meter, PBM_SETPOS, db < 0 ? 0 : db, 0);
        if (g_engine.failed.exchange(false)) {
            g_engine.Stop();
            FillDevices();
            RestartEngine();
        }
        return 0;
    }
    case WM_HOTKEY:
        if (wp == kStopHotkeyId) g_engine.StopSounds();
        else PlayIndex((int)wp - 1);
        return 0;
    case WM_HSCROLL:
        UpdateVolumes();
        if (LOWORD(wp) == TB_ENDTRACK) SaveConfig();
        return 0;
    case WM_DROPFILES: {
        HDROP d = (HDROP)wp;
        std::vector<std::wstring> paths;
        UINT n = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; i++) {
            wchar_t p[MAX_PATH];
            if (DragQueryFileW(d, i, p, MAX_PATH)) paths.push_back(p);
        }
        DragFinish(d);
        AddFiles(paths);
        return 0;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        if (id == kAdd) BrowseForSounds();
        else if (id == kRemove) RemoveSelected();
        else if (id == kPlay) PlayIndex(Selected());
        else if (id == kStopBtn) g_engine.StopSounds();
        else if (id == kHearCheck) {
            g_engine.hearMyself = SendMessageW(g_hear, BM_GETCHECK, 0, 0) == BST_CHECKED;
            SaveConfig();
        } else if ((id == kMicCombo || id == kCableCombo || id == kMonCombo) && code == CBN_SELCHANGE) {
            RestartEngine();
            SaveConfig();
        } else if (id == kSoundKey && code == EN_CHANGE && !g_settingKey) {
            int i = Selected();
            if (i >= 0) {
                g_sounds[i].hotkey = (WORD)SendMessageW(g_soundKey, HKM_GETHOTKEY, 0, 0);
                RegisterAllKeys();
                SaveConfig();
            }
        } else if (id == kStopKey && code == EN_CHANGE && !g_settingKey) {
            g_stopHotkey = (WORD)SendMessageW(g_stopKey, HKM_GETHOTKEY, 0, 0);
            RegisterAllKeys();
            SaveConfig();
        }
        return 0;
    }
    case WM_NOTIFY: {
        NMHDR* n = (NMHDR*)lp;
        if (n->idFrom == kList) {
            if (n->code == NM_DBLCLK) PlayIndex(Selected());
            else if (n->code == LVN_ITEMCHANGED) ShowSelectedKey();
            else if (n->code == LVN_KEYDOWN && ((NMLVKEYDOWN*)lp)->wVKey == VK_DELETE) RemoveSelected();
        }
        return 0;
    }
    case WM_DESTROY:
        SaveConfig();
        g_engine.Stop();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Plays a test tone into the virtual cable and checks it arrives on the cable's microphone.
int SelfTest(const std::wstring& outPath) {
    std::ostringstream log;
    std::wstring cableId, micId, cableName;
    for (int pass = 0; pass < 2 && cableId.empty(); pass++)  // VB-Cable first, then any cable
        for (auto& d : ListDevices(false))
            if (pass ? IsCableInput(d.name) : Contains(d.name, L"CABLE Input")) { cableId = d.id; cableName = d.name; break; }
    bool vb = Contains(cableName, L"CABLE Input");
    for (auto& d : ListDevices(true))
        if (vb ? Contains(d.name, L"CABLE Output") : IsCableOutput(d.name)) { micId = d.id; break; }
    bool pass = false;
    {
        std::vector<float> pcm;
        std::wstring err;
        bool ok = DecodeFile(L"C:\\Windows\\Media\\tada.wav", pcm, err);
        log << (ok ? "PASS" : "FAIL") << ": decode tada.wav, " << pcm.size() / 2.0 / kRate << " s " << Utf8(err) << "\n";
    }
    if (cableId.empty() || micId.empty()) {
        log << "FAIL: no virtual cable found\n";
    } else {
        log << "cable: " << Utf8(cableName) << "\n";
        int ch = 0, rate = 0;
        if (GetDeviceFormat(false, cableId, ch, rate)) log << "speaker side: " << ch << "ch " << rate << "\n";
        if (GetDeviceFormat(true, micId, ch, rate)) log << "mic side: " << ch << "ch " << rate << "\n";
        log << "speaker side accepts:" << ProbeFormats(false, cableId) << "\n";
        log << "mic side accepts:" << ProbeFormats(true, micId) << "\n";
        auto tone = std::make_shared<std::vector<float>>(kRate * 2);
        for (int i = 0; i < kRate; i++)
            (*tone)[i * 2] = (*tone)[i * 2 + 1] = 0.3f * (float)std::sin(i * 2 * 3.14159265358979 * 440 / kRate);
        Engine e;
        EngineConfig c;
        c.useCable = true;
        c.cableId = cableId;
        std::wstring err;
        if (!e.Start(c, err)) {
            log << "FAIL: " << Utf8(err) << "\n";
        } else {
            double quietRms = 0, rms = 0, freq = 0;
            MeasureCapture(micId, 400, quietRms, freq);
            std::thread rec([&] { MeasureCapture(micId, 1500, rms, freq); });
            Sleep(300);
            e.Play(tone);
            rec.join();
            e.Stop();
            log << "silence rms " << quietRms << ", tone rms " << rms << ", pitch " << freq << " Hz (sent 440)\n";
            pass = rms > 0.02 && quietRms < 0.005 && std::fabs(freq - 440) < 10;
            log << (pass ? "PASS" : "FAIL") << ": tone through the cable\n";
        }
    }
    std::ofstream(outPath.c_str(), std::ios::binary | std::ios::trunc) << log.str();
    return pass ? 0 : 1;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    SetProcessDPIAware();
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argc >= 3 && !wcscmp(argv[1], L"--selftest")) return SelfTest(argv[2]);

    HANDLE once = CreateMutexW(nullptr, TRUE, L"MicBoardSingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(L"MicBoardWindow", nullptr);
        if (other) { ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
        return 0;
    }
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_WIN95_CLASSES | ICC_HOTKEY_CLASS | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);
    HDC dc = GetDC(nullptr);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"MicBoardWindow";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"MicBoard", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                CW_USEDEFAULT, CW_USEDEFAULT, S(720), S(520), nullptr, nullptr, inst, nullptr);
    ShowWindow(hwnd, show);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (once) CloseHandle(once);
    return 0;
}
