#pragma once
// ─────────────────────────────────────────────────────────────
// Tomato.gg 페이지에 주입하는 JavaScript 모음.
// ★ 사이트 DOM 이 바뀌어 수집이 깨지면 이 파일만 고치면 됩니다.
//
// [2026-12 개편 대응]
//  · 사이트가 다국어(cs de es fr hr ko pl ru tr zh + en)를 지원하고, 클래스명이 Tailwind 로 바뀌었다.
//  · 그래서 "번역되는 글자"와 "클래스명" 은 기준으로 쓰지 않는다. 대신 언어와 상관없는 것만 쓴다.
//      - 전투 행      : result="win|loss" 속성을 가진 요소 (안에 /result_icons/damage 아이콘이 있어야 행으로 인정)
//      - 수치 칸      : 아이콘 이미지 경로 /result_icons/<damage|frags|blocked|credits|assist|spots|accuracy|...>.webp
//      - 차량 종류    : /classIcons/<SPG|HT|MT|LT|TD>.svg
//      - 티어/전차명  : 로마 숫자 텍스트(X, IX ...)와 그 바로 다음 텍스트
//      - 지표값       : 정확히 "WNX" / "WN8" 인 요소 바로 옆 요소
// ─────────────────────────────────────────────────────────────
#include <string>

namespace TomatoJs {

// 페이지 전체 보이는 텍스트
inline const wchar_t* PageText =
    L"(function(){ return document.body ? document.body.innerText : ''; })()";

// 사이트가 지금 보여주는 지표 모드: 'WNX' / 'WN8' / ''
//  표의 지표 행(또는 전투 행)에는 "WNX" 라벨 바로 뒤에 숫자가 온다. 언어와 무관하다.
//  (상단 탭 버튼 "WNX","WN8" 은 바로 뒤가 숫자가 아니므로 걸러진다.)
inline const wchar_t* SiteMode = LR"JS(
(function(){
  var txt = document.body ? (document.body.innerText || document.body.textContent || '') : '';
  var tk = txt.split(/[\n\t]+/).map(function (s) { return s.trim(); }).filter(Boolean);
  var num = /^[-+]?\d[\d.,\s\u00A0\u202F]*$/;
  for (var i = 0; i < tk.length - 1; i++)
    if (/^WN(X|8)$/i.test(tk[i]) && num.test(tk[i + 1])) return tk[i].toUpperCase();
  return '';
})()
)JS";

// 전투 목록 공통 함수들
inline const wchar_t* BattlesCommon = LR"JS(
var TGC_ROMAN = /^(XI|X|IX|VIII|VII|VI|V|IV|III|II|I)$/;
var TGC_ICONS = ['damage', 'frags', 'blocked', 'credits', 'assist', 'spots', 'accuracy', 'experience', 'mark'];

function tgcT(e) { return ((e && e.textContent) || '').replace(/\s+/g, ' ').trim(); }

function tgcSrcName(img) {                        // ".../classIcons/SPG.svg?x" → "SPG"
  var s = (img.getAttribute('src') || '').split('?')[0].split('/').pop();
  return s.replace(/\.[a-z0-9]+$/i, '');
}

function tgcTexts(root) {                         // 보이는 텍스트 노드를 문서 순서대로
  var out = [], w = document.createTreeWalker(root, NodeFilter.SHOW_TEXT, null), n;
  while ((n = w.nextNode())) {
    var t = (n.nodeValue || '').replace(/\s+/g, ' ').trim();
    if (t) out.push(t);
  }
  return out;
}

// 전투 행인가: result 속성 + 딜량 아이콘
function tgcIsRow(el) {
  return el.hasAttribute('result') && !!el.querySelector('img[src*="/result_icons/damage"]');
}

// 페이지의 전투 행들 (DOM 순서 = 최신순). 목록이 여러 개면 행이 가장 많은 목록을 고른다.
function tgcRows() {
  var all = document.querySelectorAll('[result]'), cand = [];
  for (var i = 0; i < all.length; i++) if (tgcIsRow(all[i])) cand.push(all[i]);
  cand = cand.filter(function (a) { return !cand.some(function (b) { return b !== a && b.contains(a); }); });
  var groups = [];
  cand.forEach(function (r) {
    var key = r.parentElement ? r.parentElement.parentElement : null, g = null;
    for (var k = 0; k < groups.length; k++) if (groups[k].key === key) g = groups[k];
    if (!g) { g = { key: key, rows: [] }; groups.push(g); }
    g.rows.push(r);
  });
  var best = null;
  groups.forEach(function (g) { if (!best || g.rows.length > best.rows.length) best = g; });
  return best ? best.rows : [];
}
)JS";

// 한 행에서 값을 의미 단위로 읽는다.
inline const wchar_t* BattlesRowInfo = LR"JS(
function tgcRating(row, info) {                   // <div>WNX</div><span>6129</span>
  var els = row.querySelectorAll('div,span');
  for (var i = 0; i < els.length; i++) {
    var e = els[i];
    if (e.children.length > 0) continue;
    var t = tgcT(e);
    if (!/^WN(X|8)$/i.test(t)) continue;
    var v = e.nextElementSibling ? tgcT(e.nextElementSibling) : '';
    if (/^\d/.test(v)) { info.label = t.toUpperCase(); info.rating = v; return; }
  }
  var m = /WN(X|8)\s*(\d[\d.,\s\u00A0\u202F]*)/i.exec(tgcT(row));
  if (m) { info.label = ('WN' + m[1]).toUpperCase(); info.rating = m[2].trim(); }
}

function tgcRowInfo(row) {
  var info = {};
  info.res = (row.getAttribute('result') || '').toLowerCase();       // win | loss

  // 왼쪽 패널 텍스트: [서버뱃지] 맵 [~전] [8:48] 티어 전차명
  var tn = tgcTexts(row.firstElementChild || row);
  var ti = -1, i;
  for (i = 1; i < tn.length; i++) if (TGC_ROMAN.test(tn[i])) { ti = i; break; }
  if (ti < 0) { tn = tgcTexts(row); for (i = 1; i < tn.length; i++) if (TGC_ROMAN.test(tn[i])) { ti = i; break; } }
  info.tier = ti >= 0 ? tn[ti] : '';
  info.tank = ti >= 0 && ti + 1 < tn.length ? tn[ti + 1] : '';
  var before = ti >= 0 ? tn.slice(0, ti) : tn.slice(0, 3);
  if (before.length >= 3 && /^[A-Z]{2,5}$/.test(before[0])) before = before.slice(1);   // 서버 뱃지(ASIA/EU/NA)
  info.map = before.length ? before[0] : '';
  info.dur = '';
  before.forEach(function (t) { if (/^\d{1,2}:\d{2}(:\d{2})?$/.test(t)) info.dur = t; });
  info.ago = before.length > 1 && before[1] !== info.dur ? before[1] : '';

  var ci = row.querySelector('img[src*="/classIcons/"]');             // SPG 이면 자주포
  info.cls = ci ? tgcSrcName(ci) : '';
  info.clsSrc = info.cls;
  var vi = row.querySelector('img[src*="/vehicle/"]');
  info.tankKey = vi ? tgcSrcName(vi) : '';

  var data = {};                                                      // 아이콘 파일명 → 값
  TGC_ICONS.forEach(function (k) {
    var im = row.querySelector('img[src*="/result_icons/' + k + '"]');
    if (!im) return;
    var ic = im.closest('.icon');
    data[k] = tgcT(ic ? ic.parentElement : im.parentElement);
  });
  info.data = data;
  tgcRating(row, info);
  return info;
}
)JS";

// Battles 목록 읽기: 결과는 JSON 객체 { ok, header, mode, via, rows:[...], html:[...] }
inline std::wstring ReadBattles()
{
    std::wstring js = L"(function(){";
    js += BattlesCommon;
    js += BattlesRowInfo;
    js += LR"JS(
var res = { ok: false, header: false, mode: null, via: 'result-attr', rows: [], html: [] };
try {
  var rows = tgcRows();
  if (!rows.length) return res;
  res.header = true;
  res.rows = rows.map(function (r) {
    var info = tgcRowInfo(r);
    info.lines = (r.innerText || r.textContent || '').split('\n').map(function (s) { return s.replace(/\s+/g, ' ').trim(); }).filter(Boolean);
    info.alts = [];
    info.win = null;
    return info;
  });
  for (var q = 0; q < res.rows.length && !res.mode; q++) if (res.rows[q].label) res.mode = res.rows[q].label;
  res.html = rows.slice(0, 2).map(function (r) { return (r.outerHTML || '').slice(0, 30000); });
  res.ok = true;
} catch (e) { res.err = String(e); }
return res;
)JS";
    js += L"})()";
    return js;
}

// 지연 로딩 유도: 전투 행(없으면 페이지 맨 아래)을 잠깐 화면에 보였다가 원위치
inline std::wstring NudgeBattles()
{
    std::wstring js = L"(function(){";
    js += BattlesCommon;
    js += LR"JS(
var y = window.scrollY, rows = tgcRows();
if (rows.length) rows[0].scrollIntoView({ block: 'center' });
else window.scrollTo(0, document.documentElement.scrollHeight);
setTimeout(function () { window.scrollTo(0, y); }, 900);
return rows.length ? 'nudged-row' : 'nudged-bottom';
)JS";
    js += L"})()";
    return js;
}

} // namespace TomatoJs
