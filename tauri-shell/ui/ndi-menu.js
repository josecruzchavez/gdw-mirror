'use strict';

const el = (id) => document.getElementById(id);
let lastDisplaySignature = '';
let lastSourceSignature = '';
let lastScaleSignature = '';
let lastBannerSignature = '';
let lastUpdateResultSignature = '';
let activePanel = 'main';
let captureOptionsExpanded = false;

const DONATE_URL = 'https://www.paypal.com/paypalme/gestiondigitalweb';
const RELEASES_URL = 'https://github.com/josecruzchavez/gdw-mirror/releases';
const SITE_URL = 'https://mirror.gdw.mx/';
const NDI_URL = 'https://ndi.video/';
const AUTHOR_URL = 'https://josecruzchavez.com';

function reportHeight() {
  window.ndi.resize(Math.ceil(document.body.scrollHeight + 4));
}

function showPanel(name) {
  activePanel = name;
  ['main', 'about', 'tools', 'donations'].forEach((panel) => {
    el(`${panel}-panel`).classList.toggle('hidden', panel !== name);
  });
  requestAnimationFrame(reportHeight);
}

function applyCaptureOptionsToggle() {
  const toggle = el('capture-toggle');
  const body = el('capture-options-body');
  if (!toggle || !body) return;
  toggle.setAttribute('aria-expanded', captureOptionsExpanded ? 'true' : 'false');
  body.classList.toggle('hidden', !captureOptionsExpanded);
}

function render(state) {
  if (!state) return;
  el('name').textContent = state.hostName || 'GDW Mirror';
  el('sub').textContent = `NDI® · v${state.version || ''} · ${state.sharing ? 'compartiendo' : 'red local'}`;
  el('about-version').textContent = `v${state.version || ''}`;

  const share = el('share');
  share.textContent = state.sharing ? 'Detener compartición' : state.starting ? 'Iniciando…' : 'Compartir pantalla';
  share.classList.toggle('stop', !!state.sharing);
  share.disabled = !!state.starting;

  const status = el('status');
  status.className = 'status' + (state.error ? ' err' : state.sharing ? ' live' : '');
  status.textContent = state.error || state.statusText || state.status || '';

  const scaleSignature = JSON.stringify([state.scaleMode, state.fps, state.audio, state.scales, state.fpsOptions, state.sharing, state.starting]);
  if (scaleSignature !== lastScaleSignature) {
    lastScaleSignature = scaleSignature;
    const scaleSelect = el('scale');
    scaleSelect.innerHTML = '';
    (state.scales || []).forEach((item) => {
      const option = document.createElement('option');
      option.value = item.key;
      option.textContent = item.label;
      if (item.key === state.scaleMode) option.selected = true;
      scaleSelect.appendChild(option);
    });
    scaleSelect.disabled = !!state.starting;
    const fpsSelect = el('fps');
    fpsSelect.innerHTML = '';
    (state.fpsOptions || []).forEach((fps) => {
      const option = document.createElement('option');
      option.value = String(fps);
      option.textContent = `${fps} fps`;
      if (fps === state.fps) option.selected = true;
      fpsSelect.appendChild(option);
    });
    fpsSelect.disabled = !!state.starting;
    el('audio').checked = !!state.audio;
    el('audio').disabled = !!state.starting;
  }

  const captureBox = el('capture-options');
  if (captureBox) {
    const isMac = (state.platform || window.ndi.platform) === 'darwin';
    captureBox.classList.toggle('hidden', !isMac);
    applyCaptureOptionsToggle();
    if (isMac) {
      const bindCapture = (id, checked) => {
        const input = el(id);
        if (!input) return;
        input.checked = checked;
        input.disabled = !!state.starting;
      };
      bindCapture('opt-exclude-menu-bar', !!state.excludeMenuBar);
      bindCapture('opt-hide-cursor', !!state.hideCursor);
      bindCapture('opt-show-clicks', !!state.showClicks);
      bindCapture('opt-window-shadows', !!state.windowShadows);
      bindCapture('opt-uyvy', !!state.uyvy);
    }
  }

  const displaySignature = JSON.stringify([state.displayId, state.displays]);
  if (displaySignature !== lastDisplaySignature) {
    lastDisplaySignature = displaySignature;
    const select = el('display');
    select.innerHTML = '';
    (state.displays || []).forEach((d) => {
      const option = document.createElement('option');
      option.value = String(d.id);
      option.textContent = `${d.name} · ${d.width}×${d.height}`;
      if (d.id === state.displayId) option.selected = true;
      select.appendChild(option);
    });
    select.disabled = !!(state.sharing || state.starting || !(state.displays || []).length);
  }

  const sourceSignature = JSON.stringify([state.sources, state.sharing, state.viewing]);
  if (sourceSignature !== lastSourceSignature) {
    lastSourceSignature = sourceSignature;
    const box = el('sources');
    box.innerHTML = '';
    const sources = state.sources || [];
    if (!sources.length) {
      const empty = document.createElement('div');
      empty.className = 'empty';
      empty.textContent = 'Buscando fuentes NDI remotas…';
      box.appendChild(empty);
    } else {
      sources.forEach((source) => {
        const row = document.createElement('div');
        row.className = 'source';
        const name = document.createElement('span');
        name.className = 'name';
        name.textContent = source.name;
        name.title = source.name;
        const button = document.createElement('button');
        button.className = 'small';
        button.textContent = state.viewing === source.name ? 'Viendo' : 'Ver';
        button.disabled = !!state.sharing;
        button.addEventListener('click', () => {
          window.ndi.hide();
          window.ndi.action({ type: 'view-source', source });
        });
        row.appendChild(name);
        row.appendChild(button);
        box.appendChild(row);
      });
    }
  }
  renderUpdateUI(state);
  requestAnimationFrame(reportHeight);
}

function renderUpdateUI(state) {
  const banner = el('update-banner');
  if (banner) {
    const update = state.availableUpdate;
    const bannerSig = JSON.stringify(update || null);
    if (bannerSig !== lastBannerSignature) {
      lastBannerSignature = bannerSig;
      if (update && update.version && update.url) {
        banner.innerHTML = '';
        const label = document.createElement('span');
        label.textContent = `Nueva versión ${update.version} disponible`;
        const action = document.createElement('span');
        action.textContent = 'Ver release ↗';
        action.style.fontWeight = '500';
        banner.appendChild(label);
        banner.appendChild(action);
        banner.onclick = () => window.ndi.action({ type: 'open-url', url: update.url });
        banner.classList.remove('hidden');
      } else {
        banner.classList.add('hidden');
      }
    }
  }
  const resultBox = el('update-result');
  const updateButton = el('check-updates');
  if (updateButton) {
    updateButton.disabled = !!state.updatesChecking;
    updateButton.textContent = state.updatesChecking ? 'Buscando actualizaciones…' : 'Buscar actualizaciones…';
  }
  if (resultBox) {
    const result = state.updateCheckResult;
    const sig = JSON.stringify(result || null);
    if (sig !== lastUpdateResultSignature) {
      lastUpdateResultSignature = sig;
      resultBox.innerHTML = '';
      resultBox.className = 'update-result hidden';
      if (result && result.message) {
        const text = document.createElement('div');
        text.textContent = result.message;
        resultBox.appendChild(text);
        if (result.status === 'available' && result.url) {
          const view = document.createElement('button');
          view.type = 'button';
          view.className = 'primary small';
          view.textContent = 'Ver release';
          view.addEventListener('click', () => window.ndi.action({ type: 'open-url', url: result.url }));
          resultBox.appendChild(view);
          resultBox.classList.add('available');
        } else if (result.status === 'error') {
          resultBox.classList.add('error');
        }
        resultBox.classList.remove('hidden');
      }
    }
  }
}

window.ndi.onState(render);
window.ndi.ready();

el('share').addEventListener('click', () => window.ndi.action({ type: 'toggle-share' }));
el('refresh').addEventListener('click', () => window.ndi.action({ type: 'refresh' }));
el('refresh-sources').addEventListener('click', () => window.ndi.action({ type: 'refresh-sources' }));
el('display').addEventListener('change', (event) => {
  window.ndi.action({ type: 'set-display', value: Number(event.target.value) });
});
el('scale').addEventListener('change', (event) => {
  window.ndi.action({ type: 'set-scale', value: event.target.value });
});
el('fps').addEventListener('change', (event) => {
  window.ndi.action({ type: 'set-fps', value: Number(event.target.value) });
});
el('audio').addEventListener('change', () => {
  window.ndi.action({ type: 'toggle-audio' });
});
const bindCaptureOption = (id, option) => {
  const input = el(id);
  if (!input) return;
  input.addEventListener('change', (event) => {
    window.ndi.action({ type: 'set-capture-option', option, value: event.target.checked });
  });
};
bindCaptureOption('opt-exclude-menu-bar', 'excludeMenuBar');
bindCaptureOption('opt-hide-cursor', 'hideCursor');
bindCaptureOption('opt-show-clicks', 'showClicks');
bindCaptureOption('opt-window-shadows', 'windowShadows');
const uyvyToggle = el('opt-uyvy');
if (uyvyToggle) uyvyToggle.addEventListener('change', () => window.ndi.action({ type: 'toggle-uyvy' }));
const captureToggle = el('capture-toggle');
if (captureToggle) {
  captureToggle.addEventListener('click', () => {
    captureOptionsExpanded = !captureOptionsExpanded;
    applyCaptureOptionsToggle();
    requestAnimationFrame(reportHeight);
  });
}
applyCaptureOptionsToggle();
el('info').addEventListener('click', () => showPanel(activePanel === 'about' ? 'main' : 'about'));
el('settings').addEventListener('click', () => showPanel(activePanel === 'tools' ? 'main' : 'tools'));
el('about-back').addEventListener('click', () => showPanel('main'));
el('tools-back').addEventListener('click', () => showPanel('main'));
el('donations-back').addEventListener('click', () => showPanel('main'));
el('copy-diag').addEventListener('click', () => window.ndi.action({ type: 'copy-diagnostics' }));
el('check-updates').addEventListener('click', () => window.ndi.action({ type: 'check-updates' }));
el('open-diag-folder').addEventListener('click', () => window.ndi.action({ type: 'open-diagnostics' }));
el('donate').addEventListener('click', () => showPanel(activePanel === 'donations' ? 'main' : 'donations'));
el('donate-paypal').addEventListener('click', () => window.ndi.action({ type: 'open-url', url: DONATE_URL }));
el('ndi-link').addEventListener('click', () => window.ndi.action({ type: 'open-url', url: NDI_URL }));
el('about-site').addEventListener('click', () => window.ndi.action({ type: 'open-url', url: SITE_URL }));
el('about-ndi').addEventListener('click', () => window.ndi.action({ type: 'open-url', url: NDI_URL }));
el('about-author').addEventListener('click', () => window.ndi.action({ type: 'open-url', url: AUTHOR_URL }));
const aboutProjects = el('about-projects');
if (aboutProjects) aboutProjects.addEventListener('click', () => window.ndi.action({ type: 'open-url', url: 'https://gdw.mx' }));
el('about-donate').addEventListener('click', () => showPanel('donations'));
el('close-window').addEventListener('click', () => window.ndi.hide());
if (window.ndi.platform === 'darwin') {
  const quitFooter = el('quit-footer');
  if (quitFooter) quitFooter.classList.remove('hidden');
  const quitButton = el('quit');
  if (quitButton) quitButton.addEventListener('click', () => window.ndi.action({ type: 'quit' }));
}
window.addEventListener('keydown', (event) => {
  if (event.key === 'Escape') {
    if (activePanel !== 'main') showPanel('main');
    else window.ndi.hide();
  }
});
