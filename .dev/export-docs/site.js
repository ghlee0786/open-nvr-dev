// Open NVR 문서 내보내기 — 다크/라이트 전환 · 목차 위치 표시.
// 문서 · 목록: 시스템 설정을 따르고 버튼으로 바꾼 값은 이 브라우저에 기억한다.
// 와이어프레임(html[data-wire]): 다크로 시작하고 버튼이 화면 안 테마도 함께 바꾼다(기억하지 않음).
(function () {
  'use strict';
  var root = document.documentElement;
  var wire = root.hasAttribute('data-wire');
  var KEY = 'nvr-docs-theme';
  if (!wire) {
    try { var t = localStorage.getItem(KEY); if (t === 'dark' || t === 'light') root.setAttribute('data-theme', t); } catch (e) { /* 저장소 없음 */ }
  }
  function current() {
    var t = root.getAttribute('data-theme');
    if (t) return t;
    return window.matchMedia && window.matchMedia('(prefers-color-scheme: dark)').matches ? 'dark' : 'light';
  }
  function label(btn) { var c = current(); btn.textContent = c === 'dark' ? '☀ 라이트' : '☾ 다크'; btn.setAttribute('aria-label', (c === 'dark' ? '라이트' : '다크') + ' 테마로 바꾸기'); }
  document.addEventListener('DOMContentLoaded', function () {
    var btns = document.querySelectorAll('.theme-btn');
    btns.forEach(function (b) {
      label(b);
      b.addEventListener('click', function () {
        var next = current() === 'dark' ? 'light' : 'dark';
        root.setAttribute('data-theme', next);
        if (wire) { if (window.DC_setTheme) window.DC_setTheme(next); }
        else { try { localStorage.setItem(KEY, next); } catch (e) { /* 저장소 없음 */ } }
        btns.forEach(label);
      });
    });
    // 좁은 화면에서는 목차를 접어 둔다
    var toc = document.querySelector('.s-toc details');
    if (toc && window.matchMedia && window.matchMedia('(max-width: 900px)').matches) toc.removeAttribute('open');
    // 지금 읽는 제목을 목차에 표시
    var links = Array.prototype.slice.call(document.querySelectorAll('.s-toc a[href^="#"]'));
    if (!links.length || !('IntersectionObserver' in window)) return;
    var map = {};
    links.forEach(function (a) { map[decodeURIComponent(a.getAttribute('href').slice(1))] = a; });
    var heads = Array.prototype.slice.call(document.querySelectorAll('.md h2[id], .md h3[id]'));
    var io = new IntersectionObserver(function (entries) {
      entries.forEach(function (e) {
        if (!e.isIntersecting) return;
        var a = map[e.target.id];
        if (!a) return;
        links.forEach(function (l) { l.classList.remove('on'); });
        a.classList.add('on');
      });
    }, { rootMargin: '-60px 0px -70% 0px' });
    heads.forEach(function (h) { io.observe(h); });
  });
})();
