// 와이어프레임 캔버스(docs/designs/wireframes/*.dc.html)를 헤드리스 Chrome 에서 한 장으로 그리는 최소 런타임.
// 캔버스 런타임(support.js)은 저장소에 없으므로 비교 이미지에 필요한 만큼만 따라 한다:
//   <helmet>(머리) · {{경로}} 치환 · <sc-if value> · <sc-for list as> · <dc-import name …>(다른 .dc.html 을 부품으로)
//   · class Component extends DCLogic { renderVals() } · data-props 의 default.
// 처음 상태 한 장만 그린다(클릭 · setState 다시 그리기는 없다). 상태는 window.DC_STATE 로 덮어쓴다.
// 입력: window.DC_SOURCES = { "<이름>": "<.dc.html 원문>" } · window.DC_BOARD = "<이름>" · window.DC_STATE = {…}
(function () {
  'use strict';
  const VOID = new Set(['area', 'base', 'br', 'col', 'embed', 'hr', 'img', 'input', 'link', 'meta', 'source', 'track', 'wbr']);
  const RAW = new Set(['style', 'script']);

  class DCLogic {
    constructor(props) {
      this.props = props || {};
      this.state = {};
    }
    setState(patch) {
      Object.assign(this.state, typeof patch === 'function' ? patch(this.state) : patch);
    }
  }

  // 템플릿 HTML → 나무. 브라우저 파서는 <select> · <table> 안의 모르는 태그(sc-for 등)를 버리므로 직접 읽는다.
  function parseTemplate(src) {
    const root = { tag: '#root', attrs: [], children: [] };
    const stack = [root];
    const top = () => stack[stack.length - 1];
    const attrRe = /\s*([^\s=\/>]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s>]+)))?/y;
    let i = 0;
    while (i < src.length) {
      if (src.startsWith('<!--', i)) {
        const e = src.indexOf('-->', i);
        i = e < 0 ? src.length : e + 3;
        continue;
      }
      if (src[i] === '<' && src[i + 1] === '/') {
        const e = src.indexOf('>', i);
        const name = src.slice(i + 2, e).trim().toLowerCase();
        for (let k = stack.length - 1; k > 0; k--) {
          if (stack[k].tag.toLowerCase() === name) {
            stack.length = k;
            break;
          }
        }
        i = e + 1;
        continue;
      }
      if (src[i] === '<' && /[A-Za-z]/.test(src[i + 1] || '')) {
        let j = i + 1;
        while (j < src.length && /[A-Za-z0-9-]/.test(src[j])) j++;
        const node = { tag: src.slice(i + 1, j), attrs: [], children: [] };
        let selfClose = false;
        for (;;) {
          while (/\s/.test(src[j])) j++;
          if (src[j] === '>') { j++; break; }
          if (src[j] === '/' && src[j + 1] === '>') { selfClose = true; j += 2; break; }
          attrRe.lastIndex = j;
          const m = attrRe.exec(src);
          if (!m || m[0].length === 0) { j++; continue; }
          const v = m[2] !== undefined ? m[2] : m[3] !== undefined ? m[3] : m[4];
          node.attrs.push([m[1], v === undefined ? null : v]);
          j = attrRe.lastIndex;
        }
        top().children.push(node);
        const lower = node.tag.toLowerCase();
        if (RAW.has(lower)) {
          const e = src.toLowerCase().indexOf('</' + lower, j);
          node.raw = src.slice(j, e < 0 ? src.length : e);
          j = e < 0 ? src.length : src.indexOf('>', e) + 1;
        } else if (!selfClose && !VOID.has(lower)) {
          stack.push(node);
        }
        i = j;
        continue;
      }
      let e = src.indexOf('<', i + 1);
      if (e < 0) e = src.length;
      top().children.push({ text: src.slice(i, e) });
      i = e;
    }
    return root;
  }

  const escapeHtml = (s) => String(s).replace(/&/g, '&amp;').replace(/[<]/g, '&lt;').replace(/>/g, '&gt;').replace(/"/g, '&quot;');
  const BIND = /^\{\{\s*([^}]+?)\s*\}\}$/;

  function resolve(path, scope) {
    if (path === 'true') return true;
    if (path === 'false') return false;
    if (path === 'null') return null;
    if (/^-?\d+(\.\d+)?$/.test(path)) return Number(path);
    let v = scope;
    for (const part of path.split('.')) {
      if (v === null || v === undefined) return undefined;
      v = v[part];
    }
    return v;
  }
  const interpolate = (text, scope, esc) =>
    text.replace(/\{\{\s*([^}]+?)\s*\}\}/g, (_, p) => {
      const v = resolve(p, scope);
      if (v === undefined || v === null || typeof v === 'function') return '';
      return esc ? escapeHtml(v) : String(v);
    });
  const attrValue = (raw, scope) => {
    const m = raw === null ? null : raw.match(BIND);
    return m ? resolve(m[1], scope) : raw === null ? true : interpolate(raw, scope, false);
  };

  const files = {};
  function load(name) {
    if (files[name]) return files[name];
    const html = window.DC_SOURCES[name];
    if (html === undefined) throw new Error('없는 부품: ' + name);
    const helmet = (html.match(/<helmet>([\s\S]*?)<\/helmet>/) || [null, ''])[1];
    const body = (html.match(/<\/helmet>([\s\S]*?)<\/x-dc>/) || html.match(/<x-dc>([\s\S]*?)<\/x-dc>/) || [null, ''])[1];
    const tag = html.match(/<script[^>]*data-dc-script[^>]*>/);
    const code = tag ? html.slice(tag.index + tag[0].length, html.indexOf('</script>', tag.index)) : '';
    const propsAttr = tag && tag[0].match(/data-props='([^']*)'/);
    const defaults = {};
    if (propsAttr) {
      for (const [k, spec] of Object.entries(JSON.parse(propsAttr[1]))) {
        if (spec && typeof spec === 'object' && 'default' in spec) defaults[k] = spec.default;
      }
    }
    const Component = code ? new Function('DCLogic', code + '\n;return Component;')(DCLogic) : null;
    files[name] = { helmet, tree: parseTemplate(body), Component, defaults };
    return files[name];
  }

  const heads = [];
  function renderComponent(name, props, state) {
    const f = load(name);
    if (!heads.includes(f.helmet)) heads.push(f.helmet);
    let vals = {};
    if (f.Component) {
      const inst = new f.Component(Object.assign({}, f.defaults, props));
      if (state) Object.assign(inst.state, state);
      vals = inst.renderVals ? inst.renderVals() : {};
    }
    return renderChildren(f.tree, vals);
  }

  const renderChildren = (node, scope) => node.children.map((c) => renderNode(c, scope)).join('');

  function renderNode(node, scope) {
    if (node.text !== undefined) return interpolate(node.text, scope, true);
    const tag = node.tag.toLowerCase();
    const attr = (n) => {
      const a = node.attrs.find(([k]) => k === n);
      return a ? attrValue(a[1], scope) : undefined;
    };
    if (tag === 'sc-if') return attr('value') ? renderChildren(node, scope) : '';
    if (tag === 'sc-for') {
      const list = attr('list') || [];
      const as = attr('as') || 'item';
      return Array.from(list).map((item) => {
        const s = Object.create(scope);
        s[as] = item;
        return renderChildren(node, s);
      }).join('');
    }
    if (tag === 'dc-import') {
      const props = {};
      for (const [k, raw] of node.attrs) {
        if (k === 'name' || k.startsWith('hint-')) continue;
        props[k.replace(/-([a-z])/g, (_, c) => c.toUpperCase())] = attrValue(raw, scope);
      }
      return renderComponent(attr('name'), props);
    }
    let out = '<' + node.tag;
    for (const [k, raw] of node.attrs) {
      if (/^on/i.test(k) || k.startsWith('hint-')) continue;
      const v = attrValue(raw, scope);
      if (typeof v === 'function' || v === undefined || v === null) continue;
      if (typeof v === 'boolean' && !k.startsWith('aria-')) {
        if (v) out += ' ' + k;
        continue;
      }
      out += ' ' + k + '="' + escapeHtml(v) + '"';
    }
    out += '>';
    if (VOID.has(tag)) return out;
    if (node.raw !== undefined) return out + node.raw + '</' + node.tag + '>';
    return out + renderChildren(node, scope) + '</' + node.tag + '>';
  }

  try {
    const html = renderComponent(window.DC_BOARD, {}, window.DC_STATE || null);
    document.head.insertAdjacentHTML('beforeend', heads.join('\n'));
    document.body.innerHTML = html;
  } catch (e) {
    document.body.innerHTML = '<pre style="color:#c00;font:14px monospace;white-space:pre-wrap">캔버스를 그리지 못했다: ' +
      escapeHtml(e && e.stack ? e.stack : e) + '</pre>';
  }
})();
