  // Running frame counter in the hero HUD (24 fps, 1-240 loop).
  (function () {
    var el = document.getElementById('frame');
    if (!el || window.matchMedia('(prefers-reduced-motion: reduce)').matches) return;
    var start = null;
    function tick(t) {
      if (start === null) start = t;
      var f = Math.floor((t - start) / (1000 / 24)) % 240 + 1;
      el.textContent = String(f).padStart(4, '0');
      requestAnimationFrame(tick);
    }
    requestAnimationFrame(tick);
  })();

  // Drag-to-compare. The video holds both shots side by side (Viewport 2.0 | Unreal);
  // the canvas draws the right half, then the left half up to the divider, from the
  // same decoded frame, so the two sides never drift apart.
  (function () {
    document.querySelectorAll('.compare').forEach(function (box) {
      var video = box.querySelector('.compare-video');
      var canvas = box.querySelector('.compare-canvas');
      var range = box.querySelector('.compare-range');
      var ctx = canvas.getContext('2d');
      var split = parseFloat(range.value) / 100;

      function draw() {
        if (video.readyState < 2 || !video.videoWidth) return;
        var hw = video.videoWidth / 2, h = video.videoHeight;
        if (canvas.width !== hw || canvas.height !== h) { canvas.width = hw; canvas.height = h; }
        ctx.drawImage(video, hw, 0, hw, h, 0, 0, hw, h);
        var sw = Math.round(hw * split);
        if (sw > 0) ctx.drawImage(video, 0, 0, sw, h, 0, 0, sw, h);
      }
      if ('requestVideoFrameCallback' in video) {
        var onFrame = function () { draw(); video.requestVideoFrameCallback(onFrame); };
        video.requestVideoFrameCallback(onFrame);
      } else {
        (function loop() { draw(); requestAnimationFrame(loop); })();
      }
      video.addEventListener('loadeddata', draw);

      function setSplit(pct) {
        pct = Math.max(0, Math.min(100, pct));
        split = pct / 100;
        box.style.setProperty('--split', pct + '%');
        range.value = Math.round(pct);
        draw();
      }
      range.addEventListener('input', function () { setSplit(+range.value); });
      function fromPointer(ev) {
        var r = box.getBoundingClientRect();
        setSplit((ev.clientX - r.left) / r.width * 100);
      }
      box.addEventListener('pointerdown', function (ev) {
        box.setPointerCapture(ev.pointerId);
        // A touch that starts a vertical page scroll must not move the divider,
        // so on touch the divider waits for the finger to move; once the page starts
        // to scroll, the browser cancels the drag.
        if (ev.pointerType !== 'touch') fromPointer(ev);
        box.addEventListener('pointermove', fromPointer);
      });
      function release() { box.removeEventListener('pointermove', fromPointer); }
      box.addEventListener('pointerup', release);
      box.addEventListener('pointercancel', release);
    });
  })();

  // Language switch: remember an explicit choice and keep the current section.
  (function () {
    var KEY = 'luv-lang';
    var page = document.documentElement.lang === 'en' ? 'en' : 'ko';
    var links = document.querySelectorAll('.lang a[data-lang]');
    function read() { try { return localStorage.getItem(KEY); } catch (e) { return null; } }
    function write(v) { try { localStorage.setItem(KEY, v); } catch (e) {} }
    links.forEach(function (a) {
      a.addEventListener('click', function (ev) {
        write(a.getAttribute('data-lang'));
        if (a.getAttribute('aria-current') === 'page') { ev.preventDefault(); return; }
        if (location.hash) a.href = a.getAttribute('href') + location.hash;
      });
    });
    // English is the default; only an explicit earlier choice changes the page.
    var saved = read();
    if (saved && saved !== page) {
      var target = document.querySelector('.lang a[data-lang="' + saved + '"]');
      if (target) location.replace(target.getAttribute('href') + location.hash);
    }
  })();
