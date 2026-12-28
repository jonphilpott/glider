// The little that moves in the docs. No libraries, and it all works from a plain folder, with
// no web server, which is why the search index is a script (search.js) and not a data file.
'use strict';
const $ = (what, where = document) => where.querySelector(what);
const all = (what, where = document) => [...where.querySelectorAll(what)];

// ---------------------------------------------------------------- dark ---
// The <head> of each page has already chosen, before anything was drawn. This is the button.
$('#dark')?.addEventListener('click', () => {
  const next = document.documentElement.dataset.theme === 'dark' ? 'light' : 'dark';
  document.documentElement.dataset.theme = next;
  try { localStorage.setItem('glider-docs-theme', next); } catch { /* not remembered, then */ }
  document.dispatchEvent(new Event('theme'));
});
$('#subjects')?.addEventListener('click', e => {
  e.target.setAttribute('aria-expanded', $('.side').classList.toggle('open'));
});

// --------------------------------------------------------------- cells ---
for (const ring of all('.ring')) ring.addEventListener('click', async () => {
  const code = $('pre', ring.parentElement);
  try {
    await navigator.clipboard.writeText(code.textContent);
  } catch {   // not allowed: select it instead, ready for Ctrl+C
    getSelection().selectAllChildren(code);
    return;
  }
  ring.classList.add('done');
  setTimeout(() => ring.classList.remove('done'), 900);
});

// -------------------------------------------------------------- search ---
// In the same order as Glider's own Help window: the thing itself, then names that contain
// what was typed, then anything that mentions it.
const search = $('#search');
if (search) {
  const found = $('#found'), nav = $('.side nav');
  const look = () => {
    const want = search.value.trim().toLowerCase();
    found.hidden = !want;
    nav.hidden = !!want;
    found.replaceChildren();
    if (!want) return;
    const rank = ([name, , , words]) => {
      const n = name.toLowerCase();
      return n === want ? 0 : n.includes(want) ? 1 : words.toLowerCase().includes(want) ? 2 : 3;
    };
    const hits = INDEX.map(e => [rank(e), e]).filter(h => h[0] < 3).sort((a, b) => a[0] - b[0]).slice(0, 40);
    for (const [, [name, kind, where, words]] of hits) {
      const a = document.createElement('a'), small = document.createElement('small');
      a.href = where;
      a.textContent = name;
      small.textContent = kind + ' · ' + words;
      a.append(small);
      found.append(a);
    }
    if (!hits.length) {
      const p = document.createElement('p');
      p.textContent = 'Nothing mentions that.';
      found.append(p);
    }
  };
  search.addEventListener('input', look);
  search.addEventListener('keydown', e => {
    if (e.key === 'Enter') $('a', found)?.click();
    if (e.key === 'Escape') { search.value = ''; look(); }
  });
  // Like F1 in Glider, but browsers want that one for themselves.
  document.addEventListener('keydown', e => {
    if (e.key === '/' && !/INPUT|TEXTAREA/.test(document.activeElement.tagName)) {
      e.preventDefault();
      search.focus();
    }
  });
}

// ---------------------------------------------------------- the canvas ---
// The front page: a clock, a notebook, Life and a view. It's only an imitation, but the wires
// follow the same curve as the real ones (see curve_points in src/canvas.cpp).
const canvas = $('.canvas');
if (canvas) {
  const wires = $('.wires', canvas), view = $('canvas', canvas), size = 40, dot = view.width / size;
  const boxes = Object.fromEntries(all('.box', canvas).map(b => [b.id, b]));
  const links = [['clock', 0, 'life', 0, true], ['tuning', 0, 'life', 1, false], ['life', 0, 'view', 0, false]];

  // 1. Wires, from the middle of one port to the middle of another.
  const middle = port => {
    const p = port.getBoundingClientRect(), c = canvas.getBoundingClientRect();
    return [p.left + p.width / 2 - c.left - canvas.clientLeft, p.top + p.height / 2 - c.top - canvas.clientTop];
  };
  const rewire = () => {
    wires.innerHTML = links.map(([from, out, to, into, event]) => {
      const [ax, ay] = middle(all('.ports.out .port', boxes[from])[out]);
      const [bx, by] = middle(all('.ports.in .port', boxes[to])[into]);
      const pull = Math.max(30, Math.abs(by - ay) / 2);
      return `<path class="${event ? 'event' : ''}" d="M${ax} ${ay}C${ax} ${ay + pull} ${bx} ${by - pull} ${bx} ${by}"/>`;
    }).join('');
  };

  // 2. Where things begin: side by side if there's room, or else down the page.
  const arrange = () => {
    const w = canvas.clientWidth, wide = Math.min(w - 40, 1140), x = (w - wide) / 2;
    const places = w > 860
      ? { clock: [x, 40], tuning: [x + wide * 0.21, 40], life: [x + 40, 372], view: [x + wide - 400, 90], hint: [x + wide * 0.28, 392] }
      : { clock: [14, 24], tuning: [Math.max(14, w - 284), 130], life: [14, 360], view: [Math.max(14, w - 330), 440], hint: [-999, 0] };
    for (const [name, [x, y]] of Object.entries(places)) {
      boxes[name].style.left = x + 'px';
      boxes[name].style.top = y + 'px';
    }
    rewire();
  };

  // 3. Drag a box by any part of it that isn't a control.
  for (const box of Object.values(boxes)) box.addEventListener('pointerdown', e => {
    if (e.target.closest('input, canvas, a') || (e.pointerType !== 'mouse' && !e.target.closest('.title'))) return;
    const x = e.clientX - box.offsetLeft, y = e.clientY - box.offsetTop;
    box.setPointerCapture(e.pointerId);
    box.classList.add('held');
    canvas.insertBefore(box, null);   // to the front
    const move = m => {
      box.style.left = Math.min(Math.max(m.clientX - x, 40 - box.offsetWidth), canvas.clientWidth - 40) + 'px';
      box.style.top = Math.min(Math.max(m.clientY - y, 0), canvas.clientHeight - 30) + 'px';
      rewire();
    };
    const drop = () => {
      box.classList.remove('held');
      box.removeEventListener('pointermove', move);
    };
    box.addEventListener('pointermove', move);
    box.addEventListener('lostpointercapture', drop, { once: true });
  });

  // 4. Life itself. The rule comes from the three sliders.
  let world = Array.from({ length: size * size }, () => +(Math.random() < 0.3));
  const rule = {};
  const paint = () => {
    const pen = view.getContext('2d');
    pen.clearRect(0, 0, view.width, view.height);
    pen.fillStyle = getComputedStyle(document.documentElement).getPropertyValue('--ink');
    world.forEach((alive, i) => { if (alive) pen.fillRect(i % size * dot, Math.floor(i / size) * dot, dot, dot); });
  };
  const step = () => {
    const at = (x, y) => world[(y + size) % size * size + (x + size) % size];   // the edges wrap round
    world = world.map((alive, i) => {
      const x = i % size, y = Math.floor(i / size);
      const n = at(x - 1, y - 1) + at(x, y - 1) + at(x + 1, y - 1) + at(x - 1, y) + at(x + 1, y)
              + at(x - 1, y + 1) + at(x, y + 1) + at(x + 1, y + 1);
      return +(alive ? n >= rule.fewest && n <= rule.most : n === rule.born);
    });
    paint();
  };
  for (const slider of all('.slide input', canvas)) {
    const moved = () => {
      rule[slider.name] = +slider.value;
      slider.nextElementSibling.textContent = slider.value;
      slider.style.setProperty('--at', 100 * (slider.value - slider.min) / (slider.max - slider.min) + '%');
    };
    slider.addEventListener('input', moved);
    moved();
  }
  const scribble = e => {
    if (e.type === 'pointermove' && !e.buttons) return;
    const r = view.getBoundingClientRect();
    const x = Math.floor((e.clientX - r.left) / r.width * size), y = Math.floor((e.clientY - r.top) / r.height * size);
    for (const [dx, dy] of [[0, 0], [1, 0], [0, 1], [-1, 0], [1, -1]])
      if (x + dx >= 0 && x + dx < size && y + dy >= 0 && y + dy < size) world[(y + dy) * size + x + dx] = 1;
    paint();
  };
  view.addEventListener('pointerdown', scribble);
  view.addEventListener('pointermove', scribble);

  // 5. The clock. Anyone who has asked their computer for less movement starts with it off.
  const running = $('#running'), seconds = $('#seconds');
  if (matchMedia('(prefers-reduced-motion: reduce)').matches) running.checked = false;
  const tick = () => {
    if (running.checked && !document.hidden) step();
    setTimeout(tick, 1000 * Math.min(Math.max(+seconds.value || 0.12, 0.03), 5));
  };
  document.addEventListener('theme', paint);
  addEventListener('resize', arrange);
  document.fonts?.ready.then(rewire);
  arrange();
  paint();
  tick();
}
