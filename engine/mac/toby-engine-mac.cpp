// Toby Engine 4 pour macOS — même protocole que la version Windows (une requête JSON par ligne).
// L'accessibilité macOS agit sur une app sans l'activer ; les touches partent directement à son processus.
#ifdef TOBY_STUBS
#include "macapi.h"
#else
#include <ApplicationServices/ApplicationServices.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif
#include <dirent.h>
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
static Str u8n(CFTypeRef v) { double d = 0; if (!v || CFGetTypeID(v) != CFNumberGetTypeID()) return "0"; CFNumberGetValue((CFNumberRef)v, kCFNumberDoubleType, &d); return std::to_string((long long)d); }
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

static std::mutex g_outM, g_refM, g_winM; static std::atomic<bool> g_cancel{false}; static std::set<pid_t> g_own; static std::atomic<uint32_t> g_last{0};
static void emit(const json& j) { Str s = j.dump(-1, ' ', false, json::error_handler_t::replace) + "\n"; std::lock_guard<std::mutex> l(g_outM); fwrite(s.data(), 1, s.size(), stdout); fflush(stdout); }

static void trace(const Str& m) { static bool on = getenv("TOBY_TRACE") != nullptr; if (on) emit({{"event", "trace"}, {"t", (int)std::fmod(nowMs(), 1e6)}, {"m", m}}); }

// ---------- apps et fenêtres ----------
struct App { pid_t pid; Str name, bundle; bool active; };
static id workspace() { return msg(cls("NSWorkspace"), "sharedWorkspace"); }
static std::set<pid_t> onScreen() {                                    // processus qui ont une fenêtre ordinaire à l'écran
  std::set<pid_t> r; CF<CFArrayRef> l = CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, 0); if (!l) return r; CF<CFStringRef> P = cs("kCGWindowOwnerPID"), L = cs("kCGWindowLayer");
  for (CFIndex i = 0; i < CFArrayGetCount(l); i++) { CFDictionaryRef d = (CFDictionaryRef)CFArrayGetValueAtIndex(l, i); if (atoi(u8(CFDictionaryGetValue(d, (CFStringRef)L)).c_str()) == 0) r.insert((pid_t)atof(u8n(CFDictionaryGetValue(d, (CFStringRef)P)).c_str())); } return r;
}
static std::vector<App> apps() {
  std::vector<App> v; id l = msg(workspace(), "runningApplications"); unsigned long n = msg<unsigned long>(l, "count"); auto seen = onScreen();
  for (unsigned long i = 0; i < n; i++) { id a = msg(l, "objectAtIndex:", i); long k = msg<long>(a, "activationPolicy"); pid_t p = msg<pid_t>(a, "processIdentifier"); if (g_own.count(p) || (k != 0 && !(k == 1 && seen.count(p)))) continue; v.push_back({p, u8((CFTypeRef)msg(a, "localizedName")), u8((CFTypeRef)msg(a, "bundleIdentifier")), (bool)msg<BOOL>(a, "isActive")}); }
  std::stable_sort(v.begin(), v.end(), [](const App& a, const App& b) { return a.active > b.active; }); return v;
}
static pid_t frontWs() { id a = msg(workspace(), "frontmostApplication"); return a ? msg<pid_t>(a, "processIdentifier") : 0; }
// Le serveur de fenêtres répond juste et tout de suite ; NSWorkspace peut avoir un temps de retard
static pid_t frontPid() {
  typedef int (*Get)(uint64_t*); typedef int (*Pid)(const uint64_t*, pid_t*); static Get g = (Get)dlsym(RTLD_DEFAULT, "_SLPSGetFrontProcess"); static Pid q = (Pid)dlsym(RTLD_DEFAULT, "GetProcessPID");
  uint64_t n = 0; pid_t p = 0; if (g && q && !g(&n) && n && !q(&n, &p) && p > 0) return p; return frontWs();
}
static CF<CFTypeRef> attr(AXUIElementRef e, const char* k) { CFTypeRef v = nullptr; if (!e || AXUIElementCopyAttributeValue(e, cs(k), &v) != kAXErrorSuccess) return CF<CFTypeRef>(); return CF<CFTypeRef>(v); }
static bool setAttr(AXUIElementRef e, const char* k, CFTypeRef v) { return AXUIElementSetAttributeValue(e, cs(k), v) == kAXErrorSuccess; }
typedef AXError (*GetWin)(AXUIElementRef, uint32_t*);
static uint32_t winId(AXUIElementRef w) { static GetWin f = (GetWin)dlsym(RTLD_DEFAULT, "_AXUIElementGetWindow"); uint32_t id = 0; if (f && f(w, &id) == kAXErrorSuccess && id) return id; return (uint32_t)(CFHash(w) & 0x7fffffff) | 0x40000000; }
struct Win { uint32_t id; CF<AXUIElementRef> el, app; Str title, name, bundle; pid_t pid; bool min, dialog, front, sys = false; };
static std::map<uint32_t, Win> g_wins;
static std::set<pid_t> g_woken;
static bool chromium(pid_t p, const Str& bundle) {
  Str b = norm(bundle); for (const char* k : {"com.microsoft.teams", "com.google.chrome", "com.microsoft.edgemac", "com.brave.", "com.vivaldi.", "com.operasoftware.", "company.thebrowser.", "org.chromium."}) if (b.rfind(k, 0) == 0) return true;
  id a = msg(cls("NSRunningApplication"), "runningApplicationWithProcessIdentifier:", p), u = a ? msg(a, "bundleURL") : nullptr; if (!u) return false; Str dir = u8((CFTypeRef)msg(u, "path")) + "/Contents/Frameworks"; DIR* d = opendir(dir.c_str()); if (!d) return false; bool y = false;
  while (dirent* f = readdir(d)) { Str n = f->d_name; if (n.find("Chrom") != Str::npos || n.find("Electron Framework") != Str::npos || n.find("WebView2") != Str::npos || n.find("Microsoft Edge") != Str::npos) y = true; } closedir(d); return y;
}
static void wake(AXUIElementRef app, pid_t p, const Str& bundle) {     // Electron et Chromium n'exposent leur contenu que si on le demande
  { std::lock_guard<std::mutex> l(g_winM); if (!g_woken.insert(p).second) return; }
  bool a = setAttr(app, "AXManualAccessibility", kCFBooleanTrue), b = !a && chromium(p, bundle) && setAttr(app, "AXEnhancedUserInterface", kCFBooleanTrue); trace(Str("réveil : manuel=") + (a ? "1" : "0") + " étendu=" + (b ? "1" : "0"));
}
// Demandes de macOS lui-même (autorisations, trousseau, Gatekeeper) : Toby les lit pour prévenir la personne, il n'y répond jamais à sa place
static void prompts(std::vector<Win>& v) {
  static const std::set<Str> own = {"com.apple.usernotificationcenter", "com.apple.securityagent", "com.apple.coreservices.uiagent", "com.apple.accessibility.universalaccessauthwarn", "com.apple.universalaccessauthwarn"};
  id l = msg(workspace(), "runningApplications"); unsigned long n = msg<unsigned long>(l, "count");
  for (unsigned long i = 0; i < n; i++) {
    id a = msg(l, "objectAtIndex:", i); Str b = u8((CFTypeRef)msg(a, "bundleIdentifier")); if (!own.count(norm(b))) continue; pid_t p = msg<pid_t>(a, "processIdentifier"); CF<AXUIElementRef> ax = AXUIElementCreateApplication(p); AXUIElementSetMessagingTimeout(ax, 0.4f);
    CF<CFTypeRef> w = attr(ax, "AXWindows"); if (!w || CFGetTypeID(w) != CFArrayGetTypeID()) continue;
    for (CFIndex k = 0; k < CFArrayGetCount((CFArrayRef)(CFTypeRef)w); k++) {
      AXUIElementRef e = (AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)(CFTypeRef)w, k); CFRetain(e); Win x; x.el = CF<AXUIElementRef>(e); x.app = ax; x.pid = p; x.name = u8((CFTypeRef)msg(a, "localizedName")); x.bundle = b; x.id = winId(e); x.min = x.front = false; x.dialog = x.sys = true;
      CF<CFTypeRef> kids = attr(e, "AXChildren"); if (kids && CFGetTypeID(kids) == CFArrayGetTypeID()) for (CFIndex j = 0; j < CFArrayGetCount((CFArrayRef)(CFTypeRef)kids); j++) { AXUIElementRef c = (AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)(CFTypeRef)kids, j); if (u8(attr(c, "AXRole")) == "AXStaticText") { Str t = u8(attr(c, "AXValue")); if (!t.empty()) x.title += (x.title.empty() ? "" : " ") + t; } }
      if (x.title.empty()) x.title = u8(attr(e, "AXTitle")); if (!x.title.empty()) v.push_back(x);
    }
  }
}
static std::vector<Win> wins() {
  std::vector<Win> v; pid_t f = frontPid(); static std::map<pid_t, double> busy;
  for (auto& a : apps()) {
    bool was; { std::lock_guard<std::mutex> l(g_winM); auto i = busy.find(a.pid); was = i != busy.end() && nowMs() - i->second < 20000; }
    CF<AXUIElementRef> ax = AXUIElementCreateApplication(a.pid); AXUIElementSetMessagingTimeout(ax, was ? 0.25f : 0.6f);
    CFTypeRef raw = nullptr; AXError er = AXUIElementCopyAttributeValue(ax, cs("AXWindows"), &raw); CF<CFTypeRef> l(raw);
    // App qui ne répond pas à temps : ses fenêtres déjà connues restent valables, et elle ne ralentit pas les suivantes
    if (er == kAXErrorCannotComplete) { std::lock_guard<std::mutex> k(g_winM); busy[a.pid] = nowMs(); for (auto& w : g_wins) if (w.second.pid == a.pid) v.push_back(w.second); continue; }
    if (was) { AXUIElementSetMessagingTimeout(ax, 0.6f); std::lock_guard<std::mutex> k(g_winM); busy.erase(a.pid); }
    if (!l || CFGetTypeID(l) != CFArrayGetTypeID()) continue; CFArrayRef ar = (CFArrayRef)(CFTypeRef)l;
    CF<CFTypeRef> main = attr(ax, "AXMainWindow"), foc = attr(ax, "AXFocusedWindow"); std::vector<AXUIElementRef> all; for (CFIndex i = 0; i < CFArrayGetCount(ar); i++) all.push_back((AXUIElementRef)CFArrayGetValueAtIndex(ar, i));
    for (CFTypeRef x : {(CFTypeRef)main, (CFTypeRef)foc}) if (x && std::none_of(all.begin(), all.end(), [&](AXUIElementRef y) { return CFEqual(x, y); })) all.push_back((AXUIElementRef)x);   // plein écran ou autre bureau
    for (AXUIElementRef w : all) {
      CFRetain(w); Win x; x.el = CF<AXUIElementRef>(w); x.app = ax; x.pid = a.pid; x.name = a.name; x.bundle = a.bundle; x.id = winId(w);
      x.title = u8(attr(w, "AXTitle")); x.min = u8(attr(w, "AXMinimized")) == "1"; Str sr = u8(attr(w, "AXSubrole")); x.dialog = sr == "AXDialog" || sr == "AXSystemDialog"; x.front = a.pid == f && main && CFEqual(main, w);
      if (x.title.empty() && !x.dialog && sr != "AXStandardWindow") continue; v.push_back(x);
    }
  }
  prompts(v); std::lock_guard<std::mutex> l(g_winM); g_wins.clear(); for (auto& w : v) g_wins[w.id] = w; return v;
}
static json winJson(const Win& w) { json j = {{"id", w.id}, {"title", clip(w.title, 300)}, {"app", w.name}}; if (w.min) j["minimized"] = true; if (w.dialog) j["dialog"] = true; if (w.front) j["foreground"] = true; if (w.sys) j["system"] = true; return j; }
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
  g_last = w.id; wake(w.app, w.pid, w.bundle); return true;
}
static void mine(uint32_t win) { std::lock_guard<std::mutex> l(g_winM); auto i = g_wins.find(win); if (i != g_wins.end() && i->second.sys) fail("C'est une demande de macOS : seule la personne peut y répondre, sur l'écran du Mac.", "system_prompt"); }
static Win must(const json& a) { Win w; if (!target(a, w)) fail(has(a, "window") ? "Fenêtre introuvable : " + str(a, "window") : "Aucune fenêtre ciblée, précise window.", "no_window"); return w; }

// macOS ne donne le clavier qu'à l'app active. On dit à la seule app visée qu'elle l'est, sans la passer devant : ta fenêtre reste
// au premier plan et garde ton clavier. Même principe que yabai et cua-driver (licence MIT) ; sans ces fonctions, on reste sur l'API publique.
struct Sky {
  typedef int (*Psn)(pid_t, uint64_t*); typedef int (*Rec)(const uint64_t*, const uint8_t*); typedef void (*Post)(pid_t, CGEventRef); typedef int (*Front)(const uint64_t*, uint32_t, uint32_t); Psn psn; Rec rec; Post post; Front front; CGEventSourceRef src;
  Sky() { dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight", RTLD_LAZY | RTLD_GLOBAL); psn = (Psn)dlsym(RTLD_DEFAULT, "GetProcessForPID"); rec = (Rec)dlsym(RTLD_DEFAULT, "SLPSPostEventRecordTo"); post = (Post)dlsym(RTLD_DEFAULT, "SLEventPostToPid"); front = (Front)dlsym(RTLD_DEFAULT, "_SLPSSetFrontProcessWithOptions"); if (auto c = (uint32_t(*)(void))dlsym(RTLD_DEFAULT, "CGSMainConnectionID")) c(); src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState); if (src) CGEventSourceSetLocalEventsSuppressionInterval(src, 0); }
};
static Sky& sky() { static Sky s; return s; }
static bool record(pid_t p, uint32_t win, uint8_t kind, uint8_t sub) {
  uint64_t n = 0; if (!sky().psn || !sky().rec || sky().psn(p, &n)) return false; uint8_t r[0xF8] = {0}; r[4] = 0xF8; r[8] = kind; memcpy(r + 0x3C, &win, 4); if (kind == 0x0D) r[0x8A] = sub; else { r[0x3A] = 0x10; memset(r + 0x20, 0xFF, 16); } return sky().rec(&n, r) == 0;
}
// Si l'app passe devant toute seule, on rend la place à la tienne, sauf si TU viens de cliquer ou de faire Cmd+Tab
static std::atomic<bool> g_flash{false};
struct Guard {
  pid_t before = frontPid(); bool stolen = false, back = false;
  // La fenêtre qui a le clavier dans cette app
  static uint32_t key(pid_t p) { CF<AXUIElementRef> a = AXUIElementCreateApplication(p); AXUIElementSetMessagingTimeout(a, 0.25f); CF<CFTypeRef> f = attr(a, "AXFocusedWindow"); if (!f) f = attr(a, "AXMainWindow"); uint32_t w = f ? winId((AXUIElementRef)(CFTypeRef)f) : 0; return w & 0x40000000 ? 0 : w; }
  // Le serveur de fenêtres le fait aussitôt ; sinon on le demande à l'app elle-même, ce qui peut arriver en retard
  static bool give(pid_t p, uint32_t w = 0, bool ask = false) {
    uint64_t n = 0; if (!ask && sky().front && sky().psn && !sky().psn(p, &n)) { if (!w) w = key(p); if (!sky().front(&n, w, 0x200)) { if (w) { record(p, w, 1, 0); record(p, w, 2, 0); } return true; } }
    CF<AXUIElementRef> a = AXUIElementCreateApplication(p); return setAttr(a, "AXFrontmost", kCFBooleanTrue);
  }
  // Et on vérifie
  static bool bring(pid_t p, uint32_t w = 0) { for (int i = 0; i < 6; i++) { double t = nowMs(); bool k = give(p, w, i % 2); for (int j = 0; j < 14; j++) { if (frontPid() == p) { trace("devant : " + std::to_string(p) + (i % 2 ? " (demandé à l'app)" : "") + " en " + std::to_string((int)(nowMs() - t)) + " ms, essai " + std::to_string(i + 1)); return true; } ms(15); } trace("devant : " + std::to_string(p) + " refusé, essai " + std::to_string(i + 1) + (k ? "" : " (appel refusé)") + ", devant " + std::to_string(frontPid()) + "/" + std::to_string(frontWs())); } return false; }
  // t : l'app visée ; 0 : n'importe quelle app qui passerait devant (après un lancement)
  static void watch(pid_t home, pid_t t, int dur) {
    double t0 = nowMs(); uint32_t clicks = CGEventSourceCounterForEventType(kCGEventSourceStateHIDSystemState, kCGEventLeftMouseDown); trace("garde : " + std::to_string(home) + " reste devant, " + std::to_string(dur) + " ms");
    std::thread([home, t, t0, dur, clicks] { Pool p; double own = 0; int tries = 0;
      while (nowMs() - t0 < dur) { ms(tries > 3 ? 250 : 40); if (g_flash) continue; pid_t f = frontPid(); bool out = f && f != home && (!t || f == t);
        if ((CGEventSourceFlagsState(kCGEventSourceStateHIDSystemState) & kCGEventFlagMaskCommand) || CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, 36) || CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, 76)) own = nowMs();   // Cmd+Tab, ou Entrée dans Spotlight
        if (CGEventSourceCounterForEventType(kCGEventSourceStateHIDSystemState, kCGEventLeftMouseDown) != clicks) { trace("garde : tu as cliqué"); return; } if (nowMs() - own < 700) { if (out) { trace("garde : tu as changé d'app"); return; } continue; }
        if (out) { tries++; bool k = bring(home); trace("garde : " + std::to_string(f) + " était devant, place rendue : " + (k ? "oui" : "non")); emit({{"event", "focus"}, {"restored", k}}); } } }).detach();
  }
  void check(pid_t t) { if (!before || before == t) return; if (frontPid() == t) { stolen = true; back = bring(before); } watch(before, t, 2500); }
  void put(json& o) const { o["focusKept"] = !stolen || back; }
};

// ---------- éléments ----------
struct El { CF<AXUIElementRef> el; pid_t pid = 0; uint32_t win = 0; Str role, sub, name, value, aid; double x = 0, y = 0, w = 0, h = 0; bool enabled = true, focus = false, sel = false, hasExp = false, exp = false, pwd = false, item = false; };
static std::map<int, El> g_refs; static int g_next = 1;
static const std::map<Str, std::pair<const char*, bool>>& roles() {
  static const std::map<Str, std::pair<const char*, bool>> m = {{"AXButton", {"button", true}}, {"AXTextField", {"edit", true}}, {"AXTextArea", {"edit", true}}, {"AXComboBox", {"combobox", true}}, {"AXPopUpButton", {"combobox", true}}, {"AXCheckBox", {"checkbox", true}}, {"AXRadioButton", {"radio", true}}, {"AXLink", {"link", true}}, {"AXMenuItem", {"menuitem", true}}, {"AXMenuButton", {"button", true}}, {"AXMenuBarItem", {"menuitem", true}}, {"AXRow", {"listitem", true}}, {"AXCell", {"cell", true}}, {"AXSlider", {"slider", true}}, {"AXIncrementor", {"spinner", true}}, {"AXDisclosureTriangle", {"button", true}}, {"AXStaticText", {"text", false}}, {"AXImage", {"image", false}}, {"AXGroup", {"group", false}}, {"AXWebArea", {"document", false}}, {"AXHeading", {"text", false}}, {"AXList", {"list", false}}, {"AXTable", {"table", false}}, {"AXOutline", {"tree", false}}, {"AXTabGroup", {"tabs", false}}, {"AXWindow", {"window", false}}, {"AXSheet", {"window", false}}};
  return m;
}
static Str roleName(const El& e) { if (e.item) return "listitem"; if (e.sub == "AXTabButton") return "tab"; if (e.sub == "AXSwitch") return "checkbox"; if (e.sub == "AXOutlineRow") return "treeitem"; auto i = roles().find(e.role); return i == roles().end() ? "other" : i->second.first; }
static bool act(const El& e) { if (e.item) return true; auto i = roles().find(e.role); return i != roles().end() && i->second.second; }
static bool edit(const El& e) { return e.role == "AXTextField" || e.role == "AXTextArea" || e.role == "AXComboBox"; }
static El readEl(AXUIElementRef r, std::vector<CF<AXUIElementRef>>* kids) {
  static const char* K[] = {"AXRole", "AXSubrole", "AXTitle", "AXDescription", "AXValue", "AXIdentifier", "AXEnabled", "AXFocused", "AXPosition", "AXSize", "AXSelected", "AXExpanded", "AXPlaceholderValue", "AXHelp", "AXChildren"};
  static CFArrayRef keys = [] { CFMutableArrayRef m = CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks); for (auto k : K) CFArrayAppendValue(m, (CFStringRef)cs(k)); return (CFArrayRef)m; }();
  El e; CFRetain(r); e.el = CF<AXUIElementRef>(r); CFArrayRef va = nullptr; if (AXUIElementCopyMultipleAttributeValues(r, keys, 0, &va) != kAXErrorSuccess || !va) return e; CF<CFArrayRef> hold(va);
  auto at = [&](int i) -> CFTypeRef { if (i >= CFArrayGetCount(va)) return nullptr; CFTypeRef v = CFArrayGetValueAtIndex(va, i); if (!v || CFGetTypeID(v) == CFNullGetTypeID()) return nullptr; if (CFGetTypeID(v) == AXValueGetTypeID() && AXValueGetType((AXValueRef)v) == kAXValueTypeAXError) return nullptr; return v; };
  e.role = u8(at(0)); e.sub = u8(at(1)); e.pwd = e.sub == "AXSecureTextField"; Str t = u8(at(2)), d = u8(at(3)); if (!e.pwd) e.value = clip(u8(at(4)), 20000); e.aid = u8(at(5));
  if (e.role == "AXHeading") e.value.clear(); e.name = !t.empty() ? t : d; if (e.name.empty()) e.name = u8(at(12)); if (e.name.empty() && e.role == "AXStaticText") e.name = e.value; if (e.name.empty()) e.name = u8(at(13));
  if (at(6)) e.enabled = u8(at(6)) == "1"; e.focus = u8(at(7)) == "1"; e.sel = u8(at(10)) == "1"; if (at(11)) { e.hasExp = true; e.exp = u8(at(11)) == "1"; }
  CGPoint p{0, 0}; CGSize s{0, 0}; if (at(8)) AXValueGetValue((AXValueRef)at(8), kAXValueTypeCGPoint, &p); if (at(9)) AXValueGetValue((AXValueRef)at(9), kAXValueTypeCGSize, &s); e.x = p.x; e.y = p.y; e.w = s.width; e.h = s.height;
  CFTypeRef c = at(14); if (kids && c && CFGetTypeID(c) == CFArrayGetTypeID()) for (CFIndex i = 0; i < CFArrayGetCount((CFArrayRef)c); i++) { AXUIElementRef k = (AXUIElementRef)CFArrayGetValueAtIndex((CFArrayRef)c, i); CFRetain(k); kids->push_back(CF<AXUIElementRef>(k)); }
  return e;
}
// Lignes, cellules et boutons sans nom : on leur donne le texte de leurs enfants
static void walk(AXUIElementRef r, const Win& w, std::vector<El>& out, double end, int depth, Str* bubble, bool list = false) {
  if (out.size() > 5000 || nowMs() > end || depth > 60) return; std::vector<CF<AXUIElementRef>> kids; El e = readEl(r, &kids); e.pid = w.pid; e.win = w.id; e.item = list && (e.role == "AXStaticText" || e.role == "AXGroup"); size_t at = out.size(); bool mine = depth > 0; if (mine) out.push_back(e);
  Str txt; for (auto& k : kids) { Str b; walk(k, w, out, end, depth + 1, &b, e.role == "AXList"); if (!b.empty() && txt.size() < 160) txt += (txt.empty() ? "" : " ") + b; }
  if (mine && e.name.empty() && act(e) && !edit(e)) out[at].name = clip(txt, 160);
  if (bubble) *bubble = e.role == "AXStaticText" ? e.name : (e.name.empty() ? txt : e.name);
}
static std::vector<El> collect(const Win& w, int budget = 5000) { std::vector<El> v; AXUIElementSetMessagingTimeout(w.el, 1.5f); walk(w.el, w, v, nowMs() + budget, 0, nullptr); return v; }
static std::vector<El> menubar(const Win& w) { std::vector<El> v; CF<CFTypeRef> m = attr(w.app, "AXMenuBar"); if (m) walk((AXUIElementRef)(CFTypeRef)m, w, v, nowMs() + 2500, 0, nullptr); v.erase(std::remove_if(v.begin(), v.end(), [](const El& e) { return e.role != "AXMenuItem" || e.name.empty(); }), v.end()); return v; }
static bool ready(const std::vector<El>& v) { int n = 0; for (auto& e : v) if (act(e)) n++; return n >= 6; }
static int addRef(const El& e) { std::lock_guard<std::mutex> l(g_refM); int id = g_next++; g_refs[id] = e; while (g_refs.size() > 9000) g_refs.erase(g_refs.begin()); return id; }
static Str one(Str s) { for (auto& c : s) if (c == '\n' || c == '\r') c = ' '; return s; }
static Str line(const El& e, int ref) {
  Str s = "e" + std::to_string(ref) + " " + roleName(e) + " \"" + one(clip(e.name.empty() ? e.aid : e.name, 110)) + "\""; Str r = roleName(e);
  if (e.pwd) s += " (mot de passe)"; else if (r == "checkbox" || r == "radio") s += e.value == "1" ? " [x]" : " [ ]"; else if (!e.value.empty() && e.value != e.name) s += " =\"" + one(clip(e.value, 90)) + "\"";
  if (e.exp) s += " (déplié)"; else if (e.hasExp && (e.sub == "AXOutlineRow" || e.role == "AXDisclosureTriangle" || e.role == "AXPopUpButton" || e.role == "AXMenuButton" || e.role == "AXComboBox")) s += " (replié)"; if (e.sel) s += " (sélectionné)"; if (!e.enabled) s += " (désactivé)"; if (e.focus) s += " (focus)"; return s;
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
static bool pick(const std::vector<El>& v, const Query& q, El& out) { std::vector<std::pair<int, int>> r; bool plain = q.text && q.name.empty(); double big = 1; if (plain) for (auto& e : v) if (score(e, q) > 0) big = std::max(big, e.w * e.h); for (int i = 0; i < (int)v.size(); i++) { int s = score(v[i], q); if (s > 0) r.push_back({-s - (plain ? (int)(15 * v[i].w * v[i].h / big) : 0), i}); } if ((int)r.size() < q.nth) return false; std::stable_sort(r.begin(), r.end(), [](auto& a, auto& b) { return a.first < b.first; }); out = v[r[q.nth - 1].second]; return true; }
static El resolve(const json& a, bool text) {
  needAx();
  if (has(a, "ref")) {
    Str r = str(a, "ref"); int id = atoi(!r.empty() && (r[0] | 32) == 'e' ? r.c_str() + 1 : r.c_str()); El e; { std::lock_guard<std::mutex> l(g_refM); auto i = g_refs.find(id); if (i == g_refs.end()) fail("Référence inconnue ou périmée : vise l'élément par son nom.", "stale_ref"); e = i->second; }
    if (!attr(e.el, "AXRole")) {                                       // l'app a redessiné son interface : même rôle, même nom, un seul candidat
      json q = {{"window", std::to_string(e.win)}}; Win w; std::vector<El> same; if (!e.name.empty() && target(q, w)) for (int i = 0; i < 5 && same.empty(); i++) { if (i) ms(60); for (auto& x : collect(w)) if (x.role == e.role && x.name == e.name) same.push_back(x); }
      if (same.size() != 1) fail("Cet élément n'existe plus : vise-le par son nom.", "stale_ref"); e = same[0]; std::lock_guard<std::mutex> l(g_refM); g_refs[id] = e;
    }
    CGPoint P{0, 0}; CGSize S{0, 0}; CF<CFTypeRef> pv = attr(e.el, "AXPosition"), sv = attr(e.el, "AXSize"); if (pv && AXValueGetValue((AXValueRef)(CFTypeRef)pv, kAXValueTypeCGPoint, &P)) { e.x = P.x; e.y = P.y; } if (sv && AXValueGetValue((AXValueRef)(CFTypeRef)sv, kAXValueTypeCGSize, &S)) { e.w = S.width; e.h = S.height; }
    g_last = e.win; return e;
  }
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
// Où se trouve chaque lettre sur CE clavier. Sur un AZERTY, la touche du « A » américain est un Q : Cmd+A deviendrait Cmd+Q et quitterait l'app.
static std::mutex g_layM; static std::map<UniChar, std::pair<CGKeyCode, CGEventFlags>> g_lay;
static void readLayout() {                                            // fil principal uniquement : macOS l'exige
  typedef void* (*Cur)(void); typedef CFTypeRef (*Prop)(void*, CFStringRef); typedef uint8_t (*Kbd)(void); typedef int32_t (*Tr)(const void*, uint16_t, uint16_t, uint32_t, uint32_t, uint32_t, uint32_t*, unsigned long, unsigned long*, UniChar*);
  static void* lib = dlopen("/System/Library/Frameworks/Carbon.framework/Carbon", RTLD_LAZY | RTLD_GLOBAL); (void)lib;
  static Cur cur = (Cur)dlsym(RTLD_DEFAULT, "TISCopyCurrentKeyboardLayoutInputSource"); static Prop prop = (Prop)dlsym(RTLD_DEFAULT, "TISGetInputSourceProperty"); static Kbd kbd = (Kbd)dlsym(RTLD_DEFAULT, "LMGetKbdType"); static Tr tr = (Tr)dlsym(RTLD_DEFAULT, "UCKeyTranslate"); static CFStringRef* k = (CFStringRef*)dlsym(RTLD_DEFAULT, "kTISPropertyUnicodeKeyLayoutData");
  if (!cur || !prop || !tr || !k) return; CF<CFTypeRef> src((CFTypeRef)cur()); if (!src) return; CFTypeRef d = prop((void*)(CFTypeRef)src, *k); if (!d) return; const void* kl = CFDataGetBytePtr((CFDataRef)d); std::map<UniChar, std::pair<CGKeyCode, CGEventFlags>> m; const CGEventFlags S = kCGEventFlagMaskShift, O = kCGEventFlagMaskAlternate; m[' '] = {49, 0};
  for (CGEventFlags f : {(CGEventFlags)0, S, O, S | O}) for (uint16_t c = 0; c < 51; c++) { uint32_t dead = 0; unsigned long n = 0; UniChar u[4]; if (!tr(kl, c, 0, (f & S ? 2 : 0) | (f & O ? 8 : 0), kbd ? kbd() : 0, 0, &dead, 4, &n, u) && !dead && n == 1 && u[0] > 32) m.insert({u[0], {c, f}}); }
  std::lock_guard<std::mutex> l(g_layM); g_lay.swap(m);
}
static Key parse(const Str& s) {
  static const std::map<Str, int> m = {{"enter", 36}, {"return", 36}, {"entree", 36}, {"tab", 48}, {"space", 49}, {"espace", 49}, {"backspace", 51}, {"delete", 117}, {"suppr", 117}, {"esc", 53}, {"escape", 53}, {"echap", 53}, {"left", 123}, {"gauche", 123}, {"right", 124}, {"droite", 124}, {"down", 125}, {"bas", 125}, {"up", 126}, {"haut", 126}, {"home", 115}, {"end", 119}, {"pageup", 116}, {"pagedown", 121}, {"f1", 122}, {"f2", 120}, {"f3", 99}, {"f4", 118}, {"f5", 96}, {"f6", 97}, {"f7", 98}, {"f8", 100}, {"f9", 101}, {"f10", 109}, {"f11", 103}, {"f12", 111}};
  static const std::map<char, int> c = {{'a', 0}, {'s', 1}, {'d', 2}, {'f', 3}, {'h', 4}, {'g', 5}, {'z', 6}, {'x', 7}, {'c', 8}, {'v', 9}, {'b', 11}, {'q', 12}, {'w', 13}, {'e', 14}, {'r', 15}, {'y', 16}, {'t', 17}, {'1', 18}, {'2', 19}, {'3', 20}, {'4', 21}, {'6', 22}, {'5', 23}, {'9', 25}, {'7', 26}, {'8', 28}, {'0', 29}, {'o', 31}, {'u', 32}, {'i', 34}, {'p', 35}, {'l', 37}, {'j', 38}, {'k', 40}, {',', 43}, {'n', 45}, {'m', 46}, {'.', 47}};
  Key k; Str n = norm(s), cur; std::vector<Str> p; for (char ch : n) { if (ch == '+' && !cur.empty()) { p.push_back(cur); cur.clear(); } else if (ch != ' ') cur += ch; } if (!cur.empty()) p.push_back(cur);
  for (auto& x : p) { if (x == "cmd" || x == "command" || x == "win" || x == "ctrl" || x == "control") k.f |= kCGEventFlagMaskCommand; else if (x == "ctl" || x == "maccontrol") k.f |= kCGEventFlagMaskControl; else if (x == "shift" || x == "maj") k.f |= kCGEventFlagMaskShift; else if (x == "alt" || x == "option") k.f |= kCGEventFlagMaskAlternate; else { auto i = m.find(x); if (i != m.end()) k.vk = (CGKeyCode)i->second; else if (x.size() == 1) { bool ok = false; { std::lock_guard<std::mutex> l(g_layM); auto z = g_lay.find((UniChar)(unsigned char)x[0]); if (z != g_lay.end()) { k.vk = z->second.first; if (!(k.f & kCGEventFlagMaskCommand)) k.f |= z->second.second; ok = true; } } if (!ok && c.count(x[0])) k.vk = (CGKeyCode)c.at(x[0]); } } }
  if (k.vk == 0xFFFF) fail("Touche inconnue : " + s, "bad_args"); return k;
}
struct Active {
  pid_t p; uint32_t w; bool on = false;
  Active(pid_t p_, uint32_t w_) : p(p_), w(w_) { if ((w & 0x40000000) || frontPid() == p) return; on = record(p, w, 0x0D, 1); trace(Str("active=") + (on ? "1" : "0") + " psn=" + (sky().psn ? "1" : "0") + " rec=" + (sky().rec ? "1" : "0") + " post=" + (sky().post ? "1" : "0")); if (!on) return; ms(35); record(p, w, 1, 0); record(p, w, 2, 0); ms(45); }
  ~Active() { if (on) record(p, w, 0x0D, 2); }
};
static void deliver(pid_t p, CGEventRef e) { if (!p) CGEventPost(kCGHIDEventTap, e); else if (sky().post) sky().post(p, e); else CGEventPostToPid(p, e); }   // p = 0 : vrai clavier, pendant une bascule éclair
static void press(pid_t p, const Key& k) { for (int d = 1; d >= 0; d--) { CF<CGEventRef> e = CGEventCreateKeyboardEvent(sky().src, k.vk, d); CGEventSetFlags(e, d ? k.f : k.f & ~(CGEventFlags)kCGEventFlagMaskCommand); deliver(p, e); ms(8); } }
// Un caractère par événement : regroupés, Chromium en perd quand l'app n'est pas devant
static void typeTo(pid_t p, const Str& t, const std::function<bool()>& go = nullptr) {
  CF<CFStringRef> s = cs(t); CFIndex n = CFStringGetLength(s); std::vector<UniChar> u((size_t)n); CFStringGetCharacters(s, CFRangeMake(0, n), u.data());
  for (CFIndex i = 0, c = 0; i < n; c++) {
    if (c % 32 == 31) { ms(12); if (go && !go()) fail("Interrompu : tu as repris la main.", "user_busy"); } if (g_cancel) fail("Annulé.", "cancelled");
    if (u[i] == '\r') { i++; continue; } if (u[i] == '\n' || u[i] == '\t') { Key k; k.vk = u[i] == '\n' ? 36 : 48; k.f = u[i] == '\n' ? kCGEventFlagMaskShift : 0; press(p, k); i++; continue; }   // Maj+Retour : jamais d'envoi accidentel
    CFIndex m = u[i] >= 0xD800 && u[i] < 0xDC00 && i + 1 < n ? 2 : 1; for (int d = 1; d >= 0; d--) { CF<CGEventRef> e = CGEventCreateKeyboardEvent(sky().src, 0, d); CGEventSetFlags(e, 0); CGEventKeyboardSetUnicodeString(e, (UniCharCount)m, &u[i]); deliver(p, e); } ms(3); i += m;
  }
}
// Vrai clavier : les touches de TON clavier quand le caractère y est, sinon il est adressé à l'app, qui est devant
static void typeReal(pid_t p, const Str& t, const std::function<bool()>& go) {
  CF<CFStringRef> s = cs(t); CFIndex n = CFStringGetLength(s); std::vector<UniChar> u((size_t)n); CFStringGetCharacters(s, CFRangeMake(0, n), u.data()); bool real = true;
  for (CFIndex i = 0; i < n;) {
    if (go && !go()) fail("Interrompu : tu as repris la main.", "user_busy"); if (g_cancel) fail("Annulé.", "cancelled"); if (u[i] == '\r') { i++; continue; }
    Key k; if (u[i] == '\n') { k.vk = 36; k.f = kCGEventFlagMaskShift; } else if (u[i] == '\t') k.vk = 48; else { std::lock_guard<std::mutex> l(g_layM); auto z = g_lay.find(u[i]); if (z != g_lay.end()) { k.vk = z->second.first; k.f = z->second.second; } }
    bool have = k.vk != 0xFFFF; if (have != real) { ms(40); real = have; }   // les deux chemins n'ont pas la même vitesse : on garde l'ordre
    if (have) { press(0, k); i++; continue; }
    CFIndex m = u[i] >= 0xD800 && u[i] < 0xDC00 && i + 1 < n ? 2 : 1; for (int d = 1; d >= 0; d--) { CF<CGEventRef> e = CGEventCreateKeyboardEvent(sky().src, 0, d); CGEventSetFlags(e, 0); CGEventKeyboardSetUnicodeString(e, (UniCharCount)m, &u[i]); deliver(p, e); } ms(5); i += m;
  }
}
static void clickPid(pid_t p, uint32_t win, CGPoint at, bool right, int n) {
  for (int i = 1; i <= n; i++) for (int d = 0; d < 2; d++) { CF<CGEventRef> e = CGEventCreateMouseEvent(nullptr, right ? (d ? kCGEventRightMouseUp : kCGEventRightMouseDown) : (d ? kCGEventLeftMouseUp : kCGEventLeftMouseDown), at, right ? kCGMouseButtonRight : kCGMouseButtonLeft); CGEventSetIntegerValueField(e, kCGMouseEventClickState, i); CGEventSetIntegerValueField(e, (CGEventField)91, win); CGEventSetIntegerValueField(e, (CGEventField)92, win); CGEventPostToPid(p, e); ms(15); }
}

// ---------- actions ----------
// ---------- champs de texte ----------
// Même règle que sous Windows : lire, remplacer en une fois, relire. Un texte présent deux fois n'est jamais « vérifié ».
static std::mutex g_writeM;
static Str tidy(const Str& s) {
  Str o; for (size_t i = 0; i < s.size(); i++) { unsigned char c = s[i], d = i + 1 < s.size() ? s[i + 1] : 0, e = i + 2 < s.size() ? s[i + 2] : 0; if (c == 0xE2 && d == 0x80 && (e == 0x8B || e == 0x8C)) { i += 2; continue; } if (c == 0xEF && d == 0xBB && e == 0xBF) { i += 2; continue; } if (c == 0xC2 && d == 0xA0) { o += ' '; i++; continue; } o += (char)c; }
  while (!o.empty() && (o.back() == '\n' || o.back() == '\r' || o.back() == ' ')) o.pop_back(); return o;
}
static bool hasKids(const El& e) { CF<CFTypeRef> c = attr(e.el, "AXChildren"); return c && CFGetTypeID(c) == CFArrayGetTypeID() && CFArrayGetCount((CFArrayRef)(CFTypeRef)c) > 0; }
// Contenu réel. Le texte d'invite (« Taper un message ») compte comme vide.
static Str content(const El& e) {
  Str v = tidy(u8(attr(e.el, "AXValue"))); if (v.empty()) { Win w; std::vector<El> k; walk(e.el, w, k, nowMs() + 600, 0, nullptr); Str a; for (auto& x : k) if (x.role == "AXStaticText" && !x.name.empty()) a += (a.empty() ? "" : "\n") + x.name; v = tidy(a); }
  if (!v.empty() && (norm(v) == norm(e.name) || norm(v) == norm(u8(attr(e.el, "AXPlaceholderValue"))))) v.clear(); return v;
}
static bool web(const El& e) { return attr(e.el, "ChromeAXNodeId") || attr(e.el, "AXDOMClassList") || attr(e.el, "AXDOMIdentifier"); }
static bool strict(const Str& a, const Str& b) { auto k = [](const Str& s) { Str o; for (char c : tidy(s)) if ((unsigned char)c > ' ') o += c; return o; }; return k(a) == k(b); }
enum { NON = 0, OUI = 1, DEUX = 2, MELANGE = 3 };
static size_t countOf(const Str& h, const Str& n) { size_t c = 0, i = 0; while (!n.empty() && (i = h.find(n, i)) != Str::npos) { c++; i += n.size(); } return c; }
static int compare(const Str& got, const Str& want) {
  Str g = bare(got), w = bare(want); if (w.empty()) { auto sq = [](const Str& s) { Str o; for (char c : norm(s)) if (c != ' ') o += c; return o; }; g = sq(got); w = sq(want); if (w.empty()) return g.empty() ? OUI : NON; }
  if (g == w) return OUI; size_t n = countOf(g, w); if (n > 1) return DEUX; if (n == 1) return MELANGE; size_t k = w.size() * 2 / 5;
  return w.size() > 24 && g.size() * 10 >= w.size() * 9 && g.size() * 10 <= w.size() * 11 && countOf(g, w.substr(0, k)) == 1 && countOf(g, w.substr(w.size() - k)) == 1 ? OUI : NON;
}
static int settle(const El& e, const Str& want, int quiet, int max, Str& got) {
  double t0 = nowMs(), moved = t0; bool first = true, sure = false; Str prev;
  for (int i = 0;; i++) { got = content(e); int c = compare(got, want); if (c == OUI) { if (sure) return c; sure = true; ms(60); continue; } sure = false; if (first || got != prev) { if (!first) moved = nowMs(); prev = got; first = false; } if (nowMs() - moved > quiet || nowMs() - t0 > max || g_cancel) return c; ms(i < 6 ? 15 : 40); }
}
static bool perform(AXUIElementRef e, const char* k);
static bool settable(const El& e, const char* k) { Boolean st = false; return AXUIElementIsAttributeSettable(e.el, cs(k), &st) == kAXErrorSuccess && st; }
static CFIndex length16(const Str& s) { return CFStringGetLength(cs(s)); }
static bool range(const El& e, CFIndex at, CFIndex len) {
  CFRange r = CFRangeMake(at, len), g = CFRangeMake(-1, 0); CF<AXValueRef> v = AXValueCreate(kAXValueTypeCFRange, &r); if (!v || !setAttr(e.el, "AXSelectedTextRange", (AXValueRef)v)) return false;
  for (int i = 0; i < 6; i++) { CF<CFTypeRef> c = attr(e.el, "AXSelectedTextRange"); if (c && AXValueGetValue((AXValueRef)(CFTypeRef)c, kAXValueTypeCFRange, &g) && g.length >= len && (len || g.location >= at)) return true; ms(20); } return false;
}
static bool focused(const El& e) { return u8(attr(e.el, "AXFocused")) == "1"; }
static bool takeFocus(const El& e) { for (int i = 0; i < 3; i++) { if (focused(e)) { trace("curseur en place, essai " + std::to_string(i)); return true; } setAttr(e.el, "AXFocused", kCFBooleanTrue); for (int j = 0; j < 8; j++) { ms(20); if (focused(e)) { trace("curseur posé, essai " + std::to_string(i)); return true; } } } trace("curseur refusé"); return false; }
static Key shortcut(const char* s) { return parse(s); }
static void selectAll(const El& e, pid_t to, const Str& cur) { if (!cur.empty() && range(e, 0, length16(u8(attr(e.el, "AXValue"))))) return; press(to, shortcut("cmd+a")); ms(30); }
static bool clearField(const El& e, pid_t to) { for (int i = 0; i < 2; i++) { Str c = content(e); if (c.empty()) return true; if (!focused(e) && !takeFocus(e)) return false; selectAll(e, to, c); Key k; k.vk = 51; press(to, k); for (double end = nowMs() + 700; nowMs() < end; ms(25)) if (content(e).empty()) return true; } return content(e).empty(); }
// Fenêtre réduite ou app masquée : ressortie le temps d'écrire, puis remise comme elle était
struct Shown {
  Win w; bool min = false, hid = false; static bool on(AXUIElementRef e, const char* k) { return u8(attr(e, k)) == "1"; }
  explicit Shown(const Win& x) : w(x) { hid = on(w.app, "AXHidden"); min = on(w.el, "AXMinimized"); if (!hid && !min) return; if (hid) setAttr(w.app, "AXHidden", kCFBooleanFalse); if (min) setAttr(w.el, "AXMinimized", kCFBooleanFalse); for (int i = 0; i < 50 && (on(w.app, "AXHidden") || on(w.el, "AXMinimized")); i++) ms(30); ms(350); trace(Str("ressortie : réduite=") + (min ? "1" : "0") + " masquée=" + (hid ? "1" : "0")); }
  ~Shown() { if (min) setAttr(w.el, "AXMinimized", kCFBooleanTrue); if (hid) setAttr(w.app, "AXHidden", kCFBooleanTrue); }
};
// Bascule éclair : l'app passe devant quelques dizaines de ms, quand tu ne tapes pas, puis te rend la place
static double since(CGEventType t) { return CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateHIDSystemState, t) * 1000; }
static bool keyReady(pid_t p, AXUIElementRef win) { CF<AXUIElementRef> a = AXUIElementCreateApplication(p); for (int i = 0; i < 40; i++) { CF<CFTypeRef> f = attr(a, "AXFocusedWindow"); if (u8(attr(a, "AXFrontmost")) == "1" && f && (!win || CFEqual(f, win) || i > 20)) return true; ms(15); } return false; }
static json flash(pid_t p, AXUIElementRef win, const std::function<void()>& work, pid_t home = 0) {
  double t0 = nowMs(); while (std::min({since(kCGEventKeyDown), since(kCGEventLeftMouseDown), since(kCGEventRightMouseDown)}) < (nowMs() - t0 < 5000 ? 600 : 320)) { if (g_cancel) fail("Annulé.", "cancelled"); if (nowMs() - t0 > 12000) fail("Tu tapes en ce moment : je n'ai pas pris le clavier.", "user_busy"); ms(15); }
  double waited = nowMs() - t0, t1 = nowMs(); pid_t prev = frontPid(); if (prev == p && home) prev = home; bool there = frontPid() == p; uint32_t mine = prev && prev != p ? Guard::key(prev) : 0; g_flash = true; struct R { ~R() { g_flash = false; } } r_; if (win) perform(win, "AXRaise");
  if (!there) { if (!Guard::bring(p, win ? winId(win) & 0x40000000 ? 0 : winId(win) : 0)) { if (prev && prev != p) Guard::watch(prev, p, 3000); fail("macOS a refusé la bascule éclair.", "denied"); } keyReady(p, win); ms(60); }
  Str err, code; try { work(); } catch (Fail& f) { err = f.msg; code = f.code; } bool back = prev == p || !prev || Guard::bring(prev, mine); trace(Str("rendu=") + (back ? "1" : "0")); if (!err.empty()) fail(err, code);
  return {{"ms", (int)(nowMs() - t1)}, {"waitedMs", (int)waited}, {"handedBack", back}};
}
struct Last { El e; double at; bool used; }; static std::map<uint32_t, Last> g_field; static std::mutex g_fieldM;
static void setField(uint32_t w, const El* e) { std::lock_guard<std::mutex> l(g_fieldM); if (e) g_field[w] = {*e, nowMs(), false}; else g_field.erase(w); }
static bool lastField(uint32_t w, El& e, bool* fresh = nullptr) { std::lock_guard<std::mutex> l(g_fieldM); auto i = g_field.find(w); if (i == g_field.end() || nowMs() - i->second.at > 90000) return false; e = i->second.e; if (fresh) *fresh = !i->second.used; i->second.used = true; return (bool)attr(e.el, "AXRole"); }
static bool isDoc(const El& e) { static const std::set<Str> d = {"com.apple.textedit", "com.apple.notes", "com.apple.iwork.pages", "com.microsoft.word"}; std::lock_guard<std::mutex> l(g_winM); auto i = g_wins.find(e.win); return i != g_wins.end() && e.role == "AXTextArea" && (d.count(norm(i->second.bundle)) || !u8(attr(i->second.el, "AXDocument")).empty()); }
// Presse-papiers prêté : le tien est mis de côté puis rendu, sauf si tu as copié autre chose entre-temps
struct Clip {
  id pb = msg(cls("NSPasteboard"), "generalPasteboard"), keep = msg(msg(cls("NSMutableArray"), "alloc"), "init"); long mine = -1;
  Clip() { if (msg<BOOL>(pb, "respondsToSelector:", sel_registerName("accessBehavior"))) { long b = msg<long>(pb, "accessBehavior"); if (b == 1 || b == 3) return; }   // macOS demanderait un accord pour lire ta copie : on s'en passe
    id items = msg(pb, "pasteboardItems"); for (unsigned long i = 0, n = items ? msg<unsigned long>(items, "count") : 0; i < n; i++) { id it = msg(items, "objectAtIndex:", i), cp = msg(msg(msg(cls("NSPasteboardItem"), "alloc"), "init"), "autorelease"), ty = msg(it, "types"); for (unsigned long j = 0, m = msg<unsigned long>(ty, "count"); j < m; j++) { id t = msg(ty, "objectAtIndex:", j), d = msg(it, "dataForType:", t); if (d) msg<BOOL>(cp, "setData:forType:", d, t); } msg<void>(keep, "addObject:", cp); } }
  void put(id objects) { msg<long>(pb, "clearContents"); msg<BOOL>(pb, "writeObjects:", objects); mine = msg<long>(pb, "changeCount"); }
  // Les gestionnaires de presse-papiers sont priés d'ignorer ce passage
  void text(const Str& s) { id it = msg(msg(msg(cls("NSPasteboardItem"), "alloc"), "init"), "autorelease"), a = msg(cls("NSMutableArray"), "array"); msg<BOOL>(it, "setString:forType:", (id)(CFStringRef)cs(s), (id)(CFStringRef)cs("public.utf8-plain-text")); for (const char* t : {"org.nspasteboard.TransientType", "org.nspasteboard.ConcealedType"}) msg<BOOL>(it, "setString:forType:", (id)(CFStringRef)cs(""), (id)(CFStringRef)cs(t)); msg<void>(a, "addObject:", it); put(a); }
  ~Clip() { if (mine >= 0 && msg<long>(pb, "changeCount") == mine) { msg<long>(pb, "clearContents"); if (msg<unsigned long>(keep, "count")) msg<BOOL>(pb, "writeObjects:", keep); } msg<void>(keep, "release"); }
};
static bool perform(AXUIElementRef e, const char* k) { AXError r = AXUIElementPerformAction(e, cs(k)); return r == kAXErrorSuccess || r == kAXErrorCannotComplete; }   // CannotComplete : l'action ouvre une boîte modale
static bool can(AXUIElementRef e, const char* k) { CFArrayRef a = nullptr; if (AXUIElementCopyActionNames(e, &a) != kAXErrorSuccess || !a) return false; CF<CFArrayRef> h(a); for (CFIndex i = 0; i < CFArrayGetCount(a); i++) if (u8(CFArrayGetValueAtIndex(a, i)) == k) return true; return false; }
static json opClick(const json& a) {
  El e = resolve(a, false); mine(e.win); if (!e.enabled) fail("Élément désactivé : " + e.name, "disabled"); bool right = str(a, "button") == "right", dbl = flag(a, "double"); Guard g; Str how; AXUIElementSetMessagingTimeout(e.el, 1.2f);
  if (right) { if (can(e.el, "AXShowMenu") && perform(e.el, "AXShowMenu")) how = "menu"; }
  else if (dbl) { if (can(e.el, "AXOpen") && perform(e.el, "AXOpen")) how = "open"; }
  else {
    if (can(e.el, "AXPress") && perform(e.el, "AXPress")) how = "press"; else if (can(e.el, "AXPick") && perform(e.el, "AXPick")) how = "pick"; else if (can(e.el, "AXConfirm") && !edit(e) && perform(e.el, "AXConfirm")) how = "confirm";
    else if (e.role == "AXRow" && setAttr(e.el, "AXSelected", kCFBooleanTrue)) how = "select"; else if (edit(e) && setAttr(e.el, "AXFocused", kCFBooleanTrue)) how = "focus";
    CF<CFTypeRef> up = attr(e.el, "AXParent"); for (int i = 0; how.empty() && up && i < 3; i++) { AXUIElementRef u = (AXUIElementRef)(CFTypeRef)up; Str r = u8(attr(u, "AXRole")); if (r == "AXWindow" || r == "AXWebArea" || r == "AXScrollArea") break; if (can(u, "AXPress") && perform(u, "AXPress")) how = "parent-press"; else if (r == "AXRow" && setAttr(u, "AXSelected", kCFBooleanTrue)) how = "select"; up = attr(u, "AXParent"); }
  }
  if (how.empty()) { if (e.w < 1) fail("Élément sans position ni action : " + e.name, "no_action"); if (can(e.el, "AXScrollToVisible")) perform(e.el, "AXScrollToVisible"); clickPid(e.pid, e.win, CGPointMake(e.x + e.w / 2, e.y + e.h / 2), right, dbl ? 2 : 1); how = "event"; }
  ms(20); g.check(e.pid); setField(e.win, nullptr); json o = {{"how", how}, {"element", elJson(e)}}; g.put(o); return o;
}
static json opSet(const json& a) {
  std::lock_guard<std::mutex> one(g_writeM); El e = resolve(a, true); mine(e.win); if (e.pwd && !flag(a, "allowPassword")) fail("Champ mot de passe : c'est à toi de le remplir.", "password");
  Str text; for (char c : str(a, "text")) if (c != '\r') text += c; bool append = flag(a, "append"), front = flag(a, "flash"), keys = front || flag(a, "keys"), allow = flag(a, "allowFlash", true), kept = false, blind = false; Guard g; json fl; const char* how = nullptr;
  Str cur = e.pwd ? "" : content(e), got = cur; int st = NON;
  if (!has(a, "append") && !flag(a, "replace") && !cur.empty() && !text.empty() && compare(cur, text) == NON && isDoc(e)) { append = kept = true; text = "\n" + text; }   // document déjà rempli : on ajoute, on n'efface pas
  Str want = append && !cur.empty() ? cur + text : text; bool rich = (hasKids(e) && !isDoc(e)) || (e.role == "AXTextArea" && web(e)); trace(Str("écrire : riche=") + (rich ? "1" : "0") + " lu=" + clip(cur, 80));
  if (!append && !text.empty() && strict(cur, want)) { how = "already"; st = OUI; }
  if (!how && !keys && !rich && !e.pwd && settable(e, "AXSelectedText") && (append || isDoc(e))) { CFIndex n = length16(u8(attr(e.el, "AXValue"))); if ((append ? range(e, n, 0) : range(e, 0, n)) && setAttr(e.el, "AXSelectedText", (CFStringRef)cs(text)) && (st = settle(e, want, 300, 1500, got)) == OUI) how = "insert"; }   // garde la mise en forme et l'annulation
  if (!how && !keys && !rich && content(e) == cur && settable(e, "AXValue") && setAttr(e.el, "AXValue", (CFStringRef)cs(want))) { if (e.pwd) { how = "value"; blind = true; } else if ((st = settle(e, want, 350, 1500, got)) == OUI) how = "value"; }
  if (!how) {
    struct Way { const char* how; bool front, paste; }; std::vector<Way> ways; bool block = text.find('\n') != Str::npos || text.size() > 160;   // plusieurs lignes ou long : collé, donc instantané et sans liste automatique
    for (int f = front ? 1 : 0; f <= (allow || front ? 1 : 0); f++) for (int k = 0; k < 2; k++) { bool y = (k == 0) == block; ways.push_back({f ? (y ? "flash-paste" : "flash") : (y ? "ghost-paste" : "ghost"), f == 1, y}); }
    Win own; AXUIElementRef win = nullptr; { std::lock_guard<std::mutex> l(g_winM); auto i = g_wins.find(e.win); if (i != g_wins.end()) { own = i->second; win = own.el; } } Shown out(own); int tries = 0; Str err, code;
    for (auto& y : ways) {
      for (int round = 0; round < 2 && !how; round++) {
        Str was = e.pwd ? "" : content(e); if (tries && compare(was, want) == OUI) { how = y.how; st = OUI; got = was; break; }   // arrivé entre-temps : surtout ne pas réécrire
        bool whole = !append || tries || was != cur; Str put = whole ? want : text; bool typed = false;
        auto work = [&](pid_t to, bool real) {
          bool f = takeFocus(e); if (!f && real) f = true; if (!f) fail("Le curseur ne va pas dans ce champ.", "no_focus"); if (put.empty()) { clearField(e, to); return; }
          if (whole) { if (!was.empty()) clearField(e, to); if (!content(e).empty()) selectAll(e, to, content(e)); } else { if (!range(e, length16(u8(attr(e.el, "AXValue"))), 0)) press(to, shortcut("cmd+down")); }
          tries++; typed = true; if (y.paste) { Clip c; c.text(put); press(to, shortcut("cmd+v")); if (!e.pwd) settle(e, want, 1200, 6000, got); else ms(400); } else typeTo(to, put, real ? std::function<bool()>([&] { return frontPid() == e.pid; }) : nullptr);
        };
        try { if (y.front) { json f = flash(e.pid, win, [&] { work(e.pid, true); if (typed && !y.paste && !e.pwd) { Str z; settle(e, want, 400, 2500, z); } ms(40); }, g.before); if (fl.is_null()) fl = f; else fl["ms"] = fl["ms"].get<int>() + f["ms"].get<int>(); } else { Active on(e.pid, e.win); work(e.pid, false); if (typed && !e.pwd) settle(e, want, 900, 5000 + 25 * (int)put.size(), got); } } catch (Fail& f) { err = f.msg; code = f.code; if (g_cancel) throw; break; }
        g.check(e.pid); if (e.pwd) { how = y.how; blind = true; break; } st = settle(e, want, 900, 4000 + 25 * (int)put.size(), got); trace(Str(y.how) + " -> " + std::to_string(st) + " lu=" + clip(got, 80) + (err.empty() ? "" : " err=" + err)); if (st == OUI) { how = y.how; break; }
        if (got.empty() && was.empty() && !put.empty() && y.front) { how = y.how; blind = true; break; } if (got == was) break;
      }
      if (how) break;
    }
    if (!how) { got = content(e); Str in = got.empty() ? " Le champ est vide." : " Le champ contient : « " + clip(got, 200) + " »."; if (code == "user_busy" || code == "denied") fail(err + in, code); if (!allow && got == cur) fail("Ce champ refuse l'écriture en arrière-plan, et la bascule éclair est désactivée dans Toby Bridge.", "needs_flash"); fail("Je n'ai pas réussi à écrire ce texte proprement." + in, "unverified"); }
  }
  g.check(e.pid); setField(e.win, &e); json o = {{"how", how}, {"element", elJson(e)}, {"verified", st == OUI}}; if (!e.pwd) o["field"] = clip(got, 300); if (kept) o["note"] = "Le document contenait déjà du texte : ajouté à la fin. replace:true pour tout remplacer."; if (blind && !e.pwd) o["note"] = "Texte envoyé, mais ce champ ne se laisse pas relire : vérifie avec screenshot avant d'aller plus loin."; if (!fl.is_null()) o["flash"] = fl; g.put(o); return o;
}
static json place(const Win& w) { El e; e.name = w.title; e.role = "AXWindow"; CGPoint p{0, 0}; CGSize s{0, 0}; CF<CFTypeRef> P = attr(w.el, "AXPosition"), S = attr(w.el, "AXSize"); if (P) AXValueGetValue((AXValueRef)(CFTypeRef)P, kAXValueTypeCGPoint, &p); if (S) AXValueGetValue((AXValueRef)(CFTypeRef)S, kAXValueTypeCGSize, &s); e.x = p.x; e.y = p.y; e.w = s.width; e.h = s.height; return elJson(e); }
static json opKey(const json& a) {
  std::lock_guard<std::mutex> one(g_writeM); Key k = parse(has(a, "keys") ? str(a, "keys") : str(a, "key")); El f; bool in = false, aim = true; Win w; if (has(a, "ref") || has(a, "name")) { f = resolve(a, flag(a, "intoField")); in = true; json q = {{"window", std::to_string(f.win)}}; w = must(q); } else { w = must(a); in = lastField(w.id, f, &aim); } mine(w.id);
  if (k.vk == 48 || k.vk == 53 || (k.f & kCGEventFlagMaskAlternate)) setField(w.id, nullptr);   // Tab, Échap, Option : la suite ira là où est le curseur
  Guard g; Shown out(w); int n = std::min(50, std::max(1, (int)num(a, "times", 1))); json o; bool front = flag(a, "flash");
  if (front && flag(a, "allowFlash", true)) { o["flash"] = flash(w.pid, w.el, [&] { if (in && aim) takeFocus(f); for (int i = 0; i < n; i++) press(0, k); }); o["how"] = "flash"; }
  else { Active on(w.pid, w.id); if (in && aim && !focused(f)) takeFocus(f); for (int i = 0; i < n; i++) press(w.pid, k); ms(30); o["how"] = "ghost"; }
  g.check(w.pid); o["element"] = in ? elJson(f) : place(w); g.put(o); return o;
}
static json opType(const json& a) { std::lock_guard<std::mutex> one(g_writeM); Win w = must(a); mine(w.id); Shown out(w); El f; bool in = lastField(w.id, f), came = false; json fl = flash(w.pid, w.el, [&] { if (in && !focused(f)) { takeFocus(f); range(f, length16(u8(attr(f.el, "AXValue"))), 0); } Str t = str(a, "text"), b0 = in ? bare(content(f)) : "", tail = bare(t); typeReal(w.pid, t, [&] { return frontPid() == w.pid; }); for (double end = nowMs() + 120 + 8.0 * t.size(), max = nowMs() + 2500; nowMs() < (in && !tail.empty() ? max : end); ms(25)) if (in && !tail.empty() && countOf(bare(content(f)), tail) > countOf(b0, tail)) { came = true; break; } ms(30); }); return {{"physical", true}, {"how", "flash"}, {"verified", came}, {"flash", fl}, {"window", w.id}, {"title", clip(w.title, 80)}}; }
// Mesure, pour les essais seulement : quel chemin de frappe arrive vraiment
static json opVariante(const json& a) {
  std::lock_guard<std::mutex> one(g_writeM); Win w = must(a); El f; bool in = lastField(w.id, f); if (!in) { json q = {{"window", std::to_string(w.id)}}; f = resolve(q, true); } Str via = str(a, "via"), t = str(a, "text"); pid_t home = frontPid();
  flash(w.pid, w.el, [&] { takeFocus(f); if (via == "touches") return typeReal(w.pid, t, nullptr); CF<CFStringRef> s = cs(t); CFIndex n = CFStringGetLength(s); std::vector<UniChar> u((size_t)n); CFStringGetCharacters(s, CFRangeMake(0, n), u.data());
    for (CFIndex i = 0; i < n; i++) { for (int d = 1; d >= 0; d--) { CF<CGEventRef> e = CGEventCreateKeyboardEvent(sky().src, 0, d); CGEventSetFlags(e, 0); CGEventKeyboardSetUnicodeString(e, 1, &u[i]); if (via == "pid") deliver(w.pid, e); else CGEventPost((CGEventTapLocation)(via == "session" ? 1 : via == "annote" ? 2 : 0), e); if (via == "hid-lent") ms(12); } ms(4); } ms(400); }, home); return json::object();
}
static json opItems(const json& a) {
  Win w = must(a); double t0 = nowMs(); auto v = collect(w); for (int i = 0; i < 10 && !ready(v) && nowMs() - t0 < 2500; i++) { ms(150); auto z = collect(w); if (z.size() > v.size()) v = z; else if (v.size() > 3) break; }
  CGPoint p{0, 0}; CGSize s{0, 0}; CF<CFTypeRef> P = attr(w.el, "AXPosition"), S = attr(w.el, "AXSize"); if (P) AXValueGetValue((AXValueRef)(CFTypeRef)P, kAXValueTypeCGPoint, &p); if (S) AXValueGetValue((AXValueRef)(CFTypeRef)S, kAXValueTypeCGSize, &s); json l = json::array(); size_t lim = (size_t)std::min(3000.0, num(a, "limit", 1500));
  for (auto& e : v) { if (l.size() >= lim) break; if (e.name.empty() && e.value.empty() && !act(e)) continue; json j = {{"role", roleName(e)}, {"name", clip(e.name.empty() ? e.aid : e.name, 1500)}, {"x", (int)e.x}, {"y", (int)e.y}, {"w", (int)e.w}, {"h", (int)e.h}}; if (act(e)) j["ref"] = "e" + std::to_string(addRef(e)); if (!e.pwd && !e.value.empty() && e.value != e.name) j["value"] = clip(e.value, 1500); if (e.w < 1 || e.x + e.w <= p.x || e.x >= p.x + s.width || e.y + e.h <= p.y || e.y >= p.y + s.height) j["off"] = true; if (!e.enabled) j["disabled"] = true; if (e.focus) j["focus"] = true; if (e.sel) j["selected"] = true; l.push_back(std::move(j)); }
  return {{"items", l}, {"window", {{"id", w.id}, {"title", w.title}, {"app", w.name}, {"x", (int)p.x}, {"y", (int)p.y}, {"w", (int)s.width}, {"h", (int)s.height}}}, {"readMs", (int)(nowMs() - t0)}};
}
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
  for (;;) { Win w; bool h = target(a, w); if (h) { if (q.name.empty() && q.role.empty()) return {{"window", w.id}, {"waitedMs", el()}}; auto v = collect(w); El e; bool f = pick(v, q, e); if (f && flag(a, "enabled") && !e.enabled) f = false; if (f && gone.empty()) return {{"element", elJson(e)}, {"ref", "e" + std::to_string(addRef(e))}, {"waitedMs", el()}}; if (!f && !gone.empty()) return {{"gone", true}, {"waitedMs", el()}}; } else if (!gone.empty()) return {{"gone", true}, {"waitedMs", el()}}; if (g_cancel) fail("Annulé.", "cancelled"); if (nowMs() > end) fail("Délai dépassé en attendant : " + (q.name.empty() ? str(a, "window") : q.name), "timeout"); ms(pause); pause = std::min(200, pause * 2); }
}
static json opRead(const json& a) {
  size_t max = (size_t)std::min(200000.0, num(a, "max", 20000)); Str s, title; if (has(a, "ref") || has(a, "name")) { El e = resolve(a, false); if (e.pwd) fail("Champ mot de passe.", "password"); if (edit(e)) { s = content(e); return {{"text", clip(s, max)}, {"empty", s.empty()}, {"focused", focused(e)}}; } s = u8(attr(e.el, "AXValue")); if (s.empty()) s = content(e); if (s.empty()) s = e.name; } else { Win w = must(a); title = w.title; Str last, doc; for (auto& e : collect(w)) { if (e.pwd) continue; if (e.role == "AXTextArea" && e.value.size() > doc.size()) doc = e.value; if (!e.name.empty() && e.name != last && (act(e) || roleName(e) == "text")) { bool st = e.role == "AXCheckBox" || e.role == "AXRadioButton" || e.role == "AXButton"; s += e.name + (e.value.empty() || e.value == e.name || (st && e.value != "1") ? "" : st ? " [x]" : " : " + e.value) + "\n"; last = e.name; } else if (e.name.empty() && !e.value.empty() && edit(e)) s += e.value + "\n"; } if (doc.size() > 200) s = doc; }
  return {{"text", clip(s, max)}, {"truncated", s.size() > max}, {"title", clip(title, 160)}};
}
static json opWindow(const json& a) {
  Win w = must(a); mine(w.id); Str k = norm(str(a, "action")); Guard g; if (k == "minimize") setAttr(w.el, "AXMinimized", kCFBooleanTrue); else if (k == "restore" || k == "back") setAttr(w.el, "AXMinimized", kCFBooleanFalse); else if (k == "close") { CF<CFTypeRef> b = attr(w.el, "AXCloseButton"); if (!b || !perform((AXUIElementRef)(CFTypeRef)b, "AXPress")) { Active on(w.pid, w.id); press(w.pid, shortcut("cmd+w")); ms(400); if (attr(w.el, "AXRole")) fail("Fermeture refusée par l'app."); } } else if (k == "front") { perform(w.el, "AXRaise"); return {{"front", Guard::give(w.pid)}}; }
  else if (k == "move") { CGPoint p = CGPointMake(num(a, "x", 0), num(a, "y", 0)); CGSize s = CGSizeMake(num(a, "width", 1000), num(a, "height", 700)); CF<AXValueRef> P = AXValueCreate(kAXValueTypeCGPoint, &p), S = AXValueCreate(kAXValueTypeCGSize, &s); setAttr(w.el, "AXPosition", (AXValueRef)P); setAttr(w.el, "AXSize", (AXValueRef)S); } else fail("Action inconnue : minimize, restore, back, close, front, move.", "bad_args");
  ms(60); g.check(w.pid); json o = {{"action", k}}; g.put(o); return o;
}
static json opRect(const json& a) { Win w = must(a); CGPoint p{0, 0}; CGSize s{0, 0}; CF<CFTypeRef> P = attr(w.el, "AXPosition"), S = attr(w.el, "AXSize"); if (P) AXValueGetValue((AXValueRef)(CFTypeRef)P, kAXValueTypeCGPoint, &p); if (S) AXValueGetValue((AXValueRef)(CFTypeRef)S, kAXValueTypeCGSize, &s); return {{"window", w.id}, {"title", w.title}, {"x", p.x}, {"y", p.y}, {"width", s.width}, {"height", s.height}, {"minimized", w.min}}; }
static json opClickAt(const json& a) { Win w = must(a); mine(w.id); Guard g; CGPoint p = CGPointMake(num(a, "x", 0), num(a, "y", 0)); clickPid(w.pid, w.id, p, str(a, "button") == "right", flag(a, "double") ? 2 : 1); ms(20); g.check(w.pid); json o = {{"how", "event"}, {"element", {{"x", (int)p.x}, {"y", (int)p.y}, {"role", "point"}, {"name", clip(w.title, 80)}}}}; g.put(o); return o; }
// Joindre un fichier : collé à la fin du champ, puis retrouvé à l'écran avant de répondre
static json opPaste(const json& a) {
  std::lock_guard<std::mutex> one(g_writeM); El e = resolve(a, true); if (e.pwd) fail("Champ mot de passe.", "password"); std::vector<Str> fs; if (has(a, "files")) for (auto& f : a["files"]) fs.push_back(f.get<Str>()); if (fs.empty()) fail("Rien à coller.", "bad_args");
  id arr = msg(cls("NSMutableArray"), "array"); for (auto& f : fs) { struct stat st; if (stat(f.c_str(), &st)) fail("Fichier introuvable : " + f, "bad_args"); msg<void>(arr, "addObject:", msg(cls("NSURL"), "fileURLWithPath:", (id)(CFStringRef)cs(f))); }
  Win w; { std::lock_guard<std::mutex> l(g_winM); w = g_wins[e.win]; } auto shot = [&] { std::map<Str, int> m; for (auto& x : collect(w)) if (!x.name.empty()) m[x.name + "|" + x.role]++; return m; }; auto b0 = shot(); Str stem = norm(fs[0].substr(fs[0].find_last_of('/') + 1)); Guard g; json o, fl; const char* how = "ghost"; bool ok = false;
  // Neuf et proche du champ, ou portant le nom du fichier : un message reçu au même moment ne compte pas
  auto seen = [&](int t) { for (double end = nowMs() + t; nowMs() < end; ms(120)) { std::map<Str, int> n; for (auto& x : collect(w)) { if (x.name.empty() && x.role != "AXImage") continue; Str k = x.name + "|" + x.role; auto i = b0.find(k); if (++n[k] <= (i == b0.end() ? 0 : i->second)) continue; double cx = x.x + x.w / 2, cy = x.y + x.h / 2; if ((!stem.empty() && norm(x.name).find(stem) != Str::npos) || (cx > e.x - 60 && cx < e.x + e.w + 60 && cy > e.y - 200 && cy < e.y + e.h + 120)) return true; } } return false; };
  auto work = [&](pid_t to) { takeFocus(e); if (!range(e, length16(u8(attr(e.el, "AXValue"))), 0)) press(to, shortcut("cmd+down")); press(to, shortcut("cmd+v")); };
  Shown out(w); { Clip c; c.put(arr); if (!flag(a, "flash")) { Active on(e.pid, e.win); work(e.pid); ok = seen(6000); }
    if (!ok && flag(a, "allowFlash", true)) { fl = flash(e.pid, w.el, [&] { work(e.pid); ms(350); }, g.before); how = "flash"; ok = seen(6000); } }
  g.check(e.pid); setField(e.win, &e); o = {{"how", how}, {"attached", ok}, {"element", elJson(e)}}; if (!fl.is_null()) o["flash"] = fl; if (!ok) o["note"] = "Collé, mais rien de nouveau n'est visible près du champ : vérifie avec screenshot avant d'envoyer."; g.put(o); return o;
}
static json opMouse(const json& a) { CGPoint p; { CF<CGEventRef> e = CGEventCreate(nullptr); p = CGEventGetLocation(e); } if (has(a, "x")) { p = CGPointMake(num(a, "x", 0), num(a, "y", 0)); CGWarpMouseCursorPosition(p); } if (str(a, "action") == "click") { bool r = str(a, "button") == "right"; for (int d = 0; d < 2; d++) { CF<CGEventRef> e = CGEventCreateMouseEvent(nullptr, r ? (d ? kCGEventRightMouseUp : kCGEventRightMouseDown) : (d ? kCGEventLeftMouseUp : kCGEventLeftMouseDown), p, r ? kCGMouseButtonRight : kCGMouseButtonLeft); CGEventPost(kCGHIDEventTap, e); ms(20); } } return {{"x", (int)p.x}, {"y", (int)p.y}, {"physical", true}}; }

static json dispatch(const json& q) {
  Str op = q.value("op", "");
  if (op == "ping") return {{"engine", "4.0.0"}, {"trusted", (bool)AXIsProcessTrusted()}, {"screen", (bool)CGPreflightScreenCaptureAccess()}};
  if (op == "ask") { const void* k[] = {kAXTrustedCheckOptionPrompt}; const void* v[] = {kCFBooleanTrue}; CF<CFDictionaryRef> d = CFDictionaryCreate(nullptr, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks); bool t = AXIsProcessTrustedWithOptions(d); if (flag(q, "screen")) CGRequestScreenCaptureAccess(); return {{"trusted", t}}; }
  if (op == "windows" && has(q, "only")) {                               // une seule fenêtre, déjà connue : titre à jour, sans interroger les autres apps
    needAx(); uint32_t id = (uint32_t)num(q, "only", 0); Win w; bool k = false; { std::lock_guard<std::mutex> l(g_winM); auto i = g_wins.find(id); if (i != g_wins.end()) { w = i->second; k = true; } }
    if (k && attr(w.el, "AXRole")) { w.title = u8(attr(w.el, "AXTitle")); w.min = u8(attr(w.el, "AXMinimized")) == "1"; w.front = frontPid() == w.pid; { std::lock_guard<std::mutex> l(g_winM); g_wins[id] = w; } return {{"windows", json::array({winJson(w)})}}; }
  }
  if (op == "windows") { needAx(); json l = json::array(); for (auto& w : wins()) l.push_back(winJson(w)); return {{"windows", l}}; }
  if (op == "front") { pid_t p = frontPid(); id a = p ? msg(cls("NSRunningApplication"), "runningApplicationWithProcessIdentifier:", p) : nullptr; json o = {{"pid", p}, {"app", a ? u8((CFTypeRef)msg(a, "localizedName")) : ""}}; if (getenv("TOBY_TRACE")) o["ws"] = frontWs(); return o; }
  if (op == "guard") { pid_t h = (pid_t)num(q, "home", 0); if (h) Guard::watch(h, 0, (int)std::min(10000.0, num(q, "ms", 3000))); return json::object(); }   // après un lancement : ta fenêtre reste devant
  if (op == "snapshot") return opSnapshot(q); if (op == "items") return opItems(q); if (op == "click") return opClick(q); if (op == "set") return opSet(q); if (op == "key") return opKey(q); if (op == "scroll") return opScroll(q); if (op == "wait") return opWait(q); if (op == "read") return opRead(q); if (op == "window") return opWindow(q); if (op == "rect") return opRect(q); if (op == "clickAt") return opClickAt(q); if (op == "paste") return opPaste(q); if (op == "mouse" || op == "cursor") return opMouse(op == "cursor" ? json::object() : q);
  if (op == "type") return opType(q); if (op == "variante" && getenv("TOBY_TRACE")) return opVariante(q);
  fail("Opération inconnue : " + op, "bad_args");
}
int main(int argc, char** argv) {
  for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--own")) g_own.insert(atoi(argv[i + 1])); g_own.insert(getpid());
  dlopen("/System/Library/Frameworks/AppKit.framework/AppKit", RTLD_NOW);
  { Pool p; frontPid(); readLayout(); sky(); } emit({{"event", "ready"}, {"uia", true}, {"trusted", (bool)AXIsProcessTrusted()}});
  std::thread([] {
    Str buf; char ch[65536]; ssize_t n;
    while ((n = read(0, ch, sizeof ch)) > 0) { buf.append(ch, (size_t)n); size_t i; while ((i = buf.find('\n')) != Str::npos) { Str ln = buf.substr(0, i); buf.erase(0, i + 1); if (ln.size() < 2) continue; json q; try { q = json::parse(ln); } catch (...) { continue; } Str op = q.value("op", ""); if (op == "cancel") { g_cancel = true; continue; } if (op == "resume") { g_cancel = false; continue; }
      std::thread([q] { Pool pool; double t0 = nowMs(); json o; try { o = dispatch(q); o["ok"] = true; } catch (Fail& f) { o = {{"ok", false}, {"error", f.msg}, {"code", f.code}}; } catch (std::exception& e) { o = {{"ok", false}, {"error", e.what()}, {"code", "error"}}; } o["id"] = q.contains("id") ? q["id"] : json(nullptr); o["ms"] = std::round((nowMs() - t0) * 10) / 10; emit(o); }).detach(); } }
    _exit(0);
  }).detach();
  for (;;) { readLayout(); if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 3.0, false) == 1) ms(300); }   // NSWorkspace ne se met à jour que si la boucle principale tourne ; la disposition du clavier peut changer en route
}
