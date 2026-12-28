// Toby Engine 3 — moteur natif de Toby Bridge.
// Lit une requête JSON par ligne sur stdin, répond une ligne JSON sur stdout.
// Règle d'or : ne jamais bouger la souris ni prendre le focus, sauf op "mouse"/"type"
// (explicitement physiques) et la bascule éclair, qui attend une pause de frappe.
#ifndef UNICODE
#define UNICODE
#define _UNICODE
#endif
#define _WIN32_WINNT 0x0A00
#define NOMINMAX
#include <initguid.h>
#include <windows.h>
#include <windowsx.h>
#include <uiautomationclient.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlguid.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <io.h>
#include <fcntl.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "nlohmann/json.hpp"
using json = nlohmann::json;
typedef std::wstring W;

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 2
#endif
#ifndef DWMWA_CLOAKED
#define DWMWA_CLOAKED 14
#endif

// ---------- utilitaires ----------
template <class T> struct Com {
  T* p = nullptr;
  Com() {}
  Com(T* q) : p(q) {}
  Com(const Com& o) : p(o.p) { if (p) p->AddRef(); }
  Com(Com&& o) noexcept : p(o.p) { o.p = nullptr; }
  Com& operator=(Com o) { std::swap(p, o.p); return *this; }
  ~Com() { if (p) p->Release(); }
  T** out() { if (p) { p->Release(); p = nullptr; } return &p; }
  T* operator->() const { return p; }
  explicit operator bool() const { return p != nullptr; }
};
struct Fail { std::string msg; std::string code; };
[[noreturn]] static void fail(const std::string& m, const std::string& c = "error") { throw Fail{m, c}; }

static std::string u8(const W& s) {
  if (s.empty()) return "";
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0, 0, 0);
  std::string r(n, 0);
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n, 0, 0);
  return r;
}
static W w16(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), 0, 0);
  W r(n, 0);
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &r[0], n);
  return r;
}
// minuscules, sans accents, espaces compactés
static W norm(const W& in) {
  if (in.empty()) return in;
  int n = FoldStringW(MAP_COMPOSITE, in.data(), (int)in.size(), 0, 0);
  W d(n > 0 ? n : 0, 0);
  if (n > 0) FoldStringW(MAP_COMPOSITE, in.data(), (int)in.size(), &d[0], n); else d = in;
  W o; bool sp = true;
  for (wchar_t c : d) {
    if (c >= 0x300 && c <= 0x36F) continue;
    if (c == 0x2019) c = L'\'';
    if (c == L'&' ) continue;
    if (c == 0xA0 || c == L'\t' || c == L'\n' || c == L'\r') c = L' ';
    if (c == L' ') { if (sp) continue; sp = true; } else sp = false;
    o += (wchar_t)(uintptr_t)CharLowerW((LPWSTR)(uintptr_t)c);
  }
  while (!o.empty() && o.back() == L' ') o.pop_back();
  return o;
}
static double nowMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}
static std::string clip(std::string s, size_t n) {
  if (s.size() <= n) return s;
  while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
  return s.substr(0, n) + "…";
}
static W str(const json& a, const char* k) {
  auto it = a.find(k);
  if (it == a.end() || it->is_null()) return L"";
  if (it->is_string()) return w16(it->get<std::string>());
  if (it->is_number_integer()) return std::to_wstring(it->get<long long>());
  return L"";
}
static double num(const json& a, const char* k, double d) {
  auto it = a.find(k);
  if (it == a.end()) return d;
  if (it->is_number()) return it->get<double>();
  if (it->is_string()) { try { return std::stod(it->get<std::string>()); } catch (...) {} }
  return d;
}
static bool flag(const json& a, const char* k, bool d = false) {
  auto it = a.find(k);
  return it == a.end() || !it->is_boolean() ? d : it->get<bool>();
}
static bool has(const json& a, const char* k) { auto it = a.find(k); return it != a.end() && !it->is_null(); }
static std::string b64(const BYTE* d, size_t n) {
  static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string o; o.reserve(n * 4 / 3 + 4);
  for (size_t i = 0; i < n; i += 3) {
    unsigned v = d[i] << 16 | (i + 1 < n ? d[i + 1] << 8 : 0) | (i + 2 < n ? d[i + 2] : 0);
    o += T[v >> 18 & 63]; o += T[v >> 12 & 63];
    o += i + 1 < n ? T[v >> 6 & 63] : '='; o += i + 2 < n ? T[v & 63] : '=';
  }
  return o;
}

// ---------- état global ----------
static Com<IUIAutomation> g_uia;
static std::set<DWORD> g_ownPids;           // nos propres fenêtres : intouchables par Toby
static std::atomic<HWND> g_last{nullptr};   // dernière fenêtre ciblée
static std::atomic<bool> g_cancel{false};
static std::mutex g_outM, g_refM, g_capM, g_physM;
static std::map<HWND, double> g_capScale;

struct El {
  Com<IUIAutomationElement> el;
  HWND top = nullptr, ctl = nullptr;     // ctl : contrôle Win32 direct quand l'app n'a pas d'arbre UIA
  W name, value, aid;
  CONTROLTYPEID type = 0;
  RECT r{};
  bool enabled = true, off = false, pwd = false, focus = false;
  bool pInvoke = false, pSel = false, pTog = false, pExp = false, pVal = false, ro = false, pScroll = false;
  bool selected = false;
  int tog = -1, exp = -1;
};
static std::map<int, El> g_refs;
static int g_nextRef = 1;

static const struct { CONTROLTYPEID id; const char* n; const wchar_t* alt; bool act; } ROLES[] = {
  {UIA_ButtonControlTypeId, "button", L"bouton", true}, {UIA_EditControlTypeId, "edit", L"champ", true},
  {UIA_CheckBoxControlTypeId, "checkbox", L"case", true}, {UIA_RadioButtonControlTypeId, "radio", L"radio", true},
  {UIA_ComboBoxControlTypeId, "combobox", L"liste deroulante", true}, {UIA_ListItemControlTypeId, "listitem", L"element", true},
  {UIA_MenuItemControlTypeId, "menuitem", L"menu", true}, {UIA_TabItemControlTypeId, "tab", L"onglet", true},
  {UIA_TreeItemControlTypeId, "treeitem", L"arbre", true}, {UIA_HyperlinkControlTypeId, "link", L"lien", true},
  {UIA_SplitButtonControlTypeId, "splitbutton", L"bouton", true}, {UIA_DocumentControlTypeId, "document", L"document", true},
  {UIA_DataItemControlTypeId, "row", L"ligne", true}, {UIA_SliderControlTypeId, "slider", L"curseur", true},
  {UIA_SpinnerControlTypeId, "spinner", L"compteur", true}, {UIA_HeaderItemControlTypeId, "header", L"entete", true},
  {UIA_TextControlTypeId, "text", L"texte", false}, {UIA_ImageControlTypeId, "image", L"image", false},
  {UIA_ListControlTypeId, "list", L"liste", false}, {UIA_MenuControlTypeId, "menu", L"menu", false},
  {UIA_MenuBarControlTypeId, "menubar", L"menus", false}, {UIA_TabControlTypeId, "tabs", L"onglets", false},
  {UIA_TreeControlTypeId, "tree", L"arbre", false}, {UIA_TableControlTypeId, "table", L"tableau", false},
  {UIA_DataGridControlTypeId, "grid", L"tableau", false}, {UIA_GroupControlTypeId, "group", L"groupe", false},
  {UIA_PaneControlTypeId, "pane", L"panneau", false}, {UIA_WindowControlTypeId, "window", L"fenetre", false},
  {UIA_StatusBarControlTypeId, "status", L"etat", false}, {UIA_ToolBarControlTypeId, "toolbar", L"outils", false},
  {UIA_ProgressBarControlTypeId, "progress", L"progression", false}, {UIA_CustomControlTypeId, "custom", L"custom", false},
  {UIA_TitleBarControlTypeId, "titlebar", L"titre", false}, {UIA_ScrollBarControlTypeId, "scrollbar", L"ascenseur", false},
};
static const char* roleName(CONTROLTYPEID t) { for (auto& r : ROLES) if (r.id == t) return r.n; return "other"; }
static bool roleAct(CONTROLTYPEID t) { for (auto& r : ROLES) if (r.id == t) return r.act; return false; }
static bool roleMatch(CONTROLTYPEID t, const W& want) {
  if (want.empty()) return true;
  for (auto& r : ROLES) if (r.id == t) return norm(w16(r.n)) == want || norm(r.alt) == want;
  return false;
}

// ---------- fenêtres ----------
static W winText(HWND h) {
  wchar_t b[512]; DWORD_PTR n = 0;
  // GetWindowText lit le cache interne : jamais bloquant, même app figée
  n = GetWindowTextW(h, b, 512);
  return W(b, n);
}
static W winClass(HWND h) { wchar_t b[256]; int n = GetClassNameW(h, b, 256); return W(b, n); }
static DWORD winPid(HWND h) { DWORD p = 0; GetWindowThreadProcessId(h, &p); return p; }
static W procName(DWORD pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return L"";
  wchar_t b[MAX_PATH * 2]; DWORD n = MAX_PATH * 2; W r;
  if (QueryFullProcessImageNameW(h, 0, b, &n)) { r.assign(b, n); size_t i = r.find_last_of(L"\\/"); if (i != W::npos) r = r.substr(i + 1); }
  CloseHandle(h);
  return r;
}
static bool elevated(DWORD pid) {
  HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
  HANDLE t = 0; bool e = false;
  if (OpenProcessToken(h, TOKEN_QUERY, &t)) {
    TOKEN_ELEVATION te; DWORD n = 0;
    if (GetTokenInformation(t, TokenElevation, &te, sizeof te, &n)) e = te.TokenIsElevated != 0;
    CloseHandle(t);
  } else e = GetLastError() == ERROR_ACCESS_DENIED;
  CloseHandle(h);
  return e;
}
struct Win { HWND h; W title, proc, cls; DWORD pid; bool min, cloaked, owned; };
static BOOL CALLBACK enumCb(HWND h, LPARAM lp) {
  auto& v = *(std::vector<Win>*)lp;
  if (!IsWindowVisible(h)) return TRUE;
  DWORD pid = winPid(h);
  if (g_ownPids.count(pid)) return TRUE;
  W cls = winClass(h);
  if (cls == L"Progman" || cls == L"WorkerW" || cls == L"Shell_TrayWnd" || cls == L"Shell_SecondaryTrayWnd") return TRUE;
  LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
  bool owned = GetWindow(h, GW_OWNER) != nullptr;
  if ((ex & WS_EX_TOOLWINDOW) && !owned) return TRUE;
  int cl = 0; DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cl, sizeof cl);
  if (cl == 1 || cl == 4) return TRUE;              // fantômes UWP ; 2 = autre bureau virtuel, on garde
  W t = winText(h);
  RECT r; GetWindowRect(h, &r);
  if (t.empty() && !owned) return TRUE;
  if (r.right - r.left < 2 || r.bottom - r.top < 2) return TRUE;
  v.push_back({h, t, L"", cls, pid, IsIconic(h) != 0, cl != 0, owned});
  return TRUE;
}
static std::vector<Win> listWins() {
  std::vector<Win> v;
  EnumWindows(enumCb, (LPARAM)&v);
  std::map<DWORD, W> names;
  for (auto& w : v) { auto it = names.find(w.pid); if (it == names.end()) it = names.emplace(w.pid, procName(w.pid)).first; w.proc = it->second; }
  return v;
}
static json winJson(const Win& w) {
  json j = {{"id", (long long)(intptr_t)w.h}, {"title", clip(u8(w.title), 120)}, {"app", u8(w.proc)}};
  if (w.min) j["minimized"] = true;
  if (w.cloaked) j["otherDesktop"] = true;
  if (w.owned) j["dialog"] = true;
  if (GetForegroundWindow() == w.h) j["foreground"] = true;
  return j;
}
static HWND matchWin(const W& q, bool dialogs = false) {
  W n = norm(q);
  static const std::map<W, std::vector<W>> alias = {
    {L"teams", {L"ms-teams.exe", L"teams.exe"}}, {L"outlook", {L"olk.exe", L"outlook.exe"}}, {L"explorateur", {L"explorer.exe"}},
    {L"explorer", {L"explorer.exe"}}, {L"edge", {L"msedge.exe"}}, {L"word", {L"winword.exe"}}, {L"powerpoint", {L"powerpnt.exe"}},
    {L"vscode", {L"code.exe"}}, {L"vs code", {L"code.exe"}}, {L"bloc-notes", {L"notepad.exe"}}, {L"terminal", {L"windowsterminal.exe", L"powershell.exe", L"cmd.exe"}}};
  auto al = alias.find(n);
  HWND best = nullptr; int bs = 0;
  for (auto& w : listWins()) {
    if (w.owned && !dialogs && w.title.empty()) continue;
    W t = norm(w.title), p = norm(w.proc), base = p.size() > 4 && p.substr(p.size() - 4) == L".exe" ? p.substr(0, p.size() - 4) : p;
    int s = 0;
    if (t == n) s = 100;
    else if (al != alias.end() && std::find(al->second.begin(), al->second.end(), p) != al->second.end()) s = 95;
    else if (p == n || base == n) s = 90;
    else if (!n.empty() && t.find(n) != W::npos) s = t.compare(0, n.size(), n) == 0 ? 75 : 70;
    else if (n.size() > 2 && base.find(n) != W::npos) s = 60;
    if (s && w.owned) s -= 5;
    if (s && w.h == g_last.load()) s += 3;           // stabilité : on reste sur la même fenêtre
    if (s > bs) { bs = s; best = w.h; }              // EnumWindows suit l'ordre Z : à égalité, la plus récente
  }
  return best;
}
static HWND targetWin(const json& a, bool allowNone = false) {
  HWND h = nullptr;
  if (has(a, "window")) {
    const json& w = a["window"];
    if (w.is_number()) h = (HWND)(intptr_t)w.get<long long>();
    else {
      std::string s = w.get<std::string>();
      if (!s.empty() && s.find_first_not_of("0123456789") == std::string::npos) h = (HWND)(intptr_t)std::stoll(s);
      if (!h || !IsWindow(h)) h = matchWin(w16(s));
    }
    if (!h || !IsWindow(h)) { if (allowNone) return nullptr; fail("Fenêtre introuvable : " + (w.is_string() ? w.get<std::string>() : w.dump()), "no_window"); }
  } else {
    h = g_last.load();
    if (!h || !IsWindow(h)) h = GetForegroundWindow();
    if (!h) { if (allowNone) return nullptr; fail("Aucune fenêtre ciblée, précise window.", "no_window"); }
  }
  h = GetAncestor(h, GA_ROOT);
  if (g_ownPids.count(winPid(h))) fail("Les fenêtres de Toby Bridge ne sont pas pilotables à distance.", "own_window");
  static bool selfElev = elevated(GetCurrentProcessId());
  if (!selfElev && elevated(winPid(h))) fail("Cette app tourne en administrateur : Windows interdit de la piloter sans droits admin.", "elevated");
  g_last = h;
  return h;
}
// Une fenêtre minimisée n'a ni arbre fiable ni rendu : on la rouvre DERRIÈRE tout, sans l'activer.
static void watchFocus(HWND user, int ms);
static bool unminimizeBehind(HWND h) {
  if (!IsIconic(h)) return false;
  HWND fg = GetForegroundWindow(); watchFocus(fg, 3000);
  ShowWindowAsync(h, SW_SHOWNOACTIVATE);
  for (int i = 0; i < 40 && IsIconic(h); i++) Sleep(15);
  SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
  if (fg && GetForegroundWindow() != fg) SetForegroundWindow(fg);
  Sleep(60);
  return true;
}
static bool forceForeground(HWND h) {
  if (GetForegroundWindow() == h) return true;
  DWORD me = GetCurrentThreadId(), fgT = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
  bool at = fgT && fgT != me && AttachThreadInput(me, fgT, TRUE);
  SetForegroundWindow(h);
  if (at) AttachThreadInput(me, fgT, FALSE);
  for (int i = 0; i < 20 && GetForegroundWindow() != h; i++) Sleep(5);
  return GetForegroundWindow() == h;
}
// Surveille le premier plan : si l'action a fait surgir une fenêtre, on rend la main à l'utilisateur.
// Une boîte de dialogue peut surgir après la réponse : un veilleur reste actif un instant de plus.
// Il s'efface dès que TU cliques ou utilises Alt/Win : un changement voulu n'est jamais annulé.
static void emit(const json& j);
static std::atomic<double> g_watchEnd{0}; static std::atomic<HWND> g_watchUser{nullptr}; static std::atomic<bool> g_watching{false}, g_flash{false};
static void watchFocus(HWND user, int ms) {
  if (!user) return;
  double end = nowMs() + ms;
  if (g_watching) { if (end > g_watchEnd) g_watchEnd = end; return; }
  g_watchUser = user; g_watchEnd = end; g_watching = true;
  std::thread([] {
    GetAsyncKeyState(VK_LBUTTON); GetAsyncKeyState(VK_MENU); GetAsyncKeyState(VK_LWIN);
    while (nowMs() < g_watchEnd) {
      Sleep(8);
      if (g_flash) continue;
      if ((GetAsyncKeyState(VK_LBUTTON) & 0x8001) || (GetAsyncKeyState(VK_MENU) & 0x8001) || (GetAsyncKeyState(VK_LWIN) & 0x8001)) break;
      HWND now = GetForegroundWindow(), u = g_watchUser;
      if (!now || now == u) continue;
      if (!IsWindow(u) || g_ownPids.count(winPid(now))) break;
      bool ok = forceForeground(u);
      emit({{"event", "focus"}, {"restored", ok}});
    }
    g_watching = false;
  }).detach();
}
struct FocusGuard {
  HWND before; bool restored = false, stolen = false;
  FocusGuard(int ms = 3000) { before = GetForegroundWindow(); watchFocus(before, ms); }
  void check() {
    HWND now = GetForegroundWindow();
    if (before && now && now != before && IsWindow(before)) {
      stolen = true;
      restored = forceForeground(before);
    }
  }
  void put(json& o) const { o["focusKept"] = !stolen || restored; if (stolen) o["focusRestored"] = restored; }
};

// ---------- UI Automation ----------
static Com<IUIAutomationCacheRequest> cacheReq() {
  Com<IUIAutomationCacheRequest> c;
  if (FAILED(g_uia->CreateCacheRequest(c.out())) || !c) fail("UI Automation indisponible");
  static const PROPERTYID P[] = {UIA_NamePropertyId, UIA_ControlTypePropertyId, UIA_BoundingRectanglePropertyId, UIA_IsEnabledPropertyId,
    UIA_IsOffscreenPropertyId, UIA_AutomationIdPropertyId, UIA_IsPasswordPropertyId, UIA_HasKeyboardFocusPropertyId, UIA_RuntimeIdPropertyId,
    UIA_IsInvokePatternAvailablePropertyId, UIA_IsSelectionItemPatternAvailablePropertyId, UIA_IsTogglePatternAvailablePropertyId,
    UIA_IsExpandCollapsePatternAvailablePropertyId, UIA_IsValuePatternAvailablePropertyId, UIA_IsScrollPatternAvailablePropertyId,
    UIA_ValueValuePropertyId, UIA_ValueIsReadOnlyPropertyId, UIA_ToggleToggleStatePropertyId, UIA_ExpandCollapseExpandCollapseStatePropertyId,
    UIA_SelectionItemIsSelectedPropertyId};
  for (auto p : P) c->AddProperty(p);
  c->put_AutomationElementMode(AutomationElementMode_Full);
  return c;
}
static W vStr(IUIAutomationElement* e, PROPERTYID p) {
  VARIANT v; VariantInit(&v); W r;
  if (SUCCEEDED(e->GetCachedPropertyValue(p, &v)) && v.vt == VT_BSTR && v.bstrVal) r.assign(v.bstrVal, SysStringLen(v.bstrVal));
  VariantClear(&v); return r;
}
static bool vBool(IUIAutomationElement* e, PROPERTYID p, bool d = false) {
  VARIANT v; VariantInit(&v); bool r = d;
  if (SUCCEEDED(e->GetCachedPropertyValue(p, &v)) && v.vt == VT_BOOL) r = v.boolVal != VARIANT_FALSE;
  VariantClear(&v); return r;
}
static int vInt(IUIAutomationElement* e, PROPERTYID p, int d) {
  VARIANT v; VariantInit(&v); int r = d;
  if (SUCCEEDED(e->GetCachedPropertyValue(p, &v)) && v.vt == VT_I4) r = v.lVal;
  VariantClear(&v); return r;
}
static W runtimeId(IUIAutomationElement* e) {
  VARIANT v; VariantInit(&v); W r;
  if (SUCCEEDED(e->GetCachedPropertyValue(UIA_RuntimeIdPropertyId, &v)) && v.vt == (VT_I4 | VT_ARRAY) && v.parray) {
    LONG lo = 0, hi = -1; SafeArrayGetLBound(v.parray, 1, &lo); SafeArrayGetUBound(v.parray, 1, &hi);
    for (LONG i = lo; i <= hi; i++) { int x; SafeArrayGetElement(v.parray, &i, &x); r += std::to_wstring(x) + L"."; }
  }
  VariantClear(&v); return r;
}
static El readEl(Com<IUIAutomationElement> e, HWND top) {
  El x; x.top = top;
  BSTR b = nullptr;
  if (SUCCEEDED(e->get_CachedName(&b)) && b) { x.name.assign(b, SysStringLen(b)); SysFreeString(b); }
  e->get_CachedControlType(&x.type);
  VARIANT rv; VariantInit(&rv);
  if (SUCCEEDED(e->GetCachedPropertyValue(UIA_BoundingRectanglePropertyId, &rv)) && rv.vt == (VT_R8 | VT_ARRAY)) {
    double d[4] = {0}; for (LONG i = 0; i < 4; i++) SafeArrayGetElement(rv.parray, &i, &d[i]);
    for (double& q : d) if (!(q > -1e6 && q < 1e6)) q = 0;
    x.r = {(LONG)d[0], (LONG)d[1], (LONG)(d[0] + d[2]), (LONG)(d[1] + d[3])};
  }
  VariantClear(&rv);
  if (x.r.right <= x.r.left) { RECT q; if (SUCCEEDED(e->get_CachedBoundingRectangle(&q)) || SUCCEEDED(e->get_CurrentBoundingRectangle(&q))) x.r = q; }
  auto p = e.p;
  x.enabled = vBool(p, UIA_IsEnabledPropertyId, true); x.off = vBool(p, UIA_IsOffscreenPropertyId);
  x.aid = vStr(p, UIA_AutomationIdPropertyId); x.pwd = vBool(p, UIA_IsPasswordPropertyId); x.focus = vBool(p, UIA_HasKeyboardFocusPropertyId);
  x.pInvoke = vBool(p, UIA_IsInvokePatternAvailablePropertyId); x.pSel = vBool(p, UIA_IsSelectionItemPatternAvailablePropertyId);
  x.pTog = vBool(p, UIA_IsTogglePatternAvailablePropertyId); x.pExp = vBool(p, UIA_IsExpandCollapsePatternAvailablePropertyId);
  x.pVal = vBool(p, UIA_IsValuePatternAvailablePropertyId); x.pScroll = vBool(p, UIA_IsScrollPatternAvailablePropertyId);
  if (x.pVal) { x.ro = vBool(p, UIA_ValueIsReadOnlyPropertyId); if (!x.pwd) x.value = vStr(p, UIA_ValueValuePropertyId); }
  if (x.pTog) x.tog = vInt(p, UIA_ToggleToggleStatePropertyId, -1);
  if (x.pExp) x.exp = vInt(p, UIA_ExpandCollapseExpandCollapseStatePropertyId, -1);
  if (x.pSel) x.selected = vBool(p, UIA_SelectionItemIsSelectedPropertyId);
  x.el = std::move(e);
  return x;
}
// La fenêtre + ses menus, boîtes de dialogue et listes déroulantes (fenêtres séparées sous Windows)
static std::vector<HWND> family(HWND root) {
  struct C { HWND root; DWORD tid; std::vector<HWND> v; } c{root, GetWindowThreadProcessId(root, nullptr), {}};
  EnumWindows([](HWND h, LPARAM lp) -> BOOL {
    auto& c = *(C*)lp;
    if (h == c.root || !IsWindowVisible(h)) return TRUE;
    bool owned = GetAncestor(h, GA_ROOTOWNER) == GetAncestor(c.root, GA_ROOTOWNER) && !g_ownPids.count(winPid(h));
    bool menu = winClass(h) == L"#32768" && GetWindowThreadProcessId(h, nullptr) == c.tid;
    if (owned || menu) c.v.push_back(h);
    return TRUE;
  }, (LPARAM)&c);
  if (c.v.size() > 6) c.v.resize(6);
  c.v.push_back(root);
  return c.v;
}
static bool isChromium(HWND h) { W c = winClass(h); return c.rfind(L"Chrome_WidgetWin", 0) == 0 || c.find(L"TeamsWebView") != W::npos || c.find(L"WebView") != W::npos; }
static W ctlText(HWND c) {
  DWORD_PTR n = 0; std::vector<wchar_t> b(8192);
  if (!SendMessageTimeoutW(c, WM_GETTEXT, b.size(), (LPARAM)b.data(), SMTO_ABORTIFHUNG, 400, &n)) return L"";
  return W(b.data(), std::min<size_t>(n, b.size() - 1));
}
// Secours : vieilles apps sans arbre UIA, on lit directement les contrôles Win32
static std::vector<El> collectWin32(HWND h) {
  struct C { HWND top; std::vector<El> v; W label; } c{h, {}, L""};
  EnumChildWindows(h, [](HWND w, LPARAM lp) -> BOOL {
    auto& c = *(C*)lp; if (!IsWindowVisible(w)) return TRUE;
    W k = norm(winClass(w)); LONG st = GetWindowLongW(w, GWL_STYLE); El e; e.top = c.top; e.ctl = w; GetWindowRect(w, &e.r); e.enabled = IsWindowEnabled(w);
    if (k == L"button") {
      LONG t = st & BS_TYPEMASK; e.name = ctlText(w); if (t == BS_GROUPBOX) { c.label = e.name; return TRUE; }
      bool chk = t == BS_CHECKBOX || t == BS_AUTOCHECKBOX || t == BS_3STATE || t == BS_AUTO3STATE, rad = t == BS_RADIOBUTTON || t == BS_AUTORADIOBUTTON;
      e.type = chk ? UIA_CheckBoxControlTypeId : rad ? UIA_RadioButtonControlTypeId : UIA_ButtonControlTypeId; e.pInvoke = true;
      if (chk || rad) { DWORD_PTR r = 0; SendMessageTimeoutW(w, BM_GETCHECK, 0, 0, SMTO_ABORTIFHUNG, 300, &r); e.tog = (int)r; }
    } else if (k == L"edit" || k.rfind(L"richedit", 0) == 0) {
      e.type = UIA_EditControlTypeId; e.pVal = true; e.name = c.label; e.pwd = k == L"edit" && (st & ES_PASSWORD); e.ro = (st & ES_READONLY) != 0; if (!e.pwd) e.value = ctlText(w);
    } else if (k == L"static") { e.type = UIA_TextControlTypeId; e.name = ctlText(w); c.label = e.name; if (e.name.empty()) return TRUE; }
    else if (k == L"combobox") { e.type = UIA_ComboBoxControlTypeId; e.name = c.label; e.value = ctlText(w); }
    else if (k == L"listbox") { e.type = UIA_ListControlTypeId; e.name = c.label; }
    else return TRUE;
    c.v.push_back(e); return TRUE;
  }, (LPARAM)&c);
  return c.v;
}
static std::vector<El> collectUia(HWND h) {
  std::vector<El> out;
  auto cr = cacheReq();
  Com<IUIAutomationElement> root;
  if (FAILED(g_uia->ElementFromHandle(h, root.out())) || !root) return out;
  Com<IUIAutomationCondition> cond;
  g_uia->get_ControlViewCondition(cond.out());
  if (!cond) g_uia->CreateTrueCondition(cond.out());
  Com<IUIAutomationElementArray> arr;
  HRESULT hr = root->FindAllBuildCache(TreeScope_Descendants, cond.p, cr.p, arr.out());
  if (FAILED(hr) || !arr) return out;
  int n = 0; arr->get_Length(&n);
  out.reserve(n);
  for (int i = 0; i < n && i < 6000; i++) {
    Com<IUIAutomationElement> e;
    if (SUCCEEDED(arr->GetElement(i, e.out())) && e) out.push_back(readEl(std::move(e), h));
  }
  return out;
}
static std::vector<El> collectOne(HWND h) { auto v = collectUia(h); return v.empty() ? collectWin32(h) : v; }
static std::vector<El> collect(HWND root) {
  std::vector<El> all; std::set<W> seen;
  for (HWND h : family(root))
    for (auto& e : collectOne(h)) {
      W id = e.el ? runtimeId(e.el.p) : L"";
      if (!id.empty() && !seen.insert(id).second) continue;
      all.push_back(std::move(e));
    }
  return all;
}
static bool usable(const std::vector<El>& v) { int n = 0; for (auto& e : v) if (roleAct(e.type) && !e.off) n++; return n >= 5; }

static int addRef(const El& e) {
  std::lock_guard<std::mutex> l(g_refM);
  int id = g_nextRef++;
  g_refs[id] = e;
  while (g_refs.size() > 5000) g_refs.erase(g_refs.begin());
  return id;
}
static std::string line(const El& e, int ref) {
  std::string s = "e" + std::to_string(ref) + " " + roleName(e.type) + " \"" + clip(u8(e.name.empty() ? e.aid : e.name), 110) + "\"";
  for (auto& c : s) if (c == '\n' || c == '\r') c = ' ';
  if (e.pwd) s += " (mot de passe)";
  else if (!e.value.empty() && e.value != e.name) { auto v = clip(u8(e.value), 90); for (auto& c : v) if (c == '\n' || c == '\r') c = ' '; s += " =\"" + v + "\""; }
  if (e.tog == 1) s += " [x]"; else if (e.tog == 0) s += " [ ]";
  if (e.exp == 0) s += " (replié)"; else if (e.exp == 1) s += " (déplié)";
  if (e.selected) s += " (sélectionné)";
  if (!e.enabled) s += " (désactivé)";
  if (e.focus) s += " (focus)";
  return s;
}
static json place(const El& e) {
  return {{"x", (e.r.left + e.r.right) / 2}, {"y", (e.r.top + e.r.bottom) / 2}};
}
static json elJson(const El& e) {
  json j = place(e); j["role"] = roleName(e.type); j["name"] = clip(u8(e.name.empty() ? e.aid : e.name), 120); return j;
}

// ---------- recherche ----------
static std::vector<W> words(const W& n) {
  static const std::set<W> stop = {L"un", L"une", L"des", L"de", L"du", L"le", L"la", L"les", L"l", L"d", L"a", L"au", L"the", L"an", L"to", L"et", L"and", L"en", L"in"};
  std::vector<W> v; W c;
  for (wchar_t ch : n + L" ") { if (iswalnum(ch)) c += ch; else if (!c.empty()) { if (!stop.count(c)) { if (c.size() > 3 && (c.back() == L's' || c.back() == L'x')) c.pop_back(); v.push_back(c); } c.clear(); } }
  return v;
}
// Tous les mots demandés présents, au pluriel ou à l'article près : « joindre un fichier » trouve « Joindre des fichiers »
static double wordHit(const std::vector<W>& q, const W& name) {
  if (q.empty()) return 0; auto w = words(name); int h = 0;
  for (auto& a : q) for (auto& b : w) if (a == b || (a.size() > 3 && b.size() > 3 && (a.compare(0, 4 + (a.size() > 6), b, 0, 4 + (a.size() > 6)) == 0))) { h++; break; }
  return (double)h / q.size();
}
struct Query { W name, role; int nth = 1; bool forText = false; };
static int score(const El& e, const Query& q) {
  if (!roleMatch(e.type, q.role)) return 0;
  int s = 0;
  if (q.name.empty()) s = 50;
  else {
    W n = norm(e.name), a = norm(e.aid), v = e.type == UIA_EditControlTypeId || e.type == UIA_ComboBoxControlTypeId ? norm(e.value) : L"";
    if (n == q.name) s = 100;
    else if (!a.empty() && a == q.name) s = 92;
    else if (!n.empty() && n.compare(0, q.name.size(), q.name) == 0) s = (n.size() > q.name.size() && iswalnum(n[q.name.size()])) ? 72 : 84;
    else { size_t i = n.find(q.name); if (i != W::npos) s = (i == 0 || !iswalnum(n[i - 1])) ? 68 : 55; }
    if (!s && !v.empty() && v.find(q.name) != W::npos) s = 50;
    if (!s && n.size() < 90) { auto w = words(q.name); if (w.size() > 1 && wordHit(w, n) >= 0.999) s = 46; }
    if (!s) return 0;
    s -= (int)std::min<size_t>(12, (n.size() > q.name.size() ? n.size() - q.name.size() : 0) / 12);
  }
  if (q.forText) {
    bool ed = e.type == UIA_EditControlTypeId || e.type == UIA_DocumentControlTypeId || e.type == UIA_ComboBoxControlTypeId || (e.pVal && !e.ro);
    if (!ed) return 0;
    if (e.ro) s -= 30;
    if (e.focus && q.name.empty()) s += 20;
    if (e.pwd) s -= 40;
  } else if (roleAct(e.type)) s += 12;
  else if (e.type == UIA_TextControlTypeId) s += 2;
  if (!e.enabled) s -= 25;
  if (e.off) s -= 15;
  if (e.r.right <= e.r.left) s -= 10;
  return s;
}
static bool pick(std::vector<El>& v, const Query& q, El& out) {
  std::vector<std::pair<int, int>> r;
  for (int i = 0; i < (int)v.size(); i++) { int s = score(v[i], q); if (s > 0) r.push_back({-s, i}); }
  if ((int)r.size() < q.nth) return false;
  std::stable_sort(r.begin(), r.end(), [](auto& a, auto& b) { return a.first < b.first; });
  out = v[r[q.nth - 1].second];
  return true;
}
static El resolve(const json& a, bool forText, HWND* winOut = nullptr) {
  if (has(a, "ref")) {
    W r = str(a, "ref"); int id = 0;
    try { id = std::stoi(!r.empty() && (r[0] == L'e' || r[0] == L'E') ? r.substr(1) : r); } catch (...) {}
    std::lock_guard<std::mutex> l(g_refM);
    auto it = g_refs.find(id);
    if (it == g_refs.end()) fail("Référence inconnue ou périmée, refais ui_snapshot.", "stale_ref");
    El e = it->second;
    if (!IsWindow(e.top)) fail("La fenêtre de cet élément est fermée.", "stale_ref");
    if (g_ownPids.count(winPid(e.top))) fail("Fenêtre protégée.", "own_window");
    CONTROLTYPEID t = 0;
    if (!e.el ? !IsWindow(e.ctl) : FAILED(e.el->get_CurrentControlType(&t))) fail("Cet élément n'existe plus, refais ui_snapshot.", "stale_ref");
    RECT rc; if (e.el ? SUCCEEDED(e.el->get_CurrentBoundingRectangle(&rc)) : GetWindowRect(e.ctl, &rc)) e.r = rc;
    HWND ro = GetAncestor(e.top, GA_ROOTOWNER);
    g_last = ro ? ro : e.top; if (winOut) *winOut = e.top;
    return e;
  }
  HWND h = targetWin(a);
  unminimizeBehind(h);
  if (winOut) *winOut = h;
  Query q; q.name = norm(str(a, "name")); q.role = norm(str(a, "role")); q.nth = std::max(1, (int)num(a, "nth", 1)); q.forText = forText;
  if (q.name.empty() && q.role.empty() && !forText) fail("Précise name, role ou ref.", "bad_args");
  double end = nowMs() + num(a, "timeout", 4000);
  int pause = 25;
  for (;;) {
    auto v = collect(h);
    El e;
    if (pick(v, q, e)) return e;
    if (g_cancel) fail("Annulé.", "cancelled");
    if (nowMs() >= end) {
      auto want = words(q.name); std::vector<std::pair<double, std::string>> near_; std::set<W> seen; int idx = 0;
      for (auto& x : v) if (!x.name.empty() && x.name.size() < 80 && !x.off && roleAct(x.type) && (!forText || x.pVal) && seen.insert(x.name).second) near_.push_back({-wordHit(want, norm(x.name)) + 1e-6 * idx++, clip(u8(x.name), 40)});
      std::stable_sort(near_.begin(), near_.end(), [](auto& a, auto& b) { return a.first < b.first; });
      std::string vis; for (size_t z = 0; z < near_.size() && z < 14; z++) vis += (z ? ", " : "") + near_[z].second;
      fail("Introuvable : \"" + u8(str(a, "name")) + "\"" + (vis.empty() ? "" : ". Visibles : " + vis), "not_found");
    }
    Sleep(pause); pause = std::min(150, pause * 2);
  }
}

// ---------- messages directs (arrière-plan, sans UIA) ----------
static HWND deepest(HWND top, POINT scr) {
  HWND h = top;
  for (int i = 0; i < 24; i++) {
    POINT c = scr; ScreenToClient(h, &c);
    HWND n = ChildWindowFromPointEx(h, c, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
    if (!n || n == h) break;
    h = n;
  }
  return h;
}
static void postClick(HWND top, POINT scr, bool right, bool dbl, HWND direct = nullptr) {
  HWND h = direct && IsWindow(direct) ? direct : deepest(top, scr);
  POINT c = scr; ScreenToClient(h, &c);
  LPARAM lp = MAKELPARAM(c.x, c.y);
  UINT dn = right ? WM_RBUTTONDOWN : WM_LBUTTONDOWN, up = right ? WM_RBUTTONUP : WM_LBUTTONUP;
  WPARAM mk = right ? MK_RBUTTON : MK_LBUTTON;
  PostMessageW(h, WM_MOUSEMOVE, 0, lp);
  if (!PostMessageW(h, dn, mk, lp)) fail("Windows a refusé le clic (app protégée ou administrateur).", "denied");
  Sleep(12);
  PostMessageW(h, up, 0, lp);
  if (dbl) { Sleep(25); PostMessageW(h, right ? WM_RBUTTONDBLCLK : WM_LBUTTONDBLCLK, mk, lp); Sleep(12); PostMessageW(h, up, 0, lp); }
}
static HWND focusChild(HWND top) {
  GUITHREADINFO g{}; g.cbSize = sizeof g;
  if (GetGUIThreadInfo(GetWindowThreadProcessId(top, nullptr), &g) && g.hwndFocus && GetAncestor(g.hwndFocus, GA_ROOTOWNER) == GetAncestor(top, GA_ROOTOWNER)) return g.hwndFocus;
  return top;
}
static const std::map<W, WORD>& vkMap() {
  static const std::map<W, WORD> m = {{L"enter", VK_RETURN}, {L"entree", VK_RETURN}, {L"return", VK_RETURN}, {L"tab", VK_TAB}, {L"esc", VK_ESCAPE}, {L"escape", VK_ESCAPE},
    {L"echap", VK_ESCAPE}, {L"space", VK_SPACE}, {L"espace", VK_SPACE}, {L"backspace", VK_BACK}, {L"retour", VK_BACK}, {L"delete", VK_DELETE}, {L"suppr", VK_DELETE}, {L"insert", VK_INSERT},
    {L"home", VK_HOME}, {L"end", VK_END}, {L"pageup", VK_PRIOR}, {L"pagedown", VK_NEXT}, {L"up", VK_UP}, {L"down", VK_DOWN}, {L"left", VK_LEFT}, {L"right", VK_RIGHT},
    {L"haut", VK_UP}, {L"bas", VK_DOWN}, {L"gauche", VK_LEFT}, {L"droite", VK_RIGHT}, {L"plus", VK_OEM_PLUS}, {L"minus", VK_OEM_MINUS}, {L"apps", VK_APPS}};
  return m;
}
struct Keys { std::vector<WORD> mods; WORD vk = 0; };
static Keys parseKeys(const W& s) {
  Keys k; W n = norm(s), cur; std::vector<W> parts;
  for (wchar_t c : n) { if (c == L'+' && !cur.empty()) { parts.push_back(cur); cur.clear(); } else if (c != L' ') cur += c; }
  if (!cur.empty()) parts.push_back(cur);
  for (auto& p : parts) {
    if (p == L"ctrl" || p == L"control") k.mods.push_back(VK_CONTROL);
    else if (p == L"shift" || p == L"maj") k.mods.push_back(VK_SHIFT);
    else if (p == L"alt") k.mods.push_back(VK_MENU);
    else if (p == L"win" || p == L"super") k.mods.push_back(VK_LWIN);
    else {
      auto it = vkMap().find(p);
      if (it != vkMap().end()) k.vk = it->second;
      else if (p.size() > 1 && p[0] == L'f' && iswdigit(p[1])) k.vk = (WORD)(VK_F1 + std::min(24, std::max(1, _wtoi(p.c_str() + 1))) - 1);
      else if (p.size() == 1) { SHORT v = VkKeyScanW(p[0]); if (v != -1) { k.vk = LOBYTE(v); if ((HIBYTE(v) & 1) && k.mods.empty()) k.mods.push_back(VK_SHIFT); } }
    }
  }
  if (!k.vk && k.mods.empty()) fail("Touche inconnue : " + u8(s), "bad_args");
  return k;
}
static bool extKey(WORD v) { return (v >= VK_PRIOR && v <= VK_DOWN) || v == VK_INSERT || v == VK_DELETE || v == VK_LWIN || v == VK_APPS; }
static LPARAM keyLp(WORD vk, bool up) {
  LPARAM lp = 1 | ((LPARAM)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) << 16) | (extKey(vk) ? 1 << 24 : 0);
  return up ? lp | (LPARAM)0xC0000000u : lp;
}
static std::atomic<DWORD> g_ownTick{0};               // nos propres frappes ne comptent pas comme les tiennes
static void sendKeys(const Keys& k) {
  std::vector<INPUT> in;
  auto add = [&](WORD v, bool up) { INPUT i{}; i.type = INPUT_KEYBOARD; i.ki.wVk = v; i.ki.wScan = (WORD)MapVirtualKeyW(v, MAPVK_VK_TO_VSC); i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (extKey(v) ? KEYEVENTF_EXTENDEDKEY : 0); in.push_back(i); };
  for (WORD m : k.mods) add(m, false);
  if (k.vk) { add(k.vk, false); add(k.vk, true); }
  for (size_t i = k.mods.size(); i-- > 0;) add(k.mods[i], true);
  UINT sent = SendInput((UINT)in.size(), in.data(), sizeof(INPUT)); g_ownTick = GetTickCount();
  if (sent != in.size()) fail("Windows a refusé la frappe.", "denied");
}
static bool sendText(const W& t, HWND must) {
  for (size_t i = 0; i < t.size();) {
    if (must && GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != GetAncestor(must, GA_ROOTOWNER)) return false;  // l'utilisateur a repris la main : stop net
    if (t[i] == L'\r') { i++; continue; }
    if (t[i] == L'\n') { sendKeys({{VK_SHIFT}, VK_RETURN}); i++; continue; }   // Maj+Entrée : jamais d'envoi accidentel
    std::vector<INPUT> in;
    for (int n = 0; n < 40 && i < t.size() && t[i] != L'\n' && t[i] != L'\r'; n++, i++) {
      INPUT a{}; a.type = INPUT_KEYBOARD; a.ki.wScan = t[i]; a.ki.dwFlags = KEYEVENTF_UNICODE; in.push_back(a);
      a.ki.dwFlags |= KEYEVENTF_KEYUP; in.push_back(a);
    }
    SendInput((UINT)in.size(), in.data(), sizeof(INPUT)); g_ownTick = GetTickCount();
    Sleep(4);
  }
  return true;
}
static DWORD idleMs() { LASTINPUTINFO l{sizeof l, 0}; GetLastInputInfo(&l); if (g_ownTick && (LONG)(l.dwTime - g_ownTick) <= 40) return 100000; return GetTickCount() - l.dwTime; }
// Bascule éclair : attend une pause de l'utilisateur, passe devant quelques dizaines de ms, rend la main.
static json flash(HWND top, const std::function<void()>& work) {
  std::lock_guard<std::mutex> lk(g_physM);
  double t0 = nowMs(), end = t0 + 15000;
  while (idleMs() < 700) { if (g_cancel) fail("Annulé.", "cancelled"); if (nowMs() > end) fail("Tu es en train d'utiliser le PC : bascule éclair reportée.", "user_busy"); Sleep(40); }
  double waited = nowMs() - t0;
  HWND prev = GetForegroundWindow();
  bool same = prev == top; g_flash = true; struct R { ~R() { g_flash = false; } } r_;
  double t1 = nowMs();
  if (!forceForeground(top)) fail("Windows a refusé la bascule éclair.", "denied");
  std::string err, code;
  try { work(); } catch (Fail& f) { err = f.msg; code = f.code; }
  bool back = same || !prev || forceForeground(prev);
  if (!err.empty()) fail(err, code);
  return {{"ms", (int)(nowMs() - t1)}, {"waitedMs", (int)waited}, {"handedBack", back}};
}

// ---------- frappe fantôme ----------
// On se rattache à la file d'entrée de l'app visée et on y place le focus INTERNE : elle se croit active,
// alors que ta fenêtre reste devant et que ton clavier continue d'aller chez toi. L'état Ctrl/Maj n'est modifié que pour elle.
static std::mutex g_ghostM; static std::set<W> g_ghostKo;            // apps où ça ne marche pas : on ne réessaie pas à chaque fois
static bool ghostKo(const W& k) { std::lock_guard<std::mutex> l(g_ghostM); return g_ghostKo.count(k) > 0; }
static void ghostFail(const W& k) { std::lock_guard<std::mutex> l(g_ghostM); g_ghostKo.insert(k); }
static HWND renderHost(HWND top, const RECT* r) {
  struct C { const RECT* r; HWND best; LONG ar; } c{r, nullptr, 0};
  EnumChildWindows(top, [](HWND h, LPARAM lp) -> BOOL {
    auto& c = *(C*)lp; if (winClass(h) != L"Chrome_RenderWidgetHostHWND") return TRUE;
    RECT w; GetWindowRect(h, &w); LONG ar = (w.right - w.left) * (w.bottom - w.top);
    if (c.r && c.r->right > c.r->left) { POINT p{(c.r->left + c.r->right) / 2, (c.r->top + c.r->bottom) / 2}; if (!PtInRect(&w, p)) return TRUE; }
    if (ar > c.ar) { c.ar = ar; c.best = h; } return TRUE; }, (LPARAM)&c);
  return c.best;
}
struct Ghost {
  DWORD me = GetCurrentThreadId(), tid = 0; bool on = false; HWND kb = nullptr; BYTE saved[256]{};
  Ghost(HWND target) {
    MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);              // crée notre file de messages
    tid = GetWindowThreadProcessId(target, nullptr);
    DWORD fgT = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    if (tid && tid != me && tid != fgT && !IsHungAppWindow(GetAncestor(target, GA_ROOT))) on = AttachThreadInput(me, tid, TRUE);
    if (on) { GetKeyboardState(saved); SetFocus(target); HWND f = GetFocus(); kb = f && GetWindowThreadProcessId(f, nullptr) == tid ? f : target; }
  }
  void mods(const std::vector<WORD>& v, bool down) {
    BYTE k[256]; GetKeyboardState(k);
    for (WORD m : v) { k[m] = down ? 0x80 : 0; if (m == VK_CONTROL) k[VK_LCONTROL] = k[m]; if (m == VK_SHIFT) k[VK_LSHIFT] = k[m]; if (m == VK_MENU) k[VK_LMENU] = k[m]; }
    SetKeyboardState(k);
  }
  // Les messages envoyés doublent les messages postés : on laisse d'abord la file se vider, puis on vérifie que l'app répond.
  // Sinon Ctrl serait relâché avant que la touche ne soit lue.
  void sync(DWORD ms = 400) { DWORD_PTR r; Sleep(18); SendMessageTimeoutW(kb, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, ms, &r); Sleep(4); SendMessageTimeoutW(kb, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, ms, &r); }
  void key(const Keys& k) {
    bool alt = std::find(k.mods.begin(), k.mods.end(), VK_MENU) != k.mods.end() && k.mods.size() == 1;
    if (!k.mods.empty()) { mods(k.mods, true); for (WORD m : k.mods) PostMessageW(kb, alt ? WM_SYSKEYDOWN : WM_KEYDOWN, m, keyLp(m, false)); }
    PostMessageW(kb, alt ? WM_SYSKEYDOWN : WM_KEYDOWN, k.vk, keyLp(k.vk, false) | (alt ? 1 << 29 : 0)); PostMessageW(kb, alt ? WM_SYSKEYUP : WM_KEYUP, k.vk, keyLp(k.vk, true));
    sync();
    if (!k.mods.empty()) { for (WORD m : k.mods) PostMessageW(kb, alt ? WM_SYSKEYUP : WM_KEYUP, m, keyLp(m, true)); sync(); mods(k.mods, false); }
  }
  void text(const W& t) {
    int n = 0;
    for (wchar_t c : t) { if (c == L'\r') continue; if (c == L'\n') { key({{VK_SHIFT}, VK_RETURN}); continue; } PostMessageW(kb, WM_CHAR, c, 1); if (++n % 64 == 0) sync(); }
    sync(1500);
  }
  ~Ghost() { if (on) { SetKeyboardState(saved); AttachThreadInput(me, tid, FALSE); } }
};

// ---------- actions ----------
static W readValue(const El& e) {
  if (!e.el) return e.pwd ? L"" : ctlText(e.ctl);
  Com<IUIAutomationValuePattern> vp;
  if (SUCCEEDED(e.el->GetCurrentPatternAs(UIA_ValuePatternId, IID_IUIAutomationValuePattern, (void**)vp.out())) && vp) {
    BSTR b = nullptr; if (SUCCEEDED(vp->get_CurrentValue(&b)) && b) { W r(b, SysStringLen(b)); SysFreeString(b); if (!r.empty()) return r; }
  }
  Com<IUIAutomationTextPattern> tp;
  if (SUCCEEDED(e.el->GetCurrentPatternAs(UIA_TextPatternId, IID_IUIAutomationTextPattern, (void**)tp.out())) && tp) {
    Com<IUIAutomationTextRange> r; BSTR b = nullptr;
    if (SUCCEEDED(tp->get_DocumentRange(r.out())) && r && SUCCEEDED(r->GetText(100000, &b)) && b) { W s(b, SysStringLen(b)); SysFreeString(b); return s; }
  }
  return L"";
}
// Certaines apps (Win32 surtout) ne rendent Invoke qu'à la fermeture de la boîte ouverte : on n'attend pas.
static bool runBounded(std::function<HRESULT()> f, HRESULT& hr, DWORD ms = 1200) {
  struct S { std::mutex m; std::condition_variable c; bool done = false; HRESULT hr = E_FAIL; };
  auto s = std::make_shared<S>();
  std::thread([s, f] {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HRESULT h = f();
    { std::lock_guard<std::mutex> l(s->m); s->hr = h; s->done = true; }
    s->c.notify_all(); CoUninitialize();
  }).detach();
  std::unique_lock<std::mutex> l(s->m);
  if (!s->c.wait_for(l, std::chrono::milliseconds(ms), [&] { return s->done; })) { hr = S_OK; return false; }
  hr = s->hr; return true;
}
template <class P> static Com<P> pat(const Com<IUIAutomationElement>& e, PATTERNID id, REFIID iid) {
  Com<P> p; e->GetCurrentPatternAs(id, iid, (void**)p.out()); return p;
}
static std::string tryPatterns(const Com<IUIAutomationElement>& e, CONTROLTYPEID t, bool strong) {
  HRESULT hr = E_FAIL;
  auto inv = [&]() -> bool { auto p = pat<IUIAutomationInvokePattern>(e, UIA_InvokePatternId, IID_IUIAutomationInvokePattern); return p && (runBounded([p] { return p->Invoke(); }, hr), SUCCEEDED(hr)); };
  auto sel = [&]() -> bool { auto p = pat<IUIAutomationSelectionItemPattern>(e, UIA_SelectionItemPatternId, IID_IUIAutomationSelectionItemPattern); return p && (runBounded([p] { return p->Select(); }, hr), SUCCEEDED(hr)); };
  auto tog = [&]() -> bool { auto p = pat<IUIAutomationTogglePattern>(e, UIA_TogglePatternId, IID_IUIAutomationTogglePattern); return p && (runBounded([p] { return p->Toggle(); }, hr), SUCCEEDED(hr)); };
  auto exp = [&]() -> bool {
    auto p = pat<IUIAutomationExpandCollapsePattern>(e, UIA_ExpandCollapsePatternId, IID_IUIAutomationExpandCollapsePattern);
    if (!p) return false;
    ExpandCollapseState st = ExpandCollapseState_Collapsed; p->get_CurrentExpandCollapseState(&st);
    if (st == ExpandCollapseState_LeafNode) return false;
    runBounded([p, st] { return st == ExpandCollapseState_Expanded ? p->Collapse() : p->Expand(); }, hr); return SUCCEEDED(hr);
  };
  auto def = [&]() -> bool {
    auto p = pat<IUIAutomationLegacyIAccessiblePattern>(e, UIA_LegacyIAccessiblePatternId, IID_IUIAutomationLegacyIAccessiblePattern);
    if (!p) return false;
    BSTR b = nullptr; p->get_CurrentDefaultAction(&b); bool any = b && SysStringLen(b); SysFreeString(b);
    return any && (runBounded([p] { return p->DoDefaultAction(); }, hr), SUCCEEDED(hr));
  };
  if (t == UIA_CheckBoxControlTypeId) { if (tog()) return "toggle"; }
  if (t == UIA_TabItemControlTypeId || t == UIA_RadioButtonControlTypeId) { if (sel()) return "select"; }
  if (t == UIA_ComboBoxControlTypeId) { if (exp()) return "expand"; }
  if (inv()) return "invoke";
  if (sel()) return "select";
  if (tog()) return "toggle";
  if (exp()) return "expand";
  if (strong && def()) return "default-action";
  return "";
}
static json opClick(const json& a) {
  HWND w; El e = resolve(a, false, &w);
  bool right = str(a, "button") == L"right" || flag(a, "right"), dbl = flag(a, "double");
  FocusGuard fg; std::string how;
  if (!e.enabled) { BOOL en = FALSE; if (e.el) e.el->get_CurrentIsEnabled(&en); if (!en) fail("Élément désactivé : " + u8(e.name), "disabled"); }
  if (e.el && e.off) { auto p = pat<IUIAutomationScrollItemPattern>(e.el, UIA_ScrollItemPatternId, IID_IUIAutomationScrollItemPattern); if (p) { p->ScrollIntoView(); Sleep(40); RECT rc; if (SUCCEEDED(e.el->get_CurrentBoundingRectangle(&rc))) e.r = rc; } }
  if (e.el && !right && !dbl && !flag(a, "posted")) {
    how = tryPatterns(e.el, e.type, true);
    if (how.empty()) {                                 // texte ou icône posé dans un bouton : on remonte un peu
      Com<IUIAutomationTreeWalker> tw; g_uia->get_ControlViewWalker(tw.out());
      Com<IUIAutomationElement> cur = e.el;
      for (int i = 0; tw && i < 3 && how.empty(); i++) {
        Com<IUIAutomationElement> up; if (FAILED(tw->GetParentElement(cur.p, up.out())) || !up) break;
        CONTROLTYPEID t = 0; up->get_CurrentControlType(&t);
        if (t == UIA_WindowControlTypeId || t == UIA_PaneControlTypeId || t == UIA_DocumentControlTypeId) break;
        how = tryPatterns(up, t, false); cur = up;
      }
      if (!how.empty()) how = "parent-" + how;
    }
  }
  if (how.empty()) {
    if (e.r.right <= e.r.left) fail("Élément sans position ni action : " + u8(e.name), "no_action");
    postClick(e.top, {(e.r.left + e.r.right) / 2, (e.r.top + e.r.bottom) / 2}, right, dbl, e.ctl); how = "message";
  }
  Sleep(15); fg.check();
  json o = {{"how", how}, {"element", elJson(e)}}; fg.put(o);
  return o;
}
// Texte réellement affiché dans un champ : valeur, motif texte, valeur MSAA, puis textes enfants (éditeurs riches)
static W readDeep(const El& e) {
  W a = readValue(e); if (!e.el || e.pwd) return a;
  auto l = pat<IUIAutomationLegacyIAccessiblePattern>(e.el, UIA_LegacyIAccessiblePatternId, IID_IUIAutomationLegacyIAccessiblePattern);
  if (l) { BSTR b = nullptr; if (SUCCEEDED(l->get_CurrentValue(&b)) && b) { a += L" " + W(b, SysStringLen(b)); SysFreeString(b); } }
  auto cr = cacheReq(); Com<IUIAutomationCondition> c; g_uia->CreateTrueCondition(c.out()); Com<IUIAutomationElementArray> ar;
  if (c && SUCCEEDED(e.el->FindAllBuildCache(TreeScope_Descendants, c.p, cr.p, ar.out())) && ar) { int n = 0; ar->get_Length(&n); for (int i = 0; i < n && i < 200; i++) { Com<IUIAutomationElement> x; BSTR b = nullptr; if (SUCCEEDED(ar->GetElement(i, x.out())) && x && SUCCEEDED(x->get_CachedName(&b)) && b) { a += L" " + W(b, SysStringLen(b)); SysFreeString(b); } } }
  return a;
}
static W bare(const W& s) { W o; for (wchar_t c : norm(s)) if (iswalnum(c)) o += c; return o; }
// 1 = texte bien là, 0 = autre chose, -1 = champ illisible. Tolère espaces, émojis convertis, ponctuation corrigée par l'app.
static int check(const El& e, const W& want, int ms = 700) {
  W n = bare(want), raw = norm(want), last; if (raw.empty()) return 1; double end = nowMs() + ms;
  for (int i = 0;; i++) {
    W v = readDeep(e), b = bare(v); last = b;
    if (n.empty() ? norm(v).find(raw) != W::npos : b.find(n) != W::npos) return 1;
    if (n.size() > 24 && b.find(n.substr(0, n.size() * 2 / 5)) != W::npos && b.find(n.substr(n.size() * 3 / 5)) != W::npos) return 1;
    if (nowMs() > end) break; Sleep(i < 4 ? 20 : 50);
  }
  return last.empty() ? -1 : 0;
}
static bool filled(const El& e, const W& want) { return check(e, want, 260) == 1; }
static json opSet(const json& a) {
  HWND w; El e = resolve(a, true, &w);
  if (e.pwd) fail("Champ mot de passe : c'est à toi de le remplir.", "password");
  W text = str(a, "text"); if (!has(a, "text")) text = str(a, "value");
  bool append = flag(a, "append");
  FocusGuard fg; std::string how; json fl;
  bool chromium = isChromium(e.top);
  W cur = append ? readValue(e) : L"";
  W want = cur + text;
  Com<IUIAutomationValuePattern> vp; if (e.el) vp = pat<IUIAutomationValuePattern>(e.el, UIA_ValuePatternId, IID_IUIAutomationValuePattern);
  if (vp && !flag(a, "flash")) {
    BSTR b = SysAllocStringLen(want.data(), (UINT)want.size()); HRESULT hr = E_FAIL;
    runBounded([vp, b] { HRESULT h = vp->SetValue(b); SysFreeString(b); return h; }, hr, 3000);
    if (SUCCEEDED(hr) && filled(e, want)) how = "value";
  }
  UIA_HWND nh = nullptr; if (e.el) e.el->get_CurrentNativeWindowHandle(&nh); HWND ch = e.el ? (HWND)nh : e.ctl;
  if (how.empty() && ch && ch != e.top && !chromium && !flag(a, "flash")) {
    DWORD_PTR r = 0;
    if (SendMessageTimeoutW(ch, WM_SETTEXT, 0, (LPARAM)want.c_str(), SMTO_ABORTIFHUNG, 2000, &r) && filled(e, want)) {
      how = "wm_settext";
      SendMessageTimeoutW(GetParent(ch), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(ch), EN_CHANGE), (LPARAM)ch, SMTO_ABORTIFHUNG, 1000, &r);
    }
  }
  int ver = how.empty() ? 0 : 1; W app = norm(procName(winPid(e.top))); HWND top = GetAncestor(e.top, GA_ROOT);
  W before = how.empty() ? bare(readDeep(e)) : L"";
  if (how.empty() && GetForegroundWindow() != top && !flag(a, "noGhost") && !ghostKo(app)) {
    HWND host = chromium ? renderHost(e.top, &e.r) : ch; Ghost g(host ? host : e.top);
    if (g.on) {
      auto l = e.el ? pat<IUIAutomationLegacyIAccessiblePattern>(e.el, UIA_LegacyIAccessiblePatternId, IID_IUIAutomationLegacyIAccessiblePattern) : Com<IUIAutomationLegacyIAccessiblePattern>();
      BOOL kf = FALSE; if (l) { l->Select(1 /* SELFLAG_TAKEFOCUS */); g.sync(); Sleep(25); e.el->get_CurrentHasKeyboardFocus(&kf); }
      if (!kf) { postClick(e.top, {(e.r.left + e.r.right) / 2, (e.r.top + e.r.bottom) / 2}, false, false, host); g.sync(); Sleep(35); }
      if (!append && !before.empty()) g.key({{VK_CONTROL}, 'A'});
      g.text(text);
      ver = check(e, text, 900);
      if (ver == 1) how = "ghost"; else if (ver == 0 && bare(readDeep(e)) == before) ghostFail(app);
    }
    fg.check();
  }
  if (how.empty()) {
    if (!flag(a, "allowFlash", true)) fail("Ce champ refuse l'écriture en arrière-plan, et la bascule éclair est désactivée dans Toby Bridge.", "needs_flash");
    bool dirty = bare(readDeep(e)) != before;                // la tentative fantôme a laissé un bout de texte : on remplace tout
    fl = flash(top, [&] {
      if (e.el ? FAILED(e.el->SetFocus()) : (postClick(e.top, {(e.r.left + e.r.right) / 2, (e.r.top + e.r.bottom) / 2}, false, false, e.ctl), false)) fail("Impossible de placer le curseur dans le champ.", "denied");
      Sleep(30);
      if (!append || dirty) { sendKeys({{VK_CONTROL}, 'A'}); Sleep(10); }
      if (!sendText(append && dirty ? cur + text : text, top)) fail("Interrompu : tu as repris la main.", "user_busy");
      Sleep(30);
    });
    ver = check(e, text, 1500); how = "flash";
    if (ver == 0 && !text.empty()) fail("Le champ contient autre chose que le texte demandé. Rien n'a été envoyé.", "unverified");
  }
  if (!fl.is_null()) {} else fg.check();
  json o = {{"how", how}, {"element", elJson(e)}, {"verified", ver == 1}}; fg.put(o);
  if (ver == -1) o["note"] = "Texte tapé, mais ce champ ne se laisse pas relire.";
  if (!fl.is_null()) o["flash"] = fl;
  return o;
}
static json opKey(const json& a) {
  HWND h = targetWin(a); unminimizeBehind(h);
  W ks = str(a, "keys"); if (ks.empty()) ks = str(a, "key");
  Keys k = parseKeys(ks); int n = std::min(50, std::max(1, (int)num(a, "times", 1)));
  FocusGuard fg; json o;
  if (std::find(k.mods.begin(), k.mods.end(), VK_LWIN) != k.mods.end()) fail("Les raccourcis Windows agissent sur ton bureau : utilise ui_window ou open_app.", "bad_args");
  if (k.mods.empty() && !flag(a, "flash") && !isChromium(h)) {
    HWND f = focusChild(h);
    for (int i = 0; i < n; i++) {
      // WM_CHAR est généré par TranslateMessage dans l'app elle-même : ne pas le doubler
      if (!PostMessageW(f, WM_KEYDOWN, k.vk, keyLp(k.vk, false))) fail("Windows a refusé la touche.", "denied");
      Sleep(6); PostMessageW(f, WM_KEYUP, k.vk, keyLp(k.vk, true)); Sleep(6);
    }
    o["how"] = "message";
  } else if (!flag(a, "flash") && GetForegroundWindow() != GetAncestor(h, GA_ROOT) && [&] {
    HWND host = isChromium(h) ? renderHost(h, nullptr) : nullptr, f = focusChild(h); Ghost g(host ? host : f); if (!g.on) return false;
    for (int i = 0; i < n; i++) { g.key(k); Sleep(8); } return true; }()) {
    o["how"] = "ghost"; o["note"] = "Envoyé sans passer devant : vérifie l'effet dans l'état renvoyé.";
  } else {
    if (!flag(a, "allowFlash", true)) fail("Ce raccourci exige la bascule éclair, désactivée dans les réglages.", "needs_flash");
    o["flash"] = flash(GetAncestor(h, GA_ROOT), [&] { for (int i = 0; i < n; i++) { if (GetForegroundWindow() != GetAncestor(h, GA_ROOT)) fail("Interrompu : tu as repris la main.", "user_busy"); sendKeys(k); Sleep(12); } Sleep(20); });
    o["how"] = "flash";
  }
  fg.check(); fg.put(o);
  RECT r; GetWindowRect(h, &r); o["element"] = {{"x", (r.left + r.right) / 2}, {"y", (r.top + r.bottom) / 2}, {"role", "window"}, {"name", clip(u8(winText(h)), 80)}};
  return o;
}
static json opScroll(const json& a) {
  HWND h = nullptr; Com<IUIAutomationScrollPattern> sp; El e; bool got = false;
  W dir = norm(str(a, "direction")); if (dir.empty()) dir = L"down";
  bool horiz = dir == L"left" || dir == L"right" || dir == L"gauche" || dir == L"droite";
  bool neg = dir == L"up" || dir == L"haut" || dir == L"left" || dir == L"gauche";
  int n = std::min(100, std::max(1, (int)num(a, "amount", 3)));
  if (has(a, "ref") || has(a, "name")) {
    e = resolve(a, false, &h); got = true;
    Com<IUIAutomationTreeWalker> tw; g_uia->get_ControlViewWalker(tw.out());
    Com<IUIAutomationElement> cur = e.el;
    for (int i = 0; i < 8 && cur && tw; i++) { sp = pat<IUIAutomationScrollPattern>(cur, UIA_ScrollPatternId, IID_IUIAutomationScrollPattern); if (sp) break; Com<IUIAutomationElement> up; if (!tw || FAILED(tw->GetParentElement(cur.p, up.out()))) break; cur = up; }
  } else {
    h = targetWin(a); unminimizeBehind(h);
    LONG best = 0;
    for (auto& x : collect(h)) if (x.pScroll && !x.off) { LONG ar = (x.r.right - x.r.left) * (x.r.bottom - x.r.top); if (ar > best) { auto p = pat<IUIAutomationScrollPattern>(x.el, UIA_ScrollPatternId, IID_IUIAutomationScrollPattern); BOOL can = FALSE; if (p) horiz ? p->get_CurrentHorizontallyScrollable(&can) : p->get_CurrentVerticallyScrollable(&can); if (can) { best = ar; sp = p; e = x; got = true; } } }
  }
  json o; FocusGuard fg; bool ok = false;
  if (sp) {
    ScrollAmount am = neg ? ScrollAmount_LargeDecrement : ScrollAmount_LargeIncrement; ok = true;
    for (int i = 0; i < n && ok; i++) ok = SUCCEEDED(sp->Scroll(horiz ? am : ScrollAmount_NoAmount, horiz ? ScrollAmount_NoAmount : am));
    if (ok) { double pc = 0; horiz ? sp->get_CurrentHorizontalScrollPercent(&pc) : sp->get_CurrentVerticalScrollPercent(&pc); o["how"] = "scroll"; o["percent"] = (int)pc; }
  }
  if (!ok) {
    RECT r; if (got && e.r.right > e.r.left) r = e.r; else GetWindowRect(h, &r);
    POINT p{(r.left + r.right) / 2, (r.top + r.bottom) / 2}; HWND t = deepest(h, p);
    for (int i = 0; i < n; i++) PostMessageW(t, horiz ? WM_MOUSEHWHEEL : WM_MOUSEWHEEL, MAKEWPARAM(0, (WORD)(short)((neg != horiz ? 1 : -1) * 360)), MAKELPARAM(p.x, p.y));
    o["how"] = "message";
  }
  Sleep(30); fg.check(); fg.put(o);
  if (got) o["element"] = elJson(e);
  return o;
}
static json opSnapshot(const json& a) {
  HWND h = targetWin(a); bool re = unminimizeBehind(h);
  W q = norm(str(a, "query")), role = norm(str(a, "role"));
  int lim = std::min(600, std::max(1, (int)num(a, "limit", 140)));
  bool all = flag(a, "all");
  double t0 = nowMs();
  auto v = collect(h);
  // Chromium/Electron n'allument leur arbre qu'à la première demande : on patiente localement
  if (isChromium(h)) for (int i = 0; i < 16 && !usable(v); i++) { Sleep(120); v = collect(h); }
  std::string s; int n = 0, hidden = 0; W lastName;
  for (auto& e : v) {
    bool act = roleAct(e.type);
    if (e.name.empty() && !(act && (e.pVal || e.pInvoke || !e.aid.empty()))) continue;
    if (!all && q.empty() && (e.off || e.r.right <= e.r.left)) { hidden++; continue; }
    if (!all && !act && e.type != UIA_TextControlTypeId && !(e.pInvoke || e.pTog)) continue;
    if (!q.empty() && norm(e.name).find(q) == W::npos && norm(e.value).find(q) == W::npos && norm(e.aid).find(q) == W::npos) continue;
    if (!role.empty() && !roleMatch(e.type, role)) continue;
    if (e.type == UIA_TextControlTypeId && e.name == lastName) continue;   // libellé déjà porté par son bouton
    lastName = e.name;
    if (++n > lim) continue;
    s += line(e, addRef(e)); s += '\n';
  }
  json o = {{"window", {{"id", (long long)(intptr_t)h}, {"title", clip(u8(winText(h)), 160)}, {"app", u8(procName(winPid(h)))}}}, {"count", std::min(n, lim)}, {"tree", s}, {"readMs", (int)(nowMs() - t0)}};
  if (n > lim) o["more"] = n - lim;
  if (re) o["reopenedBehind"] = true;
  if (n < 4) o["hint"] = "Peu d'éléments exposés : utilise screenshot avec window, puis mouse_click x,y dans cette image.";
  return o;
}
static json opWait(const json& a) {
  HWND h = nullptr; double t0 = nowMs(), end = t0 + num(a, "timeout", 10000);
  W name = norm(str(a, "name")), gone = norm(str(a, "gone")); int pause = 25;
  Query q; q.name = name.empty() ? gone : name; q.role = norm(str(a, "role"));
  if (q.name.empty() && q.role.empty()) {             // attendre seulement la fenêtre
    if (!has(a, "window")) { Sleep((DWORD)std::min(30000.0, num(a, "ms", 200))); return {{"waitedMs", (int)(nowMs() - t0)}}; }
  }
  for (;;) {
    h = targetWin(a, true);
    if (h) {
      if (q.name.empty() && q.role.empty()) return {{"window", (long long)(intptr_t)h}, {"waitedMs", (int)(nowMs() - t0)}};
      auto v = collect(h); El e; bool f = pick(v, q, e);
      if (f && gone.empty()) { json o = {{"element", elJson(e)}, {"ref", "e" + std::to_string(addRef(e))}, {"waitedMs", (int)(nowMs() - t0)}}; return o; }
      if (!f && !gone.empty()) return {{"gone", true}, {"waitedMs", (int)(nowMs() - t0)}};
    } else if (!gone.empty()) return {{"gone", true}, {"waitedMs", (int)(nowMs() - t0)}};
    if (g_cancel) fail("Annulé.", "cancelled");
    if (nowMs() > end) fail("Délai dépassé en attendant : " + u8(name.empty() ? (gone.empty() ? str(a, "window") : gone) : name), "timeout");
    Sleep(pause); pause = std::min(200, pause * 2);
  }
}
static json opRead(const json& a) {
  HWND h; std::string s; size_t max = (size_t)std::min(200000.0, num(a, "max", 20000));
  if (has(a, "ref") || has(a, "name")) { El e = resolve(a, false, &h); if (e.pwd) fail("Champ mot de passe.", "password"); s = u8(readValue(e)); if (s.empty()) s = u8(e.name); }
  else {
    h = targetWin(a); unminimizeBehind(h); auto v = collect(h);
    size_t best = 0; W doc;
    for (auto& e : v) if (!e.pwd && (e.type == UIA_DocumentControlTypeId || e.type == UIA_EditControlTypeId)) { W t = readValue(e); if (t.size() > best) { best = t.size(); doc = t; } }
    if (best > 200) s = u8(doc);
    else { W last; for (auto& e : v) if ((!e.name.empty() || !e.value.empty()) && !e.pwd && (e.name != last || !e.value.empty()) && (e.type == UIA_TextControlTypeId || roleAct(e.type))) { s += u8(e.name); if (!e.value.empty() && e.value != e.name) s += (e.name.empty() ? "" : " : ") + u8(e.value); s += '\n'; last = e.name; } }
  }
  bool cut = s.size() > max;
  return {{"text", clip(s, max)}, {"truncated", cut}, {"title", clip(u8(winText(h)), 160)}};
}

// ---------- presse-papiers : coller un fichier ou une image, puis rendre le tien ----------
struct ClipSave {
  std::vector<std::pair<UINT, std::vector<BYTE>>> v; bool ok = false;
  // Un propriétaire réel est indispensable : sans fenêtre, Windows peut refuser SetClipboardData
  static HWND own() { static thread_local HWND h = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr); return h; }
  static bool open() { for (int i = 0; i < 25; i++) { if (OpenClipboard(own())) return true; Sleep(12); } return false; }
  void take() { if (!open()) return; ok = true; size_t tot = 0;
    for (UINT f = 0; (f = EnumClipboardFormats(f));) { if (f == CF_BITMAP || f == CF_PALETTE || f == CF_ENHMETAFILE || f == CF_METAFILEPICT || (f >= CF_PRIVATEFIRST && f <= CF_GDIOBJLAST)) continue;
      HANDLE h = GetClipboardData(f); if (!h) continue; SIZE_T n = GlobalSize(h); if (!n || (tot += n) > 64u << 20) continue; if (void* p = GlobalLock(h)) { v.push_back({f, std::vector<BYTE>((BYTE*)p, (BYTE*)p + n)}); GlobalUnlock(h); } }
    CloseClipboard(); }
  void give() { if (!ok || !open()) return; EmptyClipboard(); for (auto& e : v) { HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, e.second.size()); memcpy(GlobalLock(g), e.second.data(), e.second.size()); GlobalUnlock(g); if (!SetClipboardData(e.first, g)) GlobalFree(g); } CloseClipboard(); }
};
static void putClip(UINT f, const void* d, size_t n) { HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, n); memcpy(GlobalLock(g), d, n); GlobalUnlock(g); if (!SetClipboardData(f, g)) GlobalFree(g); }
static json opPaste(const json& a) {
  std::vector<W> fs; if (has(a, "files")) for (auto& f : a["files"]) fs.push_back(w16(f.get<std::string>()));
  W text = str(a, "text"); if (fs.empty() && text.empty()) fail("Rien à coller.", "bad_args");
  for (auto& f : fs) if (GetFileAttributesW(f.c_str()) == INVALID_FILE_ATTRIBUTES) fail("Fichier introuvable : " + u8(f), "bad_args");
  HWND w; El e = resolve(a, true, &w); if (e.pwd) fail("Champ mot de passe.", "password");
  HWND top = GetAncestor(e.top, GA_ROOT); auto shot = [&] { std::multiset<W> m; for (auto& x : collect(top)) if (!x.name.empty()) m.insert(x.name); return m; }; auto b0 = shot();
  ClipSave keep; keep.take(); FocusGuard fg; json o, fl; std::string how;
  if (!ClipSave::open()) fail("Presse-papiers occupé.", "busy"); EmptyClipboard();
  if (!fs.empty()) { std::vector<BYTE> d(sizeof(DROPFILES)); auto* h = (DROPFILES*)d.data(); h->pFiles = sizeof(DROPFILES); h->fWide = TRUE; for (auto& f : fs) { auto* p = (const BYTE*)f.c_str(); d.insert(d.end(), p, p + (f.size() + 1) * 2); } d.push_back(0); d.push_back(0); putClip(CF_HDROP, d.data(), d.size()); DWORD ef = DROPEFFECT_COPY; putClip(RegisterClipboardFormatW(L"Preferred DropEffect"), &ef, 4); }
  else putClip(CF_UNICODETEXT, text.c_str(), (text.size() + 1) * 2);
  CloseClipboard();
  struct Back { ClipSave& k; ~Back() { k.give(); } } back{keep};
  auto changed = [&](int ms) { if (fs.empty()) return check(e, text, ms) == 1; double end = nowMs() + ms; while (nowMs() < end) { Sleep(80); auto n = shot(); W stem; if (!fs.empty()) { stem = norm(fs[0].substr(fs[0].find_last_of(L"\\/") + 1)); for (auto& x : n) if (norm(x).find(stem) != W::npos && n.count(x) > b0.count(x)) return true; } if (n.size() > b0.size() + 1) return true; } return false; };
  bool ok = false;
  if (GetForegroundWindow() != top) {
    HWND host = isChromium(e.top) ? renderHost(e.top, &e.r) : e.ctl; Ghost g(host ? host : e.top);
    if (g.on) { postClick(e.top, {(e.r.left + e.r.right) / 2, (e.r.top + e.r.bottom) / 2}, false, false, host); g.sync(); Sleep(35); g.key({{VK_CONTROL}, 'V'}); ok = changed(2200); if (ok) how = "ghost"; }
  }
  if (!ok) {
    if (!flag(a, "allowFlash", true)) fail("Le collage en arrière-plan n'a pas pris, et la bascule éclair est désactivée.", "needs_flash");
    fl = flash(top, [&] { if (e.el) e.el->SetFocus(); else postClick(e.top, {(e.r.left + e.r.right) / 2, (e.r.top + e.r.bottom) / 2}, false, false, e.ctl); Sleep(30); if (GetForegroundWindow() != top) fail("Interrompu : tu as repris la main.", "user_busy"); sendKeys({{VK_CONTROL}, 'V'}); Sleep(60); });
    how = "flash"; ok = changed(3000);
  }
  fg.check(); o = {{"how", how}, {"attached", ok}, {"element", elJson(e)}}; fg.put(o); if (!fl.is_null()) o["flash"] = fl;
  if (!ok) o["note"] = "Collé, mais rien de nouveau n'est visible : vérifie avec ui_snapshot avant d'envoyer.";
  return o;
}

// ---------- captures ----------
static bool jpegClsid(CLSID& c) {
  UINT n = 0, s = 0; Gdiplus::GetImageEncodersSize(&n, &s); if (!s) return false;
  std::vector<BYTE> b(s); auto* i = (Gdiplus::ImageCodecInfo*)b.data(); Gdiplus::GetImageEncoders(n, s, i);
  for (UINT k = 0; k < n; k++) if (!wcscmp(i[k].MimeType, L"image/jpeg")) { c = i[k].Clsid; return true; }
  return false;
}
static std::string encode(HBITMAP bmp, int q) {
  Gdiplus::Bitmap b(bmp, nullptr); CLSID c; if (!jpegClsid(c)) fail("Encodeur JPEG absent");
  Gdiplus::EncoderParameters ep; ULONG qu = q; ep.Count = 1; ep.Parameter[0].Guid = Gdiplus::EncoderQuality; ep.Parameter[0].Type = Gdiplus::EncoderParameterValueTypeLong; ep.Parameter[0].NumberOfValues = 1; ep.Parameter[0].Value = &qu;
  IStream* st = nullptr; CreateStreamOnHGlobal(nullptr, TRUE, &st);
  if (b.Save(st, &c, &ep) != Gdiplus::Ok) { st->Release(); fail("Capture impossible à encoder"); }
  HGLOBAL g; GetHGlobalFromStream(st, &g); STATSTG ss; st->Stat(&ss, STATFLAG_NONAME);
  std::string r = b64((BYTE*)GlobalLock(g), (size_t)ss.cbSize.QuadPart); GlobalUnlock(g); st->Release();
  return r;
}
static json opCapture(const json& a) {
  int maxw = std::min(3840, std::max(200, (int)num(a, "maxWidth", 1280))), q = std::min(95, std::max(20, (int)num(a, "quality", 70)));
  HDC scr = GetDC(nullptr); HDC src = CreateCompatibleDC(scr); HBITMAP sb = nullptr; int w, h; json o; HWND win = nullptr;
  if (has(a, "window")) {
    win = targetWin(a); unminimizeBehind(win);
    RECT r; GetWindowRect(win, &r); w = r.right - r.left; h = r.bottom - r.top;
    if (w < 1 || h < 1) { DeleteDC(src); ReleaseDC(nullptr, scr); fail("Fenêtre sans surface"); }
    sb = CreateCompatibleBitmap(scr, w, h); SelectObject(src, sb);
    if (!PrintWindow(win, src, PW_RENDERFULLCONTENT) && !PrintWindow(win, src, 0)) o["warning"] = "Rendu partiel";
    o["window"] = (long long)(intptr_t)win; o["title"] = clip(u8(winText(win)), 160);
  } else {
    struct M { std::vector<RECT> v; } m;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR, HDC, LPRECT r, LPARAM l) -> BOOL { ((M*)l)->v.push_back(*r); return TRUE; }, (LPARAM)&m);
    int i = (int)num(a, "monitor", 0); RECT r;
    if (i > 0 && i <= (int)m.v.size()) r = m.v[i - 1];
    else { int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN); r = {x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN), y + GetSystemMetrics(SM_CYVIRTUALSCREEN)}; }
    w = r.right - r.left; h = r.bottom - r.top;
    sb = CreateCompatibleBitmap(scr, w, h); SelectObject(src, sb);
    BitBlt(src, 0, 0, w, h, scr, r.left, r.top, SRCCOPY | CAPTUREBLT);
    o["monitors"] = (int)m.v.size(); o["origin"] = {{"x", r.left}, {"y", r.top}};
  }
  double sc = w > maxw ? (double)maxw / w : 1.0; int dw = (int)(w * sc), dh = std::max(1, (int)(h * sc));
  HDC dst = CreateCompatibleDC(scr); HBITMAP db = CreateCompatibleBitmap(scr, dw, dh); HGDIOBJ old = SelectObject(dst, db);
  SetStretchBltMode(dst, HALFTONE); SetBrushOrgEx(dst, 0, 0, nullptr);
  StretchBlt(dst, 0, 0, dw, dh, src, 0, 0, w, h, SRCCOPY);
  SelectObject(dst, old); GdiFlush();
  std::string e;
  try { e = encode(db, q); } catch (Fail& f) { DeleteDC(dst); DeleteDC(src); DeleteObject(db); DeleteObject(sb); ReleaseDC(nullptr, scr); throw; }
  DeleteDC(dst); DeleteDC(src); DeleteObject(db); DeleteObject(sb); ReleaseDC(nullptr, scr);
  if (win) { std::lock_guard<std::mutex> l(g_capM); g_capScale[win] = sc; }
  o["format"] = "jpeg"; o["width"] = dw; o["height"] = dh; o["scale"] = sc; o["base64"] = std::move(e);
  return o;
}
// Clic par coordonnées d'image (dernière capture de la fenêtre), toujours en arrière-plan
static json opClickAt(const json& a) {
  if (flag(a, "screen")) {                             // coordonnées d'écran : fenêtre visible à cet endroit
    POINT p{(LONG)num(a, "x", 0), (LONG)num(a, "y", 0)}; HWND w = WindowFromPoint(p); if (!w) fail("Rien à cet endroit.", "bad_args");
    json q = a; q["window"] = (long long)(intptr_t)GetAncestor(w, GA_ROOT); HWND h = targetWin(q);
    FocusGuard fg; postClick(h, p, str(a, "button") == L"right", flag(a, "double")); Sleep(20); fg.check();
    json o = {{"how", "message"}, {"element", {{"x", p.x}, {"y", p.y}, {"role", "point"}, {"name", clip(u8(winText(h)), 80)}}}}; fg.put(o); return o;
  }
  HWND h = targetWin(a); unminimizeBehind(h);
  double sc = 1; { std::lock_guard<std::mutex> l(g_capM); auto i = g_capScale.find(h); if (i != g_capScale.end()) sc = i->second; }
  RECT r; GetWindowRect(h, &r); POINT p{r.left + (LONG)(num(a, "x", 0) / sc), r.top + (LONG)(num(a, "y", 0) / sc)};
  if (!PtInRect(&r, p)) fail("Coordonnées hors de la fenêtre.", "bad_args");
  FocusGuard fg; postClick(h, p, str(a, "button") == L"right", flag(a, "double")); Sleep(20); fg.check();
  json o = {{"how", "message"}, {"element", {{"x", p.x}, {"y", p.y}, {"role", "point"}, {"name", clip(u8(winText(h)), 80)}}}}; fg.put(o); return o;
}

// ---------- fenêtres et apps ----------
static json opWindow(const json& a) {
  HWND h = targetWin(a); W act = norm(str(a, "action")); FocusGuard fg(act == L"front" ? 0 : 3000);
  if (act == L"minimize") ShowWindowAsync(h, SW_SHOWMINNOACTIVE);
  else if (act == L"restore" || act == L"back") { unminimizeBehind(h); if (act == L"back") SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
  else if (act == L"maximize") { ShowWindowAsync(h, SW_MAXIMIZE); Sleep(120); SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); }
  else if (act == L"close") PostMessageW(h, WM_CLOSE, 0, 0);
  else if (act == L"front") { if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE); bool ok = forceForeground(h); return {{"front", ok}}; }
  else if (act == L"move") SetWindowPos(h, nullptr, (int)num(a, "x", 0), (int)num(a, "y", 0), (int)num(a, "width", 1000), (int)num(a, "height", 700), SWP_NOZORDER | SWP_NOACTIVATE);
  else fail("Action inconnue : minimize, restore, back, maximize, close, front, move.", "bad_args");
  Sleep(40); fg.check(); json o = {{"action", u8(act)}}; fg.put(o); return o;
}
struct AppE { W name, id; };
static std::vector<AppE> g_apps; static std::mutex g_appM;
static void scanLnk(const W& dir, std::vector<AppE>& v, int depth = 0) {
  WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &f); if (h == INVALID_HANDLE_VALUE) return;
  do { W n = f.cFileName; if (n == L"." || n == L"..") continue;
    if (f.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth < 4) scanLnk(dir + L"\\" + n, v, depth + 1); }
    else if (n.size() > 4 && norm(n.substr(n.size() - 4)) == L".lnk") v.push_back({n.substr(0, n.size() - 4), dir + L"\\" + n});
  } while (FindNextFileW(h, &f)); FindClose(h);
}
static std::vector<AppE> apps(bool refresh = false) {
  std::lock_guard<std::mutex> l(g_appM);
  if (!g_apps.empty() && !refresh) return g_apps;
  std::vector<AppE> v; Com<IShellItem> it; Com<IEnumShellItems> en;
  if (SUCCEEDED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_IShellItem, (void**)it.out())) && it &&
      SUCCEEDED(it->BindToHandler(nullptr, BHID_EnumItems, IID_IEnumShellItems, (void**)en.out())) && en) {
    Com<IShellItem> c;
    while (en->Next(1, c.out(), nullptr) == S_OK) {
      LPWSTR n = nullptr, p = nullptr; c->GetDisplayName(SIGDN_NORMALDISPLAY, &n); c->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &p);
      if (n && p) v.push_back({n, W(L"shell:AppsFolder\\") + p}); CoTaskMemFree(n); CoTaskMemFree(p);
    }
  }
  if (v.empty())
    for (REFKNOWNFOLDERID k : {FOLDERID_CommonPrograms, FOLDERID_Programs}) { LPWSTR p = nullptr; if (SUCCEEDED(SHGetKnownFolderPath(k, 0, nullptr, &p))) scanLnk(p, v); CoTaskMemFree(p); }
  g_apps = v; return v;
}
static json opApps(const json& a) {
  W q = norm(str(a, "query")); json l = json::array();
  for (auto& x : apps(flag(a, "refresh"))) if (q.empty() || norm(x.name).find(q) != W::npos) l.push_back(u8(x.name));
  return {{"apps", l}, {"count", l.size()}};
}
static json opLaunch(const json& a) {
  W app = str(a, "app"), args = str(a, "args"), cwd = str(a, "cwd"), file = str(a, "file"); W n = norm(app), label = app;
  bool front = flag(a, "front");
  HWND ex = !n.empty() && !flag(a, "newWindow") && file.empty() && args.empty() ? matchWin(app) : nullptr;
  if (ex) { bool wasMin = unminimizeBehind(ex); g_last = ex; if (front) forceForeground(ex); json o = {{"already", true}, {"reopenedBehind", wasMin}}; for (auto& w : listWins()) if (w.h == ex) o["window"] = winJson(w); return o; }
  if (file.empty()) {
    int best = 0;
    for (auto& x : apps()) {
      W t = norm(x.name); int s = 0;
      if (t == n) s = 100; else if (t.compare(0, n.size(), n) == 0) s = 80 - (int)std::min<size_t>(20, t.size() - n.size());
      else if ((L" " + t).find(L" " + n) != W::npos) s = 55 - (int)std::min<size_t>(20, t.size() / 4);
      if (s && (t.find(L"uninstall") != W::npos || t.find(L"desinstall") != W::npos)) s = 0;
      if (s > best) { best = s; file = x.id; label = x.name; }
    }
    if (file.empty() || app.find_first_of(L"\\/:") != W::npos) { file = app; label = app; }  // chemin, URL ou exécutable du PATH
  }
  std::set<HWND> before; for (auto& w : listWins()) before.insert(w.h);
  FocusGuard fg(front ? 0 : 4000);
  SHELLEXECUTEINFOW s{}; s.cbSize = sizeof s; s.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC; s.lpFile = file.c_str();
  s.lpParameters = args.empty() ? nullptr : args.c_str(); s.lpDirectory = cwd.empty() ? nullptr : cwd.c_str(); s.nShow = front ? SW_SHOWNORMAL : SW_SHOWNOACTIVATE;
  if (!ShellExecuteExW(&s)) { DWORD e = GetLastError(); fail(e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? "App introuvable : " + u8(app.empty() ? file : app) : "Lancement refusé, code " + std::to_string(e), "launch"); }
  double end = nowMs() + num(a, "timeout", 12000); json o = {{"launched", u8(label)}};
  for (;;) {
    HWND nw = nullptr; Win ww{};
    for (auto& w : listWins()) if (!before.count(w.h) && !w.title.empty() && w.cls != L"SplashScreenClass" && w.cls != L"tooltips_class32") { nw = w.h; ww = w; break; }
    if (nw) {
      g_last = nw; o["window"] = winJson(ww);
      if (!front) for (int i = 0; i < 12; i++) {       // certaines apps se mettent devant après coup
        if (GetForegroundWindow() == nw) { fg.check(); SetWindowPos(nw, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS); break; }
        Sleep(25);
      }
      break;
    }
    if (g_cancel) fail("Annulé.", "cancelled");
    if (nowMs() > end) { o["note"] = "Lancé, mais aucune nouvelle fenêtre détectée."; break; }
    Sleep(30);
  }
  if (!front) fg.put(o);
  return o;
}

// ---------- entrées physiques (demandées explicitement) ----------
static json opMouse(const json& a) {
  std::lock_guard<std::mutex> lk(g_physM); W act = norm(str(a, "action")); json o;
  if (has(a, "x") && has(a, "y")) SetCursorPos((int)num(a, "x", 0), (int)num(a, "y", 0));
  if (act == L"click") {
    bool r = str(a, "button") == L"right"; int n = flag(a, "double") ? 2 : 1;
    for (int i = 0; i < n; i++) { INPUT in[2]{}; in[0].type = in[1].type = INPUT_MOUSE; in[0].mi.dwFlags = r ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_LEFTDOWN; in[1].mi.dwFlags = r ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_LEFTUP; SendInput(1, in, sizeof(INPUT)); Sleep(20); SendInput(1, in + 1, sizeof(INPUT)); Sleep(30); }
  }
  POINT p; GetCursorPos(&p); o["x"] = p.x; o["y"] = p.y; o["physical"] = true; o["element"] = {{"x", p.x}, {"y", p.y}, {"role", "point"}, {"name", ""}}; return o;
}
static json opType(const json& a) { std::lock_guard<std::mutex> lk(g_physM); HWND f = GetForegroundWindow(); if (g_ownPids.count(winPid(f))) fail("Fenêtre protégée.", "own_window"); W t = str(a, "text"); if (!sendText(t, f)) fail("Interrompu : la fenêtre active a changé.", "user_busy"); return {{"physical", true}, {"chars", t.size()}}; }

// ---------- app témoin (toby-engine.exe --testapp) : sert à l'autotest sur le vrai Windows ----------
namespace demo {
static HWND e1, st; static int clicks=0;
static LRESULT CALLBACK P(HWND h,UINT m,WPARAM w,LPARAM l){
  if(m==WM_CREATE){
    HINSTANCE i=GetModuleHandle(0);
    CreateWindow(L"STATIC",L"Destinataire",WS_CHILD|WS_VISIBLE,10,10,100,20,h,0,i,0);
    e1=CreateWindow(L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_BORDER|ES_AUTOHSCROLL|WS_TABSTOP,120,10,200,22,h,(HMENU)10,i,0);
    CreateWindow(L"BUTTON",L"Envoyer",WS_CHILD|WS_VISIBLE|WS_TABSTOP,10,50,100,28,h,(HMENU)11,i,0);
    CreateWindow(L"BUTTON",L"Accusé de réception",WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX,120,50,180,28,h,(HMENU)12,i,0);
    CreateWindow(L"BUTTON",L"Ouvrir une boîte",WS_CHILD|WS_VISIBLE,10,90,140,28,h,(HMENU)13,i,0);
    st=CreateWindow(L"STATIC",L"Prêt",WS_CHILD|WS_VISIBLE,10,130,300,20,h,(HMENU)14,i,0);
    CreateWindow(L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_BORDER|ES_PASSWORD,170,92,120,22,h,(HMENU)15,i,0);
  }
  if(m==WM_COMMAND){int id=LOWORD(w); if(id==11){wchar_t t[200],o[300];GetWindowText(e1,t,200);wsprintf(o,L"Envoyé %d à %s",++clicks,t);SetWindowText(st,o);} if(id==13)MessageBox(h,L"Contenu de la boîte",L"Confirmation Toby",MB_OKCANCEL);}
  if(m==WM_LBUTTONDOWN){wchar_t o[99];wsprintf(o,L"Clic brut %d,%d",(short)LOWORD(l),(short)HIWORD(l));SetWindowText(st,o);}
  if(m==WM_DESTROY){PostQuitMessage(0);return 0;}
  return DefWindowProc(h,m,w,l);
}
static int run(bool user) {
  HINSTANCE i = GetModuleHandle(nullptr); WNDCLASS c{}; c.lpfnWndProc = P; c.hInstance = i; c.lpszClassName = L"TobyTest"; c.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1); c.hCursor = LoadCursor(nullptr, IDC_ARROW); RegisterClass(&c);
  HWND h = CreateWindow(L"TobyTest", user ? L"Bureau témoin Toby" : L"App témoin Toby", WS_OVERLAPPEDWINDOW, 60, 60, 360, 220, nullptr, nullptr, i, nullptr);
  ShowWindow(h, user ? SW_SHOW : SW_SHOWNOACTIVATE); if (user) { SetForegroundWindow(h); SetFocus(e1); } else SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  SetTimer(h, 1, 120000, [](HWND w, UINT, UINT_PTR, DWORD) { DestroyWindow(w); });
  MSG m; while (GetMessage(&m, nullptr, 0, 0) > 0) { if (IsDialogMessage(h, &m)) continue; TranslateMessage(&m); DispatchMessage(&m); }
  return 0;
}
}

// ---------- boucle ----------
static json dispatch(const json& q) {
  std::string op = q.value("op", "");
  if (op == "ping") return {{"engine", "3.1.0"}, {"elevated", elevated(GetCurrentProcessId())}};
  if (op == "windows") { json l = json::array(); for (auto& w : listWins()) l.push_back(winJson(w)); return {{"windows", l}}; }
  if (op == "snapshot") return opSnapshot(q);
  if (op == "click") return opClick(q);
  if (op == "clickAt") return opClickAt(q);
  if (op == "set") return opSet(q);
  if (op == "key") return opKey(q);
  if (op == "scroll") return opScroll(q);
  if (op == "wait") return opWait(q);
  if (op == "read") return opRead(q);
  if (op == "paste") return opPaste(q);
  if (op == "capture") return opCapture(q);
  if (op == "window") return opWindow(q);
  if (op == "apps") return opApps(q);
  if (op == "launch") return opLaunch(q);
  if (op == "mouse") return opMouse(q);
  if (op == "type") return opType(q);
  if (op == "cursor") { POINT p; GetCursorPos(&p); return {{"x", p.x}, {"y", p.y}}; }
  fail("Opération inconnue : " + op, "bad_args");
}
static void emit(const json& j) {
  std::string s = j.dump(-1, ' ', false, json::error_handler_t::replace); s += '\n';
  std::lock_guard<std::mutex> l(g_outM); fwrite(s.data(), 1, s.size(), stdout); fflush(stdout);
}
int main(int argc, char** argv) {
  typedef BOOL(WINAPI * Dpi)(HANDLE);
  if (auto f = (Dpi)(void*)GetProcAddress(GetModuleHandleW(L"user32"), "SetProcessDpiAwarenessContext")) f((HANDLE)-4); else SetProcessDPIAware();
  for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--testapp")) { if (HWND c = GetConsoleWindow()) ShowWindow(c, SW_HIDE); return demo::run(i + 1 < argc && !strcmp(argv[i + 1], "user")); }
  _setmode(_fileno(stdin), _O_BINARY); _setmode(_fileno(stdout), _O_BINARY);
  for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--own")) g_ownPids.insert((DWORD)atol(argv[i + 1]));
  g_ownPids.insert(GetCurrentProcessId());
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  Gdiplus::GdiplusStartupInput gi; ULONG_PTR gt; Gdiplus::GdiplusStartup(&gt, &gi, nullptr);
  if (FAILED(CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, (void**)g_uia.out())) || !g_uia)
    CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_IUIAutomation, (void**)g_uia.out());
  if (g_uia) { Com<IUIAutomation2> u2; if (SUCCEEDED(g_uia->QueryInterface(IID_IUIAutomation2, (void**)u2.out())) && u2) { u2->put_ConnectionTimeout(2500); u2->put_TransactionTimeout(6000); } }
  std::thread([] { CoInitializeEx(nullptr, COINIT_MULTITHREADED); try { apps(); } catch (...) {} }).detach();
  emit({{"event", "ready"}, {"uia", (bool)g_uia}});
  std::string buf; char ch[65536]; int n;
  while ((n = _read(_fileno(stdin), ch, sizeof ch)) > 0) {
    buf.append(ch, n); size_t i;
    while ((i = buf.find('\n')) != std::string::npos) {
      std::string ln = buf.substr(0, i); buf.erase(0, i + 1);
      if (ln.size() < 2) continue;
      json q; try { q = json::parse(ln); } catch (...) { emit({{"ok", false}, {"error", "JSON invalide"}}); continue; }
      std::string op = q.value("op", "");
      if (op == "cancel") { g_cancel = true; continue; }
      if (op == "resume") { g_cancel = false; continue; }
      if (op == "own") { if (q.contains("pids")) for (auto& p : q["pids"]) g_ownPids.insert(p.get<DWORD>()); continue; }
      std::thread([q] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        double t0 = nowMs(); json o;
        try {
          if (!g_uia) fail("UI Automation indisponible sur ce Windows.");
          o = dispatch(q); o["ok"] = true;
        } catch (Fail& f) { o = {{"ok", false}, {"error", f.msg}, {"code", f.code}}; }
        catch (std::exception& e) { o = {{"ok", false}, {"error", e.what()}, {"code", "error"}}; }
        o["id"] = q.contains("id") ? q["id"] : json(nullptr); o["ms"] = std::round((nowMs() - t0) * 10) / 10;
        emit(o); CoUninitialize();
      }).detach();
    }
  }
  TerminateProcess(GetCurrentProcess(), 0);
}
