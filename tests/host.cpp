// Fake Notepad++ on a private window station (own clipboard, nothing visible) exercising MdNotes.dll.
#define UNICODE
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <string>
#include <fstream>
#include <sstream>
#include <filesystem>
#include "PluginInterface.h"
namespace fs = std::filesystem; using std::string; using std::wstring;
static HWND main_, sci_; static wstring path_, cfg_; static int saves, fails, uis; static bool quiet; static wstring opened, savedOther; static void(__cdecl* note)(SCNotification*); static void*(__stdcall* mk)(const char*);
static string slurp(const wstring& p) { std::ifstream f(p, std::ios::binary); std::stringstream s; s << f.rdbuf(); return s.str(); }
static void spit(const wstring& p, const string& s) { std::ofstream f(p, std::ios::binary); f << s; }
static LRESULT S(UINT m, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(sci_, m, w, l); }
static string text() { return string((char*)S(SCI_GETCHARACTERPOINTER), (size_t)S(SCI_GETLENGTH)); }
static void fire(UINT c) { SCNotification n{}; n.nmhdr.code = c; n.nmhdr.hwndFrom = main_; note(&n); }
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  if (m == WM_NOTIFY && ((NMHDR*)l)->code == SCN_UPDATEUI) ++uis;
  if (m == WM_NOTIFY && quiet) return 0;
  if (m == WM_NOTIFY && note && ((NMHDR*)l)->hwndFrom == sci_) { note((SCNotification*)l); return 0; }
  if (m == WM_CLOSE) return 0;
  switch (m) {
  case NPPM_GETCURRENTSCINTILLA: *(int*)l = 0; return TRUE;
  case NPPM_GETPLUGINSCONFIGDIR: wcscpy_s((wchar_t*)l, 1000, cfg_.c_str()); return TRUE;
  case NPPM_GETFULLCURRENTPATH: wcscpy_s((wchar_t*)l, 1000, path_.c_str()); return TRUE;
  case NPPM_CREATELEXER: return (LRESULT)mk("markdown");
  case NPPM_ISDARKMODEENABLED: return TRUE;
  case NPPM_ALLOCATEMARKER: *(int*)l = 1; return TRUE;
  case NPPM_SAVEFILE: savedOther = (wchar_t*)l; spit(savedOther, "saved"); return TRUE;
  case NPPM_DOOPEN: opened = (wchar_t*)l; return TRUE;
  case NPPM_SAVECURRENTFILE: ++saves; spit(path_, text()); S(SCI_SETSAVEPOINT); fire(NPPN_FILESAVED); return TRUE;
  }
  return DefWindowProcW(h, m, w, l);
}
static void pump(DWORD ms) { DWORD e = GetTickCount() + ms; MSG m; do { while (PeekMessageW(&m, 0, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); } Sleep(5); } while (GetTickCount() < e); }
static void ok(bool b, const char* n) { printf("%s  %s\n", b ? "PASS" : "FAIL", n); if (!b) ++fails; fflush(stdout); }
static void open(const wstring& p) { path_ = p; string s = slurp(p); LRESULT mk0 = S(SCI_GETMODEVENTMASK); S(SCI_SETMODEVENTMASK, 0); quiet = true; S(SCI_CLEARALL); S(SCI_ADDTEXT, s.size(), (LPARAM)s.data()); S(SCI_EMPTYUNDOBUFFER); S(SCI_SETSAVEPOINT); quiet = false; S(SCI_SETMODEVENTMASK, mk0); fire(NPPN_BUFFERACTIVATED); pump(50); }
static string enter(const string& s) { S(SCI_CLEARALL); S(SCI_ADDTEXT, s.size(), (LPARAM)s.data()); S(SCI_NEWLINE); pump(40); return text(); }
static void clip(UINT f, HANDLE h) { OpenClipboard(main_); EmptyClipboard(); SetClipboardData(f, h); CloseClipboard(); }
static HANDLE glob(const void* p, size_t n) { HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, n); memcpy(GlobalLock(g), p, n); GlobalUnlock(g); return g; }
static int files(const wstring& d) { int n = 0; std::error_code e; for (auto& x : fs::directory_iterator(d, e)) { (void)x; ++n; } return n; }
int main() {
  HWINSTA ws = CreateWindowStationW(0, 0, WINSTA_ALL_ACCESS, 0); if (!ws || !SetProcessWindowStation(ws)) { printf("no winsta %lu\n", GetLastError()); return 2; }
  HDESK dk = CreateDesktopW(L"t", 0, 0, 0, GENERIC_ALL, 0); if (!dk || !SetThreadDesktop(dk)) { printf("no desktop\n"); return 2; }
  CoInitialize(0); wstring base = fs::current_path().wstring(), w = base + L"\\work"; fs::remove_all(w); fs::create_directories(w + L"\\sub\\deep"); fs::create_directories(w + L"\\nomd"); cfg_ = w;
  spit(w + L"\\nomd\\a.txt", "x"); spit(w + L"\\sub\\deep\\b.md", "b"); spit(w + L"\\plain.txt", "t");
  WritePrivateProfileStringW(L"MdNotes", L"Root", w.c_str(), (w + L"\\MdNotes.ini").c_str()); WritePrivateProfileStringW(L"MdNotes", L"IdleSeconds", L"1", (w + L"\\MdNotes.ini").c_str());
  LoadLibraryW((base + L"\\Scintilla.dll").c_str()); mk = (decltype(mk))GetProcAddress(LoadLibraryW((base + L"\\lexilla.dll").c_str()), "CreateLexer");
  WNDCLASSW c{}; c.lpfnWndProc = proc; c.lpszClassName = L"fake"; RegisterClassW(&c);
  main_ = CreateWindowW(L"fake", L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 800, 600, 0, 0, 0, 0); sci_ = CreateWindowW(L"Scintilla", L"", WS_CHILD | WS_VISIBLE, 0, 0, 800, 600, main_, 0, 0, 0); S(SCI_SETCODEPAGE, SC_CP_UTF8); S(SCI_SETEOLMODE, SC_EOL_LF);
  HMODULE d = LoadLibraryW((base + L"\\MdNotes.dll").c_str()); if (!d || !sci_ || !mk) { printf("load failed %lu\n", GetLastError()); return 2; }
  note = (decltype(note))GetProcAddress(d, "beNotified"); ((void(__cdecl*)(NppData))GetProcAddress(d, "setInfo"))({ main_, sci_, CreateWindowW(L"Scintilla", L"", WS_CHILD, 0, 0, 10, 10, main_, 0, 0, 0) }); int nf; ((PFUNCGETFUNCSARRAY)GetProcAddress(d, "getFuncsArray"))(&nf);
  wstring n1 = w + L"\\заметка.md"; spit(n1, "# Привет\n"); path_ = n1; fire(NPPN_READY); open(n1);
  ok(S(SCI_GETWRAPMODE) == 1, "word wrap on for md");
  ok(enter("- a") == "- a\n- ", "list continues"); ok(enter("  - [x] a") == "  - [x] a\n  - [ ] ", "task continues unchecked"); ok(enter("9. a") == "9. a\n10. ", "numbers continue");
  ok(enter("- a\n- ") == "- a\n", "empty item ends list"); ok(enter("**bold** x") == "**bold** x\n", "bold line is not a list"); ok(enter("просто текст") == "просто текст\n", "plain text untouched"); ok(enter("---") == "---\n", "rule untouched");
  { string s = "- ab"; S(SCI_CLEARALL); S(SCI_ADDTEXT, 4, (LPARAM)s.data()); S(SCI_GOTOPOS, 3); S(SCI_NEWLINE); pump(40); ok(text() == "- a\n- b", "split item keeps tail"); }
  // live markup
  { auto render = [&](const char* md, int line) { S(SCI_CLEARALL); S(SCI_ADDTEXT, strlen(md), (LPARAM)md); S(SCI_GOTOPOS, S(SCI_POSITIONFROMLINE, line)); pump(60); S(SCI_COLOURISE, 0, -1); string r; for (LRESULT i = 0, n = S(SCI_GETLENGTH); i < n; ++i) if (S(SCI_GETSTYLEAT, i) != 13) r += (char)S(SCI_GETCHARAT, i); return r; };
    auto eq = [&](const char* md, int line, const char* want) { string g = render(md, line); ok(g == want, want); if (g != want) printf("   got: %s\n", g.c_str()); };
    open(n1); spit(n1, "# A\nb\n"); path_ = n1; S(SCI_CLEARALL); S(SCI_ADDTEXT, 6, (LPARAM)"# A\nb\n"); S(SCI_COLOURISE, 0, -1); S(SCI_SETILEXER, 0, (LPARAM)mk("null")); S(SCI_COLOURISE, 0, -1); S(SCI_GOTOPOS, 5); fire(NPPN_BUFFERACTIVATED); ok(S(SCI_GETSTYLEAT, 0) == 13 && S(SCI_GETSTYLEAT, 2) == 1, "styles replaced after another lexer (tab switch)"); open(n1);
    eq("# A\n## B *c*\n", 1, "A\n## B *c*\n"); eq("# A\n## B *c*\n", 0, "# A\nB c\n"); eq("# A\n## B *c*\n", 2, "A\nB c\n");
    eq("a **b** _c_ ~~d~~ ==e== `f`\n", 1, "a b c d e f\n"); eq("***x*** **y *z* w**\n", 1, "x y z w\n"); eq("snake_case_name 2*3*4 a * b * c\n", 1, "snake_case_name 234 a * b * c\n");
    eq("[t](http://x_y_z) [[Note]] [[Note|alias]]\n", 1, "t Note alias\n"); eq("http://a_b_c/d_e_f\n", 1, "http://a_b_c/d_e_f\n"); eq("```\n# **x**\n```\n**y**\n\n", 4, "```\n# **x**\n```\ny\n\n");
    eq("- [x] **d**\n1. _a_\n> *q*\n\n", 3, "x d\n1. a\n> q\n\n"); eq("---\nk: **v**\n---\n**t**\n\n", 4, "---\nk: **v**\n---\nt\n\n"); eq("| **a** | b |\n\n", 1, "| **a** | b |\n\n"); eq("a\n| a | b |\n|---|---|\n| c | d |\n\n", 0, "a\n\n\n\n\n"); eq("a\n| a | b |\n|---|---|\n| c | d |\n\n", 2, "a\n| a | b |\n|---|---|\n| c | d |\n\n"); eq("a\n\n---\nb\n", 0, "a\n\n\nb\n"); eq("a\n\n---\nb\n", 2, "a\n\n---\nb\n"); eq("x\n\nT *i*\n===\n", 0, "x\n\nT i\n\n"); eq("<https://a.b> [^1] %%c%%\n\n", 1, "https://a.b [^1] %%c%%\n\n"); eq("$x$ $5 and $6\n\n", 1, "x $5 and $6\n\n"); eq("> [!note] T\n\n", 1, "> [! T\n\n"); eq("\\*no\\* **open\n\n", 1, "*no* **open\n\n"); eq("#tag not heading\n\n", 1, "#tag not heading\n\n"); eq("**жирный** текст\n\n", 1, "жирный текст\n\n");
    render("**a**\n**b**\n**c**\n", 0); S(SCI_GOTOPOS, 7); pump(60); ok(S(SCI_GETSTYLEAT, 0) == 13 && S(SCI_GETSTYLEAT, 6) != 13 && S(SCI_GETSTYLEAT, 12) == 13, "markup follows the caret");
    string before = text(); ok(before == "**a**\n**b**\n**c**\n", "text itself is never changed");
    eq("<b>a</b> <U>b</U> x<sub>2</sub> <span style=\"c\">d</span> <a href=\"q.md\">e</a>\n\n", 1, "a b x2 d e\n\n"); eq("Vec<u8> a<b c>d <T>\n\n", 1, "Vec<u8> a<b c>d <T>\n\n"); eq("<b>open\n\n", 1, "<b>open\n\n"); eq("**<i>x</i>** `<b>y</b>`\n\n", 1, "x <b>y</b>\n\n"); eq("<b>a <b>c</b> d</b>\n", 1, "a c d\n");
    { const char* t = "x <u>ab</u> <s>c</s>\n\n"; render(t, 1); ok(S(SCI_INDICATORVALUEAT, 6, 5) && S(SCI_INDICATORVALUEAT, 5, 15) && !S(SCI_INDICATORVALUEAT, 6, 0), "underline and strike tags"); }
    { const char* t = "> [!warning] W\n> body\n\n> plain\n> [!Tip]\n> [!zzz] u\n\n"; render(t, 6); auto st = [&](int ln, int c) { return (int)S(SCI_GETSTYLEAT, S(SCI_POSITIONFROMLINE, ln) + c); }; ok(st(0, 0) == 76 + 7 && st(0, 2) == 50 + 7 && st(0, 13) == 63 + 7 && st(1, 0) == 76 + 7 && st(1, 2) == 0, "callout colours follow its type to the last line"); ok(st(3, 0) == 40 && st(3, 2) == 25, "plain quote stays a quote"); ok(st(4, 4) == 63 + 4 && st(5, 2) == 50, "type is the title when there is none; unknown type looks like a note"); ok((S(SCI_MARKERGET, 0) >> 1 & 127) == 8 && (S(SCI_MARKERGET, 1) >> 1 & 127) == 8 && !S(SCI_MARKERGET, 3), "callout background"); render("a\n", 0); ok(!S(SCI_MARKERGET, 0), "background removed"); }
    { const char* t = "intro\n# A\na\n## B\nb\n```\n# no\n```\n## C\nc\n# D\nd\nSet\n===\ne\n> [!note]- F\n> f\nafter\n"; render(t, 0); auto hd = [&](int l) { return (S(SCI_GETFOLDLEVEL, l) & SC_FOLDLEVELHEADERFLAG) != 0; }; auto lc = [&](int l) { return (int)S(SCI_GETLASTCHILD, l, -1); }; ok(!hd(0) && hd(1) && hd(3) && !hd(6) && hd(8) && hd(10) && hd(12) && !hd(13) && hd(15) && !hd(16), "fold points at headings and foldable callouts only"); ok(lc(1) == 9 && lc(3) == 7 && lc(8) == 9 && lc(10) == 11 && lc(15) == 16, "sections end where they should");
      S(SCI_TOGGLEFOLD, 1); SendMessageW(sci_, WM_PAINT, 0, 0); pump(60); ok(!S(SCI_GETLINEVISIBLE, 5) && S(SCI_GETLINEVISIBLE, 10), "section folds"); string z = text(); LRESULT d1 = S(SCI_GETDOCPOINTER), d2 = S(SCI_CREATEDOCUMENT); wstring p1 = path_; S(SCI_ADDREFDOCUMENT, 0, d1); S(SCI_SETDOCPOINTER, 0, d2); path_ = w + L"\\sub\\deep\\b.md"; SendMessageW(sci_, WM_PAINT, 0, 0); S(SCI_SETCODEPAGE, SC_CP_UTF8); S(SCI_ADDTEXT, 6, (LPARAM)"# q\nz\n"); fire(NPPN_BUFFERACTIVATED); SendMessageW(sci_, WM_PAINT, 0, 0); S(SCI_SETDOCPOINTER, 0, d1); S(SCI_RELEASEDOCUMENT, 0, d1); path_ = p1; SendMessageW(sci_, WM_PAINT, 0, 0); for (int i = 0; i < 18; ++i) S(SCI_SETFOLDLEVEL, i, 0x400); S(SCI_FOLDALL, 1); fire(NPPN_BUFFERACTIVATED); pump(60); ok(!S(SCI_GETLINEVISIBLE, 5) && S(SCI_GETLINEVISIBLE, 11) && text() == z, "folds survive a tab switch"); S(SCI_FOLDALL, 1); SendMessageW(sci_, WM_PAINT, 0, 0); pump(40); fire(NPPN_BUFFERACTIVATED); ok(S(SCI_GETLINEVISIBLE, 5) != 0, "unfolded stays unfolded"); }
    { render("x\n# T\n| a | b |\n|---|---|\n| c | d |\n\n# E\n", 0); SendMessageW(sci_, WM_PAINT, 0, 0); pump(60); bool was = FindWindowExW(sci_, 0, L"MdNotesPic", 0) != 0; S(SCI_TOGGLEFOLD, 1); SendMessageW(sci_, WM_PAINT, 0, 0); pump(60); bool now = FindWindowExW(sci_, 0, L"MdNotesPic", 0) != 0; ok(was && !now, "table hides with its section"); S(SCI_FOLDALL, 1); }
    { auto at = [&](const char* md, int pos) { S(SCI_CLEARALL); S(SCI_ADDTEXT, strlen(md), (LPARAM)md); S(SCI_GOTOPOS, pos); pump(60); S(SCI_COLOURISE, 0, -1); };
      at("- [ ] ab\n", 6); ok(S(SCI_GETSTYLEAT, 3) == 30 && S(SCI_GETSTYLEAT, 0) == 13, "checkbox drawn while the caret is in the text"); at("- [ ] ab\n", 6); S(SCI_GOTOPOS, 4); pump(60); ok(S(SCI_GETSTYLEAT, 3) == 28, "raw [ ] while the caret is inside it");
      at("- ab\n", 2); ok(S(SCI_GETSTYLEAT, 0) == 45, "bullet drawn"); S(SCI_GOTOPOS, 0); pump(60); ok(S(SCI_GETSTYLEAT, 0) != 45, "raw - when the caret is on it");
      auto click = [&](int pos, int dx, WPARAM k = 0) { LPARAM p = MAKELPARAM(S(SCI_POINTXFROMPOSITION, 0, pos) + dx, S(SCI_POINTYFROMPOSITION, 0, pos) + 8); SendMessageW(sci_, WM_LBUTTONDOWN, MK_LBUTTON | k, p); SendMessageW(sci_, WM_LBUTTONUP, k, p); pump(60); };
      at("x\n- [ ] ab\n1. [X] z\n", 0); UpdateWindow(sci_); click(5, 4); ok(text() == "x\n- [x] ab\n1. [X] z\n" && S(SCI_GETCURRENTPOS) == 0, "click ticks the box, caret stays"); ok(S(SCI_GETSTYLEAT, 8) == 26 && S(SCI_INDICATORVALUEAT, 5, 8), "ticked text is struck through"); click(5, 4); ok(text() == "x\n- [ ] ab\n1. [X] z\n", "second click unticks"); click(8, 2); ok(text() == "x\n- [ ] ab\n1. [X] z\n", "click on the text does not tick");
      spit(w + L"\\sub\\other note.md", "o"); at("x\n[go](sub/other%20note.md) and [[b]] [[none]]\n", 0); opened.clear(); click(4, 3); ok(opened == w + L"\\sub\\other note.md", "click opens a relative link"); opened.clear(); click(34, 2); ok(opened == w + L"\\sub\\deep\\b.md", "[[name]] is found in subfolders"); opened.clear(); click(42, 2); ok(opened.empty(), "missing note opens nothing"); S(SCI_GOTOPOS, 3); pump(60); click(4, 3); ok(opened.empty(), "on the edited line a click only moves the caret"); click(4, 3, MK_CONTROL); ok(!opened.empty(), "Ctrl+click opens it anyway");
      spit(w + L"\\evil.bat", "x"); at("x\n[go](evil.bat)\n", 0); opened.clear(); click(4, 3); ok(opened == w + L"\\evil.bat", "programs are opened as text, never run");
      at("x\n[go](#my-head)\n\n\n## My Head\n", 0); click(4, 3); ok(S(SCI_LINEFROMPOSITION, S(SCI_GETCURRENTPOS)) == 4, "link to a heading");
      at("x\n| aa | [b](sub/other%20note.md) |\n|---|:-:|\n| c<br>d | `q` **long words here** |\n", 0); SendMessageW(sci_, WM_PAINT, 0, 0); pump(60); HWND t = FindWindowExW(sci_, 0, L"MdNotesPic", 0); ok(t != 0, "table drawn"); if (t) { RECT r; GetWindowRect(t, &r); MapWindowPoints(0, sci_, (POINT*)&r, 2); printf("   table %ldx%ld\n", r.right - r.left, r.bottom - r.top); LPARAM p = MAKELPARAM(r.left + 14, r.bottom - 12); SendMessageW(sci_, WM_LBUTTONDOWN, MK_LBUTTON, p); SendMessageW(sci_, WM_LBUTTONUP, 0, p); pump(60); ok(S(SCI_LINEFROMPOSITION, S(SCI_GETCURRENTPOS)) == 3 && !FindWindowExW(sci_, 0, L"MdNotesPic", 0) && S(SCI_GETSTYLEAT, 4) != 13, "click on a cell opens its source row"); S(SCI_GOTOPOS, 0); pump(60); ok(S(SCI_GETSTYLEAT, 4) == 13, "table is drawn again when the caret leaves"); } }
    // pictures
    fs::create_directories(w + L"\\images"); { HBITMAP hb = CreateBitmap(300, 200, 1, 32, 0); (void)hb; string bmp(54 + 300 * 200 * 3, '\x40'); BITMAPFILEHEADER f{}; f.bfType = 0x4D42; f.bfOffBits = 54; f.bfSize = (DWORD)bmp.size(); BITMAPINFOHEADER bi{}; bi.biSize = 40; bi.biWidth = 300; bi.biHeight = 200; bi.biPlanes = 1; bi.biBitCount = 24; memcpy(&bmp[0], &f, 14); memcpy(&bmp[14], &bi, 40); spit(w + L"\\images\\p 1.bmp", bmp); }
    fire(NPPN_BUFFERACTIVATED); string r = render("x\n![[p 1.bmp]]\n![](images/p%201.bmp)\n![[missing.png]]\ny\n", 0); UpdateWindow(sci_); pump(80); ok(r == "x\n\n\n![[missing.png]]\ny\n", "found pictures hide their markup, missing do not"); if (r[2] != '\n') printf("   got: %s\n", r.c_str());
    int lh = (int)S(SCI_TEXTHEIGHT, 0); ok(S(SCI_ANNOTATIONGETLINES, 1) == (208 + lh - 1) / lh && S(SCI_ANNOTATIONGETLINES, 2) > 0 && !S(SCI_ANNOTATIONGETLINES, 3), "room reserved under pictures"); SendMessageW(sci_, WM_PAINT, 0, 0); pump(50);
    int wn = 0; for (HWND q = 0; (q = FindWindowExW(sci_, q, L"MdNotesPic", 0));) ++wn; ok(wn >= 1, "picture windows shown"); S(SCI_SETSAVEPOINT); S(SCI_GOTOPOS, 3); pump(50); ok(!S(SCI_GETMODIFY), "moving the caret does not mark the file as changed");
    render("no pictures\n", 0); wn = 0; for (HWND q = 0; (q = FindWindowExW(sci_, q, L"MdNotesPic", 0));) ++wn; ok(!wn, "picture windows removed");
    if (wchar_t* e = _wgetenv(L"MD_REAL")) { string big = slurp(e); LARGE_INTEGER q, a, b; QueryPerformanceFrequency(&q); auto ms = [&] { QueryPerformanceCounter(&b); double r = 1000.0 * (b.QuadPart - a.QuadPart) / q.QuadPart; QueryPerformanceCounter(&a); return r; }; S(SCI_CLEARALL); S(SCI_ADDTEXT, big.size(), (LPARAM)big.data()); S(SCI_GOTOPOS, 0); QueryPerformanceCounter(&a); fire(NPPN_BUFFERACTIVATED); UpdateWindow(sci_); printf("real note %zu KB: open %.1f ms", big.size() / 1024, ms()); pump(1500); int z = 0; for (LRESULT i = 0; i < S(SCI_GETLINECOUNT) && !z; ++i) { string s((size_t)S(SCI_LINELENGTH, i), 0); if (s.size() > 80) z = (int)i; } S(SCI_GOTOPOS, S(SCI_GETLINEENDPOSITION, z)); pump(100); uis = 0; QueryPerformanceCounter(&a); for (int i = 0; i < 50; ++i) { S(SCI_REPLACESEL, 0, (LPARAM)"x"); { SCNotification u{}; u.nmhdr.code = SCN_UPDATEUI; u.nmhdr.hwndFrom = sci_; u.updated = SC_UPDATE_CONTENT; note(&u); } } printf(", key %.2f ms (%d ui)", ms() / 50, uis); for (int i = 0; i < 50; ++i) { S(SCI_NEWLINE); { SCNotification u{}; u.nmhdr.code = SCN_UPDATEUI; u.nmhdr.hwndFrom = sci_; u.updated = SC_UPDATE_CONTENT; note(&u); } } printf(", enter %.2f ms\n", ms() / 50); }
    // speed on a big note
    string big; for (int i = 0; i < 4000; ++i) big += "## h\n- [ ] some **bold** text with `code` and [link](http://example.com) and more words here\n"; LARGE_INTEGER q, a, b; QueryPerformanceFrequency(&q); S(SCI_CLEARALL); S(SCI_ADDTEXT, big.size(), (LPARAM)big.data()); pump(500); QueryPerformanceCounter(&a); for (int i = 0; i < 200; ++i) { S(SCI_GOTOPOS, S(SCI_POSITIONFROMLINE, 4000)); S(SCI_ADDTEXT, 1, (LPARAM)"x"); UpdateWindow(sci_); } QueryPerformanceCounter(&b); printf("typing in %zu KB: %.2f ms per key\n", big.size() / 1024, 1000.0 * (b.QuadPart - a.QuadPart) / q.QuadPart / 200);
    fs::remove_all(w + L"\\images"); spit(n1, "# x\n"); open(n1); }
  // autosave
  open(n1); saves = 0; S(SCI_APPENDTEXT, 1, (LPARAM)"x"); pump(600); ok(saves == 0, "no save while typing pauses < idle"); S(SCI_APPENDTEXT, 1, (LPARAM)"y"); pump(700); ok(saves == 0, "timer restarts on typing"); pump(700); ok(saves == 1 && slurp(n1) == text(), "saved once when idle");
  pump(1500); ok(saves == 1, "no further saves without edits");
  S(SCI_APPENDTEXT, 1, (LPARAM)"z"); SendMessageW(main_, WM_ACTIVATEAPP, FALSE, 0); pump(50); ok(saves == 2, "saved on focus loss");
  Sleep(20); spit(n1, "EXTERNAL"); S(SCI_APPENDTEXT, 1, (LPARAM)"q"); pump(1400); ok(saves == 2 && slurp(n1) == "EXTERNAL", "external change is not overwritten");
  open(n1); S(SCI_APPENDTEXT, 1, (LPARAM)"!"); pump(1400); ok(saves == 3 && slurp(n1) == "EXTERNAL!", "autosave resumes after reload");
  { wstring n2 = w + L"\\sub\\deep\\b.md"; savedOther.clear(); S(SCI_APPENDTEXT, 1, (LPARAM)"k"); path_ = n2; string z = slurp(n2); HWND q = sci_; (void)q; open(n2); ok(savedOther == n1, "edited note is saved when another tab is opened"); savedOther.clear(); open(n1); ok(savedOther.empty(), "untouched note is not rewritten on tab switch");
    S(SCI_APPENDTEXT, 1, (LPARAM)"k"); Sleep(20); spit(n1, "OUTSIDE"); savedOther.clear(); open(n2); ok(savedOther.empty() && slurp(n1) == "OUTSIDE", "background save respects outside changes"); }
  open(w + L"\\plain.txt"); int sv = saves; ok(S(SCI_GETWRAPMODE) == 0, "wrap restored for txt"); S(SCI_APPENDTEXT, 1, (LPARAM)"x"); pump(1400); ok(saves == sv, "txt is not autosaved"); ok(enter("- a") == "- a\n", "txt lists untouched");
  // pictures
  open(n1); SetForegroundWindow(main_); SetFocus(sci_); printf("focus ok: %d\n", GetFocus() == sci_);
  auto paste = [&] { SetFocus(sci_); SendMessageW(main_, WM_COMMAND, 42005, 0); pump(30); };
  wstring im = w + L"\\images"; HDC dc = GetDC(0); HBITMAP b = CreateBitmap(40, 30, 1, 32, 0); ReleaseDC(0, dc); S(SCI_CLEARALL); clip(CF_BITMAP, b); paste();
  ok(text().rfind("![](images/", 0) == 0 && files(im) == 1, "bitmap pasted"); for (auto& x : fs::directory_iterator(im)) ok(slurp(x.path().wstring()).compare(1, 3, "PNG") == 0, "bitmap saved as real PNG");
  S(SCI_CLEARALL); clip(RegisterClipboardFormatW(L"PNG"), glob("\x89PNGabcd", 8)); paste(); ok(files(im) == 2, "PNG format pasted, name not reused");
  wstring pic = w + L"\\моя (1).png"; spit(pic, "\x89PNG"); { string buf(sizeof(DROPFILES), 0); auto df = (DROPFILES*)&buf[0]; df->pFiles = sizeof(DROPFILES); df->fWide = TRUE; buf.append((char*)pic.c_str(), (pic.size() + 1) * 2); buf.append(2, 0); S(SCI_CLEARALL); clip(CF_HDROP, glob(buf.data(), buf.size())); paste(); }
  ok(text() == (const char*)u8"![](images/моя%20%281%29.png)" && files(im) == 3, "copied file pasted"); 
  S(SCI_CLEARALL); clip(CF_UNICODETEXT, glob(L"hi", 6)); paste(); ok(text().empty() && files(im) == 3, "text paste left to Notepad++");
  // tree
  HWND pn = FindWindowExW(main_, 0, L"MdNotesPanel", 0), tr = FindWindowExW(pn, 0, L"SysTreeView32", 0); ok(tr != 0, "panel created"); string names;
  for (HTREEITEM i = (HTREEITEM)SendMessageW(tr, TVM_GETNEXTITEM, TVGN_ROOT, 0); i; i = (HTREEITEM)SendMessageW(tr, TVM_GETNEXTITEM, TVGN_NEXT, (LPARAM)i)) { wchar_t t[200]; TVITEMW v{}; v.mask = TVIF_TEXT; v.hItem = i; v.pszText = t; v.cchTextMax = 200; SendMessageW(tr, TVM_GETITEMW, 0, (LPARAM)&v); names += (char)('0' + wcslen(t) % 10); names += t[0] == L's' ? "sub," : t[0] == L'з' ? "note," : "other,"; }
  ok(names == "3sub,0note,", "tree lists only md and folders with md"); printf("%d failed\n", fails); fflush(stdout);
  open(n1); { int k = saves; S(SCI_APPENDTEXT, 1, (LPARAM)"c"); SendMessageW(main_, WM_CLOSE, 0, 0); printf("%s  saved on close\n", saves == k + 1 ? "PASS" : "FAIL"); fflush(stdout); }
  TerminateProcess(GetCurrentProcess(), fails ? 1 : 0);
}

