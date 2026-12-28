// Toby Engine 3 pour macOS — même protocole que la version Windows (une requête JSON par ligne).
// L'accessibilité macOS agit sur une app sans l'activer ; les touches partent directement à son processus.
#ifdef TOBY_STUBS
#include "macapi.h"
#else
#include <ApplicationServices/ApplicationServices.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "nlohmann/json.hpp"
using json = nlohmann::json;
typedef std::string Str;
extern "C" { void* objc_autoreleasePoolPush(void); void objc_autoreleasePoolPop(void*); }

struct Fail { Str msg, code; };
[[noreturn]] static void fail(const Str& m, const Str& c = "error") { throw Fail{m, c}; }
template <class T> struct CF {
  T p = nullptr; CF() {} CF(T q) : p(q) {} CF(const CF& o) : p(o.p) { if (p) CFRetain(p); } CF(CF&& o) noexcept : p(o.p) { o.p = nullptr; }
  CF& operator=(CF o) { std::swap(p, o.p); return *this; } ~CF() { if (p) CFRelease(p); } operator T() const { return p; } explicit operator bool() const { return p != nullptr; }
};
struct Pool { void* p = objc_autoreleasePoolPush(); ~Pool() { objc_autoreleasePoolPop(p); } };
template <class R = id, class... A> static R msg(id o, const char* s, A... a) { return ((R(*)(id, SEL, A...))objc_msgSend)(o, sel_registerName(s), a...); }
static id cls(const char* n) { return (id)objc_getClass(n); }

static CF<CFStringRef> cs(const Str& s) { CFStringRef r = CFStringCreateWithBytes(nullptr, (const UInt8*)s.data(), (CFIndex)s.size(), kCFStringEncodingUTF8, false); return CF<CFStringRef>(r ? r : CFStringCreateWithCString(nullptr, "", kCFStringEncodingUTF8)); }
static Str u8(CFTypeRef v) {
  if (!v) return ""; CFTypeID t = CFGetTypeID(v);
  if (t == CFStringGetTypeID()) { CFStringRef s = (CFStringRef)v; CFIndex n = CFStringGetMaximumSizeForEncoding(CFStringGetLength(s), kCFStringEncodingUTF8) + 1; if (n > 4000000) n = 4000000; Str b((size_t)n, 0); if (!CFStringGetCString(s, &b[0], n, kCFStringEncodingUTF8)) return ""; b.resize(strlen(b.c_str())); return b; }
  if (t == CFNumberGetTypeID()) { double d = 0; CFNumberGetValue((CFNumberRef)v, kCFNumberDoubleType, &d); char b[40]; snprintf(b, sizeof b, "%g", d); return b; }
  if (t == CFBooleanGetTypeID()) return CFBooleanGetValue((CFBooleanRef)v) ? "1" : "0";
  return "";
}
static Str norm(const Str& in) {
  if (in.empty()) return in; CF<CFStringRef> a = cs(in); CF<CFMutableStringRef> m = CFStringCreateMutableCopy(nullptr, 0, a);
  CFStringFold(m, kCFCompareCaseInsensitive | kCFCompareDiacriticInsensitive, nullptr); Str s = u8((CFStringRef)(CFMutableStringRef)m), o; bool sp = true;
  for (size_t i = 0; i < s.size(); i++) { unsigned char c = s[i];
    if (c == 0xC2 && i + 1 < s.size() && (unsigned char)s[i + 1] == 0xA0) { i++; c = ' '; }
    if (c == 0xE2 && i + 2 < s.size() && (unsigned char)s[i + 1] == 0x80 && (unsigned char)s[i + 2] == 0x99) { i += 2; c = '\''; }
    if (c == '\t' || c == '\n' || c == '\r') c = ' '; if (c == ' ') { if (sp) continue; sp = true; } else sp = false; o += (char)c; }
  while (!o.empty() && o.back() == ' ') o.pop_back(); return o;
}
static bool alnum(char c) { return isalnum((unsigned char)c) || (c & 0x80); }
static Str bare(const Str& s) { Str o; for (char c : norm(s)) if (alnum(c)) o += c; return o; }
static double nowMs() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static void ms(int n) { usleep((useconds_t)n * 1000); }
static Str clip(Str s, size_t n) { if (s.size() <= n) return s; while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--; return s.substr(0, n) + "…"; }
static Str str(const json& a, const char* k) { auto i = a.find(k); if (i == a.end() || i->is_null()) return ""; if (i->is_string()) return i->get<Str>(); if (i->is_number_integer()) return std::to_string(i->get<long long>()); return ""; }
static double num(const json& a, const char* k, double d) { auto i = a.find(k); return i != a.end() && i->is_number() ? i->get<double>() : d; }
static bool flag(const json& a, const char* k, bool d = false) { auto i = a.find(k); return i != a.end() && i->is_boolean() ? i->get<bool>() : d; }
static bool has(const json& a, const char* k) { auto i = a.find(k); return i != a.end() && !i->is_null(); }

static std::mutex g_outM, g_refM, g_winM, g_kbM; static std::atomic<bool> g_cancel{false}; static std::set<pid_t> g_own; static std::atomic<uint32_t> g_last{0};
static void emit(const json& j) { Str s = j.dump(-1, ' ', false, json::error_handler_t::replace) + "\n"; std::lock_guard<std::mutex> l(g_outM); fwrite(s.data(), 1, s.size(), stdout); fflush(stdout); }

// ---------- apps et fenêtres ----------
struct App { pid_t pid; Str name, bundle; bool active; };
static id workspace() { return msg(cls("NSWorkspace"), "sharedWorkspace"); }
static std::vector<App> apps() {
  std::vector<App> v; id l = msg(workspace(), "runningApplications"); unsigned long n = msg<unsigned long>(l, "count");
  for (unsigned long i = 0; i < n; i++) { id a = msg(l, "objectAtIndex:", i); if (msg<long>(a, "activationPolicy") != 0) continue; pid_t p = msg<pid_t>(a, "processIdentifier"); if (g_own.count(p)) continue; v.push_back({p, u8((CFTypeRef)msg(a, "localizedName")), u8((CFTypeRef)msg(a, "bundleIdentifier")), (bool)msg<BOOL>(a, "isActive")}); }
  std::stable_sort(v.begin(), v.end(), [](const App& a, const App& b) { return a.active > b.active; }); return v;
}
static pid_t frontPid() { id a = msg(workspace(), "frontmostApplication"); return a ? msg<pid_t>(a, "processIdentifier") : 0; }
static CF<CFTypeRef> attr(AXUIElementRef e, const char* k) { CFTypeRef v = nullptr; if (!e || AXUIElementCopyAttributeValue(e, cs(k), &v) != kAXErrorSuccess) return CF<CFTypeRef>(); return CF<CFTypeRef>(v); }
static bool setAttr(AXUIElementRef e, const char* k, CFTypeRef v) { return AXUIElementSetAttributeValue(e, cs(k), v) == kAXErrorSuccess; }
typedef AXError (*GetWin)(AXUIElementRef, uint32_t*);
static uint32_t winId(AXUIElementRef w) { static GetWin f = (GetWin)dlsym(RTLD_DEFAULT, "_AXUIElementGetWindow"); uint32_t id = 0; if (f && f(w, &id) == kAXErrorSuccess && id) return id; return (uint32_t)(CFHash(w) & 0x7fffffff) | 0x40000000; }
struct Win { uint32_t id; CF<AXUIElementRef> el, app; Str title, name, bundle; pid_t pid; bool min, dialog, front; };
static std::map<uint32_t, Win> g_wins;
static std::set<pid_t> g_woken;
static void wake(AXUIElementRef app, pid_t p) {                        // Electron et Chromium n'exposent leur contenu que si on le demande
  { std::lock_guard<std::mutex> l(g_winM); if (!g_woken.insert(p).second) return; }
  setAttr(app, "AXManualAccessibility", kCFBooleanTrue);
}
static std::vector<Win> wins() {
  std::vector<Win> v; pid_t f = frontPid();
  for (auto& a : apps()) {
    CF<AXUIElementRef> ax = AXUIElementCreateApplication(a.pid); AXUIElementSetMessagingTimeout(ax, 0.6f);
    CF<CFTypeRef> l = attr(ax, "AXWindows"); if (!l || CFGetTypeID(l) != CFArrayGetTypeID()) continue; CFArrayRef ar = (CFArrayRef)(CFTypeRef)l;
    CF<CFTypeRef> main = attr(ax, "AXMainWindow");
    for (CFIndex i = 0; i < CFArrayGetCount(ar); i++) {
      AXUIElementRef w = (AXUIElementRef)CFArrayGetValueAtIndex(ar, i); CFRetain(w); Win x; x.el = CF<AXUIElementRef>(w); x.app = ax; x.pid = a.pid; x.name = a.name; x.bundle = a.bundle; x.id = winId(w);
      x.title = u8(attr(w, "AXTitle")); x.min = u8(attr(w, "AXMinimized")) == "1"; Str sr = u8(attr(w, "AXSubrole")); x.dialog = sr == "AXDialog" || sr == "AXSystemDialog"; x.front = a.pid == f && main && CFEqual(main, w);
      if (x.title.empty() && !x.dialog && sr != "AXStandardWindow") continue; v.push_back(x);
    }
  }
  std::lock_guard<std::mutex> l(g_winM); g_wins.clear(); for (auto& w : v) g_wins[w.id] = w; return v;
}
static json winJson(const Win& w) { json j = {{"id", w.id}, {"title", clip(w.title, 120)}, {"app", w.name}}; if (w.min) j["minimized"] = true; if (w.dialog) j["dialog"] = true; if (w.front) j["foreground"] = true; return j; }
static bool match(const Str& q, Win& out) {
  Str n = norm(q); static const std::map<Str, Str> alias = {{"teams", "com.microsoft.teams2"}, {"outlook", "com.microsoft.outlook"}, {"vscode", "com.microsoft.vscode"}, {"vs code", "com.microsoft.vscode"}, {"word", "com.microsoft.word"}, {"excel", "com.microsoft.excel"}, {"chrome", "com.google.chrome"}, {"edge", "com.microsoft.edgemac"}, {"explorer", "com.apple.finder"}, {"notes", "com.apple.notes"}, {"notepad", "com.apple.textedit"}};
  auto al = alias.find(n); int bs = 0;
  for (auto& w : wins()) { Str t = norm(w.title), a = norm(w.name); int s = 0; if (t == n) s = 100; else if (al != alias.end() && norm(w.bundle) == al->second) s = 95; else if (a == n) s = 90; else if (!n.empty() && t.find(n) != Str::npos) s = 72; else if (n.size() > 2 && a.find(n) != Str::npos) s = 65; if (s && w.id == g_last) s += 3; if (s > bs) { bs = s; out = w; } }
  return bs > 0;
}
static void needAx() { if (!AXIsProcessTrusted()) fail("macOS bloque l'accès : autorise Toby Bridge dans Réglages Système > Confidentialité et sécurité > Accessibilité.", "no_permission"); }
static bool target(const json& a, Win& w) {
  needAx(); bool ok = false;
  if (has(a, "window")) {
    Str q = str(a, "window"); if (!q.empty() && q.find_first_not_of("0123456789") == Str::npos) { uint32_t id = (uint32_t)std::stoul(q); for (int i = 0; i < 2 && !ok; i++) { { std::lock_guard<std::mutex> l(g_winM); auto it = g_wins.find(id); if (it != g_wins.end()) { w = it->second; ok = true; } } if (ok && !attr(w.el, "AXRole")) ok = false; if (!ok && !i) wins(); } }
    else ok = match(q, w);
    if (!ok) return false;
  } else {
    { std::lock_guard<std::mutex> l(g_winM); auto it = g_wins.find(g_last); if (it != g_wins.end()) { w = it->second; ok = (bool)attr(w.el, "AXRole"); } }
    if (!ok) for (auto& x : wins()) if (x.front) { w = x; ok = true; }
    if (!ok) return false;
  }
  if (g_own.count(w.pid)) fail("Les fenêtres de Toby Bridge ne sont pas pilotables à distance.", "own_window");
  g_last = w.id; wake(w.app, w.pid); return true;
}
static Win must(const json& a) { Win w; if (!target(a, w)) fail(has(a, "window") ? "Fenêtre introuvable : " + str(a, "window") : "Aucune fenêtre ciblée, précise window.", "no_window"); return w; }

// Si l'app passe devant toute seule, on rend la place à la tienne, sauf si TU viens de cliquer
struct Guard {
  pid_t before = frontPid(); bool stolen = false, back = false;
  static bool give(pid_t p) { CF<AXUIElementRef> a = AXUIElementCreateApplication(p); return setAttr(a, "AXFrontmost", kCFBooleanTrue); }
  void check(pid_t t) {
    if (!before || before == t) return; if (frontPid() == t) { stolen = true; back = give(before); }
    pid_t b = before; double t0 = nowMs();
    std::thread([b, t, t0] { Pool p; while (nowMs() - t0 < 2500) { ms(40); if (CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, kCGEventLeftMouseDown) * 1000 < nowMs() - t0) return; if (frontPid() == t) { emit({{"event", "focus"}, {"restored", give(b)}}); } } }).detach();
  }
  void put(json& o) const { o["focusKept"] = !stolen || back; }
};

// ---------- éléments ----------
struct El { CF<AXUIElementRef> el; pid_t pid = 0; uint32_t win = 0; Str role, sub, name, value, aid; double x = 0, y = 0, w = 0, h = 0; bool enabled = true, focus = false, sel = false, hasExp = false, exp = false, pwd = false; };
static std::map<int, El> g_refs; static int g_next = 1;
static const std::map<Str, std::pair<const char*, bool>>& roles() {
  static const std::map<Str, std::pair<const char*, bool>> m = {{"AXButton", {"button", true}}, {"AXTextField", {"edit", true}}, {"AXTextArea", {"edit", true}}, {"AXComboBox", {"combobox", true}}, {"AXPopUpButton", {"combobox", true}}, {"AXCheckBox", {"checkbox", true}}, {"AXRadioButton", {"radio", true}}, {"AXLink", {"link", true}}, {"AXMenuItem", {"menuitem", true}}, {"AXMenuButton", {"button", true}}, {"AXMenuBarItem", {"menuitem", true}}, {"AXRow", {"listitem", true}}, {"AXCell", {"cell", true}}, {"AXSlider", {"slider", true}}, {"AXIncrementor", {"spinner", true}}, {"AXDisclosureTriangle", {"button", true}}, {"AXStaticText", {"text", false}}, {"AXImage", {"image", false}}, {"AXGroup", {"group", false}}, {"AXWebArea", {"document", false}}, {"AXHeading", {"text", false}}, {"AXList", {"list", false}}, {"AXTable", {"table", false}}, {"AXOutline", {"tree", false}}, {"AXTabGroup", {"tabs", false}}, {"AXWindow", {"window", false}}, {"AXSheet", {"window", false}}};
  return m;
}
static Str roleName(const El& e) { if (e.sub == "AXTabButton") return "tab"; if (e.sub == "AXSwitch") return "checkbox"; if (e.sub == "AXOutlineRow") return "treeitem"; auto i = roles().find(e.role); return i == roles().end() ? "other" : i->second.first; }
static bool act(const El& e) { auto i = roles().find(e.role); return i != roles().end() && i->second.second; }
static bool edit(const El& e) { return e.role == "AXTextField" || e.role == "AXTextArea" || e.role == "AXComboBox"; }
static El readEl(AXUIElementRef r, std::vector<CF<AXUIElementRef>>* kids) {
  static const char* K[] = {"AXRole", "AXSubrole", "AXTitle", "AXDescription", "AXValue", "AXIdentifier", "AXEnabled", "AXFocused", "AXPosition", "AXSize", "AXSelected", "AXExpanded", "AXPlaceholderValue", "AXHelp", "AXChildren"};
  static CFArrayRef keys = [] { CFMutableArrayRef m = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks); for (auto k : K) CFArrayAppendValue(m, (CFStringRef)cs(k)); return (CFArrayRef)m; }();
  El e; CFRetain(r); e.el = CF<AXUIElementRef>(r); CFArrayRef va = nullptr; if (AXUIElementCopyMultipleAttributeValues(r, keys, 0, &va) != kAXErrorSuccess || !va) return e; CF<CFArrayRef> hold(va);
  auto at = [&](int i) -> CFTypeRef { if (i >= CFArrayGetCount(va)) return nullptr; CFTypeRef v = CFArrayGetValueAtIndex(va, i); if (!v || CFGetTypeID(v) == CFNullGetTypeID()) return nullptr; if (CFGetTypeID(v) == AXValueGetTypeID() && AXValueGetType((AXValueRef)v) == kAXValueTypeAXError) return nullptr; return v; };
  e.role = u8(at(0)); e.sub = u8(at(1)); e.pwd = e.sub == "AXSecureTextField"; Str t = u8(at(2)), d = u8(at(3)); if (!e.pwd) e.value = clip(u8(at(4)), 20000); e.aid = u8(at(5));
  e.name = !t.empty() ? t : d; if (e.name.empty()) e.name = u8(at(12)); if (e.name.empty() && e.role == "AXStaticText") e.name = e.value; if (e.name.empty()) e.name = u8(at(13));
  if (at(6)) e.enabled = u8(at(6)) == "1"; e.focus = u8(at(7)) == "1"; e.sel = u8(at(10)) == "1"; if (at(11)) { e.hasExp = true; e.exp = u8(at(11)) == "1"; }
  CGPoint p{0, 0}; CGSize s{0, 0}; if (at(8)) AXValueGetValue((AXValueRef)at(8), kAXValueTypeCGPoint, &p); if (at(9)) AXValueGetValue((AXValueRef)at(9), kAXValueTypeCGSize, &s); e.x = p.x; e.y = p.y; e.w = s.width; e.h = s.height;
  CFTypeRef c = at(14); if (kids && c && CFGetTypeID(c) == CFArrayGetTypeID()) for (CFIndex i = 0; i < CFArrayGetCount((CFArrayRef)c); i++) { AXUIElementRef k = (AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)c, i); CFRetain(k); kids->push_back(CF<AXUIElementRef>(k)); }
  return e;
}
// Lignes, cellules et boutons sans nom : on leur donne le texte de leurs enfants
static void walk(AXUIElementRef r, const Win& w, std::vector<El>& out, double end, int depth, Str* bubble) {
  if (out.size() > 5000 || nowMs() > end || depth > 60) return; std::vector<CF<AXUIElementRef>> kids; El e = readEl(r, &kids); e.pid = w.pid; e.win = w.id; size_t at = out.size(); bool mine = depth > 0; if (mine) out.push_back(e);
  Str txt; for (auto& k : kids) { Str b; walk(k, w, out, end, depth + 1, &b); if (!b.empty() && txt.size() < 160) txt += (txt.empty() ? "" : " ") + b; }
  if (mine && e.name.empty() && act(e) && !edit(e)) out[at].name = clip(txt, 160);
  if (bubble) *bubble = e.role == "AXStaticText" ? e.name : (e.name.empty() ? txt : e.name);
}
static std::vector<El> collect(const Win& w, int budget = 5000) { std::vector<El> v; AXUIElementSetMessagingTimeout(w.el, 1.5f); walk(w.el, w, v, nowMs() + budget, 0, nullptr); return v; }
static std::vector<El> menubar(const Win& w) { std::vector<El> v; CF<CFTypeRef> m = attr(w.app, "AXMenuBar"); if (m) walk((AXUIElementRef)(CFTypeRef)m, w, v, nowMs() + 2500, 0, nullptr); v.erase(std::remove_if(v.begin(), v.end(), [](const El& e) { return e.role != "AXMenuItem" || e.name.empty(); }), v.end()); return v; }
static bool ready(const std::vector<El>& v) { int n = 0; for (auto& e : v) if (act(e)) n++; return n >= 6; }
static int addRef(const El& e) { std::lock_guard<std::mutex> l(g_refM); int id = g_next++; g_refs[id] = e; while (g_refs.size() > 5000) g_refs.erase(g_refs.begin()); return id; }
static Str one(Str s) { for (auto& c : s) if (c == '\n' || c == '\r') c = ' '; return s; }
static Str line(const El& e, int ref) {
  Str s = "e" + std::to_string(ref) + " " + roleName(e) + " \"" + one(clip(e.name.empty() ? e.aid : e.name, 110)) + "\""; Str r = roleName(e);
  if (e.pwd) s += " (mot de passe)"; else if (r == "checkbox" || r == "radio") s += e.value == "1" ? " [x]" : " [ ]"; else if (!e.value.empty() && e.value != e.name) s += " =\"" + one(clip(e.value, 90)) + "\"";
  if (e.hasExp) s += e.exp ? " (déplié)" : " (replié)"; if (e.sel) s += " (sélectionné)"; if (!e.enabled) s += " (désactivé)"; if (e.focus) s += " (focus)"; return s;
}
static json elJson(const El& e) { return {{"x", (int)(e.x + e.w / 2)}, {"y", (int)(e.y + e.h / 2)}, {"role", roleName(e)}, {"name", clip(e.name.empty() ? e.aid : e.name, 120)}}; }

// ---------- recherche ----------
static std::vector<Str> words(const Str& n) { static const std::set<Str> stop = {"un", "une", "des", "de", "du", "le", "la", "les", "l", "d", "a", "au", "the", "an", "to", "et", "and", "en", "in"}; std::vector<Str> v; Str c; for (char ch : n + " ") { if (alnum(ch)) c += ch; else if (!c.empty()) { if (!stop.count(c)) { if (c.size() > 3 && (c.back() == 's' || c.back() == 'x')) c.pop_back(); v.push_back(c); } c.clear(); } } return v; }
static double hit(const std::vector<Str>& q, const Str& name) { if (q.empty()) return 0; auto w = words(name); int h = 0; for (auto& a : q) for (auto& b : w) { size_t k = 4 + (a.size() > 6); if (a == b || (a.size() > 3 && b.size() > 3 && a.compare(0, k, b, 0, k) == 0)) { h++; break; } } return (double)h / q.size(); }
struct Query { Str name, role; int nth = 1; bool text = false; };
static int score(const El& e, const Query& q) {
  if (!q.role.empty() && roleName(e) != q.role) return 0; if (q.text && !edit(e)) return 0; int s = 0;
  if (q.name.empty()) s = 50; else {
    Str n = norm(e.name), a = norm(e.aid); if (n == q.name) s = 100; else if (!a.empty() && a == q.name) s = 92; else if (!n.empty() && n.compare(0, q.name.size(), q.name) == 0) s = 84; else { size_t i = n.find(q.name); if (i != Str::npos) s = i == 0 || !alnum(n[i - 1]) ? 68 : 55; }
    if (!s && n.size() < 90) { auto w = words(q.name); if (w.size() > 1 && hit(w, n) >= 0.999) s = 46; } if (!s && edit(e) && norm(e.value).find(q.name) != Str::npos) s = 44; if (!s) return 0;
    s -= (int)std::min<size_t>(12, (n.size() > q.name.size() ? n.size() - q.name.size() : 0) / 12);
  }
  if (act(e)) s += 12; if (!e.enabled) s -= 25; if (e.w < 1) s -= 10; if (e.focus && q.name.empty()) s += 20; if (e.pwd) s -= 40; return s;
}
static bool pick(const std::vector<El>& v, const Query& q, El& out) { std::vector<std::pair<int, int>> r; for (int i = 0; i < (int)v.size(); i++) { int s = score(v[i], q); if (s > 0) r.push_back({-s, i}); } if ((int)r.size() < q.nth) return false; std::stable_sort(r.begin(), r.end(), [](auto& a, auto& b) { return a.first < b.first; }); out = v[r[q.nth - 1].second]; return true; }
static El resolve(const json& a, bool text) {
  needAx();
  if (has(a, "ref")) { Str r = str(a, "ref"); int id = atoi(!r.empty() && (r[0] | 32) == 'e' ? r.c_str() + 1 : r.c_str()); std::lock_guard<std::mutex> l(g_refM); auto i = g_refs.find(id); if (i == g_refs.end() || !attr(i->second.el, "AXRole")) fail("Référence inconnue ou périmée, refais ui_snapshot.", "stale_ref"); g_last = i->second.win; return i->second; }
  Win w = must(a); Query q; q.name = norm(str(a, "name")); q.role = norm(str(a, "role")); q.nth = std::max(1, (int)num(a, "nth", 1)); q.text = text; if (q.name.empty() && q.role.empty() && !text) fail("Précise name, role ou ref.", "bad_args");
  double end = nowMs() + num(a, "timeout", 4000); int pause = 25; bool menu = false;
  for (;;) {
    auto v = collect(w); El e; if (pick(v, q, e)) return e;
    if (!text && !menu && (q.role.empty() || q.role == "menuitem")) { menu = true; auto m = menubar(w); if (pick(m, q, e)) return e; }   // les menus de l'app s'activent sans être ouverts
    if (g_cancel) fail("Annulé.", "cancelled");
    if (nowMs() >= end) { auto want = words(q.name); std::vector<std::pair<double, Str>> l; std::set<Str> seen; int k = 0; for (auto& x : v) if (!x.name.empty() && act(x) && (!text || edit(x)) && seen.insert(x.name).second) l.push_back({-hit(want, norm(x.name)) + 1e-6 * k++, one(clip(x.name, 40))}); std::stable_sort(l.begin(), l.end(), [](auto& a, auto& b) { return a.first < b.first; }); Str vis; for (size_t i = 0; i < l.size() && i < 14; i++) vis += (i ? ", " : "") + l[i].second; fail("Introuvable : \"" + str(a, "name") + "\"" + (vis.empty() ? "" : ". Visibles : " + vis), "not_found"); }
    ms(pause); pause = std::min(150, pause * 2);
  }
}

// ---------- clavier et souris adressés à un processus ----------
struct Key { CGKeyCode vk = 0xFFFF; CGEventFlags f = 0; };
static Key parse(const Str& s) {
  static const std::map<Str, int> m = {{"enter", 36}, {"return", 36}, {"entree", 36}, {"tab", 48}, {"space", 49}, {"espace", 49}, {"backspace", 51}, {"delete", 117}, {"suppr", 117}, {"esc", 53}, {"escape", 53}, {"echap", 53}, {"left", 123}, {"gauche", 123}, {"right", 124}, {"droite", 124}, {"down", 125}, {"bas", 125}, {"up", 126}, {"haut", 126}, {"home", 115}, {"end", 119}, {"pageup", 116}, {"pagedown", 121}, {"f1", 122}, {"f2", 120}, {"f3", 99}, {"f4", 118}, {"f5", 96}, {"f6", 97}, {"f7", 98}, {"f8", 100}, {"f9", 101}, {"f10", 109}, {"f11", 103}, {"f12", 111}};
  static const std::map<char, int> c = {{'a', 0}, {'s', 1}, {'d', 2}, {'f', 3}, {'h', 4}, {'g', 5}, {'z', 6}, {'x', 7}, {'c', 8}, {'v', 9}, {'b', 11}, {'q', 12}, {'w', 13}, {'e', 14}, {'r', 15}, {'y', 16}, {'t', 17}, {'1', 18}, {'2', 19}, {'3', 20}, {'4', 21}, {'6', 22}, {'5', 23}, {'9', 25}, {'7', 26}, {'8', 28}, {'0', 29}, {'o', 31}, {'u', 32}, {'i', 34}, {'p', 35}, {'l', 37}, {'j', 38}, {'k', 40}, {',', 43}, {'n', 45}, {'m', 46}, {'.', 47}};
  Key k; Str n = norm(s), cur; std::vector<Str> p; for (char ch : n) { if (ch == '+' && !cur.empty()) { p.push_back(cur); cur.clear(); } else if (ch != ' ') cur += ch; } if (!cur.empty()) p.push_back(cur);
  for (auto& x : p) { if (x == "cmd" || x == "command" || x == "win" || x == "ctrl" || x == "control") k.f |= kCGEventFlagMaskCommand; else if (x == "ctl" || x == "maccontrol") k.f |= kCGEventFlagMaskControl; else if (x == "shift" || x == "maj") k.f |= kCGEventFlagMaskShift; else if (x == "alt" || x == "option") k.f |= kCGEventFlagMaskAlternate; else { auto i = m.find(x); if (i != m.end()) k.vk = (CGKeyCode)i->second; else if (x.size() == 1 && c.count(x[0])) k.vk = (CGKeyCode)c.at(x[0]); } }
  if (k.vk == 0xFFFF) fail("Touche inconnue : " + s, "bad_args"); return k;
}
static void press(pid_t p, const Key& k) { for (int d = 1; d >= 0; d--) { CF<CGEventRef> e = CGEventCreateKeyboardEvent(nullptr, k.vk, d); CGEventSetFlags(e, k.f); CGEventPostToPid(p, e); ms(8); } }
static void typeTo(pid_t p, const Str& t) {
  CF<CFStringRef> s = cs(t); CFIndex n = CFStringGetLength(s); std::vector<UniChar> u((size_t)n); CFStringGetCharacters(s, CFRangeMake(0, n), u.data());
  for (CFIndex i = 0; i < n;) { if (u[i] == '\r') { i++; continue; } if (u[i] == '\n') { Key k; k.vk = 36; k.f = kCGEventFlagMaskShift; press(p, k); i++; continue; } CFIndex j = i; while (j < n && j - i < 18 && u[j] != '\n' && u[j] != '\r') j++; if (j < n && u[j - 1] >= 0xD800 && u[j - 1] < 0xDC00 && j - i > 1) j--; for (int d = 1; d >= 0; d--) { CF<CGEventRef> e = CGEventCreateKeyboardEvent(nullptr, 0, d); CGEventSetFlags(e, 0); CGEventKeyboardSetUnicodeString(e, (UniCharCount)(j - i), &u[i]); CGEventPostToPid(p, e); } ms(6); i = j; }
}
static void clickPid(pid_t p, uint32_t win, CGPoint at, bool right, int n) {
  for (int i = 1; i <= n; i++) for (int d = 0; d < 2; d++) { CF<CGEventRef> e = CGEventCreateMouseEvent(nullptr, right ? (d ? kCGEventRightMouseUp : kCGEventRightMouseDown) : (d ? kCGEventLeftMouseUp : kCGEventLeftMouseDown), at, right ? kCGMouseButtonRight : kCGMouseButtonLeft); CGEventSetIntegerValueField(e, kCGMouseEventClickState, i); CGEventSetIntegerValueField(e, (CGEventField)91, win); CGEventSetIntegerValueField(e, (CGEventField)92, win); CGEventPostToPid(p, e); ms(15); }
}

// ---------- actions ----------
static Str deep(const El& e) { Str s = u8(attr(e.el, "AXValue")); if (s.empty()) { Win w; w.el = e.el; std::vector<El> v; walk(w.el, w, v, nowMs() + 600, 0, nullptr); for (auto& x : v) if (x.role == "AXStaticText") s += x.name + " "; } return s; }
static int check(const El& e, const Str& want, int t) { Str n = bare(want), raw = norm(want), last; if (raw.empty()) return 1; double end = nowMs() + t; for (;;) { Str v = deep(e), b = bare(v); last = b; if (n.empty() ? norm(v).find(raw) != Str::npos : b.find(n) != Str::npos) return 1; if (nowMs() > end) return last.empty() ? -1 : 0; ms(30); } }
static bool perform(AXUIElementRef e, const char* k) { AXError r = AXUIElementPerformAction(e, cs(k)); return r == kAXErrorSuccess || r == kAXErrorCannotComplete; }   // CannotComplete : l'action ouvre une boîte modale
static bool can(AXUIElementRef e, const char* k) { CFArrayRef a = nullptr; if (AXUIElementCopyActionNames(e, &a) != kAXErrorSuccess || !a) return false; CF<CFArrayRef> h(a); for (CFIndex i = 0; i < CFArrayGetCount(a); i++) if (u8(CFArrayGetValueAtIndex(a, i)) == k) return true; return false; }
static json opClick(const json& a) {
  El e = resolve(a, false); if (!e.enabled) fail("Élément désactivé : " + e.name, "disabled"); bool right = str(a, "button") == "right", dbl = flag(a, "double"); Guard g; Str how; AXUIElementSetMessagingTimeout(e.el, 1.2f);
  if (right) { if (can(e.el, "AXShowMenu") && perform(e.el, "AXShowMenu")) how = "menu"; }
  else if (dbl) { if (can(e.el, "AXOpen") && perform(e.el, "AXOpen")) how = "open"; }
  else {
    if (can(e.el, "AXPress") && perform(e.el, "AXPress")) how = "press"; else if (can(e.el, "AXPick") && perform(e.el, "AXPick")) how = "pick"; else if (can(e.el, "AXConfirm") && !edit(e) && perform(e.el, "AXConfirm")) how = "confirm";
    else if (e.role == "AXRow" && setAttr(e.el, "AXSelected", kCFBooleanTrue)) how = "select"; else if (edit(e) && setAttr(e.el, "AXFocused", kCFBooleanTrue)) how = "focus";
    CF<CFTypeRef> up = attr(e.el, "AXParent"); for (int i = 0; how.empty() && up && i < 3; i++) { AXUIElementRef u = (AXUIElementRef)(CFTypeRef)up; Str r = u8(attr(u, "AXRole")); if (r == "AXWindow" || r == "AXWebArea" || r == "AXScrollArea") break; if (can(u, "AXPress") && perform(u, "AXPress")) how = "parent-press"; else if (r == "AXRow" && setAttr(u, "AXSelected", kCFBooleanTrue)) how = "select"; up = attr(u, "AXParent"); }
  }
  if (how.empty()) { if (e.w < 1) fail("Élément sans position ni action : " + e.name, "no_action"); if (can(e.el, "AXScrollToVisible")) perform(e.el, "AXScrollToVisible"); clickPid(e.pid, e.win, CGPointMake(e.x + e.w / 2, e.y + e.h / 2), right, dbl ? 2 : 1); how = "event"; }
  ms(20); g.check(e.pid); json o = {{"how", how}, {"element", elJson(e)}}; g.put(o); return o;
}
static json opSet(const json& a) {
  El e = resolve(a, true); if (e.pwd) fail("Champ mot de passe : c'est à toi de le remplir.", "password"); Str text = str(a, "text"); bool append = flag(a, "append"); Guard g; Str how, cur = append ? u8(attr(e.el, "AXValue")) : ""; int ver = 0; Boolean st = false;
  if (!flag(a, "flash") && AXUIElementIsAttributeSettable(e.el, cs("AXValue"), &st) == kAXErrorSuccess && st && setAttr(e.el, "AXValue", (CFStringRef)cs(cur + text)) && (ver = check(e, cur + text, 260)) == 1) how = "value";
  if (how.empty()) { std::lock_guard<std::mutex> l(g_kbM); setAttr(e.el, "AXFocused", kCFBooleanTrue); ms(40); if (!append && !bare(deep(e)).empty()) { Key k; k.vk = 0; k.f = kCGEventFlagMaskCommand; press(e.pid, k); ms(25); } typeTo(e.pid, text); ver = check(e, text, 1200); how = "ghost"; if (ver == 0 && !text.empty()) fail("Le champ contient autre chose que le texte demandé. Rien n'a été envoyé.", "unverified"); }
  g.check(e.pid); json o = {{"how", how}, {"element", elJson(e)}, {"verified", ver == 1}}; if (ver == -1) o["note"] = "Texte tapé, mais ce champ ne se laisse pas relire."; g.put(o); return o;
}
static json opKey(const json& a) { Win w = must(a); Key k = parse(has(a, "keys") ? str(a, "keys") : str(a, "key")); Guard g; std::lock_guard<std::mutex> l(g_kbM); for (int i = 0, n = std::min(50, std::max(1, (int)num(a, "times", 1))); i < n; i++) press(w.pid, k); g.check(w.pid); El e; e.name = w.title; e.role = "AXWindow"; CGPoint p{0, 0}; CGSize s{0, 0}; CF<CFTypeRef> P = attr(w.el, "AXPosition"), S = attr(w.el, "AXSize"); if (P) AXValueGetValue((AXValueRef)(CFTypeRef)P, kAXValueTypeCGPoint, &p); if (S) AXValueGetValue((AXValueRef)(CFTypeRef)S, kAXValueTypeCGSize, &s); e.x = p.x; e.y = p.y; e.w = s.width; e.h = s.height; json o = {{"how", "ghost"}, {"element", elJson(e)}}; g.put(o); return o; }
static json opScroll(const json& a) {
  Win w = must(a); Str d = norm(str(a, "direction")); int n = std::min(100, std::max(1, (int)num(a, "amount", 3))); bool up = d == "up" || d == "haut", hor = d == "left" || d == "right" || d == "gauche" || d == "droite", neg = up || d == "left" || d == "gauche"; auto v = collect(w); const El* b = nullptr; for (auto& e : v) if (e.role == "AXScrollArea" && (!b || e.w * e.h > b->w * b->h)) b = &e; if (!b) for (auto& e : v) if (e.role == "AXWebArea") { b = &e; break; }
  Guard g; json o; if (b) { CF<CFTypeRef> bar = attr(b->el, hor ? "AXHorizontalScrollBar" : "AXVerticalScrollBar"); if (bar) { AXUIElementRef r = (AXUIElementRef)(CFTypeRef)bar; double x = atof(u8(attr(r, "AXValue")).c_str()); x = std::min(1.0, std::max(0.0, x + (neg ? -0.12 : 0.12) * n)); CF<CFNumberRef> f = CFNumberCreate(nullptr, kCFNumberDoubleType, &x); if (setAttr(r, "AXValue", (CFNumberRef)f)) { o["how"] = "scrollbar"; o["percent"] = (int)(x * 100); } } o["element"] = elJson(*b); }
  if (!o.contains("how")) { CGPoint p = b ? CGPointMake(b->x + b->w / 2, b->y + b->h / 2) : CGPointMake(0, 0); for (int i = 0; i < n; i++) { CF<CGEventRef> e = CGEventCreateScrollWheelEvent(nullptr, kCGScrollEventUnitLine, 2, hor ? 0 : (neg ? 10 : -10), hor ? (neg ? 10 : -10) : 0); CGEventSetLocation(e, p); CGEventPostToPid(w.pid, e); ms(12); } o["how"] = "event"; }
  g.check(w.pid); g.put(o); return o;
}
static json opSnapshot(const json& a) {
  Win w = must(a); Str q = norm(str(a, "query")), role = norm(str(a, "role")); int lim = std::min(600, std::max(1, (int)num(a, "limit", 140))), n = 0; bool all = flag(a, "all"); double t0 = nowMs(); auto v = collect(w); for (int i = 0; i < 10 && !ready(v) && nowMs() - t0 < 2500; i++) { ms(150); auto z = collect(w); if (z.size() > v.size()) v = z; else if (v.size() > 3) break; }
  CGPoint p{0, 0}; CGSize s{0, 0}; CF<CFTypeRef> P = attr(w.el, "AXPosition"), S = attr(w.el, "AXSize"); if (P) AXValueGetValue((AXValueRef)(CFTypeRef)P, kAXValueTypeCGPoint, &p); if (S) AXValueGetValue((AXValueRef)(CFTypeRef)S, kAXValueTypeCGSize, &s); Str t, last;
  for (auto& e : v) { bool ac = act(e); if (e.name.empty() && !(ac && (edit(e) || !e.aid.empty()))) continue; bool in = e.x + e.w > p.x && e.x < p.x + s.width && e.y + e.h > p.y && e.y < p.y + s.height && e.w > 0; if (!all && q.empty() && !w.min && !in) continue; if (!all && !ac && roleName(e) != "text") continue; if (!q.empty() && norm(e.name).find(q) == Str::npos && norm(e.value).find(q) == Str::npos) continue; if (!role.empty() && roleName(e) != role) continue; if (!ac && (e.name == last || (last.size() > e.name.size() && last.find(e.name) != Str::npos))) continue; last = e.name; if (++n > lim) continue; t += line(e, addRef(e)) + "\n"; }
  json o = {{"window", {{"id", w.id}, {"title", clip(w.title, 160)}, {"app", w.name}}}, {"count", std::min(n, lim)}, {"tree", t}, {"readMs", (int)(nowMs() - t0)}}; if (n > lim) o["more"] = n - lim; if (n < 4) o["hint"] = "Peu d'éléments exposés : utilise screenshot avec window, puis mouse_click x,y."; return o;
}
static json opWait(const json& a) {
  double t0 = nowMs(), end = t0 + num(a, "timeout", 10000); Str name = norm(str(a, "name")), gone = norm(str(a, "gone")); Query q; q.name = name.empty() ? gone : name; q.role = norm(str(a, "role")); int pause = 25; auto el = [&] { return (int)(nowMs() - t0); };
  if (q.name.empty() && q.role.empty() && !has(a, "window")) { ms((int)std::min(30000.0, num(a, "ms", 200))); return {{"waitedMs", el()}}; }
  for (;;) { Win w; bool h = target(a, w); if (h) { if (q.name.empty() && q.role.empty()) return {{"window", w.id}, {"waitedMs", el()}}; auto v = collect(w); El e; bool f = pick(v, q, e); if (f && gone.empty()) return {{"element", elJson(e)}, {"ref", "e" + std::to_string(addRef(e))}, {"waitedMs", el()}}; if (!f && !gone.empty()) return {{"gone", true}, {"waitedMs", el()}}; } else if (!gone.empty()) return {{"gone", true}, {"waitedMs", el()}}; if (g_cancel) fail("Annulé.", "cancelled"); if (nowMs() > end) fail("Délai dépassé en attendant : " + (q.name.empty() ? str(a, "window") : q.name), "timeout"); ms(pause); pause = std::min(200, pause * 2); }
}
static json opRead(const json& a) {
  size_t max = (size_t)std::min(200000.0, num(a, "max", 20000)); Str s, title; if (has(a, "ref") || has(a, "name")) { El e = resolve(a, false); if (e.pwd) fail("Champ mot de passe.", "password"); s = deep(e); if (s.empty()) s = e.name; } else { Win w = must(a); title = w.title; Str last, doc; for (auto& e : collect(w)) { if (e.pwd) continue; if (e.role == "AXTextArea" && e.value.size() > doc.size()) doc = e.value; if (!e.name.empty() && e.name != last && (act(e) || roleName(e) == "text")) { s += e.name + (e.value.empty() || e.value == e.name ? "" : " : " + e.value) + "\n"; last = e.name; } else if (e.name.empty() && !e.value.empty() && edit(e)) s += e.value + "\n"; } if (doc.size() > 200) s = doc; }
  return {{"text", clip(s, max)}, {"truncated", s.size() > max}, {"title", clip(title, 160)}};
}
static json opWindow(const json& a) {
  Win w = must(a); Str k = norm(str(a, "action")); Guard g; if (k == "minimize") setAttr(w.el, "AXMinimized", kCFBooleanTrue); else if (k == "restore" || k == "back") setAttr(w.el, "AXMinimized", kCFBooleanFalse); else if (k == "close") { CF<CFTypeRef> b = attr(w.el, "AXCloseButton"); if (!b || !perform((AXUIElementRef)(CFTypeRef)b, "AXPress")) fail("Fermeture refusée par l'app."); } else if (k == "front") { perform(w.el, "AXRaise"); return {{"front", Guard::give(w.pid)}}; }
  else if (k == "move") { CGPoint p = CGPointMake(num(a, "x", 0), num(a, "y", 0)); CGSize s = CGSizeMake(num(a, "width", 1000), num(a, "height", 700)); CF<AXValueRef> P = AXValueCreate(kAXValueTypeCGPoint, &p), S = AXValueCreate(kAXValueTypeCGSize, &s); setAttr(w.el, "AXPosition", (AXValueRef)P); setAttr(w.el, "AXSize", (AXValueRef)S); } else fail("Action inconnue : minimize, restore, back, close, front, move.", "bad_args");
  ms(60); g.check(w.pid); json o = {{"action", k}}; g.put(o); return o;
}
static json opRect(const json& a) { Win w = must(a); CGPoint p{0, 0}; CGSize s{0, 0}; CF<CFTypeRef> P = attr(w.el, "AXPosition"), S = attr(w.el, "AXSize"); if (P) AXValueGetValue((AXValueRef)(CFTypeRef)P, kAXValueTypeCGPoint, &p); if (S) AXValueGetValue((AXValueRef)(CFTypeRef)S, kAXValueTypeCGSize, &s); return {{"window", w.id}, {"title", w.title}, {"x", p.x}, {"y", p.y}, {"width", s.width}, {"height", s.height}, {"minimized", w.min}}; }
static json opClickAt(const json& a) { Win w = must(a); Guard g; CGPoint p = CGPointMake(num(a, "x", 0), num(a, "y", 0)); clickPid(w.pid, w.id, p, str(a, "button") == "right", flag(a, "double") ? 2 : 1); ms(20); g.check(w.pid); json o = {{"how", "event"}, {"element", {{"x", (int)p.x}, {"y", (int)p.y}, {"role", "point"}, {"name", clip(w.title, 80)}}}}; g.put(o); return o; }
// Presse-papiers : on garde le tien, on colle, on le remet
static json opPaste(const json& a) {
  El e = resolve(a, true); if (e.pwd) fail("Champ mot de passe.", "password"); id pb = msg(cls("NSPasteboard"), "generalPasteboard"), arr = msg(cls("NSMutableArray"), "array"), keep = msg(cls("NSMutableArray"), "array"); id items = msg(pb, "pasteboardItems");
  for (unsigned long i = 0, n = items ? msg<unsigned long>(items, "count") : 0; i < n; i++) { id it = msg(items, "objectAtIndex:", i), cp = msg(msg(msg(cls("NSPasteboardItem"), "alloc"), "init"), "autorelease"), ty = msg(it, "types"); for (unsigned long j = 0, m = msg<unsigned long>(ty, "count"); j < m; j++) { id t = msg(ty, "objectAtIndex:", j), d = msg(it, "dataForType:", t); if (d) msg<BOOL>(cp, "setData:forType:", d, t); } msg<void>(keep, "addObject:", cp); }
  Str text = str(a, "text"); std::vector<Str> fs; if (has(a, "files")) for (auto& f : a["files"]) fs.push_back(f.get<Str>()); for (auto& f : fs) { struct stat st; if (stat(f.c_str(), &st)) fail("Fichier introuvable : " + f, "bad_args"); msg<void>(arr, "addObject:", msg(cls("NSURL"), "fileURLWithPath:", (id)(CFStringRef)cs(f))); } if (fs.empty()) { if (text.empty()) fail("Rien à coller.", "bad_args"); msg<void>(arr, "addObject:", (id)(CFStringRef)cs(text)); }
  Win w; { std::lock_guard<std::mutex> l(g_winM); w = g_wins[e.win]; } auto names = [&] { std::multiset<Str> m; for (auto& x : collect(w)) if (!x.name.empty()) m.insert(x.name); return m; }; auto b0 = names(); Guard g; std::lock_guard<std::mutex> l(g_kbM);
  msg<long>(pb, "clearContents"); msg<BOOL>(pb, "writeObjects:", arr); setAttr(e.el, "AXFocused", kCFBooleanTrue); ms(50); Key k; k.vk = 9; k.f = kCGEventFlagMaskCommand; press(e.pid, k); bool ok = false; if (fs.empty()) ok = check(e, text, 2500) == 1; else for (double end = nowMs() + 4000; !ok && nowMs() < end;) { ms(120); auto n = names(); Str stem = norm(fs[0].substr(fs[0].find_last_of('/') + 1)); for (auto& x : n) if (norm(x).find(stem) != Str::npos && n.count(x) > b0.count(x)) ok = true; if (n.size() > b0.size() + 1) ok = true; }
  msg<long>(pb, "clearContents"); if (msg<unsigned long>(keep, "count")) msg<BOOL>(pb, "writeObjects:", keep); g.check(e.pid); json o = {{"how", "ghost"}, {"attached", ok}, {"element", elJson(e)}}; if (!ok) o["note"] = "Collé, mais rien de nouveau n'est visible : vérifie avec ui_snapshot avant d'envoyer."; g.put(o); return o;
}
static json opMouse(const json& a) { CGPoint p; { CF<CGEventRef> e = CGEventCreate(nullptr); p = CGEventGetLocation(e); } if (has(a, "x")) { p = CGPointMake(num(a, "x", 0), num(a, "y", 0)); CGWarpMouseCursorPosition(p); } if (str(a, "action") == "click") { bool r = str(a, "button") == "right"; for (int d = 0; d < 2; d++) { CF<CGEventRef> e = CGEventCreateMouseEvent(nullptr, r ? (d ? kCGEventRightMouseUp : kCGEventRightMouseDown) : (d ? kCGEventLeftMouseUp : kCGEventLeftMouseDown), p, r ? kCGMouseButtonRight : kCGMouseButtonLeft); CGEventPost(kCGHIDEventTap, e); ms(20); } } return {{"x", (int)p.x}, {"y", (int)p.y}, {"physical", true}}; }

static json dispatch(const json& q) {
  Str op = q.value("op", "");
  if (op == "ping") return {{"engine", "3.1.0"}, {"trusted", (bool)AXIsProcessTrusted()}, {"screen", (bool)CGPreflightScreenCaptureAccess()}};
  if (op == "ask") { const void* k[] = {kAXTrustedCheckOptionPrompt}; const void* v[] = {kCFBooleanTrue}; CF<CFDictionaryRef> d = CFDictionaryCreate(nullptr, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks); bool t = AXIsProcessTrustedWithOptions(d); if (flag(q, "screen")) CGRequestScreenCaptureAccess(); return {{"trusted", t}}; }
  if (op == "windows") { needAx(); json l = json::array(); for (auto& w : wins()) l.push_back(winJson(w)); return {{"windows", l}}; }
  if (op == "front") { return {{"pid", frontPid()}}; }
  if (op == "snapshot") return opSnapshot(q); if (op == "click") return opClick(q); if (op == "set") return opSet(q); if (op == "key") return opKey(q); if (op == "scroll") return opScroll(q); if (op == "wait") return opWait(q); if (op == "read") return opRead(q); if (op == "window") return opWindow(q); if (op == "rect") return opRect(q); if (op == "clickAt") return opClickAt(q); if (op == "paste") return opPaste(q); if (op == "mouse" || op == "cursor") return opMouse(op == "cursor" ? json::object() : q);
  if (op == "type") { Pool p; typeTo(frontPid(), str(q, "text")); return {{"physical", true}}; }
  fail("Opération inconnue : " + op, "bad_args");
}
int main(int argc, char** argv) {
  for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--own")) g_own.insert(atoi(argv[i + 1])); g_own.insert(getpid());
  dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_NOW);
  { Pool p; frontPid(); } emit({{"event", "ready"}, {"uia", true}, {"trusted", (bool)AXIsProcessTrusted()}});
  std::thread([] {
    Str buf; char ch[65536]; ssize_t n;
    while ((n = read(0, ch, sizeof ch)) > 0) { buf.append(ch, (size_t)n); size_t i; while ((i = buf.find('\n')) != Str::npos) { Str ln = buf.substr(0, i); buf.erase(0, i + 1); if (ln.size() < 2) continue; json q; try { q = json::parse(ln); } catch (...) { continue; } Str op = q.value("op", ""); if (op == "cancel") { g_cancel = true; continue; } if (op == "resume") { g_cancel = false; continue; }
      std::thread([q] { Pool pool; double t0 = nowMs(); json o; try { o = dispatch(q); o["ok"] = true; } catch (Fail& f) { o = {{"ok", false}, {"error", f.msg}, {"code", f.code}}; } catch (std::exception& e) { o = {{"ok", false}, {"error", e.what()}, {"code", "error"}}; } o["id"] = q.contains("id") ? q["id"] : json(nullptr); o["ms"] = std::round((nowMs() - t0) * 10) / 10; emit(o); }).detach(); } }
    _exit(0);
  }).detach();
  CFRunLoopRun(); for (;;) sleep(60);                                   // NSWorkspace ne se met à jour que si la boucle principale tourne
}
