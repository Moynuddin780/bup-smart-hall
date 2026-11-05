/* BUP Smart Hall — shared client helpers */
(function () {
  const csrf = () => document.querySelector('meta[name="csrf-token"]')?.content || '';

  /** fetch JSON with CSRF header; never throws on HTTP errors. */
  window.api = async function (url, opts = {}) {
    const o = { method: 'GET', headers: {}, ...opts };
    o.headers = { 'X-CSRFToken': csrf(), 'Accept': 'application/json', ...o.headers };
    if (o.body && typeof o.body !== 'string') {
      o.body = JSON.stringify(o.body);
      o.headers['Content-Type'] = 'application/json';
    }
    try {
      const r = await fetch(url, o);
      let data = {};
      try { data = await r.json(); } catch (_) { data = { ok: false, msg: `Server error (${r.status})` }; }
      data._status = r.status;
      return data;
    } catch (e) {
      return { ok: false, msg: 'Network error — check your connection.', _status: 0 };
    }
  };

  window.esc = s => String(s ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

  window.toast = function (msg, type = 'info', ms = 3800) {
    const zone = document.querySelector('.toast-zone');
    if (!zone) return;
    const icons = { success: 'fa-circle-check text-success', danger: 'fa-circle-xmark text-danger', warning: 'fa-triangle-exclamation text-warning', info: 'fa-circle-info text-primary' };
    const el = document.createElement('div');
    el.className = `tst ${type}`;
    el.innerHTML = `<i class="fa ${icons[type] || icons.info} mt-1"></i><div>${esc(msg)}</div><button class="x" aria-label="Close">&times;</button>`;
    el.querySelector('.x').onclick = () => el.remove();
    zone.appendChild(el);
    if (ms) setTimeout(() => el.remove(), ms);
  };

  // food routine card: hall tabs
  document.addEventListener('click', e => {
    const tab = e.target.closest('[data-routine-tab]');
    if (!tab) return;
    e.preventDefault();
    const card = tab.closest('.routine-card'), hall = tab.dataset.routineTab;
    card.querySelectorAll('[data-routine-tab]').forEach(t => t.classList.toggle('on', t === tab));
    card.querySelectorAll('[data-routine-pane]').forEach(p => { p.hidden = p.dataset.routinePane !== hall; });
  });

  // sidebar (mobile)
  document.addEventListener('click', e => {
    if (e.target.closest('.burger')) document.body.classList.toggle('nav-open');
    else if (e.target.closest('.backdrop')) document.body.classList.remove('nav-open');
  });

  // confirm forms: <form data-confirm="Are you sure?">
  document.addEventListener('submit', e => {
    const m = e.target.dataset.confirm;
    if (m && !confirm(m)) e.preventDefault();
  });

  // live clock + countdowns: <span data-countdown="ISO">
  function fmtLeft(ms) {
    if (ms <= 0) return '00:00:00';
    const s = Math.floor(ms / 1000), d = Math.floor(s / 86400);
    const hms = [Math.floor(s % 86400 / 3600), Math.floor(s % 3600 / 60), s % 60].map(v => String(v).padStart(2, '0')).join(':');
    return d ? `${d}d ${hms}` : hms;
  }
  function tick() {
    const n = new Date();
    document.querySelectorAll('[data-clock]').forEach(el => {
      el.textContent = n.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' }) + ' · ' + n.toLocaleDateString([], { weekday: 'short', day: 'numeric', month: 'short' });
    });
    document.querySelectorAll('[data-countdown]').forEach(el => {
      const left = new Date(el.dataset.countdown) - n;
      el.textContent = fmtLeft(left);
      if (left <= 0 && el.dataset.reload !== undefined && !el.dataset.done) { el.dataset.done = 1; setTimeout(() => location.reload(), 1500); }
    });
  }
  tick(); setInterval(tick, 1000);

  // drag & drop file zones: <div class="drop" data-input="#id">
  document.querySelectorAll('.drop[data-input]').forEach(zone => {
    const input = document.querySelector(zone.dataset.input);
    const list = document.querySelector(zone.dataset.list || '#__none');
    const show = () => {
      if (!list) return;
      list.innerHTML = [...input.files].map(f => `<div class="small text-ink-2"><i class="fa fa-image text-primary me-1"></i>${esc(f.name)} <span class="text-ink-3">(${(f.size / 1024).toFixed(0)} KB)</span></div>`).join('');
      zone.dispatchEvent(new CustomEvent('files', { detail: input.files.length }));
    };
    zone.addEventListener('click', () => input.click());
    zone.addEventListener('dragover', e => { e.preventDefault(); zone.classList.add('over'); });
    zone.addEventListener('dragleave', () => zone.classList.remove('over'));
    zone.addEventListener('drop', e => {
      e.preventDefault(); zone.classList.remove('over');
      const dt = new DataTransfer();
      [...e.dataTransfer.files].forEach(f => dt.items.add(f));
      input.files = dt.files; show();
    });
    input.addEventListener('change', show);
  });

  // auto-submit avatar pickers: <input type=file data-autosubmit>
  document.querySelectorAll('input[data-autosubmit]').forEach(i => i.addEventListener('change', () => i.form.submit()));
})();
