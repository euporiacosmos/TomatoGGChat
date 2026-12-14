#include "pch.h"
#include "TomatoParser.h"
#include "Util.h"
#include "json.hpp"
#include <algorithm>
#include <cwchar>
#include <regex>
#include <filesystem>
#include <map>

namespace {

using Columns = std::vector<std::vector<std::wstring>>;
enum class MergeRule { None, Percent, Pair };

// ── 토큰화: 줄바꿈/탭 단위로 쪼개 공백 제거 ───────────────────
std::vector<std::wstring> Tokenize(const std::wstring& text)
{
    std::vector<std::wstring> out;
    std::wstring cur;
    auto flush = [&] {
        std::wstring t = Trim(cur);
        if (!t.empty()) out.push_back(std::move(t));
        cur.clear();
    };
    for (wchar_t c : text) {
        if (c == L'\n' || c == L'\r' || c == L'\t') flush();
        else cur.push_back(c);
    }
    flush();
    return out;
}

// ── 숫자 표기: 사이트가 언어별로 다르게 찍는다 ─────────────────
//   천 단위  "1,909"  "1.909"  "1 909"(NBSP/NNBSP)   → 1909
//   소수점   "7.44"   "7,44"                         → 7.44
//   축약     "2.1K" "3,9 Mio." "2.1천" "390만" "1,2 млн" → 접미사 배수 적용
//   (축약값은 이 앱에서 계산에 쓰이지 않는다. "숫자 칸인지" 판별하는 데만 쓰인다.)
bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }
bool IsSpaceLike(wchar_t c)
{
    return c == L' ' || c == 0x00A0 || c == 0x202F || c == 0x2009 || c == 0x2007 || c == 0x200A;
}
std::wstring StripSpaces(const std::wstring& s)
{
    std::wstring o;
    for (wchar_t c : s) if (!IsSpaceLike(c)) o.push_back(c);
    return o;
}
bool IsDashTok(const std::wstring& t)
{
    return t == L"-" || t == L"\u2013" || t == L"\u2014" || t == L"\u2212";
}

bool SuffixMultiplier(const std::wstring& raw, double& mul)
{
    std::wstring s = ToLower(StripSpaces(raw));
    while (!s.empty() && s.back() == L'.') s.pop_back();
    if (s.empty()) { mul = 1; return true; }
    static const std::map<std::wstring, double> m = {
        {L"k", 1e3}, {L"tsd", 1e3}, {L"tys", 1e3}, {L"tis", 1e3}, {L"mil", 1e3}, {L"bin", 1e3},
        {L"тыс", 1e3}, {L"천", 1e3}, {L"千", 1e3},
        {L"만", 1e4}, {L"万", 1e4}, {L"萬", 1e4},
        {L"m", 1e6}, {L"mio", 1e6}, {L"mln", 1e6}, {L"mn", 1e6}, {L"млн", 1e6},
        {L"억", 1e8}, {L"亿", 1e8}, {L"億", 1e8},
        {L"b", 1e9}, {L"md", 1e9}, {L"mrd", 1e9}, {L"mld", 1e9}, {L"mlr", 1e9}, {L"mr", 1e9}, {L"млрд", 1e9} };
    auto it = m.find(s);
    if (it == m.end()) return false;
    mul = it->second;
    return true;
}

bool ParseNumber(const std::wstring& raw, double& v)
{
    const std::wstring s = Trim(raw);
    if (s.empty()) return false;

    size_t p = 0;
    bool neg = false;
    if (s[p] == L'-' || s[p] == L'+' || s[p] == 0x2212) { neg = (s[p] != L'+'); ++p; }
    const size_t b = p;
    while (p < s.size() && (IsDigit(s[p]) || s[p] == L'.' || s[p] == L',' || IsSpaceLike(s[p]))) ++p;
    size_t e = p;
    while (e > b && (IsSpaceLike(s[e - 1]) || s[e - 1] == L'.' || s[e - 1] == L',')) --e;   // 끝의 공백/구분자는 접미사 쪽
    if (e == b) return false;

    const std::wstring body = StripSpaces(s.substr(b, e - b));
    if (!std::any_of(body.begin(), body.end(), IsDigit)) return false;

    const size_t nDot = (size_t)std::count(body.begin(), body.end(), L'.');
    const size_t nCom = (size_t)std::count(body.begin(), body.end(), L',');
    wchar_t dec = 0;                                           // 소수점 문자 (없으면 0)
    if (nDot && nCom) {
        dec = (body.rfind(L'.') > body.rfind(L',')) ? L'.' : L',';
    } else if (nDot || nCom) {
        const wchar_t sep = nDot ? L'.' : L',';
        const size_t cnt  = nDot ? nDot : nCom;
        const size_t pos  = body.rfind(sep);
        const size_t after = body.size() - pos - 1;
        const std::wstring before = body.substr(0, pos);
        // 구분자 뒤가 정확히 3자리이고 앞이 1~3자리(0 제외)면 천 단위, 아니면 소수점.
        // (이 사이트의 소수 값은 최대 2자리까지만 나온다.)
        const bool grouping = cnt > 1 || (after == 3 && !before.empty() && before != L"0" && before.size() <= 3);
        dec = grouping ? 0 : sep;
    }
    std::wstring norm;
    for (wchar_t c : body) {
        if (IsDigit(c)) norm.push_back(c);
        else if (c == dec) norm.push_back(L'.');               // 나머지 구분자는 천 단위 → 버린다
    }
    if (norm.empty() || norm == L".") return false;

    wchar_t* end = nullptr;
    const double d = std::wcstod(norm.c_str(), &end);
    if (end == norm.c_str() || *end != L'\0') return false;

    double mul = 1;
    if (!SuffixMultiplier(s.substr(e), mul)) return false;     // 모르는 접미사면 숫자가 아니다
    v = (neg ? -d : d) * mul;
    return true;
}
bool IsPctChar(wchar_t c) { return c == L'%' || c == 0xFF05; }
bool IsPercent(const std::wstring& tok, double& v)
{
    const std::wstring t = Trim(tok);
    if (t.empty()) return false;
    if (IsPctChar(t.back()))  return ParseNumber(t.substr(0, t.size() - 1), v);   // 48.9%   48,9 %
    if (IsPctChar(t.front())) return ParseNumber(t.substr(1), v);                 // %48,9   (터키어)
    return false;
}
bool IsPlainNumber(const std::wstring& tok, double& v)
{
    if (tok.find(L'%') != std::wstring::npos || tok.find(wchar_t(0xFF05)) != std::wstring::npos) return false;
    return ParseNumber(tok, v);
}

bool IsPeriodLabel(const std::wstring& s)
{
    static const std::wregex re(L"^(Overall|\\d+\\s*Days?|\\d+\\s*Battles?)$", std::regex::icase);
    return std::regex_match(s, re);
}

bool IsRowLabel(const std::wstring& s)
{
    static const wchar_t* kLabels[] = { L"Battles", L"Avg Tier", L"WNX", L"WN8", L"Wins", L"Survived",
                                        L"Damage", L"Assist", L"Damage Ratio", L"Frags", L"K/D Ratio", L"Tanks" };
    for (auto* l : kLabels) if (EqualsNoCase(s, l)) return true;
    return false;
}

// 한 행의 토큰들을 "열" 단위로 묶는다.
//  Percent: "2.1K","48.9%" 처럼 % 토큰은 앞 열에 붙인다.   (Wins 행)
//  Pair   : "3.9M","905" 처럼 값 두 개가 한 열.            (Damage 행, "-" 는 단독 열)
Columns MergeColumns(const std::vector<std::wstring>& toks, MergeRule rule)
{
    Columns cols;
    for (const auto& t : toks) {
        bool attach = false;
        if (!cols.empty()) {
            const auto& last = cols.back();
            if (rule == MergeRule::Percent) { double pv = 0; attach = IsPercent(t, pv); }
            else if (rule == MergeRule::Pair) attach = (last.size() == 1 && !IsDashTok(last[0]) && !IsDashTok(t));
        }
        if (attach) cols.back().push_back(t);
        else cols.push_back({ t });
    }
    return cols;
}

bool ExtractRow(const std::vector<std::wstring>& tk, size_t from, const wchar_t* label,
                MergeRule rule, Columns& out)
{
    for (size_t i = from; i < tk.size(); ++i) {
        if (!EqualsNoCase(tk[i], label)) continue;
        std::vector<std::wstring> vals;
        for (size_t j = i + 1; j < tk.size() && !IsRowLabel(tk[j]); ++j) vals.push_back(tk[j]);
        out = MergeColumns(vals, rule);
        return true;
    }
    return false;
}

// 타일("Recent WNX" + 값)을 찾는다. 값은 같은 토큰 안에 있거나 바로 다음 토큰들 중에 있다.
bool FindTile(const std::vector<std::wstring>& tk, const std::wregex& re, int modeGroup, int valueGroup,
              bool percent, double& val, std::wstring* modeOut)
{
    for (size_t i = 0; i < tk.size(); ++i) {
        std::wsmatch m;
        if (!std::regex_search(tk[i], m, re)) continue;
        double v = 0;
        bool got = false;
        if (valueGroup > 0 && m.size() > (size_t)valueGroup && m[valueGroup].matched && m[valueGroup].length() > 0) {
            std::wstring inl = m[valueGroup].str();
            got = percent ? IsPercent(inl, v) : IsPlainNumber(inl, v);
        }
        for (size_t j = i + 1; !got && j < tk.size() && j <= i + 3; ++j)
            got = percent ? IsPercent(tk[j], v) : IsPlainNumber(tk[j], v);
        if (!got) continue;
        val = v;
        if (modeOut && modeGroup > 0 && m.size() > (size_t)modeGroup && m[modeGroup].matched)
            *modeOut = m[modeGroup].str();
        return true;
    }
    return false;
}

// 표의 열(기간) 하나씩 PeriodStat 으로 옮긴다. (영어 라벨 경로와 구조 경로가 함께 쓴다)
void FillPeriods(OverviewData& ov, const std::vector<std::wstring>& header, const Columns& battles,
                 const Columns& tier, const Columns& rating, const Columns& wins, const Columns& dmg)
{
    for (size_t c = 0; c < header.size(); ++c) {
        PeriodStat p;
        p.label = header[c];
        double v = 0;
        if (c < battles.size() && IsPlainNumber(battles[c][0], v)) p.battles = (int)v;
        if (c < tier.size()    && IsPlainNumber(tier[c][0], v))    p.avgTier = v;
        bool hasRating = (c < rating.size() && IsPlainNumber(rating[c][0], v));
        if (hasRating) p.wnx = v;
        if (c < wins.size() && wins[c].size() >= 2 && IsPercent(wins[c][1], v)) { p.winrate = v; p.hasWinrate = true; }
        if (c < dmg.size()  && dmg[c].size()  >= 2 && IsPlainNumber(dmg[c][1], v)) { p.avgDamage = v; p.hasDamage = true; }
        p.hasData = (p.battles > 0 && hasRating);
        ov.periods.push_back(std::move(p));
    }
}

// ── 경로 1: 영어 라벨 ("Recent WNX", "Stats Overview", "Battles" ...) ─────
bool ParseOverviewByLabels(const std::vector<std::wstring>& tk, OverviewData& out, std::wstring* err)
{
    auto fail = [&](const wchar_t* msg) { if (err) *err = msg; return false; };
    OverviewData ov;

    // 1) 상단 타일
    static const std::wregex reRecentR(L"^Recent\\s*(WNX|WN8)\\s*(\\d[\\d,]*)?", std::regex::icase);
    static const std::wregex reOverallR(L"^Overall\\s*(WNX|WN8)\\s*(\\d[\\d,]*)?", std::regex::icase);
    static const std::wregex reRecentW(L"^Recent\\s*Win\\s*rate\\s*([0-9.]+%)?", std::regex::icase);
    static const std::wregex reOverallW(L"^Overall\\s*Win\\s*rate\\s*([0-9.]+%)?", std::regex::icase);

    std::wstring modeStr;
    if (!FindTile(tk, reRecentR, 1, 2, false, ov.recentWnx, &modeStr))  return fail(L"Recent 지표 타일 없음");
    if (!FindTile(tk, reOverallR, 1, 2, false, ov.overallWnx, nullptr)) return fail(L"Overall 지표 타일 없음");
    ov.mode = EqualsNoCase(modeStr, L"WN8") ? RatingMode::Wn8 : RatingMode::Wnx;
    bool gotRW = FindTile(tk, reRecentW, 0, 1, true, ov.recentWinrate, nullptr);
    bool gotOW = FindTile(tk, reOverallW, 0, 1, true, ov.overallWinrate, nullptr);

    // 2) Stats Overview 표
    size_t start = 0;
    for (size_t i = 0; i < tk.size(); ++i) if (EqualsNoCase(tk[i], L"Stats Overview")) { start = i; break; }
    size_t h = std::wstring::npos;
    for (size_t i = start; i < tk.size(); ++i) if (EqualsNoCase(tk[i], L"Overall")) { h = i; break; }
    if (h == std::wstring::npos) return fail(L"기간 표 헤더 없음");

    std::vector<std::wstring> header;
    size_t hend = h;
    while (hend < tk.size() && IsPeriodLabel(tk[hend])) header.push_back(tk[hend++]);
    if (header.size() < 2) return fail(L"기간 표 헤더 열 부족");

    Columns battles, tier, rating, wins, dmg;
    if (!ExtractRow(tk, hend, L"Battles", MergeRule::None, battles))  return fail(L"Battles 행 없음");
    if (battles.size() != header.size())                              return fail(L"Battles 열 개수 불일치");
    ExtractRow(tk, hend, L"Avg Tier", MergeRule::None, tier);
    if (!ExtractRow(tk, hend, RatingLabel(ov.mode), MergeRule::None, rating))
        ExtractRow(tk, hend, ov.mode == RatingMode::Wnx ? L"WN8" : L"WNX", MergeRule::None, rating);
    ExtractRow(tk, hend, L"Wins", MergeRule::Percent, wins);
    ExtractRow(tk, hend, L"Damage", MergeRule::Pair, dmg);

    FillPeriods(ov, header, battles, tier, rating, wins, dmg);

    // 승률 타일을 못 찾았으면 표에서 보충
    if (!gotOW && !ov.periods.empty() && ov.periods[0].hasWinrate) ov.overallWinrate = ov.periods[0].winrate;
    if (!gotRW) for (auto& p : ov.periods) if (EqualsNoCase(p.label, L"1000 Battles") && p.hasWinrate) ov.recentWinrate = p.winrate;

    out = std::move(ov);
    return true;
}

// ── 경로 2: 라벨을 쓰지 않는 구조 해석 (모든 언어) ────────────────
//  표는 항상 이런 모양이다 (번역되는 건 라벨뿐):
//      [헤더 N칸]  라벨+N값(전투수)  라벨+N값(평균 티어)  "WNX"|"WN8"+N값  라벨+값들(승리) ...
//  → "WNX"/"WN8" 라벨 바로 뒤의 숫자 N개를 닻으로 삼고, 거꾸로 두 행 + 헤더를 잡는다.
bool IsRatingLabel(const std::wstring& t) { return EqualsNoCase(t, L"WNX") || EqualsNoCase(t, L"WN8"); }

bool IsPlainOrDash(const std::wstring& t)
{
    double v = 0;
    return IsDashTok(t) || IsPlainNumber(t, v);
}

// 표의 "값 칸" 후보: 숫자, 백분율, 대시, 그리고 로케일별 축약 접미사가 붙은 숫자("2.1천" 등)
bool IsValueTok(const std::wstring& t)
{
    if (t.empty()) return false;
    double v = 0;
    if (IsDashTok(t) || IsPercent(t, v) || IsPlainNumber(t, v)) return true;
    size_t i = 0;
    if (t[i] == L'-' || t[i] == L'+' || t[i] == 0x2212) ++i;
    if (i >= t.size() || !IsDigit(t[i])) return false;
    while (i < t.size() && (IsDigit(t[i]) || t[i] == L'.' || t[i] == L',' || IsSpaceLike(t[i]))) ++i;
    const size_t rest = t.size() - i;
    if (rest == 0) return true;
    if (rest > 6) return false;                                // "1000 Battles" 같은 라벨은 값이 아니다
    for (; i < t.size(); ++i) if (IsDigit(t[i])) return false;
    return true;
}

bool HasPercentTok(const std::vector<std::wstring>& v)
{
    double d = 0;
    for (const auto& t : v) if (IsPercent(t, d)) return true;
    return false;
}

bool ParseOverviewByStructure(const std::vector<std::wstring>& tk, OverviewData& out, std::wstring* err)
{
    auto fail = [&](const wchar_t* msg) { if (err) *err = msg; return false; };

    for (size_t r = 0; r < tk.size(); ++r) {
        if (!IsRatingLabel(tk[r])) continue;
        size_t n = 0;                                          // 지표 행의 값 개수 = 열 개수
        while (r + 1 + n < tk.size() && IsPlainOrDash(tk[r + 1 + n])) ++n;
        if (n < 2 || r < 3 * n + 2) continue;                  // 앞에 헤더(n) + 두 행(n+1 씩)이 있어야 한다

        const size_t iTier = r - (n + 1), iBat = iTier - (n + 1), iHead = iBat - n;
        if (IsValueTok(tk[iTier]) || IsValueTok(tk[iBat]) || IsValueTok(tk[iHead])) continue;   // 라벨 자리
        bool shape = true;
        for (size_t k = 1; k <= n && shape; ++k)
            shape = IsPlainOrDash(tk[iTier + k]) && IsPlainOrDash(tk[iBat + k]);
        if (!shape) continue;

        // ── 닻 확정 ──
        OverviewData ov;
        ov.mode = EqualsNoCase(tk[r], L"WN8") ? RatingMode::Wn8 : RatingMode::Wnx;

        std::vector<std::wstring> header(tk.begin() + iHead, tk.begin() + iHead + n);
        Columns battles, tier, rating;
        for (size_t k = 1; k <= n; ++k) {
            battles.push_back({ tk[iBat + k] });
            tier.push_back({ tk[iTier + k] });
            rating.push_back({ tk[r + k] });
        }

        // 지표 행 아래 행들을 라벨(=값이 아닌 토큰) 기준으로 자른다: 승리, 생존, 딜량, 도움, ...
        struct Row { std::vector<std::wstring> vals; };
        std::vector<Row> rows;
        for (size_t j = r + n + 1; j < tk.size() && rows.size() < 8; ) {
            if (IsValueTok(tk[j])) { ++j; continue; }
            Row row;
            size_t k = j + 1;
            while (k < tk.size() && IsValueTok(tk[k])) row.vals.push_back(tk[k++]);
            rows.push_back(std::move(row));
            j = k;
        }
        // 승리 = % 가 든 첫 행, 생존 = 그 다음 % 행, 딜량 = 그 바로 아래 행(% 없음)
        int iWins = -1, iSurv = -1;
        for (size_t q = 0; q < rows.size(); ++q)
            if (HasPercentTok(rows[q].vals)) { if (iWins < 0) iWins = (int)q; else if (iSurv < 0) iSurv = (int)q; }
        Columns wins, dmg;
        if (iWins >= 0) {
            Columns c = MergeColumns(rows[iWins].vals, MergeRule::Percent);
            if (c.size() == n) wins = std::move(c);
        }
        const int iDmg = (iSurv >= 0 ? iSurv : iWins) + 1;
        if (iWins >= 0 && iDmg < (int)rows.size() && !HasPercentTok(rows[iDmg].vals)) {
            Columns c = MergeColumns(rows[iDmg].vals, MergeRule::Pair);
            if (c.size() == n) dmg = std::move(c);
        }

        FillPeriods(ov, header, battles, tier, rating, wins, dmg);
        ov.periods[0].label = L"Overall";                      // 첫 열은 언제나 전체 (번역된 라벨을 쓰지 않는다)
        if (!ov.periods[0].hasData) continue;                  // 엉뚱한 곳(전투 행 등)에 걸린 닻

        // 최근 = 라벨에 1000 이 들어간 열("1000 Battles"/"1000 전투"/...). 없으면 데이터 있는 마지막 열.
        size_t iRecent = 0;
        for (size_t c = 1; c < ov.periods.size(); ++c)
            if (ov.periods[c].label.find(L"1000") != std::wstring::npos) { iRecent = c; break; }
        if (iRecent == 0)
            for (size_t c = ov.periods.size(); c-- > 1; ) if (ov.periods[c].hasData) { iRecent = c; break; }
        const PeriodStat& pr = iRecent ? ov.periods[iRecent] : ov.periods[0];
        const PeriodStat& po = ov.periods[0];

        ov.overallWnx = po.wnx;
        ov.recentWnx  = pr.hasData ? pr.wnx : po.wnx;          // 판수가 모자라 최근 열이 비면 전체 값으로 대신한다

        if (po.hasWinrate) {
            ov.overallWinrate = po.winrate;
            ov.recentWinrate  = pr.hasWinrate ? pr.winrate : po.winrate;
        } else {
            // 표에서 승률을 못 읽었으면 표 위쪽 타일("… 승률" + "50.95%") 두 개를 [최근, 전체] 순서로 본다.
            std::vector<double> pc;
            for (size_t i = 1; i < iHead && pc.size() < 2; ++i) {
                double v = 0;
                if (IsPercent(tk[i], v) && !IsValueTok(tk[i - 1])) pc.push_back(v);
            }
            if (pc.size() < 2) return fail(L"승률을 읽지 못함");
            ov.recentWinrate = pc[0];
            ov.overallWinrate = pc[1];
        }
        out = std::move(ov);
        return true;
    }
    return fail(L"지표 행(WNX/WN8) 표를 못 찾음");
}

// ── 로마 숫자 (전차 티어) ─────────────────────────────────────
int RomanToInt(const std::wstring& r)
{
    static const std::map<std::wstring, int> m = {
        {L"I",1},{L"II",2},{L"III",3},{L"IV",4},{L"V",5},{L"VI",6},{L"VII",7},{L"VIII",8},{L"IX",9},{L"X",10},{L"XI",11} };
    auto it = m.find(r);
    return it == m.end() ? 0 : it->second;
}

std::vector<std::wstring> JsonStringArray(const nlohmann::json& j)
{
    std::vector<std::wstring> v;
    if (j.is_array()) for (auto& e : j) if (e.is_string()) v.push_back(Trim(FromUtf8(e.get<std::string>())));
    return v;
}

bool HasLetters(const std::wstring& s, size_t minCount)
{
    size_t n = 0;
    for (wchar_t c : s) if (std::iswalpha((wint_t)c) || (c >= 0xAC00 && c <= 0xD7A3)) ++n;
    return n >= minCount;
}

BattleRecord MakeRecord(const nlohmann::json& jr)
{
    BattleRecord b;
    b.lines = JsonStringArray(jr.value("lines", nlohmann::json::array()));
    const auto alts = JsonStringArray(jr.value("alts", nlohmann::json::array()));

    if (jr.contains("win") && jr["win"].is_boolean())
        b.result = jr["win"].get<bool>() ? BattleResult::Win : BattleResult::Loss;

    static const std::wregex reRoman(L"^(XI|X|IX|VIII|VII|VI|V|IV|III|II|I)$");
    static const std::wregex reRomanTank(L"^(XI|X|IX|VIII|VII|VI|V|IV|III|II|I)\\s+(\\S.*)$");
    static const std::wregex reLabelVal(L"^WN(?:X|8)\\s+(\\d[\\d,]*)$", std::regex::icase);

    size_t tierLine = std::wstring::npos;

    for (size_t i = 0; i < b.lines.size(); ++i) {
        const std::wstring& ln = b.lines[i];
        std::wsmatch m;
        double v = 0;

        // 지표값: "WNX" 다음 줄, "WNX 3717" 한 줄, 또는 값 다음에 라벨
        if (!b.hasWnx) {
            if (EqualsNoCase(ln, L"WNX") || EqualsNoCase(ln, L"WN8")) {
                if (i + 1 < b.lines.size() && IsPlainNumber(b.lines[i + 1], v)) { b.hasWnx = true; b.wnx = v; }
                else if (i > 0 && IsPlainNumber(b.lines[i - 1], v))              { b.hasWnx = true; b.wnx = v; }
            } else if (std::regex_match(ln, m, reLabelVal)) {
                IsPlainNumber(m[1].str(), v); b.hasWnx = true; b.wnx = v;
            }
        }

        // 티어 + 전차명
        if (b.tier == 0) {
            if (std::regex_match(ln, m, reRoman)) {
                b.tier = RomanToInt(ln);
                tierLine = i;
                for (size_t j = i + 1; j < b.lines.size() && j <= i + 2; ++j) {
                    double dummy;
                    if (HasLetters(b.lines[j], 2) && !IsPlainNumber(b.lines[j], dummy) &&
                        !EqualsNoCase(b.lines[j], L"WNX") && !EqualsNoCase(b.lines[j], L"WN8")) {
                        b.tankName = b.lines[j];
                        break;
                    }
                }
            } else if (std::regex_match(ln, m, reRomanTank)) {
                b.tier = RomanToInt(m[1].str());
                b.tankName = m[2].str();
                tierLine = i;
            }
        }
    }

    // 전차명을 못 찾았으면 이미지 alt 에서 보충
    if (b.tankName.empty()) for (auto& a : alts) if (HasLetters(a, 2)) { b.tankName = a; break; }

    // 맵 이름(휴리스틱): 티어 줄보다 앞에 있는 첫 번째 글자 줄
    size_t limit = (tierLine == std::wstring::npos) ? (std::min)(b.lines.size(), (size_t)3) : tierLine;
    for (size_t i = 0; i < limit; ++i)
        if (HasLetters(b.lines[i], 3) && b.lines[i] != b.tankName) { b.mapName = b.lines[i]; break; }

    // ── 구조화된 값 (BattleRow DOM 에서 JS 가 뽑아 준 값) 이 있으면 위 텍스트 추정보다 우선한다 ──
    auto str = [&](const char* key) -> std::wstring {
        return (jr.contains(key) && jr[key].is_string()) ? Trim(FromUtf8(jr[key].get<std::string>())) : std::wstring();
    };

    if (const std::wstring v = ToLower(str("res")); !v.empty()) {          // <div result="win|loss">
        if (v == L"win") b.result = BattleResult::Win;
        else if (v == L"loss" || v == L"lose" || v == L"defeat") b.result = BattleResult::Loss;
        else b.result = BattleResult::Unknown;
    }
    if (const std::wstring v = str("tank"); !v.empty()) b.tankName = v;
    if (const std::wstring v = str("map");  !v.empty()) b.mapName = v;
    if (const std::wstring v = str("tier"); !v.empty()) { int t = RomanToInt(v); if (t > 0) b.tier = t; }
    {
        double v = 0;
        if (IsPlainNumber(str("rating"), v)) { b.hasWnx = true; b.wnx = v; }
    }

    // 차량 종류 아이콘(/classIcons/SPG.svg, alt="SPG") → 자주포 여부
    b.isArty = EqualsNoCase(str("cls"), L"SPG") || EqualsNoCase(str("clsSrc"), L"SPG");

    if (jr.contains("data") && jr["data"].is_object()) {
        const auto& d = jr["data"];
        auto num = [&](const char* key, double& out) -> bool {
            return d.contains(key) && d[key].is_string() &&
                   IsPlainNumber(Trim(FromUtf8(d[key].get<std::string>())), out);
        };
        double dmg = 0, ast = 0;
        if (num("damage", dmg) && num("assist", ast)) {
            b.hasDetail = true;
            b.damage = (int)dmg;
            b.assist = (int)ast;
        }
        {
            double v = 0;                      // 격파는 자주포도 의미가 있으므로 항상 읽는다
            if (num("frags", v)) { b.hasFrags = true; b.frags = (int)v; }
        }
        if (!b.isArty) {                       // 자주포: 발견/도탄 칸은 아예 읽지 않는다
            double v = 0;
            if (num("spots", v))   b.spotted = (int)v;
            if (num("blocked", v)) b.bounces = (int)v;
        }
        if (d.contains("accuracy") && d["accuracy"].is_string()) {
            static const std::wregex reShots(L"^(\\d+)\\s*/\\s*(\\d+)\\s*/\\s*(\\d+)$");
            std::wsmatch sm;
            const std::wstring acc = Trim(FromUtf8(d["accuracy"].get<std::string>()));
            if (std::regex_match(acc, sm, reShots)) {
                b.hasShots = true;
                b.shots = (int)std::wcstol(sm[1].str().c_str(), nullptr, 10);
                b.hits  = (int)std::wcstol(sm[2].str().c_str(), nullptr, 10);
                b.pens  = (int)std::wcstol(sm[3].str().c_str(), nullptr, 10);
            }
        }
    }

    return b;
}

} // namespace

// ═════════════════════════════════════════════════════════════
UrlInfo CWnxParser::ClassifyUrl(const std::wstring& url)
{
    UrlInfo u;
    // 실제 주소 형태 (서버가 닉네임-ID 뒤에 온다). 영어는 접두어가 없고, 다른 언어는 경로 맨 앞에 언어 코드가 붙는다:
    //   https://tomato.gg/stats/Nick-123/ASIA   https://tomato.gg/ko/stats/Nick-123/ASIA   (cs de es fr hr ko pl ru tr zh ...)
    static const std::wregex re(
        L"^https?://(?:www\\.)?tomato\\.gg(?:/[A-Za-z]{2}(?:-[A-Za-z]{2,4})?)?/stats/([A-Za-z0-9_]+)-(\\d+)/([A-Za-z]+)(/[^?#]*)?(?:\\?([^#]*))?(?:#.*)?$",
        std::regex::icase);
    std::wsmatch m;
    if (!std::regex_match(url, m, re)) return u;

    u.nick      = m[1].str();
    u.accountId = m[2].str();
    u.server    = m[3].str();

    // 서버 뒤에 경로가 더 붙으면(예: /ASIA/rankings) 다른 탭으로 본다.
    std::wstring extraPath = m[4].matched ? m[4].str() : L"";
    extraPath.erase(std::remove(extraPath.begin(), extraPath.end(), L'/'), extraPath.end());

    // 쿼리의 tab=... 인자. Main 탭에서는 이 인자가 아예 없다.
    std::wstring tab;
    if (m[5].matched) {
        const std::wstring q = m[5].str();
        size_t pos = 0;
        while (pos <= q.size()) {
            size_t amp = q.find(L'&', pos);
            if (amp == std::wstring::npos) amp = q.size();
            const std::wstring kv = q.substr(pos, amp - pos);
            const size_t eq = kv.find(L'=');
            if (eq != std::wstring::npos && EqualsNoCase(kv.substr(0, eq), L"tab")) tab = kv.substr(eq + 1);
            pos = amp + 1;
        }
    }

    u.subPath = !extraPath.empty() ? extraPath : tab;
    const bool isMain = extraPath.empty() && (tab.empty() || EqualsNoCase(tab, L"main"));
    u.tab = isMain ? TabKind::Main : TabKind::Other;
    return u;
}

bool CWnxParser::ParseOverview(const std::wstring& pageText, const std::wstring& nick,
                               OverviewData& out, std::wstring* err)
{
    auto fail = [&](const std::wstring& msg) { if (err) *err = msg; return false; };

    // 이전 페이지 DOM 이 남아있는 경우 방어
    if (ToLower(pageText).find(ToLower(nick)) == std::wstring::npos) return fail(L"닉네임이 페이지에 없음");

    const auto tk = Tokenize(pageText);
    OverviewData ov;
    std::wstring e1, e2;
    if (ParseOverviewByLabels(tk, ov, &e1))    { out = std::move(ov); return true; }   // 영어 화면 (기존 경로)
    ov = OverviewData();
    if (ParseOverviewByStructure(tk, ov, &e2)) { out = std::move(ov); return true; }   // 그 밖의 모든 언어
    return fail(e2 + L" / 영어 라벨 경로: " + e1);
}

bool CWnxParser::ParseBattles(const std::string& jsonUtf8, std::vector<BattleRecord>& out, std::wstring* err)
{
    out.clear();
    auto fail = [&](const wchar_t* msg) { if (err) *err = msg; return false; };
    if (jsonUtf8.empty()) return fail(L"빈 응답");

    try {
        nlohmann::json j = nlohmann::json::parse(jsonUtf8);
        if (!j.is_object())                 return fail(L"JSON 객체가 아님");
        if (!j.value("header", false))      return fail(L"전투 행을 못 찾음 (아직 로딩 중이거나 사이트 구조가 바뀜)");
        if (!j.value("ok", false))          return fail(L"Battles 수집 실패");
        if (!j.contains("rows") || !j["rows"].is_array()) return fail(L"rows 없음");

        for (auto& jr : j["rows"]) out.push_back(MakeRecord(jr));
    } catch (...) {
        out.clear();
        return fail(L"JSON 파싱 예외");
    }

    // 절반 이상이 티어(로마 숫자)를 가지고 있으면, 티어 없는 행(요약 블록 등)은 전투 행이 아니라고 본다.
    size_t withTier = 0;
    for (auto& b : out) if (b.tier > 0) ++withTier;
    if (!out.empty() && withTier * 2 >= out.size())
        out.erase(std::remove_if(out.begin(), out.end(), [](const BattleRecord& b) { return b.tier == 0; }), out.end());

    return true;
}
