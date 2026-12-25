// MdNotes: small Notepad++ plugin for Markdown notes.
//  - side panel with .md files only, always rooted in one folder
//  - live Markdown (inc/live.h): markup is visible only on the caret line, pictures are shown in the text
//  - Ctrl+V with a picture: saves it to a subfolder and inserts a link
//  - autosave when idle for a few seconds or when Notepad++ loses focus
//  - Enter continues lists
#define UNICODE
#define _UNICODE
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <objidl.h>
#include <algorithm>
namespace Gdiplus { using std::min; using std::max; }
#include <gdiplus.h>
#include <map>
#include <set>
#include <memory>
#include <thread>
#include <regex>
#include <string>
#include <vector>
#include "PluginInterface.h"
#include "Docking.h"
#include "live.h"
#pragma comment(lib, "user32")
#pragma comment(lib, "gdi32")
#pragma comment(lib, "comctl32")
#pragma comment(lib, "shell32")
#pragma comment(lib, "shlwapi")
#pragma comment(lib, "uxtheme")
#pragma comment(lib, "gdiplus")
#pragma comment(lib, "ole32")
#pragma comment(lib, "advapi32")

using std::wstring; using std::string; using std::vector;

static const int CMD_PASTE = 42005; // IDM_EDIT_PASTE
enum { F_PANEL, F_ROOT, F_REFRESH, F_AUTOSAVE, F_LIVE, F_COUNT };
enum { T_IDLE = 1 };
enum { M_SYNC = WM_APP + 1, M_SAVE, M_LIST, M_STYLE, M_TOOLBAR, M_ACTIVE, M_DIAGRAM };

static HINSTANCE g_inst;
static NppData g_npp;
static FuncItem g_fn[F_COUNT];
static HWND g_msg, g_panel, g_tree;
static LiveLexer* g_lex[2];
static bool g_live = true;
static vector<wstring> g_imgDirs;
static int g_maxW = 700, g_maxH = 420;
static bool g_ready, g_panelOn, g_registered, g_autosave = true, g_wasMd[2], g_down;
static LRESULT g_wrap[2];
static wstring g_ini, g_root, g_imgDir = L"images";
static int g_idle = 5000, g_size = 12;
static wstring g_font = L"Segoe UI", g_mono = L"Consolas";
static HBRUSH g_brush;
static ULONG_PTR g_gdi;
static HIMAGELIST g_il;

struct Stamp { FILETIME t; };
static std::map<wstring, Stamp> g_known; // disk state our buffer text is based on

// ---------- helpers
static LRESULT npp(UINT m, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(g_npp._nppHandle, m, w, l); }
static int viewIdx() { int i = 0; npp(NPPM_GETCURRENTSCINTILLA, 0, (LPARAM)&i); return i == 1 ? 1 : 0; }
static HWND view(int i) { return i ? g_npp._scintillaSecondHandle : g_npp._scintillaMainHandle; }
static HWND sciH() { return view(viewIdx()); }
static LRESULT sci(HWND h, UINT m, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(h, m, w, l); }
static string utf8(const wstring& s) {
  int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), 0, 0, 0, 0);
  string r(n, 0); WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), &r[0], n, 0, 0); return r;
}
static wstring curPath() { vector<wchar_t> b(32768); npp(NPPM_GETFULLCURRENTPATH, b.size(), (LPARAM)b.data()); return b.data(); }
static bool isMd(const wstring& p) { auto e = PathFindExtensionW(p.c_str()); return !_wcsicmp(e, L".md") || !_wcsicmp(e, L".markdown"); }
static wstring key(wstring p) { CharLowerBuffW(&p[0], (DWORD)p.size()); return p; }
static bool mtime(const wstring& p, FILETIME& t) {
  WIN32_FILE_ATTRIBUTE_DATA a; if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &a)) return false; t = a.ftLastWriteTime; return true;
}
static wstring iniStr(const wchar_t* k, const wchar_t* d) { wchar_t b[2048]; GetPrivateProfileStringW(L"MdNotes", k, d, b, 2048, g_ini.c_str()); return b; }
static void iniSet(const wchar_t* k, const wstring& v) { WritePrivateProfileStringW(L"MdNotes", k, v.c_str(), g_ini.c_str()); }

// ---------- autosave
// Remember the disk timestamp only when the untouched buffer equals the file byte for byte, so autosave
// can never overwrite a change another program made.
static void syncStamp() {
  wstring p = curPath(); if (!isMd(p)) return;
  HWND h = sciH(); if (sci(h, SCI_GETMODIFY)) return;
  FILETIME t; if (!mtime(p, t)) return;
  auto it = g_known.find(key(p)); if (it != g_known.end() && !CompareFileTime(&it->second.t, &t)) return;
  HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING, 0, 0);
  if (f == INVALID_HANDLE_VALUE) return;
  LARGE_INTEGER sz; string d; DWORD got = 0; bool ok = GetFileSizeEx(f, &sz) && sz.QuadPart < 32 * 1024 * 1024;
  if (ok) { d.resize((size_t)sz.QuadPart); ok = d.empty() || (ReadFile(f, &d[0], (DWORD)d.size(), &got, 0) && got == d.size()); }
  CloseHandle(f); if (!ok) return;
  size_t off = d.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0, n = (size_t)sci(h, SCI_GETLENGTH);
  const char* b = (const char*)sci(h, SCI_GETCHARACTERPOINTER);
  if (n == d.size() - off && (!n || !memcmp(b, d.data() + off, n))) g_known[key(p)] = { t };
}
static std::map<wstring, wstring> g_dirty; // notes with unsaved edits, including those in background tabs
static void saveOthers() {
  if (!g_autosave) return; wstring cur = key(curPath()); auto all = g_dirty;
  for (auto& d : all) { if (d.first == cur) continue; g_dirty.erase(d.first); FILETIME t; auto it = g_known.find(d.first); if (it == g_known.end() || !mtime(d.second, t) || CompareFileTime(&it->second.t, &t)) continue; if (npp(NPPM_SAVEFILE, 0, (LPARAM)d.second.c_str()) && mtime(d.second, t)) g_known[d.first] = { t }; }
}
static void autosave() {
  KillTimer(g_msg, T_IDLE);
  if (!g_autosave || g_down) return;
  wstring p = curPath(); if (!isMd(p)) return;
  HWND h = sciH(); if (!sci(h, SCI_GETMODIFY) || sci(h, SCI_GETREADONLY)) return;
  FILETIME t; auto it = g_known.find(key(p));
  if (it == g_known.end() || !mtime(p, t) || CompareFileTime(&it->second.t, &t)) {
    npp(NPPM_SETSTATUSBAR, STATUSBAR_DOC_TYPE, (LPARAM)L"Автосохранение пропущено: файл изменён снаружи. Ctrl+S — сохранить вручную");
    return;
  }
  npp(NPPM_SAVECURRENTFILE);
}

// ---------- pictures in the text
enum Kind { K_IMAGE, K_TABLE, K_DIAGRAM, K_RULE };
struct Table;
struct Pic { LRESULT line; int row, w, h; wstring path; HWND wnd; Kind kind = K_IMAGE; LRESULT top = -1; std::shared_ptr<Table> table; };
struct Info { int w, h; };
static vector<Pic> g_pics[2]; static wstring g_picNote[2]; static int g_picW[2];
static std::map<string, wstring> g_found; static wstring g_foundDir;
static std::map<wstring, Info> g_info;
struct Bmp { HBITMAP b; DWORD used; }; static std::map<wstring, Bmp> g_bmp;
static wstring wide(const string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), 0, 0); wstring r(n, 0); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &r[0], n); return r; }
static bool imgInfo(const wstring& p, Info& i) {
  FILETIME t; if (!mtime(p, t)) return false; wstring k = key(p) + std::to_wstring(t.dwLowDateTime);
  auto it = g_info.find(k); if (it == g_info.end()) { Info x{ 0, 0 }; Gdiplus::Image im(p.c_str()); if (im.GetLastStatus() == Gdiplus::Ok) x = { (int)im.GetWidth(), (int)im.GetHeight() }; it = g_info.emplace(k, x).first; }
  i = it->second; return i.w > 0 && i.h > 0;
}
static wstring findImage(const string& target) {
  wstring note = curPath(), dir = note.substr(0, note.find_last_of(L'\\') + 1); if (dir != g_foundDir) { g_found.clear(); g_foundDir = dir; }
  auto it = g_found.find(target); if (it != g_found.end()) return it->second;
  wstring t = wide(target), r; std::replace(t.begin(), t.end(), L'/', L'\\'); Info i;
  auto tryp = [&](const wstring& p) { wchar_t f[4096]; if (r.empty() && GetFullPathNameW(p.c_str(), 4096, f, 0) && imgInfo(f, i)) r = f; };
  if (t.find(L":\\\\") == wstring::npos && t.compare(0, 2, L"\\\\") && t.find_first_of(L"*?\"<>|") == wstring::npos) {
    if (!PathIsRelativeW(t.c_str())) tryp(t); else { tryp(dir + t); for (auto& d : g_imgDirs) tryp((PathIsRelativeW(d.c_str()) ? dir + d : d) + L"\\" + t); tryp(g_root + L"\\" + t); }
  }
  return g_found[target] = r;
}
static bool lexHasImage(const string& t) { return !findImage(t).empty(); }
static HBITMAP scaled(const wstring& p, int w, int h) {
  wstring k = p + L"|" + std::to_wstring(w) + L"x" + std::to_wstring(h); auto it = g_bmp.find(k); if (it != g_bmp.end()) { it->second.used = GetTickCount(); return it->second.b; }
  while (g_bmp.size() >= 24) { auto o = std::min_element(g_bmp.begin(), g_bmp.end(), [](auto& a, auto& b) { return a.second.used < b.second.used; }); DeleteObject(o->second.b); g_bmp.erase(o); }
  Gdiplus::Bitmap src(p.c_str()), dst(w, h, PixelFormat32bppRGB); COLORREF bg = (COLORREF)SendMessageW(g_npp._scintillaMainHandle, SCI_STYLEGETBACK, STYLE_DEFAULT, 0);
  { Gdiplus::Graphics g(&dst); g.Clear(Gdiplus::Color(GetRValue(bg), GetGValue(bg), GetBValue(bg))); g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic); g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf); g.DrawImage(&src, 0, 0, w, h); }
  HBITMAP b = 0; dst.GetHBITMAP(Gdiplus::Color(0, 0, 0), &b); g_bmp[k] = { b, GetTickCount() }; return b;
}
static bool pngClsid(CLSID& id);
static string lineText(HWND h, LRESULT ln);
static bool skipDir(const wchar_t* n);
static bool isPic(const wstring& p);
static void replaceRange(HWND h, LRESULT a, LRESULT b, const string& s);

// ---------- tables
struct Word { int x, y, w, st, off; wstring t; };                      // off = byte offset in the source line
struct Cell { vector<Word> words; int h = 0; };
struct Table { vector<vector<Cell>> rows; vector<LRESULT> src; vector<int> col, y; int w = 0, h = 0, px = 16, lh = 24; };
struct Pal { COLORREF bg, text, muted, accent, code, border, head; };
static Pal pal() { bool d = npp(NPPM_ISDARKMODEENABLED) != 0; COLORREF bg = (COLORREF)sci(g_npp._scintillaMainHandle, SCI_STYLEGETBACK, S_TEXT);
  return d ? Pal{ bg, RGB(218, 218, 218), RGB(179, 179, 179), RGB(168, 130, 255), RGB(40, 40, 40), RGB(56, 56, 56), RGB(33, 33, 33) } : Pal{ bg, RGB(34, 34, 34), RGB(92, 92, 92), RGB(112, 72, 232), RGB(240, 240, 240), RGB(218, 218, 218), RGB(248, 248, 248) }; }
struct Fonts { // one set of GDI fonts per size
  int px = 0; std::map<int, HFONT> f;
  HFONT get(int st, int p) { if (p != px) { for (auto& x : f) DeleteObject(x.second); f.clear(); px = p; } int k = st == S_SMALL ? 6 : st == S_UND ? 7 : st == S_CODE ? 4 : st == S_STRONG || st == S_CALL ? 1 : st == S_EM || st == S_MATH ? 2 : st == S_BI ? 3 : st == S_STRIKE ? 5 : 0; auto& r = f[k];
    if (!r) r = CreateFontW(-(k == 4 ? p - 1 : k == 6 ? p * 3 / 4 : p), 0, 0, 0, k & 1 && k < 4 ? 600 : 400, k == 2 || k == 3, k == 7, k == 5, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, (k == 4 ? g_mono : g_font).c_str()); return r; }
};
static Fonts g_fonts; static std::map<string, std::shared_ptr<Table>> g_tables;
static int dpiY() { static int d = 0; if (!d) { HDC c = GetDC(0); d = GetDeviceCaps(c, LOGPIXELSY); ReleaseDC(0, c); } return d; }
struct Src { size_t a, b; };
static vector<Src> splitRow(const string& s) {
  vector<Src> v; size_t i = s.find_first_not_of(" \t"), n = s.find_last_not_of(" \t") + 1; if (i == string::npos) return v; if (s[i] == '|') ++i; size_t a = i; bool code = false;
  for (; i <= n; ++i) { if (i < n && s[i] == '\\') { ++i; continue; } if (i < n && s[i] == '`') { code = !code && s.find('`', i + 1) != string::npos; continue; } if (i == n && a >= n) break; if (i == n || (s[i] == '|' && !code)) { size_t x = a, y = i; while (x < y && isSp(s[x])) ++x; while (y > x && isSp(s[y - 1])) --y; v.push_back({ x, y }); a = i + 1; } }
  return v;
}
struct Tok { wstring t; int st, w, off; bool sp, br; };
static std::shared_ptr<Table> layoutTable(const vector<string>& lines, LRESULT first, int avail, int px) {
  string k = std::to_string(avail) + "," + std::to_string(px) + "\n"; for (auto& l : lines) k += l + "\n"; auto it = g_tables.find(k);
  if (it != g_tables.end()) { auto t = it->second; for (size_t i = 0; i < t->src.size(); ++i) t->src[i] = first + (LRESULT)(i ? i + 1 : 0); return t; }
  if (g_tables.size() > 300) g_tables.clear();
  auto t = std::make_shared<Table>(); t->px = px; t->lh = px * 3 / 2; HDC dc = CreateCompatibleDC(0); LiveLexer lx; vector<Src> al = splitRow(lines[1]); size_t nc = al.size(); vector<int> mn(nc, 20), mx(nc, 20);
  vector<vector<vector<Tok>>> toks; const int padX = 8, padY = 4;
  for (size_t r = 0; r < lines.size(); ++r) { if (r == 1) continue; auto cells = splitRow(lines[r]); cells.resize(nc, { 0, 0 }); toks.emplace_back(nc); t->src.push_back(first + (LRESULT)r);
    for (size_t c = 0; c < nc; ++c) { string s = lines[r].substr(cells[c].a, cells[c].b - cells[c].a), o = lx.cell(s, r ? S_TEXT : S_STRONG); auto& out = toks.back()[c]; int run = 0, word = 0; bool cut = true;
      auto flush = [&] { if (!out.empty() && !out.back().br && !out.back().w) { auto& q = out.back(); SelectObject(dc, g_fonts.get(q.st, px)); SIZE z; GetTextExtentPoint32W(dc, q.t.c_str(), (int)q.t.size(), &z); q.w = z.cx; run += z.cx; word = q.sp ? 0 : word + z.cx; mn[c] = std::max(mn[c], word); mx[c] = std::max(mx[c], run); } cut = true; };
      for (size_t i = 0; i < s.size();) { size_t e = i + 1; while (e < s.size() && ((unsigned char)s[e] & 0xC0) == 0x80) ++e;
        if (s[i] == '<' && (_strnicmp(s.c_str() + i, "<br>", 4) == 0 || _strnicmp(s.c_str() + i, "<br/>", 5) == 0 || _strnicmp(s.c_str() + i, "<br />", 6) == 0)) { flush(); out.push_back({ L"", 0, 0, 0, false, true }); run = word = 0; i = s.find('>', i) + 1; continue; }
        if (o[i] == S_HID) { i = e; continue; } bool sp = s[i] == ' '; if (cut || out.back().st != o[i] || out.back().sp != sp) { flush(); out.push_back({ L"", o[i], 0, (int)(cells[c].a + i), sp, false }); cut = false; } out.back().t += wide(s.substr(i, e - i)); i = e; }
      flush(); } }
  int extra = (int)nc * (2 * padX + 1) + 1, room = std::max(60, avail - extra), smn = 0, smx = 0; for (size_t c = 0; c < nc; ++c) { smn += mn[c]; smx += mx[c]; } vector<int> w(nc);
  for (size_t c = 0; c < nc; ++c) w[c] = smx <= room ? mx[c] : smn >= room ? std::max(24, (int)((double)mn[c] * room / smn)) : mn[c] + (int)((double)(mx[c] - mn[c]) * (room - smn) / std::max(1, smx - smn));
  int x = 0; for (size_t c = 0; c < nc; ++c) { t->col.push_back(x); x += w[c] + 2 * padX + 1; } t->col.push_back(x); t->w = x + 1; int y = 0;
  for (auto& row : toks) { t->y.push_back(y); t->rows.emplace_back(nc); int hh = t->lh;
    for (size_t c = 0; c < nc; ++c) { auto& cell = t->rows.back()[c]; int cx = 0, cy = 0; size_t ls = 0; const string& as = lines[1]; bool L = as[al[c].a] == ':', R = as[al[c].b - 1] == ':' && al[c].b > al[c].a; if (al[c].b <= al[c].a) L = R = false;
      auto endLine = [&] { int used = 0; for (size_t i = ls; i < cell.words.size(); ++i) if (cell.words[i].t != L" ") used = cell.words[i].x + cell.words[i].w; int sh = R ? (L ? (w[c] - used) / 2 : w[c] - used) : 0; for (size_t i = ls; i < cell.words.size(); ++i) cell.words[i].x += std::max(0, sh); ls = cell.words.size(); cx = 0; cy += t->lh; };
      auto& tk = row[c]; for (size_t i = 0; i < tk.size(); ++i) { auto& q = tk[i]; if (q.br) { endLine(); continue; } if (q.sp) { if (cx) { cell.words.push_back({ cx, cy, q.w, q.st, q.off, q.t }); cx += q.w; } continue; }
        int ww = q.w; if (i == 0 || tk[i - 1].sp || tk[i - 1].br) for (size_t j = i + 1; j < tk.size() && !tk[j].sp && !tk[j].br; ++j) ww += tk[j].w; if (cx && cx + ww > w[c] && (i == 0 || tk[i - 1].sp || cx + q.w > w[c])) endLine();
        wstring rest = q.t; int off = q.off; SelectObject(dc, g_fonts.get(q.st, px)); while (true) { SIZE z; INT fit = 0; GetTextExtentExPointW(dc, rest.c_str(), (int)rest.size(), std::max(1, w[c] - cx + 1), &fit, 0, &z); if (fit >= (int)rest.size() || rest.size() < 2) { cell.words.push_back({ cx, cy, (int)z.cx, q.st, off, rest }); cx += z.cx; break; }
          fit = std::max(1, (int)fit); wstring part = rest.substr(0, fit); GetTextExtentPoint32W(dc, part.c_str(), fit, &z); cell.words.push_back({ cx, cy, (int)z.cx, q.st, off, part }); off += (int)utf8(part).size(); rest.erase(0, fit); endLine(); } }
      if (cx || cell.words.empty()) endLine(); cell.h = cy; hh = std::max(hh, cy); }
    y += hh + 2 * padY + 1; }
  t->y.push_back(y); t->h = y + 1; DeleteDC(dc); g_tables[k] = t; return t;
}
static void paintTable(HDC d, const Table& t) {
  Pal p = pal(); RECT all{ 0, 0, t.w, t.h }; HBRUSH b = CreateSolidBrush(p.bg); FillRect(d, &all, b); DeleteObject(b); SetBkMode(d, TRANSPARENT); HBRUSH hd = CreateSolidBrush(p.head), br = CreateSolidBrush(p.border), cd = CreateSolidBrush(p.code);
  if (t.y.size() > 1) { RECT r{ 0, 0, t.w, t.y[1] }; FillRect(d, &r, hd); }
  for (int y : t.y) { RECT r{ 0, y, t.w, y + 1 }; FillRect(d, &r, br); } for (int x : t.col) { RECT r{ x, 0, x + 1, t.h }; FillRect(d, &r, br); }
  for (size_t r = 0; r < t.rows.size(); ++r) for (size_t c = 0; c < t.rows[r].size(); ++c) for (auto& w : t.rows[r][c].words) { int x = t.col[c] + 9 + w.x, y = t.y[r] + 5 + w.y; if (w.st == S_CODE) { RECT q{ x - 2, y + 2, x + w.w + 2, y + t.lh - 2 }; FillRect(d, &q, cd); }
    SelectObject(d, g_fonts.get(w.st, t.px)); SetTextColor(d, w.st == S_LINK || w.st == S_TAG || w.st == S_MATH || w.st == S_CALL ? p.accent : w.st == S_STRIKE || w.st == S_CMT ? p.muted : p.text); SIZE z; GetTextExtentPoint32W(d, L"x", 1, &z); TextOutW(d, x, y + (t.lh - z.cy) / 2, w.t.c_str(), (int)w.t.size()); }
  DeleteObject(hd); DeleteObject(br); DeleteObject(cd);
}
static bool tableHit(const Table& t, int x, int y, LRESULT& line, int& off, bool& link) { // which source character was clicked
  size_t r = 0; while (r + 1 < t.rows.size() && y >= t.y[r + 1]) ++r; size_t c = 0; while (c + 2 < t.col.size() && x >= t.col[c + 1]) ++c; if (r >= t.rows.size()) return false; line = t.src[r]; off = -1; link = false; int best = INT_MAX;
  for (auto& w : t.rows[r][c].words) { int wx = t.col[c] + 9 + w.x, wy = t.y[r] + 5 + w.y; int dx = x < wx ? wx - x : x > wx + w.w ? x - wx - w.w : 0, dy = y < wy ? wy - y : y > wy + t.lh ? y - wy - t.lh : 0; if (dy * 10 + dx < best) { best = dy * 10 + dx; int n = w.w ? std::clamp((x - wx) * (int)w.t.size() / w.w, 0, (int)w.t.size()) : 0; off = w.off + (int)utf8(w.t.substr(0, n)).size(); link = !best && w.st == S_LINK; if (link) off = w.off; } }
  return true;
}

// ---------- diagrams: mermaid is drawn once by a headless Chrome/Edge and kept as a picture
struct Job { string key, src; bool dark; COLORREF bg; }; static vector<Job> g_jobs; static bool g_jobBusy; static std::set<string> g_bad; static string g_jobKey;
static wstring tempDir() { wchar_t t[MAX_PATH]; GetTempPathW(MAX_PATH, t); wstring d = wstring(t) + L"MdNotes"; CreateDirectoryW(d.c_str(), 0); return d; }
static string hashOf(const string& s) { unsigned long long h = 1469598103934665603ull, g = 7; for (unsigned char c : s) { h = (h ^ c) * 1099511628211ull; g = g * 131 + c; } char b[40]; sprintf_s(b, "%016llx%08x", h, (unsigned)g); return b; }
static wstring browser() {
  static wstring r; if (!r.empty()) return r;
  for (auto e : { L"chrome.exe", L"msedge.exe" }) for (HKEY k : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER }) { wchar_t b[1024]; DWORD n = sizeof b; if (!RegGetValueW(k, (wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + e).c_str(), 0, RRF_RT_REG_SZ, 0, b, &n) && PathFileExistsW(b)) return r = b; } return r;
}
static bool crop(const wstring& in, const wstring& out) { // cut the empty border off the screenshot
  Gdiplus::Bitmap b(in.c_str()); int W = b.GetWidth(), H = b.GetHeight(); if (b.GetLastStatus() != Gdiplus::Ok || W < 3 || H < 3) return false; Gdiplus::Rect all(0, 0, W, H); Gdiplus::BitmapData d; if (b.LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat32bppRGB, &d) != Gdiplus::Ok) return false;
  auto px = [&](int x, int y) { return ((UINT*)((BYTE*)d.Scan0 + y * d.Stride))[x] & 0xFFFFFF; }; UINT bg = px(W - 1, H - 1); int x0 = W, y0 = H, x1 = -1, y1 = -1; for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) if (px(x, y) != bg) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = y; } b.UnlockBits(&d);
  if (x1 < x0) return false; x0 = std::max(0, x0 - 6); y0 = std::max(0, y0 - 6); x1 = std::min(W - 1, x1 + 6); y1 = std::min(H - 1, y1 + 6); std::unique_ptr<Gdiplus::Bitmap> c(b.Clone(x0, y0, x1 - x0 + 1, y1 - y0 + 1, PixelFormat24bppRGB)); CLSID id; return c && pngClsid(id) && c->Save(out.c_str(), &id) == Gdiplus::Ok;
}
static bool runJob(const Job& j, const wstring& exe, const wstring& js, const wstring& font) {
  wstring d = tempDir(), base = d + L"\\" + wide(j.key), html = base + L".html", shot = base + L".tmp.png"; string esc; for (char c : j.src) { if (c == '\\' || c == '"') { esc += '\\'; esc += c; } else if (c == '\n') esc += "\\n"; else if (c == '<') esc += "\\u003c"; else if ((unsigned char)c >= 32) esc += c; }
  wchar_t url[4096]; DWORD n = 4096; if (UrlCreateFromPathW(js.c_str(), url, &n, 0) != S_OK) return false; char bg[8]; sprintf_s(bg, "#%02x%02x%02x", GetRValue(j.bg), GetGValue(j.bg), GetBValue(j.bg));
  string h = string("<!doctype html><meta charset=utf-8><meta http-equiv=Content-Security-Policy content=\"default-src 'none'; script-src file: 'unsafe-inline' 'unsafe-eval'; style-src 'unsafe-inline'; img-src data:; font-src data:\"><body style=\"margin:10px;background:") + bg + "\"><div id=o></div><script src=\"" + utf8(url) + "\"></script><script>mermaid.initialize({startOnLoad:false,securityLevel:'strict',theme:'" + (j.dark ? "dark" : "default") + "',fontFamily:'" + utf8(font) + "',flowchart:{useMaxWidth:false},sequence:{useMaxWidth:false},gantt:{useMaxWidth:false},er:{useMaxWidth:false},class:{useMaxWidth:false},state:{useMaxWidth:false},journey:{useMaxWidth:false}});mermaid.render('g',\"" + esc + "\").then(r=>{o.innerHTML=r.svg}).catch(()=>{document.body.innerHTML=''})</script>";
  HANDLE f = CreateFileW(html.c_str(), GENERIC_WRITE, 0, 0, CREATE_ALWAYS, 0, 0); if (f == INVALID_HANDLE_VALUE) return false; DWORD w; WriteFile(f, h.data(), (DWORD)h.size(), &w, 0); CloseHandle(f); DeleteFileW(shot.c_str()); n = 4096; UrlCreateFromPathW(html.c_str(), url, &n, 0);
  wstring cmd = L"\"" + exe + L"\" --headless=new --disable-gpu --no-first-run --no-default-browser-check --disable-extensions --disable-sync --disable-background-networking --do-not-de-elevate --hide-scrollbars --allow-file-access-from-files --user-data-dir=\"" + d + L"\\profile\" --window-size=1800,3000 --virtual-time-budget=6000 --screenshot=\"" + shot + L"\" \"" + url + L"\"";
  STARTUPINFOW si{ sizeof si }; PROCESS_INFORMATION pi; HANDLE jo = CreateJobObjectW(0, 0); JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{}; li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE; SetInformationJobObject(jo, JobObjectExtendedLimitInformation, &li, sizeof li);
  bool ok = CreateProcessW(0, &cmd[0], 0, 0, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, 0, 0, &si, &pi) != 0; if (ok) { AssignProcessToJobObject(jo, pi.hProcess); ResumeThread(pi.hThread); ok = WaitForSingleObject(pi.hProcess, 40000) == WAIT_OBJECT_0; CloseHandle(pi.hThread); CloseHandle(pi.hProcess); } CloseHandle(jo);
  ok = ok && crop(shot, base + L".png"); DeleteFileW(shot.c_str()); DeleteFileW(html.c_str()); return ok;
}
static void nextJob() {
  if (g_jobBusy || g_jobs.empty() || g_down) return; Job j = g_jobs.back(); g_jobs.pop_back(); wchar_t m[MAX_PATH * 2]; GetModuleFileNameW(g_inst, m, MAX_PATH * 2); PathRemoveFileSpecW(m); wstring js = wstring(m) + L"\\mermaid.min.js", exe = browser(); if (exe.empty() || !PathFileExistsW(js.c_str())) { g_bad.insert(j.key); return; }
  g_jobBusy = true; g_jobKey = j.key; std::thread([j, exe, js, font = g_font, msg = g_msg] { bool ok = runJob(j, exe, js, font); PostMessageW(msg, M_DIAGRAM, ok, 0); }).detach();
}
static wstring diagram(const string& src) { // path of the finished picture, or empty while it is being drawn
  bool dark = npp(NPPM_ISDARKMODEENABLED) != 0; COLORREF bg = pal().bg; string k = hashOf(src + (dark ? "\nd" : "\nl") + std::to_string(bg)); wstring p = tempDir() + L"\\" + wide(k) + L".png"; Info i; if (imgInfo(p, i)) return p;
  if (!g_bad.count(k) && k != g_jobKey && std::none_of(g_jobs.begin(), g_jobs.end(), [&](const Job& j) { return j.key == k; })) { g_jobs.push_back({ k, src, dark, bg }); nextJob(); } return L"";
}

// ---------- everything drawn over the text
static LRESULT CALLBACK picProc(HWND w, UINT m, WPARAM a, LPARAM l) {
  switch (m) {
  case WM_ERASEBKGND: return 1;
  case WM_NCHITTEST: return HTTRANSPARENT; // wheel and clicks belong to the editor
  case WM_PAINT: { Pic* p = nullptr; int v = GetParent(w) == g_npp._scintillaMainHandle ? 0 : 1; for (auto& x : g_pics[v]) if (x.wnd == w) p = &x; PAINTSTRUCT ps; HDC d = BeginPaint(w, &ps);
    if (p && p->kind == K_RULE) { HBRUSH b = CreateSolidBrush(pal().border); RECT r{ 0, 0, p->w, p->h }; FillRect(d, &r, b); DeleteObject(b); }
    else if (p) { HDC c = CreateCompatibleDC(d); HBITMAP own = 0, b = p->table ? own = CreateCompatibleBitmap(d, p->w, p->h) : scaled(p->path, p->w, p->h); HGDIOBJ o = SelectObject(c, b); if (p->table) paintTable(c, *p->table); BitBlt(d, 0, 0, p->w, p->h, c, 0, 0, SRCCOPY); SelectObject(c, o); DeleteDC(c); if (own) DeleteObject(own); } EndPaint(w, &ps); return 0; }
  }
  return DefWindowProcW(w, m, a, l);
}
static void dropImages(int v) { auto old = std::move(g_pics[v]); g_pics[v].clear(); for (auto& p : old) if (p.wnd) DestroyWindow(p.wnd); }
static int textWidth(HWND h) { RECT r; GetClientRect(h, &r); int m = 0; for (int i = 0; i < 5; ++i) m += (int)sci(h, SCI_GETMARGINWIDTHN, i); return std::max(60, (int)r.right - m - 40); }
static void placeImages(int v) {
  HWND h = view(v); if (g_pics[v].empty()) return; RECT r; GetClientRect(h, &r); int lh = (int)sci(h, SCI_TEXTHEIGHT, 0), first = (int)sci(h, SCI_GETFIRSTVISIBLELINE), x = 14; for (int i = 0; i < 5; ++i) x += (int)sci(h, SCI_GETMARGINWIDTHN, i);
  static ATOM cls = 0; if (!cls) { WNDCLASSW c{}; c.lpfnWndProc = picProc; c.hInstance = g_inst; c.lpszClassName = L"MdNotesPic"; c.hCursor = LoadCursor(0, IDC_ARROW); cls = RegisterClassW(&c); }
  for (size_t i = 0; i < g_pics[v].size(); ++i) {
    Pic& p = g_pics[v][i]; int y; if (p.top >= 0) y = ((int)sci(h, SCI_VISIBLEFROMDOCLINE, p.top) - first) * lh + (p.kind == K_RULE ? lh / 2 : 2);
    else { int bottom = (int)sci(h, SCI_VISIBLEFROMDOCLINE, p.line + 1), ann = (int)sci(h, SCI_ANNOTATIONGETLINES, p.line); y = (bottom - ann + p.row - first) * lh + 4; }
    if (y + p.h <= 0 || y >= r.bottom || !sci(h, SCI_GETLINEVISIBLE, p.top >= 0 ? p.top : p.line)) { if (p.wnd) { HWND w = p.wnd; p.wnd = 0; DestroyWindow(w); } continue; }
    if (!p.wnd) { HWND w = CreateWindowExW(WS_EX_NOPARENTNOTIFY, L"MdNotesPic", L"", WS_CHILD | WS_CLIPSIBLINGS, x, y, p.w, p.h, h, 0, g_inst, 0); g_pics[v][i].wnd = w; ShowWindow(w, SW_SHOWNOACTIVATE); continue; }
    RECT c; GetWindowRect(p.wnd, &c); MapWindowPoints(0, h, (POINT*)&c, 2); if (c.left != x || c.top != y || c.right - c.left != p.w || c.bottom - c.top != p.h) SetWindowPos(p.wnd, 0, x, y, p.w, p.h, SWP_NOZORDER | SWP_NOACTIVATE);
  }
}
static const COLORREF g_hue[7] = { RGB(2, 122, 255), RGB(83, 223, 221), RGB(68, 207, 110), RGB(233, 151, 63), RGB(251, 70, 76), RGB(168, 130, 255), RGB(158, 158, 158) };
static const int g_kindHue[KINDS] = { 0, 1, 0, 0, 1, 2, 3, 3, 4, 4, 4, 5, 6 };
static int g_mark = -1; // first of 7 line markers that tint callouts
struct Block { LRESULT a, b; Kind kind; }; static vector<Block> g_blocks[2];
static void fixHeight(HWND h, LRESULT ln);
// Find pictures, tables, diagrams and rules, and reserve room for them (annotations are display-only and never saved).
static void scanImages(int v) {
  HWND h = view(v); LiveLexer* x = g_lex[v]; if (!x) return; vector<Pic> now; vector<Block> blocks; int lh = std::max(1, (int)sci(h, SCI_TEXTHEIGHT, 0)), tw = textWidth(h); std::map<LRESULT, int> rows; std::map<Sci_Position, int> setext; std::map<LRESULT, int> tint;
  int px = std::max(6, MulDiv(g_size + (int)sci(h, SCI_GETZOOM), dpiY(), 72)); vector<std::pair<Sci_Position, Sci_Position>> hide; string text; { size_t n = (size_t)sci(h, SCI_GETLENGTH); text.assign((const char*)sci(h, SCI_GETCHARACTERPOINTER), n); }
  if (g_live) {
    vector<std::pair<size_t, size_t>> L; for (size_t a = 0, n = text.size(); a <= n;) { size_t e = a; while (e < n && text[e] != '\n' && text[e] != '\r') ++e; L.push_back({ a, e }); if (e >= n) break; if (text[e] == '\r' && e + 1 < n && text[e + 1] == '\n') ++e; a = e + 1; }
    auto sv = [&](size_t i) { return std::string_view(text).substr(L[i].first, L[i].second - L[i].first); }; auto str = [&](size_t i) { return string(sv(i)); }; LRESULT act = x->active;
    auto block = [&](size_t a, size_t b, Pic p) { blocks.push_back({ (LRESULT)a, (LRESULT)b, p.kind }); if (act >= (LRESULT)a && act <= (LRESULT)b) return; p.line = b; p.top = a; p.row = 0; p.wnd = 0; int have = (int)(b - a + 1), want = (p.h + 6 + lh - 1) / lh; if (want > have) rows[b] = want - have; hide.push_back({ (Sci_Position)a, (Sci_Position)b }); now.push_back(std::move(p)); };
    int st = 0; size_t i = 0; if (!L.empty() && sv(0) == "---") for (size_t k = 1; k < L.size() && k < 60; ++k) if (sv(k) == "---") { i = k + 1; break; }
    bool para = false; // previous line is ordinary text, so --- below it is a heading underline
    int call = 0;
    for (; i < L.size(); ++i) {
      auto s = sv(i); size_t c = s.find_first_not_of(" \t"); if (c == s.npos) { para = false; call = 0; continue; } char ch = s[c]; call = ch == '>' ? calloutState(string(s), call) : 0; if (int k = (call >> ST_CALL) & 31) tint[i] = g_kindHue[k - 1];
      if (ch == '`' || ch == '~') { bool mark; int ns = nextState(string(s), st, mark); if (mark && ns) { size_t e = i + 1; int t = ns; while (e < L.size()) { bool m2; t = nextState(str(e), t, m2); if (m2) break; ++e; }
          size_t q = s.find_first_not_of("`~", c); if (e < L.size() && q != s.npos && s.substr(q, 7) == "mermaid" && e > i + 1) { string src(std::string_view(text).substr(L[i + 1].first, L[e - 1].second - L[i + 1].first)); Pic p{}; p.kind = K_DIAGRAM; bool in = act >= (LRESULT)i && act <= (LRESULT)e; if (in) blocks.push_back({ (LRESULT)i, (LRESULT)e, K_DIAGRAM }); else { p.path = diagram(src); Info f; if (!p.path.empty() && imgInfo(p.path, f)) { double k = std::min(1.0, tw / (double)f.w); p.w = std::max(1, (int)(f.w * k)); p.h = std::max(1, (int)(f.h * k)); block(i, e, p); } } }
          i = e; para = false; continue; } }
      if (ch == '|' && i + 1 < L.size() && isTableRule(str(i + 1)) && splitRow(str(i)).size() == splitRow(str(i + 1)).size()) { size_t e = i + 1; while (e + 1 < L.size()) { auto t = sv(e + 1); size_t q = t.find_first_not_of(" \t"); if (q == t.npos || t[q] != '|') break; ++e; }
        vector<string> ls; for (size_t k = i; k <= e; ++k) ls.push_back(str(k)); Pic p{}; p.kind = K_TABLE; p.table = layoutTable(ls, i, std::min(tw, std::max(900, g_maxW)), px); p.w = p.table->w; p.h = p.table->h; p.path = std::to_wstring((size_t)p.table.get()); block(i, e, p); i = e; para = false; continue; }
      if ((ch == '-' || ch == '=') && para && c < 4 && s.find_first_not_of(ch, c) == s.npos) { setext[i - 1] = setext[i] = ch == '=' ? 1 : 2; if (act != (LRESULT)i) hide.push_back({ (Sci_Position)i, (Sci_Position)i }); para = false; continue; }
      if ((ch == '-' || ch == '*' || ch == '_') && isRule(string(s))) { Pic p{}; p.kind = K_RULE; p.w = std::min(tw, std::max(900, g_maxW)); p.h = 1; block(i, i, p); para = false; continue; }
      para = ch != '#' && ch != '>' && ch != '|' && !marker(string(s)).ok;
      if (s.find("![") != s.npos || s.find("<img") != s.npos) { string z(s); for (size_t k = 0; (k = nextImage(z, k)) != string::npos;) { ImgRef r; if (!imageAt(z, k, r)) { k += 2; continue; } k = r.end; wstring p = findImage(r.target); Info f; if (p.empty() || !imgInfo(p, f)) continue;
          double q = std::min({ 1.0, (r.width > 0 ? r.width : g_maxW) / (double)f.w, tw / (double)f.w, g_maxH / (double)f.h }); int w = std::max(1, (int)(f.w * q)), hh = std::max(1, (int)(f.h * q)); int& row = rows[i]; Pic n{}; n.line = i; n.row = row; n.w = w; n.h = hh; n.path = p; now.push_back(n); row += (hh + 8 + lh - 1) / lh; } }
    }
  }
  for (auto& p : now) for (auto& o : g_pics[v]) if (o.wnd && o.kind == p.kind && o.path == p.path && o.w == p.w && o.h == p.h) { p.wnd = o.wnd; o.wnd = 0; break; } // keep windows of unchanged items
  dropImages(v); g_pics[v] = std::move(now); g_blocks[v] = std::move(blocks); g_picW[v] = tw;
  LRESULT lines = sci(h, SCI_GETLINECOUNT); for (LRESULT i = 0; i < lines; ++i) { int want = 0; if (g_mark >= 0) { int has = (int)((sci(h, SCI_MARKERGET, i) >> g_mark) & 127); auto t = tint.find(i); int need = t == tint.end() ? 0 : 1 << t->second; if (has != need) for (int k = 0; k < 7; ++k) { if (has >> k & 1 && !(need >> k & 1)) sci(h, SCI_MARKERDELETE, i, g_mark + k); if (need >> k & 1 && !(has >> k & 1)) sci(h, SCI_MARKERADD, i, g_mark + k); } } auto it = rows.find(i); if (it != rows.end()) want = it->second; int have = (int)sci(h, SCI_ANNOTATIONGETLINES, i); if (want == have) continue;
    if (!want) sci(h, SCI_ANNOTATIONSETTEXT, i, 0); else { string t; for (int k = 0; k < want; ++k) t += k ? "\n " : " "; sci(h, SCI_ANNOTATIONSETTEXT, i, (LPARAM)t.c_str()); sci(h, SCI_ANNOTATIONSETSTYLE, i, S_TEXT); } }
  std::sort(hide.begin(), hide.end());
  if (hide != x->hidden || setext != x->setext) { auto old = std::move(x->hidden); x->hidden = hide; x->setext = std::move(setext); sci(h, SCI_COLOURISE, 0, -1);
    for (auto* s : { &old, &hide }) for (auto& r : *s) if (!std::binary_search(s == &old ? hide.begin() : old.begin(), s == &old ? hide.end() : old.end(), r)) for (LRESULT i = r.first; i <= r.second; ++i) fixHeight(h, i); }
  placeImages(v);
}
static void diagramDone(bool ok) { g_jobBusy = false; if (!ok) g_bad.insert(g_jobKey); g_jobKey.clear(); if (g_down) return; for (int v = 0; v < 2; ++v) if (g_lex[v]) scanImages(v); nextJob(); }

// ---------- styles
static void style(HWND h, int id, COLORREF f, int size = 0, int weight = 400, bool it = false, const string* font = nullptr, int back = -1) {
  sci(h, SCI_STYLESETFORE, id, f); if (size) sci(h, SCI_STYLESETSIZE, id, size); sci(h, SCI_STYLESETWEIGHT, id, weight); sci(h, SCI_STYLESETITALIC, id, it);
  if (font) sci(h, SCI_STYLESETFONT, id, (LPARAM)font->c_str()); if (back >= 0) sci(h, SCI_STYLESETBACK, id, back);
}
static void rewrap(HWND h) { sci(h, SCI_SETMARGINLEFT, 0, sci(h, SCI_GETMARGINLEFT)); }
static void fixHeight(HWND h, LRESULT ln) { // hidden markup can change how many rows a line takes
  if (ln < 0 || ln >= sci(h, SCI_GETLINECOUNT) || !sci(h, SCI_GETLINEVISIBLE, ln)) return; LRESULT have = sci(h, SCI_VISIBLEFROMDOCLINE, ln + 1) - sci(h, SCI_VISIBLEFROMDOCLINE, ln);
  if (have != sci(h, SCI_WRAPCOUNT, ln) + sci(h, SCI_ANNOTATIONGETLINES, ln)) rewrap(h);
}
static int blockOf(int v, LRESULT ln) { for (size_t i = 0; i < g_blocks[v].size(); ++i) if (ln >= g_blocks[v][i].a && ln <= g_blocks[v][i].b) return (int)g_blocks[v][i].a; return -1; }
static void recolour(HWND h, LRESULT i) { LRESULT n = sci(h, SCI_GETLINECOUNT); if (i < 0 || i >= n) return; LRESULT a = sci(h, SCI_POSITIONFROMLINE, i), b = i + 1 < n ? sci(h, SCI_POSITIONFROMLINE, i + 1) : sci(h, SCI_GETLENGTH); if (b > a) sci(h, SCI_COLOURISE, a, b); }
static bool sameSetext(LiveLexer* x, LRESULT a, LRESULT b) { return !x->setext.count(a) && !x->setext.count(b); }
static void updateActive(int v) {
  HWND h = view(v); LiveLexer* x = g_lex[v]; if (!x || GetCapture() == h) return; // during a mouse drag nothing may move
  LRESULT pos = sci(h, SCI_GETCURRENTPOS), ln = sci(h, SCI_LINEFROMPOSITION, pos), was = x->active, col = pos - sci(h, SCI_POSITIONFROMLINE, ln), oc = x->col; if (ln == was && col == oc) return; x->active = ln; x->col = col; if (!x->live) return;
  if (ln == was) { Marker m = marker(lineText(h, ln)); auto in = [&](LRESULT c) { return m.ok && c >= (LRESULT)m.a && c < (LRESULT)m.text; }; if (in(col) != in(oc)) { recolour(h, ln); fixHeight(h, ln); } return; }
  if (blockOf(v, was) != blockOf(v, ln) || !sameSetext(x, was, ln)) scanImages(v); if (g_lex[v] != x) return;
  recolour(h, was); recolour(h, ln); fixHeight(h, was); fixHeight(h, ln);
}

// ---------- links
static wstring g_miss;
static bool findNote(const wstring& dir, const wstring& name, wstring& out, int& budget) {
  WIN32_FIND_DATAW d; HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, 0, FIND_FIRST_EX_LARGE_FETCH); if (f == INVALID_HANDLE_VALUE) return false; vector<wstring> sub; bool r = false;
  do { if (--budget <= 0) break; if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!skipDir(d.cFileName) && !(d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) sub.push_back(dir + L"\\" + d.cFileName); } else if (!_wcsicmp(d.cFileName, name.c_str())) { out = dir + L"\\" + d.cFileName; r = true; break; } } while (FindNextFileW(f, &d));
  FindClose(f); for (auto& s : sub) { if (r || budget <= 0) break; r = findNote(s, name, out, budget); } return r;
}
static wstring slug(const wstring& s) { wstring r; for (wchar_t c : s) if (IsCharAlphaNumericW(c)) r += c; CharLowerBuffW(&r[0], (DWORD)r.size()); return r; }
static void gotoHeading(const wstring& a) {
  HWND h = sciH(); wstring want = slug(a); if (want.empty()) return; LRESULT n = sci(h, SCI_GETLINECOUNT);
  for (LRESULT i = 0; i < n; ++i) { if (sci(h, SCI_GETCHARAT, sci(h, SCI_POSITIONFROMLINE, i)) != '#') continue; string s = lineText(h, i); size_t p = s.find_first_not_of('#'); if (p == string::npos || slug(wide(s.substr(p))) != want) continue; LRESULT e = sci(h, SCI_POSITIONFROMLINE, i); sci(h, SCI_ENSUREVISIBLE, i); sci(h, SCI_GOTOPOS, e); sci(h, SCI_SETFIRSTVISIBLELINE, sci(h, SCI_VISIBLEFROMDOCLINE, i)); return; }
}
static void openLink(string t, bool wiki) {
  if (!_strnicmp(t.c_str(), "http://", 7) || !_strnicmp(t.c_str(), "https://", 8) || !_strnicmp(t.c_str(), "mailto:", 7)) { ShellExecuteW(0, L"open", wide(t).c_str(), 0, 0, SW_SHOWNORMAL); return; }
  if (!wiki) { string u; for (size_t k = 0; k < t.size(); ++k) if (t[k] == '%' && k + 2 < t.size() && isxdigit((unsigned char)t[k + 1]) && isxdigit((unsigned char)t[k + 2])) { u += (char)strtol(t.substr(k + 1, 2).c_str(), 0, 16); k += 2; } else u += t[k]; t = u; }
  wstring w = wide(t), anchor; size_t q = w.find(L'#'); if (q != wstring::npos) { anchor = w.substr(q + 1); w.resize(q); size_t z = anchor.rfind(L'#'); if (z != wstring::npos) anchor = anchor.substr(z + 1); } if (w.empty()) { gotoHeading(anchor); return; }
  std::replace(w.begin(), w.end(), L'/', L'\\'); wstring note = curPath(), dir = note.substr(0, note.find_last_of(L'\\') + 1), hit; bool net = !w.compare(0, 2, L"\\\\") || w.find_first_of(L"*?\"<>|") != wstring::npos;
  auto tryp = [&](const wstring& p) { wchar_t f[4096]; if (hit.empty() && GetFullPathNameW(p.c_str(), 4096, f, 0) && PathFileExistsW(f)) hit = f; };
  if (!net) { wstring md = isMd(w) ? w : w + L".md"; if (!PathIsRelativeW(w.c_str())) { tryp(md); tryp(w); } else { for (auto& b : { dir, g_root + L"\\" }) { tryp(b + md); tryp(b + w); } if (hit.empty() && wiki) { HCURSOR c = SetCursor(LoadCursor(0, IDC_WAIT)); int budget = 200000; wstring name = PathFindFileNameW((*PathFindExtensionW(w.c_str()) && PathFindExtensionW(w.c_str())[1] != L' ' && isPic(w) ? w : md).c_str()); findNote(g_root, name, hit, budget); SetCursor(c); } } }
  if (hit.empty()) { g_miss = L"Не найдено: " + w; npp(NPPM_SETSTATUSBAR, STATUSBAR_DOC_TYPE, (LPARAM)g_miss.c_str()); return; }
  DWORD at = GetFileAttributesW(hit.c_str()); if (at & FILE_ATTRIBUTE_DIRECTORY) { ShellExecuteW(0, L"open", L"explorer.exe", (L"\"" + hit + L"\"").c_str(), 0, SW_SHOWNORMAL); return; }
  if (isPic(hit) || !_wcsicmp(PathFindExtensionW(hit.c_str()), L".pdf")) { ShellExecuteW(0, L"open", hit.c_str(), 0, 0, SW_SHOWNORMAL); return; } // never run programs from a link: everything else opens as text
  npp(NPPM_DOOPEN, 0, (LPARAM)hit.c_str()); if (!anchor.empty()) gotoHeading(anchor);
}

// ---------- mouse
struct Press { bool on = false, wiki = false; string target; POINT pt{}; WPARAM keys = 0; }; static Press g_press;
static Pic* picAt(int v, POINT p) { POINT t = p; ClientToScreen(view(v), &t); RECT c; for (auto& x : g_pics[v]) if (x.wnd && GetWindowRect(x.wnd, &c) && PtInRect(&c, t)) return &x; return nullptr; }
static bool linkUnder(int v, POINT p, bool ctrl, string& target, bool& wiki) {
  HWND h = view(v); if (Pic* w = picAt(v, p)) { if (!w->table) return false; RECT c; GetWindowRect(w->wnd, &c); POINT t = p; ClientToScreen(h, &t); LRESULT ln; int off; bool link; return tableHit(*w->table, t.x - c.left, t.y - c.top, ln, off, link) && link && linkAt(lineText(h, ln), off, target, wiki); }
  LRESULT pos = sci(h, SCI_CHARPOSITIONFROMPOINTCLOSE, p.x, p.y); if (pos < 0 || sci(h, SCI_GETSTYLEAT, pos) != S_LINK) return false; LRESULT ln = sci(h, SCI_LINEFROMPOSITION, pos); if (!ctrl && (!g_live || ln == g_lex[v]->active)) return false;
  return linkAt(lineText(h, ln), (size_t)(pos - sci(h, SCI_POSITIONFROMLINE, ln)), target, wiki);
}
static bool toggleBox(int v, POINT p) {
  HWND h = view(v); LRESULT pos = sci(h, SCI_POSITIONFROMPOINT, p.x, p.y), ln = sci(h, SCI_LINEFROMPOSITION, pos), a = sci(h, SCI_POSITIONFROMLINE, ln); Marker m = marker(lineText(h, ln)); if (!m.ok || m.box == string::npos) return false; int st = (int)sci(h, SCI_GETSTYLEAT, a + m.box); if (st != S_BOX && st != S_BOXX) return false;
  int x0 = (int)sci(h, SCI_POINTXFROMPOSITION, 0, a + m.box), x1 = (int)sci(h, SCI_POINTXFROMPOSITION, 0, a + m.box + 1), y = (int)sci(h, SCI_POINTYFROMPOSITION, 0, a + m.box); if (p.x < x0 - 2 || p.x > x1 + 2 || p.y < y || p.y >= y + sci(h, SCI_TEXTHEIGHT, ln) || sci(h, SCI_GETREADONLY)) return false;
  replaceRange(h, a + m.box, a + m.box + 1, st == S_BOX ? "x" : " "); recolour(h, ln); return true;
}
// Notepad++ forgets our folds when tabs change, so remember them per note.
static std::map<wstring, vector<LRESULT>> g_folds; static wstring g_foldNote[2]; static LRESULT g_foldDoc[2];
static void keepFolds(int v) { HWND h = view(v); if (g_foldNote[v].empty() || sci(h, SCI_GETDOCPOINTER) != g_foldDoc[v]) return; vector<LRESULT> f; for (LRESULT i = -1; (i = sci(h, SCI_CONTRACTEDFOLDNEXT, i + 1)) >= 0;) f.push_back(i); g_folds[g_foldNote[v]] = std::move(f); }
static void restoreFolds(int v) { HWND h = view(v); g_foldNote[v] = key(curPath()); g_foldDoc[v] = sci(h, SCI_GETDOCPOINTER); auto f = g_folds[g_foldNote[v]]; for (LRESULT i : f) if (sci(h, SCI_GETFOLDLEVEL, i) & SC_FOLDLEVELHEADERFLAG) sci(h, SCI_FOLDLINE, i, SC_FOLDACTION_CONTRACT); }
static LRESULT CALLBACK sciProc(HWND w, UINT m, WPARAM a, LPARAM l, UINT_PTR, DWORD_PTR vv) {
  int v = (int)vv; POINT p{ (short)LOWORD(l), (short)HIWORD(l) };
  if (g_lex[v] && !g_down) switch (m) {
  case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: {
    if (a & MK_SHIFT) break; string t; bool wiki; if (g_live && !(a & MK_CONTROL) && toggleBox(v, p)) { SetFocus(w); return 0; }
    if (linkUnder(v, p, (a & MK_CONTROL) != 0, t, wiki)) { SetFocus(w); g_press = { true, wiki, t, p, a }; return 0; }
    if (Pic* q = picAt(v, p)) { if (q->kind == K_IMAGE || q->kind == K_RULE) { if (m == WM_LBUTTONDBLCLK && q->kind == K_IMAGE) { ShellExecuteW(0, L"open", q->path.c_str(), 0, 0, SW_SHOWNORMAL); return 0; } break; }
      SetFocus(w); LRESULT ln = q->top + 1; int off = 0; if (q->table) { RECT c; GetWindowRect(q->wnd, &c); POINT s = p; ClientToScreen(w, &s); bool link; tableHit(*q->table, s.x - c.left, s.y - c.top, ln, off, link); } sci(w, SCI_GOTOPOS, std::min(sci(w, SCI_GETLINEENDPOSITION, ln), sci(w, SCI_POSITIONFROMLINE, ln) + std::max(0, off))); return 0; }
    break; }
  case WM_MOUSEMOVE: if (g_press.on && (a & MK_LBUTTON) && (abs(p.x - g_press.pt.x) > 4 || abs(p.y - g_press.pt.y) > 4)) { g_press.on = false; DefSubclassProc(w, WM_LBUTTONDOWN, g_press.keys, MAKELPARAM(g_press.pt.x, g_press.pt.y)); } break; // it was a selection, not a click
  case WM_LBUTTONUP: if (g_press.on) { g_press.on = false; openLink(g_press.target, g_press.wiki); return 0; } break;
  case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) { POINT c; GetCursorPos(&c); ScreenToClient(w, &c); string t; bool wiki; if (linkUnder(v, c, GetKeyState(VK_CONTROL) < 0, t, wiki)) { SetCursor(LoadCursor(0, IDC_HAND)); return TRUE; } } break;
  }
  LRESULT r = DefSubclassProc(w, m, a, l);
  if (m == WM_PAINT) { if (g_lex[v]) { keepFolds(v); if (textWidth(w) != g_picW[v] && !g_blocks[v].empty() + !g_pics[v].empty()) scanImages(v); else placeImages(v); } }
  else if (m == WM_LBUTTONUP || m == WM_CAPTURECHANGED) PostMessageW(g_msg, M_ACTIVE, v, 0);
  return r;
}

static void applyStyle() {
  int v = viewIdx(); HWND h = view(v); bool md = isMd(curPath());
  static int sym[2][7]; const char* dots = " \xE2\x80\xA6";
  if (!md) {
    dropImages(v); g_foldNote[v].clear();
    if (g_wasMd[v]) { g_wasMd[v] = false; for (int i = 0; i < 7; ++i) sci(h, SCI_MARKERDEFINE, 25 + i, sym[v][i]); sci(h, SCI_FOLDDISPLAYTEXTSETSTYLE, SC_FOLDDISPLAYTEXT_HIDDEN); for (int i = S_CI; i < S_CT; ++i) sci(h, SCI_STYLESETVISIBLE, i, 1); for (int i = S_CB; i < S_CB + KINDS; ++i) sci(h, SCI_STYLESETVISIBLE, i, 1); sci(h, SCI_STYLESETVISIBLE, S_BR, 1); sci(h, SCI_SETWRAPMODE, g_wrap[v]); sci(h, SCI_SETEXTRAASCENT, 0); sci(h, SCI_SETEXTRADESCENT, 0); sci(h, SCI_SETMARGINLEFT, 0, 0); sci(h, SCI_SETMARGINRIGHT, 0, 0); for (int i : { S_HID, S_DOT, S_QBAR, S_BOX, S_BOXX }) sci(h, SCI_STYLESETVISIBLE, i, 1); }
    return;
  }
  if (!g_wasMd[v]) { g_wasMd[v] = true; g_wrap[v] = sci(h, SCI_GETWRAPMODE); for (int i = 0; i < 7; ++i) sym[v][i] = (int)sci(h, SCI_MARKERSYMBOLDEFINED, 25 + i); }
  bool dark = npp(NPPM_ISDARKMODEENABLED) != 0;
  int bg = (int)sci(h, SCI_STYLEGETBACK, STYLE_DEFAULT), lnF = (int)sci(h, SCI_STYLEGETFORE, STYLE_LINENUMBER), lnB = (int)sci(h, SCI_STYLEGETBACK, STYLE_LINENUMBER);
  auto c = [&](COLORREF d, COLORREF l) { return dark ? d : l; }; string font = utf8(g_font), mono = utf8(g_mono); int s = g_size;
  auto* lx = new LiveLexer; lx->live = g_live; lx->hasImage = lexHasImage; lx->active = sci(h, SCI_LINEFROMPOSITION, sci(h, SCI_GETCURRENTPOS)); lx->col = sci(h, SCI_GETCURRENTPOS) - sci(h, SCI_POSITIONFROMLINE, lx->active);
  sci(h, SCI_SETILEXER, 0, (LPARAM)static_cast<Scintilla::ILexer5*>(lx)); lx->slot = &g_lex[v]; g_lex[v] = lx;
  // Obsidian's default palette
  COLORREF text = c(RGB(218, 218, 218), RGB(34, 34, 34)), faint = c(RGB(102, 102, 102), RGB(171, 171, 171)), muted = c(RGB(179, 179, 179), RGB(92, 92, 92)), accent = c(RGB(168, 130, 255), RGB(112, 72, 232));
  int code = c(RGB(40, 40, 40), RGB(246, 246, 246));
  style(h, STYLE_DEFAULT, text, s, 400, false, &font, bg); sci(h, SCI_STYLECLEARALL); style(h, STYLE_LINENUMBER, lnF, s > 3 ? s - 3 : s, 400, false, &mono, lnB);
  const int num[6] = { 162, 146, 132, 119, 107, 100 }, wt[6] = { 700, 680, 660, 640, 620, 600 };
  for (int i = 0; i < 6; ++i) { int z = s * num[i]; style(h, S_H1 + i, text, 0, wt[i]); style(h, S_HM1 + i, faint, 0, wt[i]); sci(h, SCI_STYLESETSIZEFRACTIONAL, S_H1 + i, z); sci(h, SCI_STYLESETSIZEFRACTIONAL, S_HM1 + i, z); }
  sci(h, SCI_STYLESETVISIBLE, S_HID, 0);
  style(h, S_STRONG, text, s, 600); style(h, S_EM, text, s, 400, true); style(h, S_BI, text, s, 600, true); style(h, S_STRIKE, muted, s); style(h, S_DONE, muted, s);
  style(h, S_MARK, text, s, 400, false, nullptr, c(RGB(92, 76, 20), RGB(255, 240, 160)));
  style(h, S_CODE, text, s - 1, 400, false, &mono, code); style(h, S_FENCE, text, s - 1, 400, false, &mono, code); style(h, S_FMARK, faint, s - 1, 400, false, &mono, code); style(h, S_TABLE, text, s - 1, 400, false, &mono);
  style(h, S_LINK, accent, s); style(h, S_SYM, faint, s); style(h, S_BULLET, muted, s, 600); style(h, S_QUOTE, muted, s, 400, true); style(h, S_TASK, accent, s);
  style(h, S_TAG, accent, s); style(h, S_CMT, faint, s); style(h, S_CALL, accent, s, 700); style(h, S_MATH, accent, s, 400, true);
  static const string icons = "Segoe MDL2 Assets"; style(h, S_PAD, text, s, 400, false, &mono); style(h, S_DOT, muted, s, 700); style(h, S_QBAR, accent, s);
  style(h, S_BOX, muted, s, 400, false, &icons); style(h, S_BOXX, accent, s, 400, false, &icons);
  struct { int st; const char* g; } glyph[] = { { S_DOT, "\xE2\x80\xA2" }, { S_QBAR, "\xE2\x96\x8E" }, { S_BOX, "\xEE\x9C\xB9" }, { S_BOXX, "\xEE\x9C\xBD" } };
  for (auto& g : glyph) { sci(h, SCI_STYLESETVISIBLE, g.st, 0); sci(h, SCI_STYLESETINVISIBLEREPRESENTATION, g.st, (LPARAM)g.g); }
  style(h, S_SMALL, text, s * 3 / 4); style(h, S_UND, text, s); style(h, S_BR, faint, s - 2); sci(h, SCI_STYLESETVISIBLE, S_BR, 0); sci(h, SCI_STYLESETINVISIBLEREPRESENTATION, S_BR, (LPARAM)"\xE2\x86\xB5");
  sci(h, SCI_INDICSETSTYLE, IND_UNDER, INDIC_PLAIN); sci(h, SCI_INDICSETFORE, IND_UNDER, text);
  auto blend = [&](COLORREF a, int p) { auto m = [&](int x, int y) { return (x * p + y * (100 - p)) / 100; }; return RGB(m(GetRValue(a), GetRValue(bg)), m(GetGValue(a), GetGValue(bg)), m(GetBValue(a), GetBValue(bg))); };
  static const int icon[KINDS] = { 0xE70F, 0xE77F, 0xE946, 0xE9D5, 0xEA80, 0xE73E, 0xE897, 0xE7BA, 0xE711, 0xE945, 0xEBE8, 0xE8FD, 0xE8BD };
  for (int k = 0; k < KINDS; ++k) { COLORREF q = g_hue[g_kindHue[k]]; if (!dark) q = RGB(GetRValue(q) * 3 / 4, GetGValue(q) * 3 / 4, GetBValue(q) * 3 / 4); style(h, S_CI + k, q, s, 400, false, &icons); style(h, S_CT + k, q, s, 600); style(h, S_CB + k, q, s); wchar_t w[2] = { (wchar_t)icon[k], 0 }; string g = utf8(w);
    sci(h, SCI_STYLESETVISIBLE, S_CI + k, 0); sci(h, SCI_STYLESETINVISIBLEREPRESENTATION, S_CI + k, (LPARAM)g.c_str()); sci(h, SCI_STYLESETVISIBLE, S_CB + k, 0); sci(h, SCI_STYLESETINVISIBLEREPRESENTATION, S_CB + k, (LPARAM)"\xE2\x96\x8E"); }
  if (g_mark >= 0) for (int k = 0; k < 7; ++k) { sci(h, SCI_MARKERDEFINE, g_mark + k, SC_MARK_BACKGROUND); sci(h, SCI_MARKERSETBACK, g_mark + k, blend(g_hue[k], 11)); }
  for (int i = 25; i < 30; ++i) sci(h, SCI_MARKERDEFINE, i, SC_MARK_EMPTY); for (int i : { SC_MARKNUM_FOLDER, SC_MARKNUM_FOLDEREND }) sci(h, SCI_MARKERDEFINE, i, SC_MARK_ARROW); for (int i : { SC_MARKNUM_FOLDEROPEN, SC_MARKNUM_FOLDEROPENMID }) sci(h, SCI_MARKERDEFINE, i, SC_MARK_ARROWDOWN);
  style(h, STYLE_FOLDDISPLAYTEXT, faint, s); sci(h, SCI_SETDEFAULTFOLDDISPLAYTEXT, 0, (LPARAM)dots); sci(h, SCI_FOLDDISPLAYTEXTSETSTYLE, SC_FOLDDISPLAYTEXT_STANDARD);
  for (int i : { S_FENCE, S_FMARK }) sci(h, SCI_STYLESETEOLFILLED, i, 1);
  sci(h, SCI_INDICSETSTYLE, IND_STRIKE, INDIC_STRIKE); sci(h, SCI_INDICSETFORE, IND_STRIKE, muted);
  sci(h, SCI_SETWRAPMODE, SC_WRAP_WORD); sci(h, SCI_ANNOTATIONSETVISIBLE, ANNOTATION_STANDARD);
  sci(h, SCI_SETEXTRAASCENT, (WPARAM)-(s / 2)); sci(h, SCI_SETEXTRADESCENT, 0); // big headings set the row height; trim their empty top
  sci(h, SCI_SETMARGINLEFT, 0, 14); sci(h, SCI_SETMARGINRIGHT, 0, 14);
  scanImages(v); sci(h, SCI_COLOURISE, 0, -1); restoreFolds(v); // drop styles left by the previous lexer
}

// ---------- lists
static string lineText(HWND h, LRESULT ln) {
  LRESULT a = sci(h, SCI_POSITIONFROMLINE, ln), b = sci(h, SCI_GETLINEENDPOSITION, ln);
  string s((size_t)(b - a), 0); if (!s.empty()) { Sci_TextRangeFull r{ { a, b }, &s[0] }; vector<char> t((size_t)(b - a) + 1); r.lpstrText = t.data(); sci(h, SCI_GETTEXTRANGEFULL, 0, (LPARAM)&r); s.assign(t.data(), (size_t)(b - a)); }
  return s;
}
static void replaceRange(HWND h, LRESULT a, LRESULT b, const string& s) {
  sci(h, SCI_SETTARGETRANGE, a, b); sci(h, SCI_REPLACETARGET, s.size(), (LPARAM)s.c_str());
}
static void continueList() {
  HWND h = sciH(); if (!isMd(curPath()) || sci(h, SCI_GETSELECTIONS) != 1) return;
  LRESULT pos = sci(h, SCI_GETCURRENTPOS), ln = sci(h, SCI_LINEFROMPOSITION, pos); if (ln < 1) return;
  string prev = lineText(h, ln - 1), cur = lineText(h, ln);
  if (prev.size() > 8192) return;
  size_t i = prev.find_first_not_of(" \t"); if (i == string::npos) return;
  string ind = prev.substr(0, i), mark; size_t j = i;
  if (strchr("-*+", prev[j])) { mark = prev.substr(j++, 1); }
  else { while (j < prev.size() && isdigit((unsigned char)prev[j])) ++j; if (j == i || j - i > 6 || j >= prev.size() || (prev[j] != '.' && prev[j] != ')')) return; mark = std::to_string(atoi(prev.c_str() + i) + 1) + prev[j++]; }
  if (j >= prev.size() || prev[j] != ' ') return; ++j; mark += ' ';
  if (prev.size() >= j + 3 && prev[j] == '[' && prev[j + 2] == ']' && strchr(" xX", prev[j + 1])) { mark += "[ ] "; j += 3; if (j < prev.size() && prev[j] == ' ') ++j; }
  bool empty = prev.find_first_not_of(" \t", j) == string::npos;
  size_t lead = cur.find_first_not_of(" \t"); if (lead == string::npos) lead = cur.size();
  LRESULT a = sci(h, SCI_POSITIONFROMLINE, ln);
  if (empty && lead != cur.size()) return;
  sci(h, SCI_BEGINUNDOACTION);
  if (empty) { LRESULT p = sci(h, SCI_POSITIONFROMLINE, ln - 1); replaceRange(h, p, a + (LRESULT)cur.size(), ""); sci(h, SCI_GOTOPOS, p); }
  else { string s = ind + mark; replaceRange(h, a, a + (LRESULT)lead, s); sci(h, SCI_GOTOPOS, a + s.size()); }
  sci(h, SCI_ENDUNDOACTION);
}

// ---------- pictures
static bool pngClsid(CLSID& id) {
  UINT n = 0, sz = 0; Gdiplus::GetImageEncodersSize(&n, &sz); if (!sz) return false;
  vector<BYTE> b(sz); auto e = (Gdiplus::ImageCodecInfo*)b.data(); Gdiplus::GetImageEncoders(n, sz, e);
  for (UINT i = 0; i < n; ++i) if (!wcscmp(e[i].MimeType, L"image/png")) { id = e[i].Clsid; return true; } return false;
}
static bool isPic(const wstring& p) { auto e = PathFindExtensionW(p.c_str()); for (auto x : { L".png", L".jpg", L".jpeg", L".gif", L".webp", L".bmp", L".svg" }) if (!_wcsicmp(e, x)) return true; return false; }
static string urlPath(const wstring& s) { string r; for (char ch : utf8(s)) { if (ch == ' ') r += "%20"; else if (ch == '\\') r += '/'; else if (ch == '(') r += "%28"; else if (ch == ')') r += "%29"; else r += ch; } return r; }
static wstring freeName(const wstring& dir, const wstring& stem, const wstring& ext) {
  wstring n = stem + ext; for (int i = 2; PathFileExistsW((dir + L"\\" + n).c_str()); ++i) n = stem + L"-" + std::to_wstring(i) + ext; return n;
}
// Returns true when the clipboard held a picture and it was handled.
static bool pastePicture() {
  wstring note = curPath(); if (!isMd(note) || PathIsRelativeW(note.c_str())) return false;
  UINT fPng = RegisterClipboardFormatW(L"PNG");
  if (IsClipboardFormatAvailable(CF_UNICODETEXT)) return false;
  bool files = IsClipboardFormatAvailable(CF_HDROP) != 0, bmp = IsClipboardFormatAvailable(CF_BITMAP) || IsClipboardFormatAvailable(fPng);
  if (!files && !bmp) return false;
  HWND h = sciH(); if (sci(h, SCI_GETREADONLY)) return false;
  wstring dir = note.substr(0, note.find_last_of(L'\\')) + L"\\" + g_imgDir;
  if (!OpenClipboard(g_msg)) return false;
  vector<wstring> src, out; bool err = false;
  if (files) {
    HDROP d = (HDROP)GetClipboardData(CF_HDROP); UINT n = d ? DragQueryFileW(d, ~0u, 0, 0) : 0;
    for (UINT i = 0; i < n; ++i) { wchar_t b[4096]; if (DragQueryFileW(d, i, b, 4096) && isPic(b)) src.push_back(b); }
    if (src.empty()) { CloseClipboard(); return false; }
  }
  SHCreateDirectoryExW(0, dir.c_str(), 0);
  if (files) {
    for (auto& s : src) {
      wstring nm = PathFindFileNameW(s.c_str()), ext = PathFindExtensionW(nm.c_str()), stem = nm.substr(0, nm.size() - ext.size());
      wstring to = freeName(dir, stem, ext); if (CopyFileW(s.c_str(), (dir + L"\\" + to).c_str(), TRUE)) out.push_back(to); else err = true;
    }
  } else {
    SYSTEMTIME t; GetLocalTime(&t); wchar_t st[64]; swprintf_s(st, L"%04d-%02d-%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    wstring nm = freeName(dir, st, L".png"), full = dir + L"\\" + nm; bool ok = false;
    HANDLE g = IsClipboardFormatAvailable(fPng) ? GetClipboardData(fPng) : nullptr;
    if (g) if (void* p = GlobalLock(g)) {
      HANDLE f = CreateFileW(full.c_str(), GENERIC_WRITE, 0, 0, CREATE_NEW, 0, 0); DWORD w = 0, n = (DWORD)GlobalSize(g);
      if (f != INVALID_HANDLE_VALUE) { ok = WriteFile(f, p, n, &w, 0) && w == n; CloseHandle(f); if (!ok) DeleteFileW(full.c_str()); }
      GlobalUnlock(g);
    }
    if (!ok) if (HBITMAP b = (HBITMAP)GetClipboardData(CF_BITMAP)) { Gdiplus::Bitmap im(b, nullptr); CLSID id; ok = pngClsid(id) && im.Save(full.c_str(), &id) == Gdiplus::Ok; }
    if (ok) out.push_back(nm); else err = true;
  }
  CloseClipboard();
  if (err) MessageBoxW(g_npp._nppHandle, (L"Не удалось сохранить картинку в папку\n" + dir).c_str(), L"MdNotes", MB_ICONWARNING);
  string s; for (auto& o : out) { if (!s.empty()) s += "\n"; s += "![](" + urlPath(g_imgDir + L"/" + o) + ")"; }
  if (!s.empty()) sci(h, SCI_REPLACESEL, 0, (LPARAM)s.c_str());
  return true;
}

// ---------- file panel
struct Entry { wstring name; bool dir; };
static bool skipDir(const wchar_t* n) { if (n[0] == L'.' || n[0] == L'$') return true; for (auto x : { L"node_modules", L"target", L"__pycache__", L"System Volume Information" }) if (!_wcsicmp(n, x)) return true; return false; }
static bool hasMd(const wstring& dir, int& budget) { // breadth is bounded: a huge folder is simply shown
  WIN32_FIND_DATAW d; HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, 0, FIND_FIRST_EX_LARGE_FETCH);
  if (f == INVALID_HANDLE_VALUE) return false; vector<wstring> sub; bool r = false;
  do { if (--budget <= 0) { r = true; break; }
    if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (!skipDir(d.cFileName) && !(d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) sub.push_back(d.cFileName); }
    else if (isMd(d.cFileName)) { r = true; break; } } while (FindNextFileW(f, &d));
  FindClose(f); for (auto& s : sub) { if (r) break; r = hasMd(dir + L"\\" + s, budget); } return r;
}
static vector<Entry> list(const wstring& dir) {
  vector<Entry> v; WIN32_FIND_DATAW d; HANDLE f = FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, 0, 0);
  if (f == INVALID_HANDLE_VALUE) return v;
  do { bool isd = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY; int budget = 4000;
    if (isd ? (!skipDir(d.cFileName) && hasMd(dir + L"\\" + d.cFileName, budget)) : isMd(d.cFileName)) v.push_back({ d.cFileName, isd }); } while (FindNextFileW(f, &d));
  FindClose(f);
  std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) { return a.dir != b.dir ? a.dir : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0; }); return v;
}
static wstring itemText(HTREEITEM i, LPARAM* lp = nullptr) { wchar_t b[1024] = L""; TVITEMW t{}; t.mask = TVIF_TEXT | TVIF_PARAM; t.hItem = i; t.pszText = b; t.cchTextMax = 1024; TreeView_GetItem(g_tree, &t); if (lp) *lp = t.lParam; return b; }
static wstring itemPath(HTREEITEM i) { wstring p; for (; i; i = TreeView_GetParent(g_tree, i)) p = L"\\" + itemText(i) + p; return g_root + p; }
static void fill(HTREEITEM par, const wstring& dir) {
  for (auto& e : list(dir)) { TVINSERTSTRUCTW s{}; s.hParent = par; s.hInsertAfter = TVI_LAST; s.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
    s.item.pszText = (LPWSTR)e.name.c_str(); s.item.lParam = e.dir; s.item.cChildren = e.dir; s.item.iImage = s.item.iSelectedImage = e.dir ? 0 : 1; TreeView_InsertItem(g_tree, &s); }
}
static HTREEITEM child(HTREEITEM p, const wstring& n) { for (HTREEITEM i = p ? TreeView_GetChild(g_tree, p) : TreeView_GetRoot(g_tree); i; i = TreeView_GetNextSibling(g_tree, i)) if (!_wcsicmp(itemText(i).c_str(), n.c_str())) return i; return 0; }
static HTREEITEM reveal(const wstring& path, bool select) {
  if (path.size() <= g_root.size() + 1 || _wcsnicmp(path.c_str(), g_root.c_str(), g_root.size()) || path[g_root.size()] != L'\\') return 0;
  HTREEITEM cur = 0; size_t a = g_root.size() + 1;
  while (true) { size_t b = path.find(L'\\', a); HTREEITEM n = child(cur, path.substr(a, b == wstring::npos ? b : b - a)); if (!n) return 0; cur = n; if (b == wstring::npos) break; TreeView_Expand(g_tree, cur, TVE_EXPAND); a = b + 1; }
  if (select) { TreeView_SelectItem(g_tree, cur); TreeView_EnsureVisible(g_tree, cur); } return cur;
}
static void expanded(HTREEITEM i, vector<wstring>& v) { for (; i; i = TreeView_GetNextSibling(g_tree, i)) if (TreeView_GetItemState(g_tree, i, TVIS_EXPANDED) & TVIS_EXPANDED) { v.push_back(itemPath(i)); expanded(TreeView_GetChild(g_tree, i), v); } }
static void refresh() {
  if (!g_tree) return; vector<wstring> ex; expanded(TreeView_GetRoot(g_tree), ex);
  SendMessageW(g_tree, WM_SETREDRAW, FALSE, 0); TreeView_DeleteAllItems(g_tree); fill(0, g_root);
  for (auto& p : ex) if (HTREEITEM i = reveal(p, false)) TreeView_Expand(g_tree, i, TVE_EXPAND);
  reveal(curPath(), true); SendMessageW(g_tree, WM_SETREDRAW, TRUE, 0); InvalidateRect(g_tree, 0, TRUE);
}
static void panelColors() {
  if (!g_tree) return; bool dark = npp(NPPM_ISDARKMODEENABLED) != 0; COLORREF bg = dark ? RGB(33, 33, 33) : RGB(246, 246, 246);
  TreeView_SetBkColor(g_tree, bg); TreeView_SetTextColor(g_tree, dark ? RGB(210, 210, 210) : RGB(34, 34, 34));
  SetWindowTheme(g_tree, dark ? L"DarkMode_Explorer" : L"Explorer", 0);
  if (g_brush) DeleteObject(g_brush); g_brush = CreateSolidBrush(bg); InvalidateRect(g_panel, 0, TRUE);
}
static void chooseRoot() {
  IFileOpenDialog* d = 0; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, 0, CLSCTX_ALL, IID_PPV_ARGS(&d)))) return;
  d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM); IShellItem* it = 0; PWSTR p = 0;
  if (SUCCEEDED(d->Show(g_npp._nppHandle)) && SUCCEEDED(d->GetResult(&it))) { if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p))) { g_root = p; while (!g_root.empty() && g_root.back() == L'\\') g_root.pop_back(); iniSet(L"Root", g_root); CoTaskMemFree(p); if (g_tree) { TreeView_DeleteAllItems(g_tree); refresh(); } } it->Release(); }
  d->Release();
}
static void act(HTREEITEM i, bool toggle) { if (!i) return; LPARAM dir; itemText(i, &dir); if (dir) { if (toggle) TreeView_Expand(g_tree, i, TVE_TOGGLE); } else npp(NPPM_DOOPEN, 0, (LPARAM)itemPath(i).c_str()); }
static void check(int f, bool on);
static LRESULT CALLBACK panelProc(HWND w, UINT m, WPARAM a, LPARAM l) {
  switch (m) {
  case WM_SIZE: if (g_tree) MoveWindow(g_tree, 0, 0, LOWORD(l), HIWORD(l), TRUE); return 0;
  case WM_ERASEBKGND: if (g_brush) { RECT r; GetClientRect(w, &r); FillRect((HDC)a, &r, g_brush); return 1; } break;
  case WM_SETFOCUS: SetFocus(g_tree); return 0;
  case WM_NOTIFY: { auto n = (NMHDR*)l; if (n->hwndFrom == g_npp._nppHandle && LOWORD(n->code) == 1051 /*DMN_CLOSE*/) { g_panelOn = false; check(F_PANEL, false); iniSet(L"Panel", L"0"); return 0; } if (n->hwndFrom != g_tree) break;
    if (n->code == TVN_ITEMEXPANDINGW) { auto t = (NMTREEVIEWW*)l; if (t->action == TVE_EXPAND && !TreeView_GetChild(g_tree, t->itemNew.hItem)) fill(t->itemNew.hItem, itemPath(t->itemNew.hItem)); return 0; }
    if (n->code == NM_CLICK || n->code == NM_RCLICK) { TVHITTESTINFO h{}; GetCursorPos(&h.pt); POINT sp = h.pt; ScreenToClient(g_tree, &h.pt); HTREEITEM i = TreeView_HitTest(g_tree, &h);
      if (n->code == NM_CLICK) { if (h.flags & TVHT_ONITEM) act(i, true); return 0; }
      HMENU mn = CreatePopupMenu(); if (i) AppendMenuW(mn, 0, 1, L"Показать в Проводнике"); AppendMenuW(mn, 0, 2, L"Обновить (F5)"); AppendMenuW(mn, 0, 3, L"Выбрать папку…");
      int c = TrackPopupMenu(mn, TPM_RETURNCMD, sp.x, sp.y, 0, w, 0); DestroyMenu(mn);
      if (c == 1) { wstring arg = L"/select,\"" + itemPath(i) + L"\""; ShellExecuteW(0, 0, L"explorer.exe", arg.c_str(), 0, SW_SHOW); } else if (c == 2) refresh(); else if (c == 3) chooseRoot(); return 1; }
    if (n->code == NM_DBLCLK) return 1;
    if (n->code == NM_RETURN) { act(TreeView_GetSelection(g_tree), true); return 1; }
    if (n->code == TVN_KEYDOWN && ((NMTVKEYDOWN*)l)->wVKey == VK_F5) refresh();
    break; }
  }
  return DefWindowProcW(w, m, a, l);
}
static void check(int f, bool on) { npp(NPPM_SETMENUITEMCHECK, g_fn[f]._cmdID, on); }
static void showPanel(bool on) {
  if (on && !g_registered) {
    WNDCLASSW c{}; c.lpfnWndProc = panelProc; c.hInstance = g_inst; c.lpszClassName = L"MdNotesPanel"; c.hCursor = LoadCursor(0, IDC_ARROW); RegisterClassW(&c);
    g_panel = CreateWindowExW(WS_EX_CONTROLPARENT, c.lpszClassName, L"Заметки", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 230, 400, g_npp._nppHandle, 0, g_inst, 0);
    g_tree = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TVS_HASBUTTONS | TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_TRACKSELECT, 0, 0, 230, 400, g_panel, (HMENU)1, g_inst, 0);
    TreeView_SetExtendedStyle(g_tree, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
    g_il = ImageList_Create(16, 16, ILC_COLOR32 | ILC_MASK, 2, 0); SHFILEINFOW fi{};
    for (int i = 0; i < 2; ++i) if (SHGetFileInfoW(i ? L"x.txt" : L"x", i ? FILE_ATTRIBUTE_NORMAL : FILE_ATTRIBUTE_DIRECTORY, &fi, sizeof fi, SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES)) { ImageList_AddIcon(g_il, fi.hIcon); DestroyIcon(fi.hIcon); }
    TreeView_SetImageList(g_tree, g_il, TVSIL_NORMAL); HFONT f = CreateFontW(-15, 0, 0, 0, 0, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); SendMessageW(g_tree, WM_SETFONT, (WPARAM)f, 1); TreeView_SetItemHeight(g_tree, 24);
    static tTbData d; d.hClient = g_panel; d.pszName = L"Заметки"; d.dlgID = F_PANEL; d.uMask = DWS_DF_CONT_LEFT | DWS_USEOWNDARKMODE; d.pszModuleName = L"MdNotes.dll";
    npp(NPPM_DMMREGASDCKDLG, 0, (LPARAM)&d); g_registered = true; panelColors(); refresh();
  }
  if (g_registered) npp(on ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, (LPARAM)g_panel);
  g_panelOn = on; check(F_PANEL, on);
}
static void __cdecl cmdPanel() { showPanel(!g_panelOn); iniSet(L"Panel", g_panelOn ? L"1" : L"0"); }
static void __cdecl cmdRoot() { chooseRoot(); }
static void __cdecl cmdRefresh() { refresh(); }
static void __cdecl cmdAuto() { g_autosave = !g_autosave; iniSet(L"Autosave", g_autosave ? L"1" : L"0"); check(F_AUTOSAVE, g_autosave); }

static void __cdecl cmdLive() { g_live = !g_live; iniSet(L"Live", g_live ? L"1" : L"0"); check(F_LIVE, g_live); applyStyle(); }

// ---------- toolbar button
static HICON panelIcon(COLORREF c) {
  Gdiplus::Bitmap b(32, 32, PixelFormat32bppARGB); { Gdiplus::Graphics g(&b); Gdiplus::Color k(255, GetRValue(c), GetGValue(c), GetBValue(c)); Gdiplus::Pen p(k, 2.5f); Gdiplus::SolidBrush f(Gdiplus::Color(255, 168, 130, 255)); g.FillRectangle(&f, 5, 6, 8, 20); g.DrawRectangle(&p, 4, 5, 24, 22); g.DrawLine(&p, 13, 5, 13, 27); }
  HICON i = 0; b.GetHICON(&i); return i;
}
static void addButton() {
  if (!g_gdi) { Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&g_gdi, &gi, 0); }
  static toolbarIconsWithDarkMode t; t.hToolbarIcon = panelIcon(RGB(60, 60, 60)); t.hToolbarIconDarkMode = panelIcon(RGB(215, 215, 215));
  Gdiplus::Bitmap b(16, 16, PixelFormat32bppRGB); { Gdiplus::Graphics g(&b); g.Clear(Gdiplus::Color(240, 240, 240)); Gdiplus::Pen p(Gdiplus::Color(60, 60, 60)); g.DrawRectangle(&p, 1, 2, 13, 11); g.DrawLine(&p, 5, 2, 5, 13); } b.GetHBITMAP(Gdiplus::Color(240, 240, 240), &t.hToolbarBmp);
  npp(NPPM_ADDTOOLBARICON_FORDARKMODE, g_fn[F_PANEL]._cmdID, (LPARAM)&t);
}
static BOOL CALLBACK findBar(HWND w, LPARAM l) { wchar_t c[64]; GetClassNameW(w, c, 64); if (!wcscmp(c, TOOLBARCLASSNAMEW) && SendMessageW(w, TB_COMMANDTOINDEX, g_fn[F_PANEL]._cmdID, 0) >= 0) { *(HWND*)l = w; return FALSE; } return TRUE; }
static void moveButton() { // first place on the left, right above the panel
  HWND t = 0; EnumChildWindows(g_npp._nppHandle, findBar, (LPARAM)&t); if (!t) return; LRESULT i = SendMessageW(t, TB_COMMANDTOINDEX, g_fn[F_PANEL]._cmdID, 0); if (i > 0) SendMessageW(t, TB_MOVEBUTTON, i, 0); check(F_PANEL, g_panelOn);
}

// ---------- windows
static LRESULT CALLBACK msgProc(HWND w, UINT m, WPARAM a, LPARAM l) {
  switch (m) {
  case WM_TIMER: if (a == T_IDLE) autosave(); return 0;
  case M_SAVE: autosave(); return 0;
  case M_SYNC: if (!g_down) { syncStamp(); saveOthers(); } return 0;
  case M_LIST: continueList(); return 0;
  case M_STYLE: if (!g_down) applyStyle(); return 0;
  case M_ACTIVE: if (!g_down) { updateActive((int)a); placeImages((int)a); } return 0;
  case M_TOOLBAR: moveButton(); return 0;
  case M_DIAGRAM: diagramDone(a != 0); return 0;
  }
  return DefWindowProcW(w, m, a, l);
}
static LRESULT CALLBACK nppProc(HWND w, UINT m, WPARAM a, LPARAM l, UINT_PTR, DWORD_PTR) {
  if (m == WM_COMMAND && LOWORD(a) == CMD_PASTE) { HWND f = GetFocus(); if ((f == g_npp._scintillaMainHandle || f == g_npp._scintillaSecondHandle) && pastePicture()) return 0; }
  if (m == WM_CLOSE && g_ready) { autosave(); saveOthers(); }
  if (m == WM_ACTIVATEAPP && a && g_ready) g_found.clear();
  if (m == WM_ACTIVATEAPP && g_ready) PostMessageW(g_msg, a ? M_SYNC : M_SAVE, 0, 0);
  return DefSubclassProc(w, m, a, l);
}
static void start() {
  WNDCLASSW c{}; c.lpfnWndProc = msgProc; c.hInstance = g_inst; c.lpszClassName = L"MdNotesMsg"; RegisterClassW(&c);
  g_msg = CreateWindowExW(0, c.lpszClassName, 0, 0, 0, 0, 0, 0, HWND_MESSAGE, 0, g_inst, 0);
  if (!g_gdi) { Gdiplus::GdiplusStartupInput gi; Gdiplus::GdiplusStartup(&g_gdi, &gi, 0); }
  SetWindowSubclass(g_npp._nppHandle, nppProc, 1, 0);
  for (int v = 0; v < 2; ++v) { SetWindowSubclass(view(v), sciProc, 1, v); SetWindowLongPtrW(view(v), GWL_STYLE, GetWindowLongPtrW(view(v), GWL_STYLE) | WS_CLIPCHILDREN); }
  { int m = 0; if (npp(NPPM_ALLOCATEMARKER, 7, (LPARAM)&m) && m > 0) g_mark = m; }
  g_ready = true; check(F_AUTOSAVE, g_autosave); check(F_LIVE, g_live); PostMessageW(g_msg, M_TOOLBAR, 0, 0);
  if (iniStr(L"Panel", L"1") == L"1" && !g_panelOn) showPanel(true);
  PostMessageW(g_msg, M_STYLE, 0, 0); PostMessageW(g_msg, M_SYNC, 0, 0);
}

extern "C" __declspec(dllexport) void setInfo(NppData d) {
  g_npp = d; wchar_t b[MAX_PATH * 4]; npp(NPPM_GETPLUGINSCONFIGDIR, MAX_PATH * 4, (LPARAM)b); g_ini = wstring(b) + L"\\MdNotes.ini";
  g_root = iniStr(L"Root", L""); if (g_root.empty()) { wchar_t p[MAX_PATH]; SHGetFolderPathW(0, CSIDL_PERSONAL, 0, 0, p); g_root = p; }
  g_imgDir = iniStr(L"ImageFolder", L"images"); g_font = iniStr(L"Font", L"Segoe UI"); g_mono = iniStr(L"CodeFont", L"Consolas");
  g_size = std::clamp((int)GetPrivateProfileIntW(L"MdNotes", L"FontSize", 12, g_ini.c_str()), 6, 40);
  g_idle = std::clamp((int)GetPrivateProfileIntW(L"MdNotes", L"IdleSeconds", 5, g_ini.c_str()), 1, 600) * 1000;
  g_live = iniStr(L"Live", L"1") == L"1";
  g_maxW = std::clamp((int)GetPrivateProfileIntW(L"MdNotes", L"ImageMaxWidth", 700, g_ini.c_str()), 50, 4000); g_maxH = std::clamp((int)GetPrivateProfileIntW(L"MdNotes", L"ImageMaxHeight", 420, g_ini.c_str()), 50, 3000);
  { wstring d = g_imgDir + L";" + iniStr(L"ImageSearch", L""); size_t a = 0; while (a <= d.size()) { size_t b = d.find(L';', a); if (b == wstring::npos) b = d.size(); if (b > a) g_imgDirs.push_back(d.substr(a, b - a)); a = b + 1; } }
  g_autosave = iniStr(L"Autosave", L"1") == L"1";
  auto set = [](int i, const wchar_t* n, PFUNCPLUGINCMD f) { wcscpy_s(g_fn[i]._itemName, n); g_fn[i]._pFunc = f; };
  set(F_PANEL, L"Панель заметок", cmdPanel); set(F_ROOT, L"Выбрать папку заметок…", cmdRoot); set(F_REFRESH, L"Обновить список", cmdRefresh); set(F_AUTOSAVE, L"Автосохранение", cmdAuto); set(F_LIVE, L"Скрывать разметку вне текущей строки", cmdLive);
}
extern "C" __declspec(dllexport) const wchar_t* getName() { return L"MdNotes"; }
extern "C" __declspec(dllexport) FuncItem* getFuncsArray(int* n) { *n = F_COUNT; return g_fn; }
extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }
extern "C" __declspec(dllexport) BOOL isUnicode() { return TRUE; }
extern "C" __declspec(dllexport) void beNotified(SCNotification* n) {
  if (n->nmhdr.code == NPPN_TBMODIFICATION) { addButton(); return; }
  if (n->nmhdr.code == NPPN_READY) { start(); return; }
  if (!g_ready || g_down) return;
  switch (n->nmhdr.code) {
  case NPPN_SHUTDOWN: g_down = true; KillTimer(g_msg, T_IDLE); RemoveWindowSubclass(g_npp._nppHandle, nppProc, 1); for (int v = 0; v < 2; ++v) { RemoveWindowSubclass(view(v), sciProc, 1); dropImages(v); } break;
  case NPPN_BUFFERACTIVATED: applyStyle(); PostMessageW(g_msg, M_SYNC, 0, 0); if (g_tree) reveal(curPath(), true);
    if (sci(sciH(), SCI_GETMODIFY)) SetTimer(g_msg, T_IDLE, g_idle, 0); break;
  case NPPN_LANGCHANGED: case NPPN_WORDSTYLESUPDATED: PostMessageW(g_msg, M_STYLE, 0, 0); break;
  case NPPN_TOOLBARICONSETCHANGED: PostMessageW(g_msg, M_TOOLBAR, 0, 0); break;
  case NPPN_DARKMODECHANGED: PostMessageW(g_msg, M_TOOLBAR, 0, 0); panelColors(); PostMessageW(g_msg, M_STYLE, 0, 0); break;
  case NPPN_FILESAVED: { PostMessageW(g_msg, M_SYNC, 0, 0); wstring p = curPath(); if (g_tree && isMd(p) && !_wcsnicmp(p.c_str(), g_root.c_str(), g_root.size()) && !reveal(p, false)) refresh(); break; }
  case SCN_SAVEPOINTLEFT: { wstring p = curPath(); if (isMd(p)) g_dirty[key(p)] = p; break; }
  case SCN_SAVEPOINTREACHED: g_dirty.erase(key(curPath())); PostMessageW(g_msg, M_SYNC, 0, 0); break;
  case SCN_MODIFIED: if (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)) SetTimer(g_msg, T_IDLE, g_idle, 0); break;
  case SCN_UPDATEUI: { int v = n->nmhdr.hwndFrom == g_npp._scintillaSecondHandle && g_npp._scintillaSecondHandle != g_npp._scintillaMainHandle; if (!g_lex[v]) break;
    if (n->updated & SC_UPDATE_CONTENT) scanImages(v); updateActive(v); break; }
  case SCN_ZOOM: for (int v = 0; v < 2; ++v) if (g_lex[v]) scanImages(v); break;
  case SCN_CHARADDED: if (n->ch == '\n') PostMessageW(g_msg, M_LIST, 0, 0); break;
  }
}
BOOL APIENTRY DllMain(HINSTANCE h, DWORD r, LPVOID) { if (r == DLL_PROCESS_ATTACH) g_inst = h; return TRUE; }
