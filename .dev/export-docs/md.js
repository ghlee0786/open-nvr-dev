// 작은 마크다운 → HTML 변환기(Node 내장만). GFM 의 표 · 펜스 코드 · 중첩 목록 · 강조 · 인라인 코드 · 링크 · 이미지 · 인용 · 원시 HTML 을 다룬다.
// render(text, { resolve(url) → {href}|{xref}|null, rewriteHtml(html) }) → { html, title, toc, meta, desc }
'use strict';

function esc(s) {
  return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
}
function unesc(s) {
  return s.replace(/&lt;/g, '<').replace(/&gt;/g, '>').replace(/&quot;/g, '"').replace(/&#39;/g, "'").replace(/&amp;/g, '&');
}
// GitHub 식 제목 앵커
function slugify(text) {
  return text.trim().toLowerCase().replace(/[^\p{L}\p{N}\p{M}\s_-]/gu, '').replace(/\s/g, '-');
}

const INLINE_TAGS = 'br|kbd|sub|sup|b|i|em|strong|a|span|img|code|small|u|s|del|ins|mark|abbr|details|summary|p|div';
const BLOCK_TAGS = new Set(('address article aside blockquote body center details dialog dd div dl dt fieldset figcaption figure footer form ' +
  'h1 h2 h3 h4 h5 h6 header hr html iframe li main nav ol p picture pre section summary table tbody td tfoot th thead tr ul img svg').split(' '));

const RE_FENCE = /^( {0,3})(`{3,}|~{3,})\s*([^`\s]*)[^`]*$/;
const RE_ATX = /^ {0,3}(#{1,6})(?:[ \t]+(.*?))?(?:[ \t]+#+)?[ \t]*$/;
const RE_HR = /^ {0,3}([-*_])(?:[ \t]*\1){2,}[ \t]*$/;
const RE_QUOTE = /^ {0,3}> ?/;
const RE_LIST = /^( *)([-*+]|\d{1,9}[.)])( +|$)(.*)$/;
const RE_TABLE_SEP = /^\s*\|?\s*:?-+:?\s*(\|\s*:?-+:?\s*)*\|?\s*$/;
const RE_HTML = /^ {0,3}(?:<!--|<\/?([a-zA-Z][a-zA-Z0-9-]*)(?:\s|\/?>|$))/;

function isHtmlStart(line) {
  const m = RE_HTML.exec(line);
  if (!m) return false;
  return !m[1] || BLOCK_TAGS.has(m[1].toLowerCase());
}

function splitRow(line) {
  let s = line.trim();
  if (s.startsWith('|')) s = s.slice(1);
  if (s.endsWith('|') && !s.endsWith('\\|')) s = s.slice(0, -1);
  const cells = [];
  let cur = '';
  for (let i = 0; i < s.length; i++) {
    const c = s[i];
    if (c === '\\' && s[i + 1] === '|') { cur += '|'; i++; continue; }
    if (c === '|') { cells.push(cur.trim()); cur = ''; continue; }
    cur += c;
  }
  cells.push(cur.trim());
  return cells;
}

class Renderer {
  constructor(opts) {
    this.resolve = opts.resolve || (() => null);
    this.rewriteHtml = opts.rewriteHtml || ((h) => h);
    this.toc = [];
    this.slugs = new Map();
    this.title = null;
  }

  uniqueSlug(text) {
    let base = slugify(text) || 'section';
    let s = base;
    const n = this.slugs.get(base) || 0;
    if (n) s = base + '-' + n;
    this.slugs.set(base, n + 1);
    return s;
  }

  // ---------- 인라인 ----------
  inline(src) {
    const ph = [];
    const P = (html) => { ph.push(html); return '\u0001' + (ph.length - 1) + '\u0002'; };
    let s = src;
    // 코드 스팬
    s = s.replace(/(`+)([\s\S]*?[^`])\1(?!`)/g, (m, ticks, body) => {
      let b = body.replace(/\n/g, ' ');
      if (/^ .* $/.test(b) && b.trim()) b = b.slice(1, -1);
      return P((b.length <= 24 ? '<code class="nw">' : '<code>') + esc(b) + '</code>');
    });
    // 줄 끝 강제 줄바꿈
    s = s.replace(/(?: {2,}|\\)\n/g, () => P('<br>'));
    // 이스케이프
    s = s.replace(/\\([!-\/:-@\[-`{-~])/g, (m, c) => P(esc(c)));
    // 원시 인라인 HTML
    s = s.replace(/<!--[\s\S]*?-->/g, (m) => P(m));
    s = s.replace(new RegExp('</?(?:' + INLINE_TAGS + ')(?:\\s[^<>]*)?/?>', 'gi'), (m) => P(this.rewriteHtml(m)));
    // 자동 링크 <http://…>
    s = s.replace(/<(https?:\/\/[^\s<>]+)>/g, (m, u) => P('<a href="' + esc(u) + '">' + esc(u) + '</a>'));
    // 이미지
    s = s.replace(/!\[([^\]]*)\]\(\s*<?([^)\s>]*)>?(?:\s+"([^"]*)")?\s*\)/g, (m, alt, url, title) => {
      const r = this.resolve(url, true);
      const href = r && r.href ? r.href : url;
      return P('<img src="' + esc(href) + '" alt="' + esc(alt) + '"' + (title ? ' title="' + esc(title) + '"' : '') + '>');
    });
    // 링크 — 대상이 저장소 밖으로 이어지지 않으면 글자만 남긴다
    s = s.replace(/\[((?:[^\[\]]|\[[^\]]*\])*)\]\(\s*<?([^)\s>]*)>?(?:\s+"([^"]*)")?\s*\)/g, (m, text, url, title) => {
      const r = this.resolve(url, false);
      if (r && r.href) return P('<a href="' + esc(r.href) + '"' + (title ? ' title="' + esc(title) + '"' : '') + '>') + text + P('</a>');
      if (r && r.xref) return P('<span class="xref" title="저장소 경로: ' + esc(r.xref) + '">') + text + P('</span>');
      return P('[') + text + P(esc('](' + url + (title ? ' "' + title + '"' : '') + ')'));
    });
    // 맨 URL
    s = s.replace(/(^|[\s(（])(https?:\/\/[^\s<>()\u0001\u0002]*[^\s<>().,;:!?'"\u0001\u0002])/g, (m, pre, u) => pre + P('<a href="' + esc(u) + '">' + esc(u) + '</a>'));
    // 남은 글자 이스케이프
    s = esc(s);
    // 강조
    s = s.replace(/~~(?=\S)([\s\S]*?\S)~~/g, '<del>$1</del>');
    s = s.replace(/\*\*\*(?=\S)([\s\S]*?\S)\*\*\*/g, '<strong><em>$1</em></strong>');
    s = s.replace(/\*\*(?=\S)([\s\S]*?\S)\*\*/g, '<strong>$1</strong>');
    s = s.replace(/(^|[^\p{L}\p{N}_])__(?=\S)([\s\S]*?\S)__(?![\p{L}\p{N}_])/gu, '$1<strong>$2</strong>');
    s = s.replace(/(^|[^*])\*(?=[^\s*])([\s\S]*?[^\s*])\*(?!\*)/g, '$1<em>$2</em>');
    s = s.replace(/(^|[^\p{L}\p{N}_])_(?=[^\s_])([\s\S]*?[^\s_])_(?![\p{L}\p{N}_])/gu, '$1<em>$2</em>');
    // 자리표시 복원(중첩 대비 반복)
    for (let k = 0; k < 5 && /\u0001\d+\u0002/.test(s); k++) s = s.replace(/\u0001(\d+)\u0002/g, (m, n) => ph[+n]);
    return s;
  }

  // ---------- 블록 ----------
  blocks(lines, tight) {
    const out = [];
    let i = 0;
    const n = lines.length;
    const blank = (l) => /^\s*$/.test(l);
    const startsBlock = (l, next) => RE_FENCE.test(l) || RE_ATX.test(l) || RE_HR.test(l) || RE_QUOTE.test(l) || RE_LIST.test(l) && RE_LIST.exec(l)[1].length < 4 && RE_LIST.exec(l)[4].trim() !== '' || isHtmlStart(l) || (l.includes('|') && next !== undefined && RE_TABLE_SEP.test(next) && next.includes('-'));
    while (i < n) {
      const line = lines[i];
      if (blank(line)) { i++; continue; }
      let m;
      // 펜스 코드
      if ((m = RE_FENCE.exec(line))) {
        const ind = m[1].length, fence = m[2], lang = m[3] || '';
        const body = [];
        i++;
        while (i < n) {
          const l = lines[i];
          const close = new RegExp('^ {0,3}' + (fence[0] === '`' ? '`' : '~') + '{' + fence.length + ',}\\s*$');
          if (close.test(l)) { i++; break; }
          body.push(l.replace(new RegExp('^ {0,' + ind + '}'), ''));
          i++;
        }
        const cls = lang ? ' class="language-' + esc(lang) + '"' : '';
        const label = lang ? '<span class="code-lang">' + esc(lang) + '</span>' : '';
        out.push('<pre' + (lang === 'mermaid' ? ' class="mermaid-src"' : '') + '>' + label + '<code' + cls + '>' + esc(body.join('\n')) + '</code></pre>');
        continue;
      }
      // ATX 제목
      if ((m = RE_ATX.exec(line))) {
        out.push(this.heading(m[1].length, (m[2] || '').trim()));
        i++;
        continue;
      }
      // 구분선
      if (RE_HR.test(line)) { out.push('<hr>'); i++; continue; }
      // 인용
      if (RE_QUOTE.test(line)) {
        const body = [];
        while (i < n && !blank(lines[i]) && (RE_QUOTE.test(lines[i]) || (body.length && !startsBlock(lines[i], lines[i + 1])))) {
          body.push(lines[i].replace(RE_QUOTE, ''));
          i++;
        }
        out.push('<blockquote>' + this.blocks(body, false) + '</blockquote>');
        continue;
      }
      // 표
      if (line.includes('|') && i + 1 < n && RE_TABLE_SEP.test(lines[i + 1]) && lines[i + 1].includes('-')) {
        const head = splitRow(line);
        const aligns = splitRow(lines[i + 1]).map((c) => (/^:-+:$/.test(c) ? 'center' : /^-+:$/.test(c) ? 'right' : /^:-+$/.test(c) ? 'left' : ''));
        i += 2;
        const rows = [];
        while (i < n && !blank(lines[i]) && lines[i].includes('|')) { rows.push(splitRow(lines[i])); i++; }
        const al = (k) => (aligns[k] ? ' style="text-align:' + aligns[k] + '"' : '');
        let h = '<div class="table-wrap"><table><thead><tr>' + head.map((c, k) => '<th' + al(k) + '>' + this.inline(c) + '</th>').join('') + '</tr></thead><tbody>';
        for (const r of rows) {
          h += '<tr>';
          for (let k = 0; k < head.length; k++) h += '<td' + al(k) + '>' + this.inline(r[k] || '') + '</td>';
          h += '</tr>';
        }
        out.push(h + '</tbody></table></div>');
        continue;
      }
      // 목록
      if ((m = RE_LIST.exec(line)) && m[1].length < 4) {
        const r = this.list(lines, i);
        out.push(r.html);
        i = r.next;
        continue;
      }
      // 원시 HTML 블록(빈 줄까지)
      if (isHtmlStart(line)) {
        const body = [];
        if (/^ {0,3}<!--/.test(line)) {
          while (i < n) { body.push(lines[i]); if (lines[i].includes('-->')) { i++; break; } i++; }
        } else {
          while (i < n && !blank(lines[i])) { body.push(lines[i]); i++; }
        }
        out.push(this.rewriteHtml(body.join('\n')));
        continue;
      }
      // 문단(+ setext 제목)
      const para = [line];
      i++;
      while (i < n && !blank(lines[i])) {
        if (/^ {0,3}=+\s*$/.test(lines[i])) { out.push(this.heading(1, para.join(' ').trim())); para.length = 0; i++; break; }
        if (/^ {0,3}-+\s*$/.test(lines[i])) { out.push(this.heading(2, para.join(' ').trim())); para.length = 0; i++; break; }
        if (startsBlock(lines[i], lines[i + 1])) break;
        para.push(lines[i]);
        i++;
      }
      if (para.length) {
        const body = this.inline(para.map((l) => l.replace(/^\s+/, '')).join('\n'));
        out.push(tight ? body : '<p>' + body + '</p>');
      }
    }
    return out.join('\n');
  }

  heading(level, text) {
    const inner = this.inline(text);
    const plain = unesc(inner.replace(/<[^>]+>/g, ''));
    if (level === 1 && this.title === null) this.title = plain;
    const id = this.uniqueSlug(plain);
    if (level >= 2 && level <= 3) this.toc.push({ level, id, text: plain });
    return '<h' + level + ' id="' + esc(id) + '"><a class="anchor" href="#' + esc(id) + '" aria-label="이 제목 링크">#</a>' + inner + '</h' + level + '>';
  }

  list(lines, start) {
    const n = lines.length;
    const first = RE_LIST.exec(lines[start]);
    const ordered = /\d/.test(first[2]);
    const base = first[1].length;
    const items = [];
    let loose = false;
    let i = start;
    while (i < n) {
      const m = RE_LIST.exec(lines[i]);
      if (!m || /\d/.test(m[2]) !== ordered || m[1].length > base + 3 || m[1].length < base - 0 && items.length && m[1].length < base) break;
      if (m[1].length < base) break;
      const spaces = m[3].length;
      const W = m[1].length + m[2].length + (spaces > 4 || spaces === 0 ? 1 : spaces);
      const body = [m[4]];
      i++;
      let sawBlank = false;
      while (i < n) {
        const l = lines[i];
        if (/^\s*$/.test(l)) { body.push(''); sawBlank = true; i++; continue; }
        const ind = l.match(/^ */)[0].length;
        if (ind >= W) { body.push(l.slice(W)); if (sawBlank) loose = true; sawBlank = false; i++; continue; }
        const lm = RE_LIST.exec(l);
        if (lm && lm[1].length < W) break;
        if (!sawBlank && !RE_FENCE.test(l) && !RE_ATX.test(l) && !RE_HR.test(l) && !RE_QUOTE.test(l) && !isHtmlStart(l)) { body.push(l.trim()); i++; continue; }
        break;
      }
      // 끝의 빈 줄은 항목 사이 간격
      while (body.length && body[body.length - 1] === '') body.pop();
      if (sawBlank && i < n) {
        const nm = RE_LIST.exec(lines[i]);
        if (nm && nm[1].length === base && /\d/.test(nm[2]) === ordered) loose = true;
      }
      items.push({ body, num: parseInt(m[2], 10) });
      if (sawBlank && !(i < n && RE_LIST.exec(lines[i]))) break;
    }
    let html = ordered ? '<ol' + (items[0].num !== 1 ? ' start="' + items[0].num + '"' : '') + '>' : '<ul>';
    for (const it of items) {
      let body = it.body.slice();
      let check = '';
      const tm = /^\[([ xX])\]\s+/.exec(body[0] || '');
      if (tm) { check = '<input type="checkbox" disabled' + (tm[1] !== ' ' ? ' checked' : '') + '> '; body[0] = body[0].slice(tm[0].length); }
      html += '<li' + (check ? ' class="task"' : '') + '>' + check + this.blocks(body, !loose) + '</li>';
    }
    html += ordered ? '</ol>' : '</ul>';
    return { html, next: i };
  }
}

function render(text, opts) {
  let src = text.replace(/^﻿/, '').replace(/\r\n?/g, '\n').replace(/\t/g, '    ');
  const meta = {};
  const fm = /^---\n([\s\S]*?)\n---\n/.exec(src);
  if (fm) {
    for (const l of fm[1].split('\n')) { const mm = /^([A-Za-z_]+):\s*(.*)$/.exec(l); if (mm) meta[mm[1]] = mm[2].trim(); }
    src = src.slice(fm[0].length);
  }
  const r = new Renderer(opts || {});
  const lines = src.split('\n');
  const html = r.blocks(lines, false);
  // 한 줄 설명: 첫 제목 뒤 첫 문단
  let desc = '';
  const pm = /<p>([\s\S]*?)<\/p>/.exec(html);
  if (pm) desc = unesc(pm[1].replace(/<[^>]+>/g, '')).replace(/\s+/g, ' ').trim();
  if (desc.length > 140) desc = desc.slice(0, 137) + '…';
  return { html, title: r.title || meta.title || '', toc: r.toc, meta, desc };
}

module.exports = { render, esc, slugify };
