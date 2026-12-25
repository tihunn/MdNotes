// Live Markdown: a lexer that hides markup on every line except the one with the caret.
#pragma once
#include "ILexer.h"
enum St { S_TEXT, S_H1, S_H2, S_H3, S_H4, S_H5, S_H6, S_HM1, S_HM2, S_HM3, S_HM4, S_HM5, S_HM6, S_HID, S_STRONG, S_EM, S_BI, S_STRIKE, S_MARK, S_CODE, S_FENCE, S_FMARK, S_LINK, S_SYM, S_BULLET, S_QUOTE, S_DONE, S_TABLE, S_TASK, S_PAD, S_BOX, S_BOXX, /* 32..39 belong to Scintilla */ S_QBAR = 40, S_TAG, S_CMT, S_CALL, S_MATH, S_DOT, S_SMALL, S_UND, S_BR, S_CI = 50, S_CT = 63, S_CB = 76 }; // icon, title and bar of each callout kind
enum { KINDS = 13 };
static const int IND_STRIKE = 5, IND_UNDER = 6;
static const int ST_CALL = 20, ST_FOLD = 1 << 26; // line state: low bits = fence, then callout kind + 1, then "callout can be folded"
static bool sameNoCase(const std::string& a, const char* b) { return !_stricmp(a.c_str(), b); }
static int calloutKind(const std::string& t) { // the same names and groups as in Obsidian; unknown names look like a note
  static const char* n[KINDS][4] = { { "note" }, { "abstract", "summary", "tldr" }, { "info" }, { "todo" }, { "tip", "hint", "important" }, { "success", "check", "done" }, { "question", "help", "faq" }, { "warning", "caution", "attention" }, { "failure", "fail", "missing" }, { "danger", "error" }, { "bug" }, { "example" }, { "quote", "cite" } };
  for (int i = 0; i < KINDS; ++i) for (auto* x : n[i]) if (x && sameNoCase(t, x)) return i; return 0;
}
static size_t quoteEnd(const std::string& s) { size_t p = 0, q = 0; while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p; if (p > 3) return 0; while (p < s.size() && s[p] == '>') { q = ++p; while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p; } return q ? p : 0; }
// Callout bits of a line, given those of the line before.
static int calloutState(const std::string& s, int prev) {
  size_t p = quoteEnd(s); if (!p) return 0;
  if (s.compare(p, 2, "[!") == 0) { size_t e = s.find(']', p); if (e != std::string::npos && e > p + 2) return ((calloutKind(s.substr(p + 2, e - p - 2)) + 1) << ST_CALL) | (e + 1 < s.size() && (s[e + 1] == '-' || s[e + 1] == '+') ? ST_FOLD : 0); }
  return prev & ((31 << ST_CALL) | ST_FOLD);
}
static int headingLevel(const std::string& s) { size_t i = 0; while (i < s.size() && s[i] == ' ') ++i; size_t h = i; while (h < s.size() && s[h] == '#') ++h; size_t k = h - i; return i < 4 && k && k <= 6 && (h == s.size() || s[h] == ' ' || s[h] == '\t') ? (int)k : 0; }

// HTML tag at s[i]. Only tags with a known meaning count, so Vec<u8> or a < b stay plain text.
struct Tag { std::string name; bool close = false; size_t end = 0; int st = -1; };
static bool tagAt(const std::string& s, size_t i, Tag& t) {
  if (i >= s.size() || s[i] != '<') return false; size_t e = i + 1; t.close = e < s.size() && s[e] == '/'; if (t.close) ++e; size_t a = e; while (e < s.size() && isalnum((unsigned char)s[e])) ++e; if (e == a || e >= s.size() || (s[e] != '>' && s[e] != ' ' && s[e] != '/')) return false;
  t.name = s.substr(a, e - a); for (auto& c : t.name) c = (char)tolower((unsigned char)c); size_t q = s.find('>', e); if (q == std::string::npos) return false; t.end = q + 1;
  static const std::map<std::string, int> m = { { "b", S_STRONG }, { "strong", S_STRONG }, { "summary", S_STRONG }, { "i", S_EM }, { "em", S_EM }, { "cite", S_EM }, { "var", S_EM }, { "s", S_STRIKE }, { "del", S_STRIKE }, { "strike", S_STRIKE }, { "u", S_UND }, { "ins", S_UND }, { "mark", S_MARK }, { "code", S_CODE }, { "kbd", S_CODE }, { "samp", S_CODE }, { "tt", S_CODE }, { "sub", S_SMALL }, { "sup", S_SMALL }, { "small", S_SMALL }, { "a", S_LINK },
    { "span", S_TEXT }, { "font", S_TEXT }, { "center", S_TEXT }, { "div", S_TEXT }, { "p", S_TEXT }, { "details", S_TEXT }, { "br", S_BR }, { "hr", S_CMT }, { "img", S_CMT } };
  auto it = m.find(t.name); if (it == m.end()) return false; t.st = it->second; return true;
}
static std::string attr(const std::string& tag, const char* name) { // value of name="..."
  std::string low = tag; for (auto& c : low) c = (char)tolower((unsigned char)c); size_t p = low.find(std::string(" ") + name + "="); if (p == std::string::npos) return ""; p += strlen(name) + 2; if (p >= tag.size()) return ""; char q = tag[p]; if (q == '"' || q == '\'') { size_t e = tag.find(q, p + 1); return e == std::string::npos ? "" : tag.substr(p + 1, e - p - 1); } size_t e = tag.find_first_of(" >", p); return tag.substr(p, e - p);
}
static size_t closingTag(const std::string& s, size_t from, size_t to, const std::string& name, size_t& end) { int d = 1; for (size_t i = from; (i = s.find('<', i)) != std::string::npos && i < to; ++i) { Tag t; if (!tagAt(s, i, t) || t.name != name || t.end > to) continue; d += t.close ? -1 : 1; if (!d) { end = t.end; return i; } } return std::string::npos; }

struct ImgRef { std::string target; int width = 0; size_t begin = 0, end = 0; };
// Picture markup at s[i]: ![[name|300]] or ![alt](path)
static bool imageAt(const std::string& s, size_t i, ImgRef& r) {
  if (s.compare(i, 3, "![[") == 0) {
    size_t e = s.find("]]", i + 3); if (e == std::string::npos) return false;
    std::string t = s.substr(i + 3, e - i - 3); size_t p = t.find('|'); r.width = 0;
    if (p != std::string::npos) { r.width = atoi(t.c_str() + p + 1); t.resize(p); }
    r.target = t; r.begin = i; r.end = e + 2; return !t.empty();
  }
  if (s.compare(i, 2, "![") == 0) {
    size_t m = s.find("](", i + 2); if (m == std::string::npos) return false;
    int d = 1; size_t e = m + 2; for (; e < s.size(); ++e) { if (s[e] == '(') ++d; else if (s[e] == ')' && !--d) break; } if (e >= s.size()) return false;
    std::string t = s.substr(m + 2, e - m - 2); size_t q = t.find(" \""); if (q != std::string::npos) t.resize(q);
    if (t.size() > 1 && t.front() == '<' && t.back() == '>') t = t.substr(1, t.size() - 2);
    std::string u; for (size_t k = 0; k < t.size(); ++k) if (t[k] == '%' && k + 2 < t.size() && isxdigit((unsigned char)t[k + 1]) && isxdigit((unsigned char)t[k + 2])) { u += (char)strtol(t.substr(k + 1, 2).c_str(), 0, 16); k += 2; } else u += t[k];
    r.target = u; r.width = 0; r.begin = i; r.end = e + 1; return !u.empty();
  }
  if (s.compare(i, 4, "<img") == 0) { Tag t; if (!tagAt(s, i, t)) return false; std::string g = s.substr(i, t.end - i); r.target = attr(g, "src"); r.width = atoi(attr(g, "width").c_str()); r.begin = i; r.end = t.end; return !r.target.empty(); }
  return false;
}
static size_t nextImage(const std::string& s, size_t i) { return std::min(s.find("![", i), s.find("<img", i)); }
// Fence state carried between lines: 0 = none, else (length << 8) | fence char; 1 = front matter.
static int nextState(const std::string& s, int st, bool& mark) {
  mark = false; size_t i = s.find_first_not_of(" \t"); if (i == std::string::npos) return st;
  if (st == 1) { if (s.compare(0, 3, "---") == 0 && s.find_first_not_of(" \t", 3) == std::string::npos) { mark = true; return 0; } return 1; }
  char c = s[i]; if (c != '`' && c != '~') return st; size_t e = i; while (e < s.size() && s[e] == c) ++e; int n = (int)(e - i); if (n < 3) return st;
  if (!st) { if (c == '`' && s.find('`', e) != std::string::npos) return 0; mark = true; return (std::min(n, 200) << 8) | c; }
  if ((st & 255) == c && n >= (st >> 8) && s.find_first_not_of(" \t", e) == std::string::npos) { mark = true; return 0; } return st;
}

// List marker at the start of a line. [a, text) is the marker, box = offset of the character inside [ ] or npos.
struct Marker { size_t a = 0, dash = 0, text = 0, box = std::string::npos; bool bullet = false, ok = false; };
static bool isSp(char c) { return c == ' ' || c == '\t'; }
static Marker marker(const std::string& s) {
  Marker m; size_t n = s.size(), p = 0; while (p < n && isSp(s[p])) ++p; while (p < n && s[p] == '>') { ++p; while (p < n && isSp(s[p])) ++p; }
  size_t j = p; if (j < n && (s[j] == '-' || s[j] == '*' || s[j] == '+')) { ++j; m.bullet = true; } else { while (j < n && isdigit((unsigned char)s[j])) ++j; if (j > p && j - p < 10 && j < n && (s[j] == '.' || s[j] == ')')) ++j; else return m; }
  if (j >= n || !isSp(s[j])) return m; m.ok = true; m.a = p; m.dash = j; while (j < n && isSp(s[j])) ++j; m.text = j;
  if (j + 3 <= n && s[j] == '[' && s[j + 2] == ']' && (j + 3 == n || isSp(s[j + 3])) && strchr(" xX", s[j + 1])) { m.box = j + 1; j += 3; if (j < n) ++j; m.text = j; }
  return m;
}
static bool isRule(const std::string& s) { size_t i = s.find_first_not_of(" \t"); if (i == s.npos || i > 3 || !strchr("-*_", s[i])) return false; size_t c = 0; for (size_t j = i; j < s.size(); ++j) { if (s[j] == s[i]) ++c; else if (!isSp(s[j])) return false; } return c >= 3; }
static bool isTableRule(const std::string& s) { if (s.find('-') == s.npos || s.find('|') == s.npos) return false; for (char c : s) if (!strchr("|-: \t", c)) return false; return true; }
// Link whose text covers offset p; the target is returned undecoded.
static bool linkAt(const std::string& s, size_t p, std::string& t, bool& wiki) {
  for (size_t i = 0; i < s.size() && i <= p;) {
    if (s[i] == '`') { size_t e = s.find('`', i + 1); if (e == s.npos) { ++i; continue; } i = e + 1; continue; }
    if (s.compare(i, 2, "[[") == 0) { size_t e = s.find("]]", i); if (e == s.npos) { ++i; continue; } if (p < e + 2) { t = s.substr(i + 2, e - i - 2); size_t b = t.find('|'); if (b != t.npos) t.resize(b); if (!t.empty() && t.back() == '\\') t.pop_back(); wiki = true; return !t.empty(); } i = e + 2; continue; }
    if (s[i] == '[') { size_t m = s.find("](", i + 1); if (m != s.npos && s.find('[', i + 1) >= m) { int d = 1; size_t e = m + 2; for (; e < s.size(); ++e) { if (s[e] == '(') ++d; else if (s[e] == ')' && !--d) break; } if (e < s.size()) { if (p <= e) { t = s.substr(m + 2, e - m - 2); size_t q = t.find(" \""); if (q != t.npos) t.resize(q); if (t.size() > 1 && t.front() == '<' && t.back() == '>') t = t.substr(1, t.size() - 2); wiki = false; return !t.empty(); } i = e + 1; continue; } } }
    Tag g; if (s[i] == '<' && tagAt(s, i, g) && g.name == "a" && !g.close) { size_t q; size_t c = closingTag(s, g.end, s.size(), "a", q); if (c != s.npos) { if (p < q) { t = attr(s.substr(i, g.end - i), "href"); wiki = false; return !t.empty(); } i = q; continue; } }
    if (s.compare(i, 7, "http://") == 0 || s.compare(i, 8, "https://") == 0) { size_t e = i; while (e < s.size() && !isSp(s[e]) && !strchr("<>\")", s[e])) ++e; if (p < e) { t = s.substr(i, e - i); wiki = false; return true; } i = e; continue; }
    ++i;
  }
  return false;
}

class LiveLexer final : public Scintilla::ILexer5 {
public:
  Sci_Position active = -1, col = 0; std::vector<std::pair<Sci_Position, Sci_Position>> hidden; std::map<Sci_Position, int> setext; bool live = true; bool (*hasImage)(const std::string&) = nullptr; LiveLexer** slot = nullptr;
  int SCI_METHOD Version() const override { return Scintilla::lvRelease5; }
  void SCI_METHOD Release() override { if (slot && *slot == this) *slot = nullptr; delete this; }
  const char* SCI_METHOD PropertyNames() override { return ""; }
  int SCI_METHOD PropertyType(const char*) override { return 0; }
  const char* SCI_METHOD DescribeProperty(const char*) override { return ""; }
  Sci_Position SCI_METHOD PropertySet(const char*, const char*) override { return -1; }
  const char* SCI_METHOD DescribeWordListSets() override { return ""; }
  Sci_Position SCI_METHOD WordListSet(int, const char*) override { return -1; }
  // Every heading folds the text down to the next heading of the same or a higher level.
  void SCI_METHOD Fold(Sci_PositionU start, Sci_Position len, int, Scintilla::IDocument* d) override {
    const int B = 0x400, HDR = 0x2000, NUM = 0xFFF; Sci_Position ln = d->LineFromPosition(start), last = d->LineFromPosition((Sci_Position)start + len);
    for (; ln <= last; ++ln) {
      int prev = ln ? d->GetLevel(ln - 1) : B, cur = (prev & NUM) + (prev & HDR ? 1 : 0), ps = ln ? d->GetLineState(ln - 1) : 0, cs = d->GetLineState(ln), lev; if (cur < B) cur = B;
      std::string s((size_t)(d->LineEnd(ln) - d->LineStart(ln)), 0); if (!s.empty()) d->GetCharRange(&s[0], d->LineStart(ln), (Sci_Position)s.size());
      size_t q = quoteEnd(s); bool title = (cs & ST_FOLD) && q && s.compare(q, 2, "[!") == 0; if ((ps & ST_FOLD) && (title || !(cs & ST_FOLD))) cur = std::max(B, cur - 1);
      int h = 0; if (!((ps | cs) & 0xFFFFF)) { h = headingLevel(s); auto a = setext.find(ln), b = setext.find(ln + 1); if (!h && a != setext.end() && b != setext.end() && a->second == b->second && s.find_first_not_of(s.empty() ? ' ' : s[0]) != std::string::npos) h = a->second; }
      lev = h ? (B + h - 1) | HDR : title ? cur | HDR : cur; if (d->GetLevel(ln) != lev) d->SetLevel(ln, lev);
    }
  }
  void* SCI_METHOD PrivateCall(int, void*) override { return nullptr; }
  int SCI_METHOD LineEndTypesSupported() override { return 0; }
  int SCI_METHOD AllocateSubStyles(int, int) override { return -1; }
  int SCI_METHOD SubStylesStart(int) override { return -1; }
  int SCI_METHOD SubStylesLength(int) override { return 0; }
  int SCI_METHOD StyleFromSubStyle(int s) override { return s; }
  int SCI_METHOD PrimaryStyleFromStyle(int s) override { return s; }
  void SCI_METHOD FreeSubStyles() override {}
  void SCI_METHOD SetIdentifiers(int, const char*) override {}
  int SCI_METHOD DistanceToSecondaryStyles() override { return 0; }
  const char* SCI_METHOD GetSubStyleBases() override { return ""; }
  int SCI_METHOD NamedStyles() override { return 0; }
  const char* SCI_METHOD NameOfStyle(int) override { return ""; }
  const char* SCI_METHOD TagsOfStyle(int) override { return ""; }
  const char* SCI_METHOD DescriptionOfStyle(int) override { return ""; }
  const char* SCI_METHOD GetName() override { return "mdnotes"; }
  int SCI_METHOD GetIdentifier() override { return 98; } // same id as the stock Markdown lexer: 0 would mean "container"
  const char* SCI_METHOD PropertyGet(const char*) override { return ""; }

  void SCI_METHOD Lex(Sci_PositionU start, Sci_Position len, int, Scintilla::IDocument* d) override {
    Sci_Position end = (Sci_Position)start + len, ln = d->LineFromPosition(start), last = d->LineFromPosition(end), docLen = d->Length();
    for (Sci_Position p = d->LineStart(ln); ln <= last && p < docLen; ++ln) {
      Sci_Position e = d->LineEnd(ln), nx = std::min(d->LineStart(ln + 1), docLen); if (nx <= p) nx = docLen;
      std::string s((size_t)(e - p), 0); if (!s.empty()) d->GetCharRange(&s[0], p, e - p);
      int full = ln ? d->GetLineState(ln - 1) : 0, st = full & 0xFFFFF; bool mark = false;
      if (!ln && s == "---" && frontEnds(d)) { mark = true; st = 1; } else if (true) { int was = st; st = nextState(s, st, mark); if (!mark && was) { code_ = true; } }
      int call = st || mark ? 0 : calloutState(s, full); kind_ = ((call >> ST_CALL) & 31) - 1; strikes_.clear(); unders_.clear(); std::string o(s.size(), (char)S_TEXT);
      if (live && hiddenLine(ln)) o.assign(s.size(), (char)S_HID); else if (mark) o.assign(s.size(), (char)S_FMARK); else if (code_) o.assign(s.size(), (char)S_FENCE); else if (live && hiddenLine(ln)) o.assign(s.size(), (char)S_HID); else { auto sx = setext.find(ln); if (sx != setext.end()) { int sy = live && ln != active ? S_HID : S_HM1 + sx->second - 1; inl(s, o, 0, s.size(), S_H1 + sx->second - 1, sy, live && ln != active); } else line(s, o, live && ln != active, live && !(ln == active)); }
      code_ = false; d->SetLineState(ln, st | call);
      char tail = o.empty() || o.back() == S_HID ? (char)S_TEXT : o.back(); o.append((size_t)(nx - e), tail);
      d->StartStyling(p); d->SetStyles((Sci_Position)o.size(), o.data());
      d->DecorationSetCurrentIndicator(IND_STRIKE); d->DecorationFillRange(p, 0, nx - p);
      for (auto& k : strikes_) d->DecorationFillRange(p + (Sci_Position)k.first, 1, (Sci_Position)(k.second - k.first));
      d->DecorationSetCurrentIndicator(IND_UNDER); d->DecorationFillRange(p, 0, nx - p); for (auto& k : unders_) d->DecorationFillRange(p + (Sci_Position)k.first, 1, (Sci_Position)(k.second - k.first));
      p = nx;
    }
  }
  std::string cell(const std::string& s, int base) { std::string o(s.size(), (char)base); strikes_.clear(); unders_.clear(); auto h = hasImage; hasImage = nullptr; inl(s, o, 0, s.size(), base, S_HID, true); hasImage = h; for (auto& k : strikes_) for (size_t i = k.first; i < k.second; ++i) if (o[i] != S_HID) o[i] = S_STRIKE; for (auto& k : unders_) for (size_t i = k.first; i < k.second; ++i) if (o[i] == S_TEXT) o[i] = S_UND; return o; }
private:
  bool hiddenLine(Sci_Position l) const { auto it = std::upper_bound(hidden.begin(), hidden.end(), std::make_pair(l, (Sci_Position)PTRDIFF_MAX)); return it != hidden.begin() && l <= (--it)->second; }
  bool code_ = false; int kind_ = -1; std::vector<std::pair<size_t, size_t>> strikes_, unders_;
  static bool frontEnds(Scintilla::IDocument* d) {
    for (Sci_Position i = 1; i < 60; ++i) { Sci_Position a = d->LineStart(i), b = d->LineEnd(i); if (a >= d->Length()) return false; if (b - a == 3) { char t[4] = {}; d->GetCharRange(t, a, 3); if (!strcmp(t, "---")) return true; } } return false;
  }
  static bool word(unsigned char c) { return c >= 128 || isalnum(c); }
  static bool sp(char c) { return c == ' ' || c == '\t'; }
  static void put(std::string& o, size_t a, size_t b, int s) { for (; a < b; ++a) o[a] = (char)s; }
  static int mix(int base, int add) { if (base >= S_H1 && base <= S_H6) return base; if ((base == S_STRONG && add == S_EM) || (base == S_EM && add == S_STRONG) || base == S_BI) return S_BI; return add; }
  void inl(const std::string& s, std::string& o, size_t a, size_t b, int base, int sym, bool hide) {
    put(o, a, b, base);
    for (size_t i = a; i < b;) {
      char c = s[i];
      if (c == '\\' && i + 1 < b && ispunct((unsigned char)s[i + 1])) { o[i] = (char)sym; i += 2; continue; }
      if (c == '`') {
        size_t n = i; while (n < b && s[n] == '`') ++n; size_t k = n - i, j = n; bool ok = false;
        while (j < b) { if (s[j] != '`') { ++j; continue; } size_t q = j; while (q < b && s[q] == '`') ++q; if (q - j == k) { ok = true; break; } j = q; }
        if (ok) { put(o, i, n, sym); put(o, n, j, S_CODE); put(o, j, j + k, sym); i = j + k; } else i = n; continue;
      }
      if (c == '!') { ImgRef r; if (imageAt(s, i, r) && r.end <= b) { bool have = hasImage && hasImage(r.target); put(o, r.begin, r.end, hide && have ? S_HID : S_LINK); i = r.end; continue; } }
      if (c == '[') {
        if (i + 1 < b && s[i + 1] == '^') { size_t e = s.find(']', i); if (e != std::string::npos && e < b && e > i + 2) { put(o, i, e + 1, S_LINK); i = e + 1; continue; } }
        if (i + 1 < b && s[i + 1] == '[') { size_t e = s.find("]]", i + 2); if (e != std::string::npos && e + 2 <= b && e > i + 2) { size_t p = s.find('|', i + 2), t = p < e ? p + 1 : i + 2; put(o, i, t, sym); put(o, t, e, S_LINK); put(o, e, e + 2, sym); i = e + 2; continue; } }
        size_t m = s.find("](", i + 1);
        if (m != std::string::npos && m < b && m > i + 1 && s.find('[', i + 1) >= m) { int dp = 1; size_t e = m + 2; for (; e < b; ++e) { if (s[e] == '(') ++dp; else if (s[e] == ')' && !--dp) break; }
          if (e < b) { put(o, i, i + 1, sym); put(o, i + 1, m, S_LINK); put(o, m, e + 1, sym); i = e + 1; continue; } }
      }
      if (c == '<') {
        if (s.compare(i, 5, "<http") == 0) { size_t e = s.find('>', i); if (e != std::string::npos && e < b) { put(o, i, i + 1, sym); put(o, i + 1, e, S_LINK); put(o, e, e + 1, sym); i = e + 1; continue; } }
        if (s.compare(i, 4, "<!--") == 0) { size_t e = s.find("-->", i); e = e == std::string::npos || e + 3 > b ? b : e + 3; put(o, i, e, S_CMT); i = e; continue; }
        ImgRef r; if (imageAt(s, i, r) && r.end <= b) { put(o, r.begin, r.end, hide && hasImage && hasImage(r.target) ? S_HID : S_CMT); i = r.end; continue; }
        Tag t; if (tagAt(s, i, t) && t.end <= b) {
          if (t.st == S_BR) { put(o, i, t.end, hide ? S_BR : S_SYM); i = t.end; continue; }
          size_t q = 0, c = t.close ? std::string::npos : closingTag(s, t.end, b, t.name, q);
          if (c != std::string::npos) { if (t.st == S_CODE) put(o, t.end, c, S_CODE); else inl(s, o, t.end, c, t.st == S_TEXT || t.st == S_UND ? base : mix(base, t.st), sym, hide); if (t.st == S_STRIKE) strikes_.push_back({ t.end, c }); if (t.st == S_UND) unders_.push_back({ t.end, c }); put(o, i, t.end, sym); put(o, c, q, sym); i = q; continue; }
          put(o, i, t.end, S_CMT); i = t.end; continue; }
      }
      if (c == '%' && i + 1 < b && s[i + 1] == '%') { size_t e = s.find("%%", i + 2); if (e != std::string::npos && e + 2 <= b) { put(o, i, e + 2, S_CMT); i = e + 2; continue; } }
      if (c == '#' && (i == a || sp(s[i - 1])) && i + 1 < b && ((unsigned char)s[i + 1] >= 128 || isalpha((unsigned char)s[i + 1])) && base == S_TEXT) { size_t e = i + 1; while (e < b && (word(s[e]) || strchr("-_/", s[e]))) ++e; put(o, i, e, S_TAG); i = e; continue; }
      if (c == '$' && i + 2 < b && s[i + 1] != '$' && !sp(s[i + 1])) { size_t e = s.find('$', i + 1); if (e != std::string::npos && e < b && !sp(s[e - 1]) && !(e + 1 < b && isdigit((unsigned char)s[e + 1]))) { put(o, i, i + 1, sym); put(o, i + 1, e, S_MATH); put(o, e, e + 1, sym); i = e + 1; continue; } }
      if (c == 'h' && (s.compare(i, 7, "http://") == 0 || s.compare(i, 8, "https://") == 0)) { size_t e = i; while (e < b && !sp(s[e]) && s[e] != '<' && s[e] != '>' && s[e] != '"' && s[e] != ')') ++e; put(o, i, e, S_LINK); i = e; continue; }
      if (c == '*' || c == '_' || ((c == '~' || c == '=') && i + 1 < b && s[i + 1] == c)) {
        size_t n = i; while (n < b && s[n] == c) ++n; size_t k = n - i;
        bool open = n < b && !sp(s[n]) && k <= 3 && !(c == '_' && i > a && word(s[i - 1])) && ((c != '~' && c != '=') || k == 2);
        if (open) { size_t j = n; bool ok = false;
          while (j < b) { if (s[j] == '\\') { j += 2; continue; } if (s[j] == '`') { size_t q = s.find('`', j + 1); if (q != std::string::npos && q < b) { j = q + 1; continue; } }
            if (s[j] != c) { ++j; continue; } size_t q = j; while (q < b && s[q] == c) ++q;
            if (q - j == k || (q - j > k && q - j == 3)) { if (!sp(s[j - 1]) && !(c == '_' && q < b && word(s[q]))) { j = q - k; ok = true; break; } } j = q; }
          if (ok) { int add = c == '~' ? S_STRIKE : c == '=' ? S_MARK : k == 1 ? S_EM : k == 2 ? S_STRONG : S_BI; int in = mix(base, add); inl(s, o, n, j, in, sym, hide); if (c == '~') strikes_.push_back({ n, j }); put(o, i, n, sym); put(o, j, j + k, sym); i = j + k; continue; } }
        i = n; continue;
      }
      ++i;
    }
  }
  void line(const std::string& s, std::string& o, bool hide, bool) {
    size_t n = s.size(), i = 0; while (i < n && sp(s[i])) ++i; if (i == n) return; int sym = hide ? S_HID : S_SYM;
    if (s[i] == '#' && i < 4) { size_t h = i; while (h < n && s[h] == '#') ++h; size_t k = h - i; if (k <= 6 && (h == n || sp(s[h]))) { while (h < n && sp(s[h])) ++h; int hm = hide && h < n ? S_HID : (int)(S_HM1 + k - 1); put(o, 0, h, hm); inl(s, o, h, n, (int)(S_H1 + k - 1), hide ? S_HID : (int)(S_HM1 + k - 1), hide); return; } }
    if (s[i] == '-' || s[i] == '*' || s[i] == '_') { size_t c = 0, j = i; for (; j < n && (s[j] == s[i] || sp(s[j])); ++j) c += s[j] == s[i]; if (j == n && c >= 3) { put(o, 0, n, S_SYM); return; } }
    if (s[i] == '|') { put(o, 0, n, S_TABLE); return; }
    int base = S_TEXT; size_t p = i;
    while (p < n && s[p] == '>') { o[p] = (char)(hide ? (kind_ >= 0 ? S_CB + kind_ : S_QBAR) : S_SYM); ++p; base = kind_ >= 0 ? S_TEXT : S_QUOTE; while (p < n && sp(s[p])) ++p; }
    if (kind_ >= 0 && s.compare(p, 2, "[!") == 0) { size_t e = s.find(']', p); if (e != std::string::npos) { size_t f = e + 1; if (f < n && (s[f] == '-' || s[f] == '+')) ++f; size_t t = f; while (t < n && sp(s[t])) ++t; put(o, p, p + 2, hide ? S_CI + kind_ : S_SYM); put(o, p + 2, e, hide && t < n ? S_HID : S_CT + kind_); put(o, e, f, sym); if (hide) put(o, f, t, S_PAD); inl(s, o, t, n, S_CT + kind_, sym, hide); return; } }
    Marker m = marker(s);
    if (m.ok) { // the marker is drawn unless the caret stands right inside it
      bool raw = !live || (!hide && col >= (Sci_Position)m.a && col < (Sci_Position)m.text); p = m.text;
      if (m.box != std::string::npos) { bool done = s[m.box] != ' '; if (raw) { put(o, m.a, m.dash, S_BULLET); put(o, m.box - 1, m.box + 2, S_TASK); } else { if (m.bullet) put(o, m.a, m.box, S_HID); else { put(o, m.a, m.dash, S_BULLET); put(o, m.box - 1, m.box, S_HID); } o[m.box] = (char)(done ? S_BOXX : S_BOX); o[m.box + 1] = (char)S_HID; put(o, m.box + 2, m.text, S_PAD); }
        if (done) { base = S_DONE; if (p < n) strikes_.push_back({ p, n }); } }
      else if (raw || !m.bullet) put(o, m.a, m.dash, S_BULLET); else { put(o, m.a, m.dash, S_DOT); put(o, m.dash, m.text, S_PAD); }
    }
    inl(s, o, p, n, base, sym, hide);
  }
};
