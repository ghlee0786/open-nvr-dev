// 와이어프레임 조각(*.dc.html)용 작은 런타임 — 캔버스 런타임 없이 같은 모양 · 같은 클릭 동작이 나오게 한다.
// 지원: {{경로}} 보간 · sc-for(list, as) · sc-if(value) · dc-import(name, props, on-*) · onClick="{{fn}}" · DCLogic(setState).
// 내보내기 단계가 <sc-for>/<sc-if>/<dc-import> 를 <template data-dc="for|if|import"> 로 바꿔 둔다(표 · select 안에서도 깨지지 않게).
(function () {
  'use strict';
  var classes = {};
  var instances = new Map();
  var seen = null;
  var pending = false;

  function DCLogic(props) { this.props = props || {}; this.state = {}; }
  DCLogic.prototype.setState = function (patch) {
    var p = typeof patch === 'function' ? patch(this.state, this.props) : patch;
    this.state = Object.assign({}, this.state, p || {});
    schedule();
  };
  DCLogic.prototype.forceUpdate = function () { schedule(); };
  DCLogic.prototype.renderVals = function () { return {}; };
  window.DCLogic = DCLogic;
  // 캔버스 런타임 API 를 부르는 코드가 있어도 멈추지 않게 하는 빈 대리자
  var noop = function () { return stub; };
  var stub = typeof Proxy === 'function' ? new Proxy(noop, { get: function (t, k) { return k === Symbol.toPrimitive ? function () { return ''; } : stub; }, apply: function () { return stub; } }) : noop;
  ['dc', 'DC', 'DCRuntime', 'canvas', 'dcCanvas'].forEach(function (k) { if (!(k in window)) window[k] = stub; });

  function load(name) {
    if (classes[name]) return classes[name];
    var el = document.querySelector('script[type="text/x-dc-class"][data-name="' + name + '"]');
    var tpl = document.getElementById('tpl-' + name);
    if (!el || !tpl) return null;
    var Cls;
    try { Cls = new Function('DCLogic', el.textContent + '\n;return Component;')(DCLogic); }
    catch (e) { console.error('[dc] ' + name, e); Cls = DCLogic; }
    var defaults = {};
    try { defaults = JSON.parse(el.getAttribute('data-defaults') || '{}'); } catch (e) { /* 기본값 없음 */ }
    classes[name] = { Cls: Cls, tpl: tpl, defaults: defaults };
    return classes[name];
  }

  function lookup(path, scope) {
    path = path.trim();
    if (path === 'true') return true;
    if (path === 'false') return false;
    if (path === 'null') return null;
    if (/^-?\d+(\.\d+)?$/.test(path)) return +path;
    var m = /^'(.*)'$|^"(.*)"$/.exec(path);
    if (m) return m[1] !== undefined ? m[1] : m[2];
    var parts = path.split('.');
    var v = scope;
    for (var i = 0; i < parts.length; i++) { if (v == null) return undefined; v = v[parts[i]]; }
    return v;
  }
  var ONE = /^\s*\{\{\s*([^}]+?)\s*\}\}\s*$/;
  function value(str, scope) {
    var m = ONE.exec(str);
    if (m) return lookup(m[1], scope);
    return str.replace(/\{\{\s*([^}]+?)\s*\}\}/g, function (all, p) { var v = lookup(p, scope); return v == null || v === false ? '' : String(v); });
  }
  function camel(n) { return n.replace(/-([a-z])/g, function (a, c) { return c.toUpperCase(); }); }
  function guard(fn) { return function (ev) { try { fn(ev); } catch (e) { console.error('[dc] handler', e); } }; }

  function renderNodes(list, parent, scope, key) {
    for (var i = 0; i < list.length; i++) {
      var node = list[i];
      if (node.nodeType === 3) { parent.appendChild(document.createTextNode(node.data.indexOf('{{') >= 0 ? value(node.data, scope) : node.data)); continue; }
      if (node.nodeType !== 1) continue;
      var kind = node.getAttribute('data-dc');
      var kids = node.content ? node.content.childNodes : node.childNodes;
      if (kind === 'for') {
        var arr = value(node.getAttribute('list') || '', scope);
        var as = node.getAttribute('as') || 'item';
        if (Array.isArray(arr)) arr.forEach(function (item, j) {
          var s2 = Object.create(scope);
          s2[as] = item;
          renderNodes(kids, parent, s2, key + '/' + i + '.' + j);
        });
        continue;
      }
      if (kind === 'if') {
        if (value(node.getAttribute('value') || '', scope)) renderNodes(kids, parent, scope, key + '/' + i);
        continue;
      }
      if (kind === 'import') {
        var props = {};
        for (var a = 0; a < node.attributes.length; a++) {
          var at = node.attributes[a];
          if (at.name === 'name' || at.name === 'data-dc' || at.name.indexOf('hint-') === 0) continue;
          props[camel(at.name)] = at.value.indexOf('{{') >= 0 ? value(at.value, scope) : at.value;
        }
        var box = document.createElement('span');
        box.className = 'dc-import';
        box.style.display = 'contents';
        parent.appendChild(box);
        renderComponent(node.getAttribute('name'), key + '/' + i + ':' + node.getAttribute('name'), props, box);
        continue;
      }
      if (node.localName === 'script') continue;
      var el = node.namespaceURI && node.namespaceURI !== 'http://www.w3.org/1999/xhtml'
        ? document.createElementNS(node.namespaceURI, node.localName) : document.createElement(node.localName);
      for (var b = 0; b < node.attributes.length; b++) {
        var att = node.attributes[b];
        if (att.value.indexOf('{{') < 0) {
          if (/^on/i.test(att.name)) continue; // 조각 안 인라인 이벤트 문자열은 쓰지 않는다
          if (att.namespaceURI) el.setAttributeNS(att.namespaceURI, att.name, att.value); else el.setAttribute(att.name, att.value);
          continue;
        }
        var v = value(att.value, scope);
        if (/^on/i.test(att.name)) {
          if (typeof v === 'function') el.addEventListener(att.name.slice(2).toLowerCase(), guard(v));
          continue;
        }
        if (v === false || v == null) continue;
        el.setAttribute(att.name, v === true ? '' : String(v));
      }
      parent.appendChild(el);
      renderNodes(node.content ? node.content.childNodes : node.childNodes, el, scope, key + '/' + i);
    }
  }

  function renderComponent(name, key, props, container) {
    var def = load(name);
    if (!def) { container.appendChild(document.createTextNode('[' + name + ' 없음]')); return; }
    var inst = instances.get(key);
    var full = Object.assign({}, def.defaults, props || {});
    if (!inst || inst.__dcName !== name) {
      try { inst = new def.Cls(full); } catch (e) { console.error('[dc] ' + name, e); inst = new DCLogic(full); }
      inst.__dcName = name;
      instances.set(key, inst);
    } else inst.props = full;
    seen.add(key);
    var vals;
    try { vals = inst.renderVals() || {}; } catch (e) { console.error('[dc] renderVals ' + name, e); vals = {}; }
    renderNodes(def.tpl.content.childNodes, container, vals, key);
  }

  // 다시 그릴 때 안쪽 스크롤 위치를 지킨다
  function pathOf(el, root) { var p = []; while (el && el !== root) { p.unshift(Array.prototype.indexOf.call(el.parentNode.children, el)); el = el.parentNode; } return p.join('.'); }
  function byPath(root, p) { var el = root; if (!p) return root; var parts = p.split('.'); for (var i = 0; i < parts.length && el; i++) el = el.children[+parts[i]]; return el; }

  function render() {
    pending = false;
    var root = document.getElementById('dc-root');
    if (!root) return;
    var saved = [];
    root.querySelectorAll('*').forEach(function (el) { if (el.scrollTop || el.scrollLeft) saved.push([pathOf(el, root), el.scrollTop, el.scrollLeft]); });
    seen = new Set();
    var frag = document.createDocumentFragment();
    renderComponent(window.DC_ROOT, 'root', window.DC_PROPS || {}, frag);
    root.replaceChildren ? root.replaceChildren(frag) : (root.innerHTML = '', root.appendChild(frag));
    instances.forEach(function (v, k) { if (!seen.has(k)) instances.delete(k); });
    saved.forEach(function (s) { var el = byPath(root, s[0]); if (el) { el.scrollTop = s[1]; el.scrollLeft = s[2]; } });
  }
  function schedule() { if (!pending) { pending = true; (window.queueMicrotask || setTimeout)(render); } }

  // 바깥(머리 표시줄)의 다크/라이트 전환 — 화면 상태에 theme 이 있으면 그것도 바꾼다
  window.DC_setTheme = function (t) {
    var inst = instances.get('root');
    if (inst && inst.state && 'theme' in inst.state) inst.setState({ theme: t });
    else schedule();
  };
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', render); else render();
})();
