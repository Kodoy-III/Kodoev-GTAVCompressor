#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>
#include "OptimizerEngine.hpp"

constexpr UINT WM_APP_LOG = WM_APP + 10;
constexpr UINT WM_APP_PROG = WM_APP + 11;
constexpr UINT WM_APP_DONE = WM_APP + 12;
constexpr UINT WM_APP_BLOAT = WM_APP + 13;

enum {
    ID_NAV_MAIN = 101, ID_NAV_BLOAT, ID_NAV_TOOLS, ID_NAV_SKIPS,
    ID_LANG = 110, ID_THEME, ID_STOP, ID_SAVE_LOG, ID_CLEAR_LOG, ID_OPEN_OUT,
    ID_IN_PATH = 201, ID_BTN_FOLDER, ID_BTN_FILES, ID_OUT_PATH, ID_BTN_OUT,
    ID_THRESH, ID_SCALE, ID_CHK_YTD, ID_CHK_YDR_TEX, ID_CHK_LOD,
    ID_CHK_HI_YTD, ID_CHK_HI_YDR, ID_CHK_HI_YFT, ID_CHK_SKIP_HI,
    ID_CHK_FAST_MIP, ID_CHK_IN_PLACE, ID_BTN_PREVIEW, ID_BTN_RUN,
    ID_LBL_IN, ID_LBL_OUT, ID_LBL_RES,
    ID_AN_IN = 301, ID_AN_FOLDER, ID_AN_FILES, ID_AN_RUN, ID_AN_LIST,
    ID_AN_SEND, ID_AN_EXPLORER, ID_AN_COPY,
    ID_TL_IN = 401, ID_TL_BROWSE, ID_TL_OUT, ID_TL_OUT_BROWSE,
    ID_TL_YTD_INFO, ID_TL_YTD_EXP, ID_TL_RPF_LIST, ID_TL_RPF_EX, ID_LBL_TL_IN, ID_LBL_TL_OUT,
    ID_SKIP_EDIT = 501, ID_LBL_SKIP,
    ID_LOG = 601, ID_PROG, ID_STATUS
};

enum class Lang { En = 0, Ru = 1, Uk = 2, De = 3 };
enum class Theme { Sys = 0, Light = 1, Dark = 2 };

struct App {
    HWND hwnd = nullptr, hdr = nullptr, tip = nullptr, log = nullptr, prog = nullptr, status = nullptr;
    HWND langCb = nullptr, themeCb = nullptr, stopBtn = nullptr, openOutBtn = nullptr;
    HWND nav[4]{};
    std::vector<HWND> pages[4];
    int page = 0;
    Lang lang = Lang::En;
    Theme theme = Theme::Sys;
    bool dark = false;
    HBRUSH bgBrush = nullptr, editBrush = nullptr;
    HFONT font = nullptr, fontBold = nullptr;
    std::unique_ptr<OptimizerEngine> engine;
    std::thread worker;
    std::mutex mtx;
    std::string logBuf;
    bool logPending = false;
    std::vector<BloatItem> bloat;
    std::wstring lastOut;
    bool busy = false;
    bool logDirty = false;
} g;

std::wstring Utf8ToW(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), static_cast<int>(s.size()), nullptr, 0);
    UINT cp = CP_UTF8;
    if (n <= 0) { cp = CP_ACP; n = MultiByteToWideChar(cp, 0, s.data(), static_cast<int>(s.size()), nullptr, 0); }
    if (n <= 0) return {};
    std::wstring w(n, 0);
    MultiByteToWideChar(cp, cp == CP_UTF8 ? MB_ERR_INVALID_CHARS : 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string WToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring NormalizeCrLf(const std::wstring& in) {
    std::wstring out; out.reserve(in.size() + 16);
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == L'\n' && (i == 0 || in[i - 1] != L'\r')) out.push_back(L'\r');
        out.push_back(in[i]);
    }
    return out;
}

std::wstring GetTxt(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring w(n + 1, 0);
    if (n > 0) GetWindowTextW(h, w.data(), n + 1);
    w.resize(n);
    return w;
}

std::wstring TrimUnquote(std::wstring s) {
    auto sp = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    while (!s.empty() && sp(s.front())) s.erase(s.begin());
    while (!s.empty() && sp(s.back())) s.pop_back();
    if (s.size() >= 2 && s.front() == L'"' && s.back() == L'"') s = s.substr(1, s.size() - 2);
    return s;
}

std::wstring ExeDir() {
    std::wstring p(32768, 0);
    DWORD len = GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size()));
    p.resize(len);
    auto sl = p.find_last_of(L"\\/");
    return sl == std::wstring::npos ? L"." : p.substr(0, sl);
}

const wchar_t* L(const wchar_t* en, const wchar_t* ru, const wchar_t* uk, const wchar_t* de) {
    switch (g.lang) { case Lang::Ru: return ru; case Lang::Uk: return uk; case Lang::De: return de; default: return en; }
}

void SetTip(HWND ctrl, const wchar_t* text) {
    if (!g.tip || !ctrl || !text) return;
    static std::set<HWND> added;
    static UINT tipSz = 0;
    auto mk = [&](UINT sz) {
        TOOLINFOW ti{}; ti.cbSize = sz; ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = g.hwnd; ti.uId = reinterpret_cast<UINT_PTR>(ctrl); ti.lpszText = const_cast<wchar_t*>(text);
        return ti;
    };
    if (added.count(ctrl)) {
        if (tipSz) { TOOLINFOW ti = mk(tipSz); SendMessageW(g.tip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti)); }
        return;
    }
    if (tipSz == 0) {
#ifdef TTTOOLINFOW_V2_SIZE
        UINT v2 = static_cast<UINT>(TTTOOLINFOW_V2_SIZE);
#else
        UINT v2 = static_cast<UINT>(sizeof(TOOLINFOW) - sizeof(void*));
#endif
        TOOLINFOW ti = mk(v2);
        if (SendMessageW(g.tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti))) tipSz = v2;
        else {
            TOOLINFOW tif = mk(sizeof(TOOLINFOW));
            if (SendMessageW(g.tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tif))) tipSz = sizeof(TOOLINFOW);
        }
    } else {
        TOOLINFOW ti = mk(tipSz);
        SendMessageW(g.tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    }
    if (tipSz) added.insert(ctrl);
}

void TipId(int id, const wchar_t* text) { SetTip(GetDlgItem(g.hwnd, id), text); }

void UpdateNavLabels() {
    const wchar_t* names[] = {
        L(L"Main", L"Главная", L"Головна", L"Haupttab"),
        L(L"Bloat Analyzer", L"Анализатор", L"Аналізатор", L"Bloat-Analyse"),
        L(L"YTD / RPF Tools", L"YTD / RPF", L"YTD / RPF", L"YTD / RPF-Tools"),
        L(L"Skip List", L"Исключения", L"Винятки", L"Ausschlüsse")
    };
    for (int i = 0; i < 4; ++i) {
        std::wstring cap = (i == g.page ? L"\u2022 " : L"") + std::wstring(names[i]);
        SetWindowTextW(g.nav[i], cap.c_str());
    }
}

void SaveCfg() {
    if (!g.hwnd) return;
    std::wstring ini = ExeDir() + L"\\GTAVCompressorGui.ini";
    WritePrivateProfileStringW(L"State", L"Page", std::to_wstring(g.page).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"State", L"Lang", std::to_wstring(static_cast<int>(g.lang)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"State", L"Theme", std::to_wstring(static_cast<int>(g.theme)).c_str(), ini.c_str());
    for (auto [k, id] : {std::pair{L"In", ID_IN_PATH}, {L"Out", ID_OUT_PATH}, {L"Thr", ID_THRESH},
                         {L"AnIn", ID_AN_IN}, {L"TlIn", ID_TL_IN}, {L"TlOut", ID_TL_OUT}})
        WritePrivateProfileStringW(L"Edits", k, GetTxt(GetDlgItem(g.hwnd, id)).c_str(), ini.c_str());
    WritePrivateProfileStringW(L"State", L"Scale",
        std::to_wstring(SendMessageW(GetDlgItem(g.hwnd, ID_SCALE), CB_GETCURSEL, 0, 0)).c_str(), ini.c_str());
    for (int id : {ID_CHK_YTD, ID_CHK_YDR_TEX, ID_CHK_LOD, ID_CHK_HI_YTD, ID_CHK_HI_YDR,
                   ID_CHK_HI_YFT, ID_CHK_SKIP_HI, ID_CHK_FAST_MIP, ID_CHK_IN_PLACE}) {
        bool on = SendMessageW(GetDlgItem(g.hwnd, id), BM_GETCHECK, 0, 0) == BST_CHECKED;
        WritePrivateProfileStringW(L"Checks", std::to_wstring(id).c_str(), on ? L"1" : L"0", ini.c_str());
    }
    std::ofstream sf(fs::path(ExeDir() + L"\\GTAVCompressorSkipList.txt"), std::ios::binary);
    sf << WToUtf8(GetTxt(GetDlgItem(g.hwnd, ID_SKIP_EDIT)));
}

void LoadCfg() {
    std::wstring ini = ExeDir() + L"\\GTAVCompressorGui.ini";
    wchar_t buf[32768]{};
    for (auto [k, id] : {std::pair{L"In", ID_IN_PATH}, {L"Out", ID_OUT_PATH}, {L"Thr", ID_THRESH},
                         {L"AnIn", ID_AN_IN}, {L"TlIn", ID_TL_IN}, {L"TlOut", ID_TL_OUT}}) {
        if (GetPrivateProfileStringW(L"Edits", k, L"__NO__", buf, 32768, ini.c_str()) > 0 && wcscmp(buf, L"__NO__") != 0)
            SetWindowTextW(GetDlgItem(g.hwnd, id), buf);
    }
    int sc = GetPrivateProfileIntW(L"State", L"Scale", 0, ini.c_str());
    SendMessageW(GetDlgItem(g.hwnd, ID_SCALE), CB_SETCURSEL, std::clamp(sc, 0, 2), 0);
    for (int id : {ID_CHK_YTD, ID_CHK_YDR_TEX, ID_CHK_LOD, ID_CHK_HI_YTD, ID_CHK_HI_YDR,
                   ID_CHK_HI_YFT, ID_CHK_SKIP_HI, ID_CHK_FAST_MIP, ID_CHK_IN_PLACE}) {
        int v = GetPrivateProfileIntW(L"Checks", std::to_wstring(id).c_str(), -1, ini.c_str());
        if (v == 0 || v == 1) SendMessageW(GetDlgItem(g.hwnd, id), BM_SETCHECK, v ? BST_CHECKED : BST_UNCHECKED, 0);
    }
    g.lang = static_cast<Lang>(std::clamp<int>(GetPrivateProfileIntW(L"State", L"Lang", 0, ini.c_str()), 0, 3));
    g.theme = static_cast<Theme>(std::clamp<int>(GetPrivateProfileIntW(L"State", L"Theme", 0, ini.c_str()), 0, 2));
    g.page = std::clamp<int>(GetPrivateProfileIntW(L"State", L"Page", 0, ini.c_str()), 0, 3);
    SendMessageW(g.langCb, CB_SETCURSEL, static_cast<int>(g.lang), 0);
    SendMessageW(g.themeCb, CB_SETCURSEL, static_cast<int>(g.theme), 0);

    std::ifstream sf(fs::path(ExeDir() + L"\\GTAVCompressorSkipList.txt"), std::ios::binary);
    if (sf) {
        std::string txt((std::istreambuf_iterator<char>(sf)), {});
        SetWindowTextW(GetDlgItem(g.hwnd, ID_SKIP_EDIT), NormalizeCrLf(Utf8ToW(txt)).c_str());
    }
}

bool IsSysDark() {
    DWORD val = 1, sz = sizeof(val);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &val, &sz);
    return val == 0;
}

void ApplyTheme() {
    g.dark = (g.theme == Theme::Dark) || (g.theme == Theme::Sys && IsSysDark());
    if (g.dark && !g.bgBrush) {
        g.bgBrush = CreateSolidBrush(RGB(28, 28, 30));
        g.editBrush = CreateSolidBrush(RGB(42, 42, 46));
    }
    static HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    using DwmFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    static auto setDwm = dwm ? reinterpret_cast<DwmFn>(GetProcAddress(dwm, "DwmSetWindowAttribute")) : nullptr;
    if (setDwm) { BOOL f = g.dark; if (FAILED(setDwm(g.hwnd, 20, &f, sizeof(f)))) setDwm(g.hwnd, 19, &f, sizeof(f)); }

    static HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    using UxFn = HRESULT(WINAPI*)(HWND, LPCWSTR, LPCWSTR);
    static auto setUx = ux ? reinterpret_cast<UxFn>(GetProcAddress(ux, "SetWindowTheme")) : nullptr;
    if (g.tip && setUx) setUx(g.tip, g.dark ? L"DarkMode_Explorer" : nullptr, nullptr);

    EnumChildWindows(g.hwnd, [](HWND c, LPARAM) -> BOOL {
        wchar_t cls[32]{}; GetClassNameW(c, cls, 32);
        if (!lstrcmpiW(cls, L"EDIT") || !lstrcmpiW(cls, WC_LISTVIEWW)) {
            if (setUx) setUx(c, g.dark ? L"DarkMode_Explorer" : nullptr, nullptr);
            if (!lstrcmpiW(cls, WC_LISTVIEWW)) {
                if (HWND hd = ListView_GetHeader(c); hd && setUx) setUx(hd, g.dark ? L"DarkMode_ItemsView" : nullptr, nullptr);
                ListView_SetBkColor(c, g.dark ? RGB(42, 42, 46) : RGB(255, 255, 255));
                ListView_SetTextBkColor(c, g.dark ? RGB(42, 42, 46) : RGB(255, 255, 255));
                ListView_SetTextColor(c, g.dark ? RGB(240, 240, 240) : RGB(20, 20, 20));
            }
        } else if (!lstrcmpiW(cls, L"COMBOBOX")) {
            if (setUx) setUx(c, g.dark ? L"DarkMode_CFD" : nullptr, nullptr);
        } else if (!lstrcmpiW(cls, PROGRESS_CLASSW)) {
            if (setUx) setUx(c, g.dark ? L"" : nullptr, g.dark ? L"" : nullptr);
            SendMessageW(c, PBM_SETBKCOLOR, 0, g.dark ? static_cast<LPARAM>(RGB(42, 42, 46)) : static_cast<LPARAM>(CLR_DEFAULT));
            SendMessageW(c, PBM_SETBARCOLOR, 0, g.dark ? static_cast<LPARAM>(RGB(70, 145, 230)) : static_cast<LPARAM>(CLR_DEFAULT));
        } else if (!lstrcmpiW(cls, L"BUTTON")) {
            LONG_PTR st = GetWindowLongPtrW(c, GWL_STYLE), bt = st & BS_TYPEMASK;
            if (bt == BS_AUTOCHECKBOX) { if (setUx) setUx(c, g.dark ? L"" : nullptr, g.dark ? L"" : nullptr); }
            else if (bt == BS_PUSHBUTTON || bt == BS_OWNERDRAW)
                SetWindowLongPtrW(c, GWL_STYLE, (st & ~BS_TYPEMASK) | (g.dark ? BS_OWNERDRAW : BS_PUSHBUTTON));
        }
        InvalidateRect(c, nullptr, TRUE);
        return TRUE;
    }, 0);
    RedrawWindow(g.hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void DrawDarkBtn(const DRAWITEMSTRUCT* d) {
    bool act = false;
    for (int i = 0; i < 4; ++i) if (g.nav[i] == d->hwndItem && i == g.page) act = true;
    bool dis = (d->itemState & ODS_DISABLED) != 0, prs = (d->itemState & ODS_SELECTED) != 0;
    COLORREF bg = dis ? RGB(36, 36, 40) : (act ? RGB(48, 84, 130) : (prs ? RGB(38, 38, 42) : RGB(52, 52, 58)));
    COLORREF br = act ? RGB(96, 152, 224) : RGB(84, 84, 92);
    HBRUSH fb = CreateSolidBrush(bg), bb = CreateSolidBrush(br);
    FillRect(d->hDC, &d->rcItem, fb); FrameRect(d->hDC, &d->rcItem, bb);
    DeleteObject(fb); DeleteObject(bb);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, dis ? RGB(120, 120, 128) : RGB(240, 240, 240));
    SelectObject(d->hDC, g.font);
    auto t = GetTxt(d->hwndItem);
    RECT r = d->rcItem; if (prs) OffsetRect(&r, 1, 1);
    DrawTextW(d->hDC, t.c_str(), static_cast<int>(t.size()), &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

HWND AddCtrl(int pg, const wchar_t* cls, const wchar_t* txt, DWORD st, int id, DWORD ex = 0) {
    HWND hw = CreateWindowExW(ex, cls, txt, WS_CHILD | WS_VISIBLE | st, 0, 0, 10, 10, g.hwnd,
                              reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(hw, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    if (pg >= 0 && pg < 4) g.pages[pg].push_back(hw);
    return hw;
}

void FitCheck(int id, int x, int y, int maxW, int h) {
    HWND hw = GetDlgItem(g.hwnd, id);
    if (!hw) return;
    auto t = GetTxt(hw);
    HDC dc = GetDC(hw);
    HGDIOBJ old = dc ? SelectObject(dc, g.font) : nullptr;
    SIZE sz{};
    if (dc && !t.empty()) GetTextExtentPoint32W(dc, t.c_str(), static_cast<int>(t.size()), &sz);
    if (dc && old) SelectObject(dc, old);
    if (dc) ReleaseDC(hw, dc);
    int w = std::clamp(static_cast<int>(sz.cx) + 26, 40, std::max(40, maxW));
    MoveWindow(hw, x, y, w, h, TRUE);
}

void Layout() {
    if (!g.hwnd) return;
    RECT rc{}; GetClientRect(g.hwnd, &rc);
    int W = rc.right, H = rc.bottom, m = 16, cw = std::max(500, W - m * 2);

    MoveWindow(g.hdr, m, 12, std::max(200, cw - 290), 26, TRUE);
    MoveWindow(g.langCb, W - m - 282, 12, 140, 140, TRUE);
    MoveWindow(g.themeCb, W - m - 134, 12, 134, 140, TRUE);

    int nw = (cw - 18) / 4;
    for (int i = 0; i < 4; ++i) MoveWindow(g.nav[i], m + i * (nw + 6), 46, nw, 30, TRUE);

    auto mv = [&](int id, int x, int y, int w, int h) { MoveWindow(GetDlgItem(g.hwnd, id), x, y, w, h, TRUE); };
    mv(ID_LBL_IN, m, 92, 145, 22); mv(ID_IN_PATH, m + 150, 88, cw - 346, 26);
    mv(ID_BTN_FOLDER, W - m - 188, 87, 90, 28); mv(ID_BTN_FILES, W - m - 92, 87, 92, 28);
    mv(ID_LBL_OUT, m, 126, 145, 22); mv(ID_OUT_PATH, m + 150, 122, cw - 250, 26); mv(ID_BTN_OUT, W - m - 92, 121, 92, 28);
    mv(ID_LBL_RES, m, 160, 145, 22); mv(ID_THRESH, m + 150, 156, 75, 26); mv(ID_SCALE, m + 235, 156, 160, 120);

    int col2 = m + cw / 2, colW = cw / 2 - 10;
    FitCheck(ID_CHK_YTD, m, 194, colW, 22);       FitCheck(ID_CHK_YDR_TEX, m, 220, colW, 22);
    FitCheck(ID_CHK_LOD, m, 246, colW, 22);       FitCheck(ID_CHK_HI_YTD, m, 272, colW, 22);
    FitCheck(ID_CHK_HI_YDR, col2, 194, colW, 22); FitCheck(ID_CHK_HI_YFT, col2, 220, colW, 22);
    FitCheck(ID_CHK_SKIP_HI, col2, 246, colW, 22); FitCheck(ID_CHK_FAST_MIP, col2, 272, colW, 22);
    FitCheck(ID_CHK_IN_PLACE, m, 300, cw, 22);
    mv(ID_BTN_PREVIEW, m + 150, 330, 175, 32); mv(ID_BTN_RUN, m + 335, 330, 195, 32);

    mv(ID_AN_IN, m, 88, cw - 196, 26); mv(ID_AN_FOLDER, W - m - 188, 87, 90, 28); mv(ID_AN_FILES, W - m - 92, 87, 92, 28);
    mv(ID_AN_RUN, m, 122, 140, 28); mv(ID_AN_SEND, m + 148, 122, 165, 28);
    mv(ID_AN_EXPLORER, m + 321, 122, 155, 28); mv(ID_AN_COPY, m + 484, 122, 130, 28);
    mv(ID_AN_LIST, m, 158, cw, 206);
    ListView_SetColumnWidth(GetDlgItem(g.hwnd, ID_AN_LIST), 3, std::max(200, cw - 380));

    mv(ID_LBL_TL_IN, m, 92, 145, 22); mv(ID_TL_IN, m + 150, 88, cw - 250, 26); mv(ID_TL_BROWSE, W - m - 92, 87, 92, 28);
    mv(ID_LBL_TL_OUT, m, 126, 145, 22); mv(ID_TL_OUT, m + 150, 122, cw - 250, 26); mv(ID_TL_OUT_BROWSE, W - m - 92, 121, 92, 28);
    mv(ID_TL_YTD_INFO, m + 150, 164, 150, 32); mv(ID_TL_YTD_EXP, m + 310, 164, 160, 32);
    mv(ID_TL_RPF_LIST, m + 480, 164, 140, 32); mv(ID_TL_RPF_EX, m + 630, 164, 160, 32);

    mv(ID_LBL_SKIP, m, 90, cw, 22); mv(ID_SKIP_EDIT, m, 118, cw, 246);

    int logTop = 376, logH = std::max(100, H - logTop - 42);
    mv(ID_OPEN_OUT, W - m - 426, logTop, 120, 26);
    mv(ID_SAVE_LOG, W - m - 298, logTop, 110, 26);
    mv(ID_CLEAR_LOG, W - m - 180, logTop, 86, 26);
    mv(ID_STOP, W - m - 86, logTop, 86, 26);
    MoveWindow(g.log, m, logTop + 32, cw, logH - 36, TRUE);
    MoveWindow(g.prog, m, H - 30, cw - 220, 14, TRUE);
    MoveWindow(g.status, W - m - 210, H - 32, 210, 20, TRUE);
    InvalidateRect(g.hwnd, nullptr, TRUE);
}

void ShowPage(int p) {
    g.page = p;
    for (int i = 0; i < 4; ++i) {
        for (HWND h : g.pages[i]) ShowWindow(h, i == p ? SW_SHOW : SW_HIDE);
        InvalidateRect(g.nav[i], nullptr, TRUE);
    }
    UpdateNavLabels();
}

void UpdateUiEnabled() {
    bool en = !g.busy;
    for (int id : {ID_BTN_PREVIEW, ID_BTN_RUN, ID_AN_RUN, ID_TL_YTD_INFO, ID_TL_YTD_EXP, ID_TL_RPF_LIST, ID_TL_RPF_EX})
        EnableWindow(GetDlgItem(g.hwnd, id), en);
    EnableWindow(g.stopBtn, g.busy);
    EnableWindow(g.openOutBtn, en && !g.lastOut.empty());
    bool ip = SendMessageW(GetDlgItem(g.hwnd, ID_CHK_IN_PLACE), BM_GETCHECK, 0, 0) == BST_CHECKED;
    EnableWindow(GetDlgItem(g.hwnd, ID_OUT_PATH), en && !ip);
    EnableWindow(GetDlgItem(g.hwnd, ID_BTN_OUT), en && !ip);
    bool hasSel = en && ListView_GetNextItem(GetDlgItem(g.hwnd, ID_AN_LIST), -1, LVNI_SELECTED) >= 0;
    for (int id : {ID_AN_SEND, ID_AN_EXPLORER, ID_AN_COPY}) EnableWindow(GetDlgItem(g.hwnd, id), hasSel);
}

void ApplyLang() {
    UpdateNavLabels();

    int ts = static_cast<int>(g.theme);
    SendMessageW(g.themeCb, CB_RESETCONTENT, 0, 0);
    for (auto s : {L(L"Theme: System", L"Тема: Система", L"Тема: Система", L"Design: System"),
                   L(L"Theme: Light", L"Тема: Светлая", L"Тема: Світла", L"Design: Hell"),
                   L(L"Theme: Dark", L"Тема: Тёмная", L"Тема: Темна", L"Design: Dunkel")})
        SendMessageW(g.themeCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
    SendMessageW(g.themeCb, CB_SETCURSEL, ts, 0);

    SetWindowTextW(GetDlgItem(g.hwnd, ID_LBL_IN), L(L"Input Folder / Files:", L"Папка / файлы:", L"Тека / файли:", L"Quelle:"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_LBL_OUT), L(L"Output (Optional):", L"Папка вывода (опц.):", L"Вивід (опц.):", L"Ziel (optional):"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_LBL_RES), L(L"Min Res (px):", L"Мин. размер (px):", L"Мін. розмір (px):", L"Min. Aufl. (px):"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_BTN_FOLDER), L(L"Folder...", L"Папка...", L"Тека...", L"Ordner..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_BTN_FILES), L(L"Files...", L"Файлы...", L"Файли...", L"Dateien..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_BTN_OUT), L(L"Browse...", L"Обзор...", L"Огляд...", L"Ordner..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_BTN_PREVIEW), L(L"Dry-Run (Scan)", L"Разведка (Dry-Run)", L"Розвідка (Dry-Run)", L"Testlauf (Scan)"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_BTN_RUN), L(L"Compress!", L"Сжать!", L"Стиснути!", L"Komprimieren!"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_YTD), L(L"Compress YTD textures", L"Сжимать текстуры YTD", L"Стискати текстури YTD", L"YTD-Texturen komprimieren"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_YDR_TEX), L(L"Compress YDR embedded textures", L"Сжимать текстуры внутри YDR", L"Стискати текстури в YDR", L"Eingebettete YDR-Texturen"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_LOD), L(L"Replace High LOD -> Medium (YDR)", L"Заменить High LOD на Medium (YDR)", L"Замінити High LOD на Medium", L"High-LOD -> Medium (YDR)"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_HI_YTD), L(L"HI Cleaner: remove +hi / +hidr / +hifr YTD", L"HI Cleaner: удалить +hi / +hidr / +hifr YTD", L"HI Cleaner: видалити +hi YTD", L"HI: +hi/+hidr/+hifr YTD entfernen"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_HI_YDR), L(L"Remove _hi.ydr (weapons)", L"Удалить _hi.ydr (оружие)", L"Видалити _hi.ydr (зброя)", L"_hi.ydr entfernen (Waffen)"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_HI_YFT), L(L"Remove _hi.yft (vehicles)", L"Удалить _hi.yft (машины)", L"Видалити _hi.yft (авто)", L"_hi.yft entfernen (Fahrzeuge)"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_SKIP_HI), L(L"Protect +hi YTD from compression", L"Не сжимать +hi YTD (реком.)", L"Не стискати +hi YTD", L"+hi-YTD schützen (empfohlen)"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_FAST_MIP), L(L"[Test] Fast mip-chain trim (skip re-encode)", L"[Тест] Быстрая обрезка мипов", L"[Тест] Швидке обрізання міпів", L"[Test] Schnelles Mip-Trimming"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CHK_IN_PLACE), L(L"In-place: overwrite originals after verify", L"In-place: заменить оригиналы после проверки", L"In-place: замінити оригінали", L"In-place: Originale ersetzen"));

    SetWindowTextW(GetDlgItem(g.hwnd, ID_AN_FOLDER), L(L"Folder...", L"Папка...", L"Тека...", L"Ordner..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_AN_FILES), L(L"Files...", L"Файлы...", L"Файли...", L"Dateien..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_AN_RUN), L(L"Analyze Bloat", L"Анализировать", L"Аналізувати", L"Analysieren"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_AN_SEND), L(L"Send to Main", L"В Главную", L"В Головну", L"Zum Haupttab"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_AN_EXPLORER), L(L"Show in Explorer", L"Открыть папку", L"Показати в теці", L"Im Explorer"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_AN_COPY), L(L"Copy Path", L"Копировать путь", L"Копіювати шлях", L"Pfad kopieren"));

    SetWindowTextW(GetDlgItem(g.hwnd, ID_LBL_TL_IN), L(L"Input YTD/RPF:", L"Файл YTD/RPF:", L"Файл YTD/RPF:", L"YTD/RPF-Datei:"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_LBL_TL_OUT), L(L"Output Folder:", L"Папка вывода:", L"Тека виводу:", L"Zielordner:"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_TL_BROWSE), L(L"Browse...", L"Обзор...", L"Огляд...", L"Durchsuchen..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_TL_OUT_BROWSE), L(L"Browse...", L"Обзор...", L"Огляд...", L"Ordner..."));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_TL_YTD_INFO), L(L"Inspect YTD", L"Инфо YTD", L"Інфо YTD", L"YTD prüfen"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_TL_YTD_EXP), L(L"Export DDS/PNG", L"Экспорт DDS/PNG", L"Експорт DDS/PNG", L"DDS/PNG-Export"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_TL_RPF_LIST), L(L"List RPF", L"Список RPF", L"Список RPF", L"RPF auflisten"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_TL_RPF_EX), L(L"Extract All RPF", L"Распаковать RPF", L"Розпакувати RPF", L"RPF entpacken"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_LBL_SKIP), L(
        L"Skip patterns (one per line, supports * wildcards, e.g. vehshare, *hud*, script_txds.rpf):",
        L"Исключения (по одному в строке, поддерживается маска *, напр. vehshare, *hud*):",
        L"Винятки (по одному в рядку, підтримується маска *, напр. vehshare, *hud*):",
        L"Ausschlussmuster (eins pro Zeile, * Platzhalter erlaubt, z. B. vehshare, *hud*):"));

    SetWindowTextW(g.stopBtn, L(L"Stop", L"Стоп", L"Стоп", L"Stopp"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_SAVE_LOG), L(L"Save Log", L"Сохранить лог", L"Зберегти лог", L"Log speichern"));
    SetWindowTextW(GetDlgItem(g.hwnd, ID_CLEAR_LOG), L(L"Clear", L"Очистить", L"Очистити", L"Leeren"));
    SetWindowTextW(g.openOutBtn, L(L"Open Output", L"Открыть вывод", L"Відкрити вивід", L"Ausgabe öffnen"));

    const wchar_t* cols[] = {L(L"Type", L"Тип", L"Тип", L"Typ"), L(L"Size", L"Размер", L"Розмір", L"Größe"),
                             L(L"Details", L"Детали", L"Деталі", L"Details"), L(L"Path", L"Путь", L"Шлях", L"Pfad")};
    HWND lv = GetDlgItem(g.hwnd, ID_AN_LIST);
    for (int i = 0; i < 4; ++i) { LVCOLUMNW c{LVCF_TEXT}; c.pszText = const_cast<wchar_t*>(cols[i]); ListView_SetColumn(lv, i, &c); }
    if (!g.busy) SetWindowTextW(g.status, L(L"Ready to purge", L"Готов к работе", L"Готовий до роботи", L"Bereit"));
    if (!g.logDirty) {
        SetWindowTextW(g.log, L(
            L"Kodoev-GTAVCompressor ready. Drop RPFs/mods — zero mercy for 4K bloat.\r\n",
            L"Kodoev-GTAVCompressor готов. Кидай RPF/моды — пощады 4K-мусору не будет.\r\n",
            L"Kodoev-GTAVCompressor готовий. Кидай RPF/моди сюди.\r\n",
            L"Kodoev-GTAVCompressor bereit. RPF/Mods ablegen — keine Gnade für 4K-Bloat.\r\n"));
    }

    SetTip(g.langCb, L(L"Switch interface language (EN / RU / UK / DE).", L"Переключить язык интерфейса.", L"Змінити мову інтерфейсу.", L"Sprache der Oberfläche wechseln."));
    SetTip(g.themeCb, L(L"Switch System / Light / Dark window theme.", L"Переключить системную, светлую или тёмную тему.", L"Змінити тему оформлення.", L"Zwischen System-, hellem und dunklem Design wechseln."));
    TipId(ID_IN_PATH, L(L"Folder or files (.rpf, .ytd, .ydr). Drag & Drop multiple files supported!", L"Папка или файлы (.rpf, .ytd, .ydr). Можно перетаскивать несколько файлов!", L"Тека або файли (.rpf, .ytd, .ydr).", L"Ordner oder Dateien (.rpf, .ytd, .ydr)."));
    TipId(ID_BTN_FOLDER, L(L"Pick a source folder (scans recursively).", L"Выбрать папку (рекурсивный скан).", L"Вибрати теку.", L"Quellordner wählen."));
    TipId(ID_BTN_FILES, L(L"Pick one or more .rpf/.ytd/.ydr files.", L"Выбрать один или несколько файлов.", L"Вибрати файли.", L"Dateien wählen."));
    TipId(ID_OUT_PATH, L(L"Optional output folder. Leave empty to save beside originals.", L"Папка вывода (опционально). Пусто — сохранит рядом.", L"Тека виводу (опційно).", L"Optionaler Zielordner."));
    TipId(ID_BTN_OUT, L(L"Pick an output folder.", L"Выбрать папку вывода.", L"Вибрати теку виводу.", L"Zielordner wählen."));
    TipId(ID_THRESH, L(L"Textures at or below this size (e.g. 128 px) are untouched.", L"Текстуры <= порога (напр. 128 px) не сжимаются.", L"Текстури <= порогу не стискаються.", L"Texturen <= Schwellenwert bleiben unberührt."));
    TipId(ID_SCALE, L(L"Downscale factor: 50% (1/2), 25% (1/4), 12.5% (1/8).", L"Масштаб сжатия: 1/2, 1/4 или 1/8.", L"Масштаб стиснення: 1/2, 1/4, 1/8.", L"Skalierung: 50%, 25% oder 12.5%."));
    TipId(ID_CHK_YTD, L(L"Downscale textures in .ytd files and RPFs (with vector normal filtering).", L"Сжимать текстуры в .ytd и внутри RPF (векторно для нормалей).", L"Стискати текстури в .ytd та RPF.", L"YTD-Texturen in Dateien und RPFs verkleinern."));
    TipId(ID_CHK_YDR_TEX, L(L"Downscale textures embedded inside .ydr models.", L"Сжимать текстуры внутри 3D-моделей .ydr.", L"Стискати текстури всередині .ydr.", L"Eingebettete YDR-Texturen verkleinern."));
    TipId(ID_CHK_LOD, L(L"Replace High LOD geometry with Medium in .ydr props.", L"Заменить High LOD геометрию на Medium в .ydr моделях.", L"Замінити High LOD на Medium у .ydr.", L"High-LOD durch Medium-LOD ersetzen."));
    TipId(ID_CHK_HI_YTD, L(L"Remove +hi.ytd, +hidr.ytd, +hifr.ytd high-res texture files.", L"Удалить +hi.ytd, +hidr.ytd, +hifr.ytd из RPF.", L"Видалити +hi YTD з RPF.", L"+hi/+hidr/+hifr.ytd aus RPFs entfernen."));
    TipId(ID_CHK_HI_YDR, L(L"Remove *_hi.ydr weapon models (keeps base .ydr).", L"Удалить *_hi.ydr модели оружия (базовые .ydr остаются).", L"Видалити *_hi.ydr зброї.", L"*_hi.ydr Waffenmodelle entfernen."));
    TipId(ID_CHK_HI_YFT, L(L"Remove *_hi.yft vehicle models (keeps base .yft).", L"Удалить *_hi.yft модели машин (базовые .yft остаются).", L"Видалити *_hi.yft авто.", L"*_hi.yft Fahrzeugmodelle entfernen."));
    TipId(ID_CHK_SKIP_HI, L(L"Protect +hi YTDs during texture compression (recommended).", L"Не сжимать +hi YTD файлы (рекомендуется).", L"Не стискати +hi YTD.", L"+hi-YTDs nicht verkleinern (empfohlen)."));
    TipId(ID_CHK_FAST_MIP, L(L"[Test] Drops top mip levels without re-encoding!\r\nIf YTD/YDR compression is ON: re-encodes textures without mips.\r\nIf OFF: skips textures without mips.", L"[Тест] Срезает верхние мип-уровни без перекодирования!\r\nЕсли сжатие вкл: перекодирует текстуры без мипов.\r\nЕсли выкл: пропускает их.", L"[Тест] Зрізає верхні міпи без перекодування!", L"[Test] Entfernt obere Mips ohne Neukodierung!"));
    TipId(ID_CHK_IN_PLACE, L(L"Verifies .tmp archive and atomically replaces originals.", L"Проверяет .tmp и заменяет оригиналы на месте (экономит место).", L"Перевіряє .tmp і замінює оригінали.", L"Prüft .tmp und ersetzt Originale direkt."));
    TipId(ID_BTN_PREVIEW, L(L"Dry-run scan: prints what would change without writing files.", L"Пробный прогон: показывает статистику без записи на диск.", L"Пробний прогін без запису.", L"Testlauf ohne Schreibvorgang."));
    TipId(ID_BTN_RUN, L(L"Runs all checked operations in a single RPF rebuild pass.", L"Запускает все операции за один проход пересборки RPF.", L"Запускає операції за один прохід.", L"Führt alle Aktionen in einem Durchgang aus."));
    TipId(ID_AN_RUN, L(L"Read-only scan for heaviest RPFs, models, and 4K/2K textures.", L"Безопасный скан самых тяжёлых RPF, моделей и 4K/2K-текстур.", L"Скан найважчих файлів і 4K-текстур.", L"Nur-Lese-Scan für große Assets."));
    TipId(ID_AN_SEND, L(L"Sends selected file to Main tab.", L"Отправляет выбранный файл на Главную.", L"Надіслати на Головну.", L"An Haupttab senden."));
    TipId(ID_AN_EXPLORER, L(L"Highlights selected file in Windows Explorer.", L"Показывает файл в Проводнике.", L"Показати в Провіднику.", L"Im Explorer anzeigen."));
    TipId(ID_AN_COPY, L(L"Copies full asset path to clipboard.", L"Копирует путь в буфер обмена.", L"Копіювати шлях.", L"Pfad kopieren."));
    TipId(ID_TL_YTD_INFO, L(L"Inspects textures, sizes and formats inside YTD.", L"Показывает текстуры, размеры и форматы в YTD.", L"Інформація про YTD.", L"YTD-Inhalt prüfen."));
    TipId(ID_TL_YTD_EXP, L(L"Exports all YTD textures to DDS and PNG.", L"Экспортирует все текстуры из YTD в DDS и PNG.", L"Експорт в DDS та PNG.", L"Als DDS und PNG exportieren."));
    TipId(ID_TL_RPF_LIST, L(L"Lists all files inside RPF archive.", L"Список всех файлов в RPF.", L"Список файлів RPF.", L"RPF-Inhalt auflisten."));
    TipId(ID_TL_RPF_EX, L(L"Extracts entire RPF including nested RPFs.", L"Распаковывает весь RPF (с вложенными).", L"Розпакувати весь RPF.", L"Gesamtes RPF entpacken."));
    TipId(ID_OPEN_OUT, L(L"Opens last output folder/file.", L"Открывает папку результата.", L"Відкрити результат.", L"Ausgabe öffnen."));
    TipId(ID_SAVE_LOG, L(L"Saves log to .txt file.", L"Сохраняет лог в .txt.", L"Зберегти лог у .txt.", L"Log als .txt speichern."));
    TipId(ID_CLEAR_LOG, L(L"Clears output log.", L"Очищает лог.", L"Очистити лог.", L"Log leeren."));
    SetTip(g.stopBtn, L(L"Safely stops active operation.", L"Безопасно останавливает задачу.", L"Безпечно зупинити.", L"Vorgang sicher abbrechen."));
    Layout();
}

std::vector<fs::path> ParseInputs(const std::wstring& s) {
    std::vector<fs::path> res;
    std::wstringstream ss(s);
    std::wstring item;
    while (std::getline(ss, item, L'|')) { item = TrimUnquote(item); if (!item.empty()) res.emplace_back(item); }
    return res;
}

std::vector<std::string> ParseSkips() {
    std::vector<std::string> out;
    std::istringstream ss(WToUtf8(GetTxt(GetDlgItem(g.hwnd, ID_SKIP_EDIT))));
    std::string line;
    while (std::getline(ss, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        while (!line.empty() && line.front() == ' ') line.erase(line.begin());
        if (!line.empty() && line[0] != '#') {
            for (char& c : line) {
                if (c == '\\') c = '/';
                else c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            out.push_back(line);
        }
    }
    return out;
}

bool CheckLowSpace(const std::vector<fs::path>& inputs, const fs::path& outDir) {
    if (inputs.empty()) return true;
    fs::path probe = outDir.empty() ? (fs::is_directory(inputs[0]) ? inputs[0] : inputs[0].parent_path()) : outDir;
    std::wstring root = fs::absolute(probe).root_path().wstring();
    ULARGE_INTEGER avail{};
    if (root.empty() || !GetDiskFreeSpaceExW(root.c_str(), &avail, nullptr, nullptr)) return true;
    uint64_t need = 0; std::error_code ec;
    for (const auto& p : inputs) {
        if (fs::is_regular_file(p, ec)) need += fs::file_size(p, ec);
        else if (fs::is_directory(p, ec)) {
            for (fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), e; it != e && !ec; it.increment(ec))
                if (it->is_regular_file(ec)) need += it->file_size(ec);
        }
    }
    if (avail.QuadPart < need + 64ull * 1024ull * 1024ull)
        return MessageBoxW(g.hwnd, L(L"Low free space on destination drive! Continue anyway?",
            L"Мало места на диске! Всё равно продолжить?",
            L"Мало місця на диску! Продовжити?",
            L"Wenig Speicherplatz auf dem Ziellaufwerk! Trotzdem fortfahren?"),
            L"Kodoev-GTAVCompressor", MB_ICONWARNING | MB_YESNO) == IDYES;
    return true;
}

void PickFolder(int targetId) {
    BROWSEINFOW bi{}; bi.hwndOwner = g.hwnd; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    if (PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi)) {
        wchar_t buf[MAX_PATH]{};
        if (SHGetPathFromIDListW(pidl, buf)) SetWindowTextW(GetDlgItem(g.hwnd, targetId), buf);
        CoTaskMemFree(pidl);
    }
}

void PickFiles(int targetId, const wchar_t* filter, bool multi) {
    std::vector<wchar_t> buf(65536, 0);
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = g.hwnd; ofn.lpstrFilter = filter; ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | (multi ? OFN_ALLOWMULTISELECT : 0);
    if (!GetOpenFileNameW(&ofn)) return;
    const wchar_t* p = buf.data();
    std::wstring first = p; p += first.size() + 1;

    std::vector<std::wstring> incoming;
    if (!multi || *p == 0) incoming.push_back(first);
    else { while (*p) { incoming.push_back(first + L"\\" + p); p += wcslen(p) + 1; } }

    HWND ed = GetDlgItem(g.hwnd, targetId);
    if (multi) {
        auto existing = ParseInputs(GetTxt(ed));
        std::error_code ec;
        if (!existing.empty() && !(existing.size() == 1 && fs::is_directory(existing[0], ec))) {
            int ch = MessageBoxW(g.hwnd, L(L"Add selected files to current list?\r\nYes = Add, No = Replace",
                L"Добавить к текущему списку?\r\nДа = Добавить, Нет = Заменить",
                L"Додати до списку?\r\nТак = Додати, Ні = Замінити",
                L"Zur aktuellen Liste hinzufügen?\r\nJa = Hinzufügen, Nein = Ersetzen"),
                L"Kodoev-GTAVCompressor", MB_ICONQUESTION | MB_YESNOCANCEL);
            if (ch == IDCANCEL) return;
            if (ch == IDYES) {
                std::vector<std::wstring> merged;
                for (const auto& e : existing) merged.push_back(e.wstring());
                for (const auto& n : incoming) {
                    bool dup = false;
                    for (const auto& m : merged) if (!lstrcmpiW(m.c_str(), n.c_str())) { dup = true; break; }
                    if (!dup) merged.push_back(n);
                }
                incoming = std::move(merged);
            }
        }
    }
    std::wstring joined;
    for (const auto& item : incoming) { if (!joined.empty()) joined += L" | "; joined += item; }
    SetWindowTextW(ed, joined.c_str());
}

void LaunchWorker(std::function<void()> task) {
    if (g.busy) return;
    SaveCfg();
    if (g.worker.joinable()) g.worker.join();
    g.busy = true; g.logDirty = true; UpdateUiEnabled();
    SetWindowTextW(g.status, L(L"Running...", L"Работаем...", L"Працюємо...", L"Läuft..."));
    SendMessageW(g.prog, PBM_SETPOS, 0, 0);

    auto pushLog = [](const std::string& m) {
        bool post = false;
        { std::lock_guard<std::mutex> lk(g.mtx); g.logBuf += m; if (!g.logPending) { g.logPending = true; post = true; } }
        if (post) PostMessageW(g.hwnd, WM_APP_LOG, 0, 0);
    };
    g.engine = std::make_unique<OptimizerEngine>(pushLog, [](size_t d, size_t t) { PostMessageW(g.hwnd, WM_APP_PROG, d, t); });
    g.worker = std::thread([task = std::move(task), pushLog]() {
        try { task(); }
        catch (const StopError&) { pushLog("\r\n[STOP] Cancelled by user.\r\n"); }
        catch (const std::exception& e) { pushLog(std::string("\r\n[ERROR] ") + e.what() + "\r\n"); }
        PostMessageW(g.hwnd, WM_APP_DONE, 0, 0);
    });
}

void RunMain(bool dry) {
    auto inputs = ParseInputs(GetTxt(GetDlgItem(g.hwnd, ID_IN_PATH)));
    if (inputs.empty()) {
        MessageBoxW(g.hwnd, L(L"Select input folder or files first.", L"Сначала выберите папку или файлы.",
            L"Спочатку виберіть теку або файли.", L"Zuerst Quellordner oder Dateien wählen."),
            L"Kodoev-GTAVCompressor", MB_ICONWARNING);
        return;
    }
    auto chk = [](int id) { return SendMessageW(GetDlgItem(g.hwnd, id), BM_GETCHECK, 0, 0) == BST_CHECKED; };
    OptimizeConfig cfg;
    cfg.dry_run = dry; cfg.in_place = chk(ID_CHK_IN_PLACE);
    cfg.opt_ytd = chk(ID_CHK_YTD); cfg.opt_ydr_tex = chk(ID_CHK_YDR_TEX);
    cfg.replace_lod = chk(ID_CHK_LOD); cfg.clean_hi_ytd = chk(ID_CHK_HI_YTD);
    cfg.clean_hi_ydr = chk(ID_CHK_HI_YDR); cfg.clean_hi_yft = chk(ID_CHK_HI_YFT);
    cfg.skip_hi_ytd = chk(ID_CHK_SKIP_HI); cfg.fast_mip = chk(ID_CHK_FAST_MIP);
    cfg.mip_trim_only = cfg.fast_mip && !cfg.opt_ytd && !cfg.opt_ydr_tex;
    if (cfg.mip_trim_only) { cfg.opt_ytd = true; cfg.opt_ydr_tex = true; }
    if (!cfg.opt_ytd && !cfg.opt_ydr_tex && !cfg.replace_lod && !cfg.clean_hi_ytd && !cfg.clean_hi_ydr && !cfg.clean_hi_yft) {
        MessageBoxW(g.hwnd, L(L"Select at least one operation.", L"Выберите хотя бы одну операцию.",
            L"Виберіть хоча б одну операцію.", L"Mindestens eine Aktion wählen."),
            L"Kodoev-GTAVCompressor", MB_ICONWARNING);
        return;
    }
    std::wstring thrTxt = TrimUnquote(GetTxt(GetDlgItem(g.hwnd, ID_THRESH)));
    int th = thrTxt.empty() ? 128 : _wtoi(thrTxt.c_str());
    if (th < 1 || th > 65535) { MessageBoxW(g.hwnd, L"Min Res: 1..65535", L"Kodoev-GTAVCompressor", MB_ICONWARNING); return; }
    cfg.threshold = static_cast<unsigned>(th);
    cfg.passes = static_cast<unsigned>(SendMessageW(GetDlgItem(g.hwnd, ID_SCALE), CB_GETCURSEL, 0, 0) + 1);
    cfg.lang = static_cast<int>(g.lang);
    cfg.skip_patterns = ParseSkips();

    fs::path outDir = cfg.in_place ? fs::path{} : fs::path(TrimUnquote(GetTxt(GetDlgItem(g.hwnd, ID_OUT_PATH))));
    if (!dry && cfg.in_place && MessageBoxW(g.hwnd, L(L"In-place will OVERWRITE originals after verification. Continue?",
        L"In-place ПЕРЕЗАПИШЕТ оригиналы после проверки. Продолжить?",
        L"In-place ПЕРЕЗАПИШЕ оригінали. Продовжити?",
        L"In-place ÜBERSCHREIBT Originale nach Prüfung. Fortfahren?"),
        L"Kodoev-GTAVCompressor", MB_ICONWARNING | MB_YESNO) != IDYES) return;
    if (!dry && !CheckLowSpace(inputs, outDir)) return;
    g.lastOut = dry ? L"" : (outDir.empty() ? inputs.front().wstring() : outDir.wstring());
    LaunchWorker([inputs, outDir, cfg]() { g.engine->RunUnified(inputs, outDir, cfg); });
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g.hwnd = hwnd;
        g.font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        g.fontBold = CreateFontW(-18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");

        g.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, nullptr, nullptr);
        if (g.tip) {
            SendMessageW(g.tip, TTM_SETMAXTIPWIDTH, 0, 440);
            SendMessageW(g.tip, TTM_SETDELAYTIME, TTDT_INITIAL, 280);
            SendMessageW(g.tip, TTM_SETDELAYTIME, TTDT_AUTOPOP, 20000);
            SendMessageW(g.tip, TTM_ACTIVATE, TRUE, 0);
        }

        g.hdr = AddCtrl(-1, L"STATIC", L"Kodoev-GTAVCompressor", SS_LEFT, 0);
        SendMessageW(g.hdr, WM_SETFONT, reinterpret_cast<WPARAM>(g.fontBold), TRUE);
        g.langCb = AddCtrl(-1, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_LANG);
        for (auto s : {L"Lang: English", L"Язык: Русский", L"Мова: Українська", L"Sprache: Deutsch"})
            SendMessageW(g.langCb, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        g.themeCb = AddCtrl(-1, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_THEME);
        for (int i = 0; i < 4; ++i) g.nav[i] = AddCtrl(-1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_NAV_MAIN + i);

        AddCtrl(0, L"STATIC", L"", SS_LEFT, ID_LBL_IN);
        SendMessageW(AddCtrl(0, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_IN_PATH, WS_EX_CLIENTEDGE), EM_SETLIMITTEXT, 1024 * 1024, 0);
        AddCtrl(0, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_FOLDER);
        AddCtrl(0, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_FILES);
        AddCtrl(0, L"STATIC", L"", SS_LEFT, ID_LBL_OUT);
        AddCtrl(0, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_OUT_PATH, WS_EX_CLIENTEDGE);
        AddCtrl(0, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_OUT);
        AddCtrl(0, L"STATIC", L"", SS_LEFT, ID_LBL_RES);
        AddCtrl(0, L"EDIT", L"128", ES_AUTOHSCROLL | WS_TABSTOP, ID_THRESH, WS_EX_CLIENTEDGE);
        HWND sc = AddCtrl(0, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, ID_SCALE);
        for (auto s : {L"50% (1/2)", L"25% (1/4)", L"12.5% (1/8)"}) SendMessageW(sc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
        SendMessageW(sc, CB_SETCURSEL, 0, 0);
        for (auto [id, on] : {std::pair{ID_CHK_YTD, true}, {ID_CHK_YDR_TEX, true}, {ID_CHK_LOD, false}, {ID_CHK_HI_YTD, false},
                              {ID_CHK_HI_YDR, false}, {ID_CHK_HI_YFT, false}, {ID_CHK_SKIP_HI, true}, {ID_CHK_FAST_MIP, false}, {ID_CHK_IN_PLACE, false}})
            SendMessageW(AddCtrl(0, L"BUTTON", L"", BS_AUTOCHECKBOX | WS_TABSTOP, id), BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
        AddCtrl(0, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_PREVIEW);
        AddCtrl(0, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_BTN_RUN);

        SendMessageW(AddCtrl(1, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_AN_IN, WS_EX_CLIENTEDGE), EM_SETLIMITTEXT, 1024 * 1024, 0);
        AddCtrl(1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_AN_FOLDER);
        AddCtrl(1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_AN_FILES);
        AddCtrl(1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_AN_RUN);
        AddCtrl(1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_AN_SEND);
        AddCtrl(1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_AN_EXPLORER);
        AddCtrl(1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_AN_COPY);
        HWND lv = AddCtrl(1, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | WS_BORDER | WS_TABSTOP, ID_AN_LIST, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(lv, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
        int cws[] = {80, 95, 180, 540};
        for (int i = 0; i < 4; ++i) { LVCOLUMNW c{LVCF_WIDTH}; c.cx = cws[i]; ListView_InsertColumn(lv, i, &c); }

        AddCtrl(2, L"STATIC", L"", SS_LEFT, ID_LBL_TL_IN);
        AddCtrl(2, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_TL_IN, WS_EX_CLIENTEDGE);
        AddCtrl(2, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_TL_BROWSE);
        AddCtrl(2, L"STATIC", L"", SS_LEFT, ID_LBL_TL_OUT);
        AddCtrl(2, L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, ID_TL_OUT, WS_EX_CLIENTEDGE);
        AddCtrl(2, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_TL_OUT_BROWSE);
        AddCtrl(2, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_TL_YTD_INFO);
        AddCtrl(2, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_TL_YTD_EXP);
        AddCtrl(2, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_TL_RPF_LIST);
        AddCtrl(2, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_TL_RPF_EX);

        AddCtrl(3, L"STATIC", L"", SS_LEFT, ID_LBL_SKIP);
        SendMessageW(AddCtrl(3, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP, ID_SKIP_EDIT, WS_EX_CLIENTEDGE), EM_SETLIMITTEXT, 1024 * 1024, 0);

        g.openOutBtn = AddCtrl(-1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_OPEN_OUT);
        AddCtrl(-1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_SAVE_LOG);
        AddCtrl(-1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_CLEAR_LOG);
        g.stopBtn = AddCtrl(-1, L"BUTTON", L"", BS_PUSHBUTTON | WS_TABSTOP, ID_STOP);
        g.log = AddCtrl(-1, L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, ID_LOG, WS_EX_CLIENTEDGE);
        SendMessageW(g.log, EM_SETLIMITTEXT, 8 * 1024 * 1024, 0);
        g.prog = AddCtrl(-1, PROGRESS_CLASSW, L"", PBS_SMOOTH, ID_PROG);
        g.status = AddCtrl(-1, L"STATIC", L"", SS_RIGHT, ID_STATUS);

        DragAcceptFiles(hwnd, TRUE);
        LoadCfg(); ApplyLang(); ShowPage(g.page); ApplyTheme(); UpdateUiEnabled();
        return 0;
    }
    case WM_SIZE: Layout(); return 0;
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        mmi->ptMinTrackSize.x = 900; mmi->ptMinTrackSize.y = 630; return 0;
    }
    case WM_DROPFILES: {
        HDROP d = reinterpret_cast<HDROP>(wp);
        UINT cnt = DragQueryFileW(d, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::wstring> incoming;
        for (UINT i = 0; i < cnt; ++i) {
            UINT len = DragQueryFileW(d, i, nullptr, 0);
            std::wstring p(len + 1, 0);
            DragQueryFileW(d, i, p.data(), len + 1);
            p.resize(len);
            if (!p.empty()) incoming.push_back(std::move(p));
        }
        DragFinish(d);
        if (incoming.empty()) return 0;

        int id = (g.page == 1) ? ID_AN_IN : (g.page == 2 ? ID_TL_IN : ID_IN_PATH);
        HWND ed = GetDlgItem(hwnd, id);
        if (g.page == 2) {
            SetWindowTextW(ed, incoming.front().c_str());
            return 0;
        }
        std::vector<std::wstring> merged;
        for (const auto& ex : ParseInputs(GetTxt(ed))) merged.push_back(ex.wstring());
        for (const auto& nw : incoming) {
            bool dup = false;
            for (const auto& m : merged) if (!lstrcmpiW(m.c_str(), nw.c_str())) { dup = true; break; }
            if (!dup) merged.push_back(nw);
        }
        std::wstring joined;
        for (const auto& item : merged) { if (!joined.empty()) joined += L" | "; joined += item; }
        SetWindowTextW(ed, joined.c_str());
        return 0;
    }
    case WM_ERASEBKGND:
        if (g.dark && g.bgBrush) { RECT r; GetClientRect(hwnd, &r); FillRect(reinterpret_cast<HDC>(wp), &r, g.bgBrush); return 1; }
        break;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (g.dark && g.bgBrush) {
            HDC dc = reinterpret_cast<HDC>(wp); SetTextColor(dc, RGB(240, 240, 240)); SetBkColor(dc, RGB(28, 28, 30));
            return reinterpret_cast<LRESULT>(g.bgBrush);
        }
        break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (g.dark && g.editBrush) {
            HDC dc = reinterpret_cast<HDC>(wp); SetTextColor(dc, RGB(240, 240, 240)); SetBkColor(dc, RGB(42, 42, 46));
            return reinterpret_cast<LRESULT>(g.editBrush);
        }
        break;
    case WM_DRAWITEM:
        if (g.dark && wp != 0) { DrawDarkBtn(reinterpret_cast<const DRAWITEMSTRUCT*>(lp)); return TRUE; }
        break;
    case WM_SETTINGCHANGE:
        if (g.theme == Theme::Sys) ApplyTheme();
        return 0;
    case WM_NOTIFY: {
        auto* nm = reinterpret_cast<NMHDR*>(lp);
        if (nm && nm->idFrom == ID_AN_LIST) {
            if (nm->code == LVN_ITEMCHANGED) UpdateUiEnabled();
            else if (nm->code == NM_DBLCLK) SendMessageW(hwnd, WM_COMMAND, ID_AN_EXPLORER, 0);
            else if (nm->code == NM_RCLICK && ListView_GetNextItem(nm->hwndFrom, -1, LVNI_SELECTED) >= 0) {
                HMENU m = CreatePopupMenu();
                AppendMenuW(m, MF_STRING, ID_AN_SEND, L(L"Send to Main", L"В Главную", L"В Головну", L"Zum Haupttab"));
                AppendMenuW(m, MF_STRING, ID_AN_EXPLORER, L(L"Show in Explorer", L"Открыть папку", L"Показати в теці", L"Im Explorer"));
                AppendMenuW(m, MF_STRING, ID_AN_COPY, L(L"Copy Path", L"Копировать путь", L"Копіювати шлях", L"Pfad kopieren"));
                POINT pt; GetCursorPos(&pt);
                int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
                DestroyMenu(m);
                if (cmd) SendMessageW(hwnd, WM_COMMAND, cmd, 0);
            }
        }
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == ID_LANG && HIWORD(wp) == CBN_SELCHANGE) { g.lang = static_cast<Lang>(SendMessageW(g.langCb, CB_GETCURSEL, 0, 0)); ApplyLang(); SaveCfg(); return 0; }
        if (id == ID_THEME && HIWORD(wp) == CBN_SELCHANGE) { g.theme = static_cast<Theme>(SendMessageW(g.themeCb, CB_GETCURSEL, 0, 0)); ApplyTheme(); SaveCfg(); return 0; }
        if (id >= ID_NAV_MAIN && id <= ID_NAV_SKIPS) { ShowPage(id - ID_NAV_MAIN); return 0; }
        if (id == ID_BTN_FOLDER) { PickFolder(ID_IN_PATH); return 0; }
        if (id == ID_BTN_OUT) { PickFolder(ID_OUT_PATH); return 0; }
        if (id == ID_BTN_FILES) { PickFiles(ID_IN_PATH, L"GTA5 Assets (*.rpf;*.ytd;*.ydr)\0*.rpf;*.ytd;*.ydr\0All\0*.*\0", true); return 0; }
        if (id == ID_AN_FOLDER) { PickFolder(ID_AN_IN); return 0; }
        if (id == ID_AN_FILES) { PickFiles(ID_AN_IN, L"GTA5 Assets (*.rpf;*.ytd;*.ydr;*.yft;*.ydd)\0*.rpf;*.ytd;*.ydr;*.yft;*.ydd\0All\0*.*\0", true); return 0; }
        if (id == ID_TL_BROWSE) { PickFiles(ID_TL_IN, L"GTA5 Files (*.rpf;*.ytd)\0*.rpf;*.ytd\0All\0*.*\0", false); return 0; }
        if (id == ID_TL_OUT_BROWSE) { PickFolder(ID_TL_OUT); return 0; }
        if (id == ID_CHK_IN_PLACE) { UpdateUiEnabled(); return 0; }
        if (id == ID_BTN_PREVIEW) { RunMain(true); return 0; }
        if (id == ID_BTN_RUN) { RunMain(false); return 0; }
        if (id == ID_AN_RUN) {
            auto in = ParseInputs(GetTxt(GetDlgItem(hwnd, ID_AN_IN)));
            if (in.empty()) return 0;
            auto sk = ParseSkips(); g.lastOut.clear(); int lg = static_cast<int>(g.lang);
            LaunchWorker([in, sk, lg]() {
                auto res = g.engine->AnalyzeBloat(in, sk, lg);
                PostMessageW(g.hwnd, WM_APP_BLOAT, 0, reinterpret_cast<LPARAM>(new std::vector<BloatItem>(std::move(res))));
            });
            return 0;
        }
        if (id == ID_AN_SEND || id == ID_AN_EXPLORER || id == ID_AN_COPY) {
            int sel = ListView_GetNextItem(GetDlgItem(hwnd, ID_AN_LIST), -1, LVNI_SELECTED);
            if (sel < 0 || static_cast<size_t>(sel) >= g.bloat.size()) return 0;
            const auto& row = g.bloat[sel];
            if (id == ID_AN_SEND) { SetWindowTextW(GetDlgItem(hwnd, ID_IN_PATH), Utf8ToW(row.disk_path).c_str()); ShowPage(0); }
            else if (id == ID_AN_EXPLORER) ShellExecuteW(hwnd, L"open", L"explorer.exe", (L"/select,\"" + Utf8ToW(row.disk_path) + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            else if (OpenClipboard(hwnd)) {
                EmptyClipboard(); auto w = Utf8ToW(row.full_path);
                HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * 2);
                if (m) {
                    if (void* ptr = GlobalLock(m)) {
                        std::memcpy(ptr, w.c_str(), (w.size() + 1) * 2);
                        GlobalUnlock(m);
                        if (!SetClipboardData(CF_UNICODETEXT, m)) GlobalFree(m);
                    } else GlobalFree(m);
                }
                CloseClipboard();
            }
            return 0;
        }
        if (id == ID_TL_YTD_INFO || id == ID_TL_YTD_EXP || id == ID_TL_RPF_LIST || id == ID_TL_RPF_EX) {
            fs::path p(TrimUnquote(GetTxt(GetDlgItem(hwnd, ID_TL_IN))));
            fs::path o(TrimUnquote(GetTxt(GetDlgItem(hwnd, ID_TL_OUT))));
            if (p.empty()) return 0;
            fs::path dst = (id == ID_TL_YTD_EXP) ? (o.empty() ? p.parent_path() / "ytd_export" : o)
                                                 : (o.empty() ? p.parent_path() / "rpf_extract" : o);
            g.lastOut = (id == ID_TL_YTD_EXP || id == ID_TL_RPF_EX) ? dst.wstring() : L"";
            int lg = static_cast<int>(g.lang);
            LaunchWorker([id, p, dst, lg]() {
                if (id == ID_TL_YTD_INFO) g.engine->InspectYtd(p, lg);
                else if (id == ID_TL_YTD_EXP) g.engine->ExportYtd(p, dst, lg);
                else if (id == ID_TL_RPF_LIST) g.engine->ListRpf(p, lg);
                else if (id == ID_TL_RPF_EX) g.engine->ExtractAllRpf(p, dst, lg);
            });
            return 0;
        }
        if (id == ID_STOP && g.engine) {
            g.engine->RequestStop();
            SetWindowTextW(g.status, L(L"Stopping...", L"Остановка...", L"Зупинка...", L"Wird gestoppt..."));
            return 0;
        }
        if (id == ID_CLEAR_LOG) { g.logDirty = true; SetWindowTextW(g.log, L""); return 0; }
        if (id == ID_OPEN_OUT && !g.lastOut.empty()) {
            std::error_code ec;
            if (fs::is_directory(fs::path(g.lastOut), ec)) ShellExecuteW(hwnd, L"open", g.lastOut.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            else ShellExecuteW(hwnd, L"open", L"explorer.exe", (L"/select,\"" + g.lastOut + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            return 0;
        }
        if (id == ID_SAVE_LOG) {
            wchar_t p[MAX_PATH]{}; OPENFILENAMEW ofn{sizeof(ofn)};
            ofn.hwndOwner = hwnd; ofn.lpstrFilter = L"Text (*.txt)\0*.txt\0"; ofn.lpstrFile = p; ofn.nMaxFile = MAX_PATH;
            ofn.lpstrDefExt = L"txt"; ofn.Flags = OFN_OVERWRITEPROMPT;
            if (GetSaveFileNameW(&ofn)) { std::ofstream f(fs::path(p), std::ios::binary); f << WToUtf8(GetTxt(g.log)); }
            return 0;
        }
        break;
    }
    case WM_APP_LOG: {
        std::string b; { std::lock_guard<std::mutex> lk(g.mtx); b.swap(g.logBuf); g.logPending = false; }
        auto w = Utf8ToW(b);
        int len = GetWindowTextLengthW(g.log);
        if (len > 2 * 1024 * 1024) { SendMessageW(g.log, EM_SETSEL, 0, len / 2); SendMessageW(g.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(L"[Log trimmed]\r\n")); len = GetWindowTextLengthW(g.log); }
        SendMessageW(g.log, EM_SETSEL, len, len);
        SendMessageW(g.log, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(w.c_str()));
        SendMessageW(g.log, EM_SCROLLCARET, 0, 0);
        return 0;
    }
    case WM_APP_PROG: {
        size_t d = wp, t = lp;
        SendMessageW(g.prog, PBM_SETRANGE32, 0, static_cast<LPARAM>(t));
        SendMessageW(g.prog, PBM_SETPOS, d, 0);
        if (t > 0) SetWindowTextW(g.status, (std::to_wstring(d) + L" / " + std::to_wstring(t) + L" (" + std::to_wstring((d * 100) / t) + L"%)").c_str());
        return 0;
    }
    case WM_APP_BLOAT: {
        auto* ptr = reinterpret_cast<std::vector<BloatItem>*>(lp);
        g.bloat = std::move(*ptr); delete ptr;
        HWND lv = GetDlgItem(hwnd, ID_AN_LIST);
        ListView_DeleteAllItems(lv);
        for (size_t i = 0; i < g.bloat.size(); ++i) {
            auto c0 = Utf8ToW(g.bloat[i].type), c1 = Utf8ToW(g.bloat[i].size_str),
                 c2 = Utf8ToW(g.bloat[i].details), c3 = Utf8ToW(g.bloat[i].full_path);
            LVITEMW it{LVIF_TEXT, static_cast<int>(i)}; it.pszText = c0.data();
            int idx = ListView_InsertItem(lv, &it);
            ListView_SetItemText(lv, idx, 1, c1.data());
            ListView_SetItemText(lv, idx, 2, c2.data());
            ListView_SetItemText(lv, idx, 3, c3.data());
        }
        UpdateUiEnabled();
        return 0;
    }
    case WM_APP_DONE:
        if (g.worker.joinable()) g.worker.join();
        g.busy = false; UpdateUiEnabled();
        SetWindowTextW(g.status, L(L"Ready to purge", L"Готов к работе", L"Готовий до роботи", L"Bereit"));
        return 0;
    case WM_CLOSE:
        SaveCfg();
        if (g.busy && MessageBoxW(hwnd, L(L"An operation is still running. Stop it and exit?",
            L"Задача ещё выполняется. Остановить и выйти?",
            L"Задача ще виконується. Зупинити та вийти?",
            L"Ein Vorgang läuft noch. Abbrechen und beenden?"),
            L"Kodoev-GTAVCompressor", MB_ICONWARNING | MB_YESNO) != IDYES) return 0;
        DestroyWindow(hwnd); return 0;
    case WM_DESTROY:
        if (g.engine) g.engine->RequestStop();
        if (g.worker.joinable()) g.worker.join();
        DeleteObject(g.bgBrush); DeleteObject(g.editBrush); DeleteObject(g.font); DeleteObject(g.fontBold);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR, int) {
    OleInitialize(nullptr);
    INITCOMMONCONTROLSEX ic{sizeof(ic), ICC_PROGRESS_CLASS | ICC_LISTVIEW_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&ic);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc; wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"KodoevGTAVCompressorClass";
    RegisterClassExW(&wc);
    CreateWindowExW(0, wc.lpszClassName, L"Kodoev-GTAVCompressor",
        WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN | WS_VISIBLE,
        CW_USEDEFAULT, CW_USEDEFAULT, 962, 670, nullptr, nullptr, inst, nullptr);
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (m.message == WM_KEYDOWN && m.wParam == 'A' && (GetKeyState(VK_CONTROL) & 0x8000)) {
            HWND f = GetFocus(); wchar_t cls[16]{};
            if (f && GetClassNameW(f, cls, 16) > 0 && !lstrcmpiW(cls, L"EDIT")) { SendMessageW(f, EM_SETSEL, 0, -1); continue; }
        }
        if (!IsDialogMessageW(g.hwnd, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    OleUninitialize();
    return 0;
}