// 개발 문서 · 와이어프레임 → 정적 HTML 묶음. .dev/export-docs.ps1 이 부른다(Node 내장만 쓴다).
//   node build.js <저장소> <출력 폴더> [--no-shots] [--chrome <경로>]
'use strict';
const fs = require('fs');
const path = require('path');
const os = require('os');
const { execFileSync } = require('child_process');
const md = require('./md');
const { esc } = md;

const args = process.argv.slice(2);
const REPO = path.resolve(args[0] || path.join(__dirname, '..', '..'));
const OUT = path.resolve(args[1] || path.join(REPO, '..', 'nvr-docs-export'));
const NO_SHOTS = args.includes('--no-shots');
const chromeArg = args.indexOf('--chrome') >= 0 ? args[args.indexOf('--chrome') + 1] : '';
const P = path.posix;

// ---------- 출력 폴더 비우기 ----------
if (path.basename(OUT) !== 'nvr-docs-export') { console.error('출력 폴더 이름은 nvr-docs-export 여야 한다(실수로 다른 폴더를 비우지 않게): ' + OUT); process.exit(2); }
if (fs.existsSync(OUT)) for (const e of fs.readdirSync(OUT)) fs.rmSync(path.join(OUT, e), { recursive: true, force: true });
fs.mkdirSync(OUT, { recursive: true });

const write = (rel, text) => { const f = path.join(OUT, rel); fs.mkdirSync(path.dirname(f), { recursive: true }); fs.writeFileSync(f, text, 'utf8'); };
const copy = (srcRel, outRel) => { const f = path.join(OUT, outRel); fs.mkdirSync(path.dirname(f), { recursive: true }); fs.copyFileSync(path.join(REPO, srcRel), f); };
const readRepo = (rel) => fs.readFileSync(path.join(REPO, rel), 'utf8');
const existsRepo = (rel) => fs.existsSync(path.join(REPO, rel));

copy('.dev/export-docs/site.css', 'assets/site.css');
copy('.dev/export-docs/site.js', 'assets/site.js');
copy('.dev/export-docs/dc-runtime.js', 'wireframes/dc-runtime.js');

// ---------- 문서 목록 ----------
function listMd(dir, recursive) {
  const abs = path.join(REPO, dir);
  if (!fs.existsSync(abs)) return [];
  const out = [];
  for (const e of fs.readdirSync(abs, { withFileTypes: true }).sort((a, b) => a.name.localeCompare(b.name))) {
    const rel = P.join(dir, e.name);
    if (e.isDirectory()) { if (recursive) out.push(...listMd(rel, true)); } else if (e.name.endsWith('.md')) out.push(rel);
  }
  return out;
}
const GROUPS = [
  { name: '저장소 소개', files: ['README.md'] },
  { name: '요구사항 · 아키텍처(PRD)', files: listMd('docs/prds') },
  { name: '화면 설계 · 디자인', files: listMd('docs/designs') },
  { name: 'KCMVP 암호 모듈', files: listMd('docs/kcmvp') },
  { name: '보안 인증(CC · 시험)', files: listMd('docs/cert', true) },
  { name: 'CI · 이식', files: listMd('docs/ci') },
  { name: '세션 기록', files: listMd('.dev/session-notes') },
  { name: '문서 안내', files: existsRepo('docs/README.md') ? ['docs/README.md'] : [] } // 여러 문서가 링크하는 docs 목차
];
const outRelOf = (srcRel) => srcRel.replace(/^\.dev\//, 'dev/').replace(/\.md$/, '.html');
const docMap = new Map();
for (const g of GROUPS) for (const f of g.files) docMap.set(f, outRelOf(f));

function gitDate(rel) {
  try {
    const d = execFileSync('git', ['-c', 'core.quotepath=off', 'log', '-1', '--format=%cs', '--', rel], { cwd: REPO, encoding: 'utf8' }).trim();
    if (d) return d;
  } catch (e) { /* git 없음 */ }
  return fs.statSync(path.join(REPO, rel)).mtime.toISOString().slice(0, 10);
}
function relLink(fromOut, toOut) {
  let r = P.relative(P.dirname(fromOut), toOut);
  if (!r) r = P.basename(toOut);
  return r.split('/').map((s) => s.replace(/%/g, '%25').replace(/ /g, '%20').replace(/#/g, '%23').replace(/\?/g, '%3F')).join('/');
}
const ASSET_RE = /\.(svg|png|jpe?g|gif|webp|ico)$/i;

function resolver(srcRel, fromOut) {
  return (url, isImg) => {
    if (!url) return null;
    if (/^(https?:|mailto:|data:)/i.test(url)) return { href: url };
    if (url.startsWith('#')) return { href: url };
    const hash = url.indexOf('#');
    const p = hash >= 0 ? url.slice(0, hash) : url;
    const frag = hash >= 0 ? url.slice(hash) : '';
    let dec = p;
    try { dec = decodeURIComponent(p); } catch (e) { /* 그대로 */ }
    if (/\s/.test(dec) && !existsRepo(P.join(P.dirname(srcRel), dec))) return null; // [저장](사유 필수) 같은 글자
    const target = P.normalize(P.join(P.dirname(srcRel), dec)).replace(/\/$/, '');
    if (target.startsWith('..')) return null;
    if (docMap.has(target)) return { href: relLink(fromOut, docMap.get(target)) + frag };
    if (target === 'docs/designs/nvr-architecture.html') return { href: relLink(fromOut, target) + frag };
    if (target === 'docs/designs/wireframes' || target.startsWith('docs/designs/wireframes/')) {
      const m = /([A-Za-z0-9]+)\.dc\.html$/.exec(target);
      if (m && existsRepo(target)) return { href: relLink(fromOut, 'wireframes/' + m[1] + '.html') };
      if (target === 'docs/designs/wireframes' || /README\.md$/.test(target)) return { href: relLink(fromOut, 'wireframes/index.html') };
    }
    if (existsRepo(target)) {
      if ((isImg || ASSET_RE.test(target)) && fs.statSync(path.join(REPO, target)).isFile()) {
        const o = target.replace(/^\.dev\//, 'dev/');
        copy(target, o);
        return { href: relLink(fromOut, o) + frag };
      }
      return { xref: target };
    }
    return null;
  };
}
function htmlRewriter(resolve) {
  return (html) => html.replace(/\s(href|src)="([^"]*)"/g, (m, attr, url) => {
    const r = resolve(url.replace(/&amp;/g, '&'), attr === 'src');
    if (r && r.href) return ' ' + attr + '="' + esc(r.href) + '"';
    if (r && r.xref) return ' data-xref="' + esc(r.xref) + '"';
    return m;
  });
}

function pageHead(title, depth, extraHead, htmlAttrs) {
  const up = '../'.repeat(depth);
  return '<!doctype html>\n<html lang="ko"' + (htmlAttrs || '') + '>\n<head>\n<meta charset="utf-8">\n<meta name="viewport" content="width=device-width, initial-scale=1">\n' +
    '<title>' + esc(title) + '</title>\n<link rel="stylesheet" href="' + up + 'assets/site.css">\n<script src="' + up + 'assets/site.js"></script>\n' + (extraHead || '') + '</head>\n';
}
function topBar(depth, crumb, navHtml) {
  const up = '../'.repeat(depth);
  return '<header class="s-top"><a class="brand" href="' + up + 'index.html">Open NVR 문서</a><span class="crumb">' + crumb + '</span><nav class="nav">' + (navHtml || '') +
    '<button type="button" class="s-btn theme-btn">테마</button></nav></header>\n';
}

// ---------- 문서 변환 ----------
const docsInfo = [];
for (const g of GROUPS) {
  for (const srcRel of g.files) {
    const outRel = docMap.get(srcRel);
    const depth = outRel.split('/').length - 1;
    const resolve = resolver(srcRel, outRel);
    const r = md.render(readRepo(srcRel), { resolve, rewriteHtml: htmlRewriter(resolve) });
    const title = r.title || P.basename(srcRel, '.md');
    const updated = gitDate(srcRel);
    docsInfo.push({ group: g.name, srcRel, outRel, title, desc: r.desc, updated, status: r.meta.status || '' });
    const toc = r.toc.length
      ? '<nav class="s-toc" aria-label="목차"><details open><summary>목차</summary><ul>' +
        r.toc.map((t) => '<li class="l' + t.level + '"><a href="#' + esc(t.id) + '">' + esc(t.text) + '</a></li>').join('') + '</ul></details></nav>'
      : '<nav class="s-toc" aria-label="목차"></nav>';
    const meta = '<div class="doc-meta"><span>' + esc(srcRel) + '</span><span>수정 ' + esc(updated) + '</span>' + (r.meta.status ? '<span>상태 ' + esc(r.meta.status) + '</span>' : '') + '</div>';
    // 첫 h1 바로 뒤에 메타 줄
    let body = r.html;
    const h1end = body.indexOf('</h1>');
    body = h1end >= 0 ? body.slice(0, h1end + 5) + meta + body.slice(h1end + 5) : meta + body;
    write(outRel, pageHead(title + ' — Open NVR 문서', depth) + '<body class="site doc">\n' + topBar(depth, esc(g.name) + ' › ' + esc(title)) +
      '<div class="s-layout">' + toc + '<main class="md">' + body + '</main></div>\n</body>\n</html>\n');
  }
}
copy('docs/designs/nvr-architecture.html', 'docs/designs/nvr-architecture.html');

// ---------- 와이어프레임 ----------
const WF = 'docs/designs/wireframes';
const canvas = JSON.parse(readRepo(WF + '/canvas.json'));
const between = (s, a, b) => { const i = s.indexOf(a); if (i < 0) return ''; const j = s.indexOf(b, i + a.length); return j < 0 ? '' : s.slice(i + a.length, j); };
const comps = {};
function parseComp(name) {
  if (comps[name]) return comps[name];
  const file = WF + '/' + name + '.dc.html';
  if (!existsRepo(file)) return null;
  const t = readRepo(file);
  const helmet = between(t, '<helmet>', '</helmet>');
  let css = '';
  helmet.replace(/<style[^>]*>([\s\S]*?)<\/style>/g, (m, c) => { css += c + '\n'; return m; });
  css = css.replace(/@font-face\s*\{[^}]*url\(\s*['"]?https?:[^}]*\}/g, '').replace(/@import[^;]*;/g, '');
  let body = between(t, '</helmet>', '</x-dc>');
  body = body
    .replace(/<sc-for\b/g, '<template data-dc="for"').replace(/<\/sc-for>/g, '</template>')
    .replace(/<sc-if\b/g, '<template data-dc="if"').replace(/<\/sc-if>/g, '</template>')
    .replace(/<dc-import\b/g, '<template data-dc="import"').replace(/<\/dc-import>/g, '</template>')
    .replace(/\b([A-Za-z0-9]+)\.dc\.html\b/g, '$1.html');
  const sm = /<script type="text\/x-dc" data-dc-script data-props='([^']*)'>([\s\S]*?)<\/script>/.exec(t);
  const defaults = {};
  let preview = null;
  let script = 'class Component extends DCLogic {}';
  if (sm) {
    try {
      const pr = JSON.parse(sm[1]);
      for (const k of Object.keys(pr)) { if (k === '$preview') preview = pr[k]; else if (pr[k] && 'default' in pr[k]) defaults[k] = pr[k].default; }
    } catch (e) { /* 속성 없음 */ }
    script = sm[2].replace(/\b([A-Za-z0-9]+)\.dc\.html\b/g, '$1.html');
  }
  const imports = [...new Set([...body.matchAll(/<template data-dc="import" name="([^"]+)"/g)].map((m) => m[1]))];
  const title = (/<title>([^<]*)<\/title>/.exec(t) || [])[1] || name;
  comps[name] = { name, css, body, script, defaults, preview, imports, title };
  return comps[name];
}
function compClosure(name, acc) {
  acc = acc || [];
  const c = parseComp(name);
  if (!c || acc.includes(name)) return acc;
  for (const i of c.imports) compClosure(i, acc);
  acc.push(name);
  return acc;
}

// 테마 토큰: 디자인 시스템 문서 표 → Tokens.dc.html 값으로 덮는다. 다크가 :root 기본, 라이트는 html[data-theme=light].
const tokDark = {}, tokLight = {}, tokVid = {};
for (const l of readRepo('docs/designs/2026-10-24-nvr-디자인-시스템.md').split(/\r?\n/)) {
  const cells = l.split('|').map((c) => c.trim());
  if (cells.length < 5) continue;
  const name = /^`(--[a-z0-9]+)`/.exec(cells[1] || '');
  if (!name) continue;
  const vals = cells.slice(2).map((c) => /^`(#[0-9A-Fa-f]{3,8}|rgba?\([^)]*\))`$/.exec(c)).filter(Boolean).map((m) => m[1]);
  if (vals.length >= 2) { tokDark[name[1]] = vals[0]; tokLight[name[1]] = vals[1]; }
  else if (vals.length === 1 && /^--v/.test(name[1])) tokVid[name[1]] = vals[0];
}
{
  const t = readRepo(WF + '/Tokens.dc.html');
  const block = (sel) => { const m = new RegExp('\\' + sel + '\\{([^}]*)\\}').exec(t); return m ? m[1] : ''; };
  const parse = (s, into) => s.split(';').forEach((d) => { const m = /^\s*(--[a-z0-9]+)\s*:\s*(.+?)\s*$/.exec(d); if (m) into[m[1]] = m[2]; });
  parse(block('.th-dark'), tokDark); parse(block('.th-light'), tokLight); parse(block('.vid'), tokVid);
}
const decl = (o) => Object.keys(o).map((k) => k + ':' + o[k]).join(';');
const TOKENS_CSS = ':root{' + decl(tokDark) + ';' + decl(tokVid) + '}\nhtml[data-theme="light"]{' + decl(tokLight) + '}\n';

const order = canvas.order.filter((f) => canvas.boards[f]);
const boards = order.map((f) => {
  const b = canvas.boards[f];
  const name = f.replace(/\.dc\.html$/, '');
  const m = /^(SB\d+(?:–SB\d+)?|S\d+)\s+(.*)$/.exec(b.title);
  // 메모: 같은 페이지 · 같은 높이 · 오른쪽에 있는 가장 가까운 메모
  let note = null, best = Infinity;
  for (const k of Object.keys(canvas.notes || {})) {
    const nt = canvas.notes[k];
    if (nt.page !== b.page || nt.kind === 'title1' || nt.y !== b.y || nt.x < b.x + b.w) continue;
    if (nt.x - (b.x + b.w) < best) { best = nt.x - (b.x + b.w); note = nt; }
  }
  return { file: f, name, id: m ? m[1] : name, label: m ? m[2] : b.title, title: b.title, w: b.w, h: b.h, page: b.page, note };
});

function memoHtml(note) {
  if (!note) return '';
  const lines = note.text.split('\n');
  const head = lines.shift();
  const items = lines.map((l) => {
    const m = /^((?:S|SB|T)\d+(?:-\d+)?)\s+(.*)$/.exec(l);
    return '<li>' + (m ? '<code>' + esc(m[1]) + '</code>' + esc(m[2]) : esc(l)) + '</li>';
  }).join('');
  return '<details class="wf-memo" open><summary>메모 · 요소 ID — ' + esc(head) + '</summary><ul>' + items + '</ul></details>';
}

boards.forEach((b, i) => {
  const names = compClosure(b.name);
  const root = comps[b.name];
  const prev = boards[i - 1], next = boards[i + 1];
  const nav = (prev ? '<a class="s-btn" href="' + prev.name + '.html" title="' + esc(prev.title) + '">← 이전</a>' : '<span class="s-btn" aria-disabled="true">← 이전</span>') +
    '<a class="s-btn" href="index.html">갤러리</a>' +
    (next ? '<a class="s-btn" href="' + next.name + '.html" title="' + esc(next.title) + '">다음 →</a>' : '<span class="s-btn" aria-disabled="true">다음 →</span>');
  const css = names.map((n) => '/* ' + n + ' */\n' + comps[n].css).join('\n');
  const head = '<script>if(/[?&]bare=1/.test(location.search))document.documentElement.classList.add("bare");</script>\n' +
    '<style id="dc-tokens">\n' + TOKENS_CSS + '</style>\n<style id="dc-helmet">\n' + css + '</style>\n';
  const tpls = names.map((n) => '<template id="tpl-' + n + '">' + comps[n].body + '</template>').join('\n');
  const scripts = names.map((n) => '<script type="text/x-dc-class" data-name="' + n + '" data-defaults="' + esc(JSON.stringify(comps[n].defaults)) + '">' + comps[n].script + '</script>').join('\n');
  const html = pageHead(b.title + ' — 와이어프레임', 1, head, ' data-wire data-theme="dark"') +
    '<body class="site wire">\n' + topBar(1, '와이어프레임 › ' + esc(b.id) + ' ' + esc(b.label), nav) +
    '<section class="wf-info"><h1><span class="id">' + esc(b.id) + '</span>' + esc(b.label) + '<span class="size">' + b.w + ' × ' + b.h + ' · ' + esc(b.file) + '</span></h1>' + memoHtml(b.note) + '</section>\n' +
    '<div class="wf-stage"><div class="wf-frame" style="width:' + b.w + 'px;height:' + b.h + 'px"><div id="dc-root"></div></div></div>\n' +
    tpls + '\n' + scripts + '\n<script>window.DC_ROOT=' + JSON.stringify(b.name) + ';window.DC_PROPS={};</script>\n<script src="dc-runtime.js"></script>\n</body>\n</html>\n';
  write('wireframes/' + b.name + '.html', html);
  b.title2 = root.title;
});

// 갤러리
{
  let body = '<div class="s-wrap"><div class="s-hero"><h1>와이어프레임 갤러리</h1><p>' + esc(canvas.title || '') + ' — ' + boards.length +
    '개 보드. 썸네일은 각 페이지를 실제 크기로 렌더한 것이다. 누르면 화면을 직접 눌러 볼 수 있는 페이지가 열린다. 설계 문서: <a href="../' +
    relLink('index.html', 'docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.html') + '">와이어프레임 및 스토리보드</a> · <a href="../' +
    relLink('index.html', 'docs/designs/2026-10-24-nvr-디자인-시스템.html') + '">디자인 시스템</a></p></div>';
  for (const pg of canvas.pages) {
    const list = boards.filter((b) => b.page === pg.id);
    if (!list.length) continue;
    const tall = pg.id === 'flows';
    body += '<section class="s-group"><h2>' + esc(pg.name) + ' <small style="color:var(--s-muted);font-weight:400">' + list.length + '개</small></h2><div class="s-thumbs' + (tall ? ' tall' : '') + '">';
    for (const b of list) {
      body += '<a class="s-thumb' + (tall ? ' tall' : '') + '" href="' + b.name + '.html"><div class="img"><img loading="lazy" src="thumbs/' + b.name + '.png" width="' + b.w + '" height="' + b.h +
        '" alt="' + esc(b.title) + ' 썸네일"></div><div class="cap"><b>' + esc(b.id) + '</b>' + esc(b.label) + '<small>' + b.w + ' × ' + b.h + '</small></div></a>';
    }
    body += '</div></section>';
  }
  body += '</div>';
  write('wireframes/index.html', pageHead('와이어프레임 갤러리 — Open NVR 문서', 1) + '<body class="site">\n' + topBar(1, '와이어프레임 갤러리') + body + '\n</body>\n</html>\n');
}

// ---------- 첫 화면 ----------
{
  const design = docsInfo.find((d) => /와이어프레임/.test(d.srcRel));
  let body = '<div class="s-wrap"><div class="s-hero"><h1>Open NVR 개발 문서</h1><p>저장소 문서 ' + docsInfo.length + '개 · 와이어프레임 ' + boards.length +
    '개를 브라우저에서 바로 보도록 내보낸 묶음(' + new Date().toISOString().slice(0, 10) + ' 생성). 인터넷 없이 열린다.</p></div>' +
    '<div class="s-quick">' +
    '<a class="s-card" href="wireframes/index.html"><span class="t">와이어프레임 갤러리 →</span><span class="d">화면 S0–S23 · 스토리보드 SB1–SB19 · 공용 컴포넌트 · 테마 토큰. 각 화면은 실제로 눌러 볼 수 있다.</span></a>' +
    '<a class="s-card" href="docs/designs/nvr-architecture.html"><span class="t">아키텍처 설명서 →</span><span class="d">서버 · 클라이언트 · 저장 · 암호 · 이중화 구조를 그림으로 설명한 페이지(원본 HTML 그대로).</span></a>' +
    (design ? '<a class="s-card" href="' + design.outRel + '"><span class="t">화면 설계 문서 →</span><span class="d">' + esc(design.title) + '</span></a>' : '') +
    '</div>';
  for (const g of GROUPS) {
    const list = docsInfo.filter((d) => d.group === g.name);
    if (!list.length) continue;
    body += '<section class="s-group"><h2>' + esc(g.name) + '</h2><div class="s-list">';
    for (const d of list) {
      body += '<a class="s-card" href="' + relLink('index.html', d.outRel) + '"><span class="t">' + esc(d.title) + '</span><span class="d">' + esc(d.desc || '') +
        '</span><span class="m"><span>' + esc(d.srcRel) + '</span><span>수정 ' + esc(d.updated) + '</span>' + (d.status ? '<span>' + esc(d.status) + '</span>' : '') + '</span></a>';
    }
    body += '</div></section>';
  }
  body += '</div>';
  write('index.html', pageHead('Open NVR 개발 문서', 0) + '<body class="site">\n' + topBar(0, '문서 목록') + body + '\n</body>\n</html>\n');
}

// ---------- 썸네일(헤드리스 Chrome · Edge) ----------
function findChrome() {
  const c = [chromeArg, 'C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe', 'C:\\Program Files (x86)\\Google\\Chrome\\Application\\chrome.exe',
    'C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe', 'C:\\Program Files\\Microsoft\\Edge\\Application\\msedge.exe'].filter(Boolean);
  return c.find((p) => fs.existsSync(p)) || '';
}
function fileUrl(abs) { return 'file:///' + abs.replace(/\\/g, '/').split('/').map((s, i) => (i === 0 ? s : encodeURIComponent(s))).join('/'); }
function shot(browser, url, png, w, h) {
  const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'nvr-docs-shot-'));
  try {
    execFileSync(browser, ['--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run', '--no-default-browser-check', '--disable-extensions',
      '--user-data-dir=' + prof, '--window-size=' + w + ',' + h, '--virtual-time-budget=3000', '--screenshot=' + png, url], { stdio: 'ignore', timeout: 120000 });
  } finally { try { fs.rmSync(prof, { recursive: true, force: true }); } catch (e) { /* 남아도 무방 */ } }
}
if (!NO_SHOTS) {
  const browser = findChrome();
  if (!browser) { console.error('Chrome · Edge 를 찾지 못해 썸네일을 건너뛴다(--chrome <경로>)'); }
  else {
    fs.mkdirSync(path.join(OUT, 'wireframes', 'thumbs'), { recursive: true });
    for (const b of boards) {
      const png = path.join(OUT, 'wireframes', 'thumbs', b.name + '.png');
      shot(browser, fileUrl(path.join(OUT, 'wireframes', b.name + '.html')) + '?bare=1', png, b.w, b.h);
      if (!fs.existsSync(png)) console.error('썸네일 실패: ' + b.name);
    }
    console.log('썸네일 ' + fs.readdirSync(path.join(OUT, 'wireframes', 'thumbs')).length + '개');
  }
}

// ---------- 내부 링크 점검 ----------
function walk(dir) { return fs.readdirSync(dir, { withFileTypes: true }).flatMap((e) => (e.isDirectory() ? walk(path.join(dir, e.name)) : [path.join(dir, e.name)])); }
const htmlFiles = walk(OUT).filter((f) => f.endsWith('.html'));
const idCache = new Map();
const idsOf = (f) => {
  if (!idCache.has(f)) { const s = new Set(); for (const m of fs.readFileSync(f, 'utf8').matchAll(/\sid="([^"]*)"/g)) s.add(m[1].replace(/&amp;/g, '&').replace(/&quot;/g, '"')); idCache.set(f, s); }
  return idCache.get(f);
};
const broken = [];
let checked = 0;
for (const f of htmlFiles) {
  const text = fs.readFileSync(f, 'utf8');
  for (const m of text.matchAll(/\s(?:href|src)="([^"]*)"/g)) {
    const raw = m[1].replace(/&amp;/g, '&');
    if (!raw || raw === '#' || /^(https?:|mailto:|data:|javascript:)/i.test(raw) || raw.includes('{{')) continue;
    checked++;
    const hash = raw.indexOf('#');
    let p = hash >= 0 ? raw.slice(0, hash) : raw;
    let frag = hash >= 0 ? raw.slice(hash + 1) : '';
    p = p.replace(/\?.*$/, '');
    try { p = decodeURIComponent(p); frag = decodeURIComponent(frag); } catch (e) { /* 그대로 */ }
    const target = p ? path.resolve(path.dirname(f), p) : f;
    if (!fs.existsSync(target) || fs.statSync(target).isDirectory()) { broken.push(path.relative(OUT, f) + ' → ' + raw); continue; }
    if (frag && target.endsWith('.html') && !idsOf(target).has(frag)) broken.push(path.relative(OUT, f) + ' → ' + raw + ' (앵커 없음)');
  }
}
console.log('문서 ' + docsInfo.length + '개 · 와이어프레임 ' + boards.length + '개 · 내부 링크 ' + checked + '개 점검 · 깨진 링크 ' + broken.length + '개');
for (const b of broken.slice(0, 50)) console.log('  깨짐: ' + b);
console.log('열기: ' + path.join(OUT, 'index.html'));
process.exit(broken.length ? 1 : 0);
