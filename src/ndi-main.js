'use strict';

const { app, Tray, BrowserWindow, ipcMain, screen, shell, clipboard, dialog } = require('electron');
const { spawn, spawnSync } = require('child_process');
const os = require('os');
const path = require('path');
const fs = require('fs');

const icons = require('./icons');
const { diagnosticsDirectory, writeDiagnosticLog } = require('./diagnostics');

const VERSION = require('../package.json').version;

let availableUpdate = null;
let updateCheckResult = null;
let updatesChecking = false;
let updatesInProgress = false;
let updatesLastCheck = 0;
let updatesStarted = false;

const FPS_OPTIONS = [30, 60, 90];
const SCALES = [
  { key: 'native', label: 'Nativa · resolución completa' },
  { key: 'logical', label: 'Renderizada 1x · resolución lógica' },
  { key: 'half', label: 'Escalada a la mitad' },
  { key: 'hd', label: 'Escalada a 1080p' },
];

let tray = null;
let menuWin = null;
let discoverProc = null;
let sendProc = null;
let viewProc = null;
let quitting = false;
let displayRefreshTimer = null;
let discoverRestartTimer = null;

const state = {
  hostName: os
    .hostname()
    .replace(/\.local$/i, '')
    .replace(/-/g, ' ')
    .replace(/\s+/g, ' ')
    .trim(),
  displays: [],
  displayId: null,
  fps: 60,
  scaleMode: 'native',
  audio: false,
  sources: [],
  sharing: false,
  starting: false,
  video: null,
  stats: null,
  viewing: null,
  error: null,
  status: 'Listo',
};

function numericVersion(value) {
  const text = String(value || '').replace(/^v/, '');
  const parts = text.split('.');
  if (parts.length !== 3 || parts.some((p) => !/^\d+$/.test(p))) return null;
  return parts.map(Number);
}

function isNewerVersion(candidate, installed) {
  const a = numericVersion(candidate);
  const b = numericVersion(installed);
  if (!a || !b) return false;
  for (let i = 0; i < 3; i++) {
    if (a[i] !== b[i]) return a[i] > b[i];
  }
  return false;
}

function isTrustedReleaseURL(value) {
  return typeof value === 'string' && value.startsWith('https://github.com/josecruzchavez/gdw-mirror/releases/');
}

function releaseCachePath() {
  return path.join(app.getPath('userData'), 'release-checker.json');
}

function loadReleaseCache() {
  try {
    const data = JSON.parse(fs.readFileSync(releaseCachePath(), 'utf8'));
    updatesLastCheck = Number(data.lastCheck) || 0;
    if (data.version && data.url && isNewerVersion(data.version, VERSION) && isTrustedReleaseURL(data.url)) {
      availableUpdate = { version: data.version, url: data.url };
    }
  } catch (e) {
    /* sin caché */
  }
}

function saveReleaseCache(lastCheck, update) {
  try {
    fs.mkdirSync(app.getPath('userData'), { recursive: true });
    const payload = { lastCheck };
    if (update) {
      payload.version = update.version;
      payload.url = update.url;
    }
    fs.writeFileSync(releaseCachePath(), JSON.stringify(payload, null, 2));
  } catch (e) {
    /* ignore */
  }
}

async function fetchLatestRelease() {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), 15000);
  try {
    const response = await fetch('https://api.github.com/repos/josecruzchavez/gdw-mirror/releases/latest', {
      headers: { Accept: 'application/vnd.github+json', 'User-Agent': 'GDW Mirror' },
      signal: controller.signal,
    });
    if (!response.ok) {
      throw new Error(`GitHub respondió con el estado HTTP ${response.status}. Inténtalo de nuevo más tarde.`);
    }
    const data = await response.json();
    const tag = data && data.tag_name;
    const url = data && data.html_url;
    if (!tag || !url || !isTrustedReleaseURL(url)) {
      throw new Error('GitHub devolvió información de versión no válida.');
    }
    return { tag, url };
  } catch (err) {
    if (err && err.name === 'AbortError') {
      throw new Error('No se pudo conectar con GitHub. Revisa la conexión e inténtalo de nuevo.');
    }
    if (err && /GitHub/.test(String(err.message))) throw err;
    throw new Error('No se pudo conectar con GitHub. Revisa la conexión e inténtalo de nuevo.');
  } finally {
    clearTimeout(timer);
  }
}

async function checkForUpdates(force, interactive) {
  if (updatesInProgress) return;
  const now = Math.floor(Date.now() / 1000);
  if (!force && updatesLastCheck && now - updatesLastCheck < 72 * 60 * 60) {
    pushState();
    return;
  }
  updatesInProgress = true;
  updatesChecking = true;
  updatesLastCheck = now;
  if (interactive) updateCheckResult = { status: 'checking', message: 'Buscando actualizaciones…' };
  saveReleaseCache(now, availableUpdate);
  pushState();
  try {
    const release = await fetchLatestRelease();
    const update = isNewerVersion(release.tag, VERSION) ? { version: release.tag, url: release.url } : null;
    availableUpdate = update;
    saveReleaseCache(updatesLastCheck, update);
    if (interactive) {
      updateCheckResult = update
        ? { status: 'available', message: `GDW Mirror ${update.version} está disponible.`, version: update.version, url: update.url }
        : { status: 'uptodate', message: 'Estás al día.' };
    }
    writeDiagnosticLog('release', 'check-ok', { tag: release.tag, update: !!update });
  } catch (err) {
    const message = err && err.message ? err.message : 'No se pudo conectar con GitHub. Revisa la conexión e inténtalo de nuevo.';
    if (interactive) updateCheckResult = { status: 'error', message };
    writeDiagnosticLog('release', 'check-failed', { error: message });
  } finally {
    updatesInProgress = false;
    updatesChecking = false;
    pushState();
  }
}

function helperPath() {
  const base = app.isPackaged ? path.join(process.resourcesPath, 'native') : path.join(__dirname, '..', 'native', 'bin');
  if (process.platform === 'win32') return path.join(base, 'windows', 'gdw-ndi-helper.exe');
  return path.join(base, 'macos', 'gdw-ndi-helper');
}

function ethernetIPv4Addresses() {
  if (process.platform !== 'darwin') return [];
  try {
    const result = spawnSync('/usr/sbin/networksetup', ['-listallhardwareports'], { encoding: 'utf8' });
    if (result.status !== 0 || !result.stdout) return [];
    const devices = [];
    for (const block of result.stdout.split(/\n\s*\n/)) {
      const port = (/Hardware Port:\s*(.*)/.exec(block) || [])[1] || '';
      const device = (/Device:\s*(\S+)/.exec(block) || [])[1] || '';
      if (!device) continue;
      if (/wi-?fi|thunderbolt|bridge|bluetooth|wireguard/i.test(port)) continue;
      if (/ethernet|lan/i.test(port)) devices.push(device);
    }
    const interfaces = os.networkInterfaces();
    const addresses = [];
    for (const device of devices) {
      for (const info of interfaces[device] || []) {
        if (info.family === 'IPv4' && !info.internal) addresses.push(info.address);
      }
    }
    return [...new Set(addresses)];
  } catch (e) {
    return [];
  }
}

function applyEthernetPriority() {
  if (process.platform !== 'darwin') return;
  try {
    const configPath = path.join(os.homedir(), 'ndi-config.v1.json');
    const statePath = path.join(app.getPath('userData'), 'ndi-ethernet-priority.json');
    let state = { applied: false, previous: null };
    try {
      state = JSON.parse(fs.readFileSync(statePath, 'utf8')) || state;
    } catch (e) {
      /* sin estado previo */
    }
    const addresses = ethernetIPv4Addresses();
    if (!addresses.length) {
      if (state.applied) {
        if (state.previous == null) {
          try { fs.unlinkSync(configPath); } catch (e) { /* ignore */ }
        } else {
          fs.writeFileSync(configPath, state.previous, 'utf8');
        }
        state = { applied: false, previous: null };
        fs.writeFileSync(statePath, JSON.stringify(state, null, 2));
        writeDiagnosticLog('network', 'ethernet-priority-restored');
      }
      return;
    }
    if (!state.applied) {
      state.previous = fs.existsSync(configPath) ? fs.readFileSync(configPath, 'utf8') : null;
      state.applied = true;
    }
    let config = {};
    try {
      config = JSON.parse(state.previous || '{}') || {};
    } catch (e) {
      config = {};
    }
    if (!config.ndi || typeof config.ndi !== 'object') config.ndi = {};
    config.ndi.adapters = { ...(config.ndi.adapters || {}), allowed: addresses };
    fs.writeFileSync(configPath, JSON.stringify(config, null, 2) + '\n', 'utf8');
    const nextState = { applied: true, previous: state.previous };
    fs.writeFileSync(statePath, JSON.stringify(nextState, null, 2));
    writeDiagnosticLog('network', 'ethernet-priority-applied', { addresses });
  } catch (e) {
    writeDiagnosticLog('network', 'ethernet-priority-failed', { error: String(e) });
  }
}

let lineBuffer = '';

function attachJsonLineReader(child, onMessage) {
  child.stdout.setEncoding('utf8');
  child.stdout.on('data', (chunk) => {
    lineBuffer += chunk;
    let index;
    while ((index = lineBuffer.indexOf('\n')) >= 0) {
      const line = lineBuffer.slice(0, index).trim();
      lineBuffer = lineBuffer.slice(index + 1);
      if (!line) continue;
      try {
        onMessage(JSON.parse(line));
      } catch (e) {
        writeDiagnosticLog('helper', 'invalid-json', { line: line.slice(0, 200) });
      }
    }
  });
}

function refreshDisplays() {
  const result = spawnSync(helperPath(), ['displays'], { encoding: 'utf8' });
  if (result.error) {
    state.error = `No se encontró el helper NDI: ${result.error.message}`;
    return;
  }
  try {
    const parsed = JSON.parse((result.stdout || '').trim());
    state.displays = parsed.displays || [];
    if (state.displayId == null || !state.displays.some((d) => d.id === state.displayId)) {
      state.displayId = state.displays.length ? state.displays[0].id : null;
    }
  } catch (e) {
    state.error = 'No se pudieron leer las pantallas.';
  }
}

function startDiscovery() {
  if (discoverProc || quitting) return;
  applyEthernetPriority();
  discoverProc = spawn(helperPath(), ['discover'], { stdio: ['pipe', 'pipe', 'pipe'], windowsHide: true });
  writeDiagnosticLog('discovery', 'helper-started', { pid: discoverProc.pid });
  attachJsonLineReader(discoverProc, (message) => {
    if (message.type === 'sources' && Array.isArray(message.sources)) {
      state.sources = message.sources;
      pushState();
    } else if (message.type === 'error') {
      state.error = String(message.error || 'Error de descubrimiento NDI');
      pushState();
    }
  });
  discoverProc.on('exit', () => {
    discoverProc = null;
    if (quitting) return;
    clearTimeout(discoverRestartTimer);
    discoverRestartTimer = setTimeout(() => startDiscovery(), 1500);
  });
  discoverProc.on('error', (err) => {
    state.error = `No se pudo iniciar el descubrimiento NDI: ${err.message}`;
    pushState();
  });
}

function stopDiscovery() {
  clearTimeout(discoverRestartTimer);
  if (discoverProc) {
    try {
      discoverProc.stdin.write('stop\n');
    } catch (e) {
      /* ignore */
    }
    discoverProc.kill();
    discoverProc = null;
  }
}

function startSharing() {
  if (state.sharing || state.starting || sendProc) return;
  if (state.displayId == null) {
    state.error = 'No hay ninguna pantalla disponible para compartir.';
    pushState();
    return;
  }
  state.error = null;
  state.starting = true;
  state.status = 'Iniciando captura NDI…';
  pushState();

  sendProc = spawn(helperPath(), ['send', '--display-id', String(state.displayId), '--fps', String(state.fps), '--scale', state.scaleMode].concat(state.audio ? ['--audio'] : []), {
    stdio: ['pipe', 'pipe', 'pipe'],
    windowsHide: true,
  });
  writeDiagnosticLog('sender', 'helper-started', { displayId: state.displayId, pid: sendProc.pid });
  attachJsonLineReader(sendProc, (message) => {
    if (message.type === 'started') {
      state.starting = false;
      state.sharing = true;
      state.video = { width: message.width, height: message.height, fps: message.fps };
      state.status = `Compartiendo ${message.width}×${message.height} @ ${message.fps} fps`;
      writeDiagnosticLog('sender', 'started', { source: message.source, width: message.width, height: message.height, fps: message.fps, displayId: message.displayId });
      pushState();
    } else if (message.type === 'stats') {
      state.stats = message;
      state.status = `Compartiendo · ${message.width}×${message.height} @ ${message.fps} fps · ${message.connections} receptor(es)`;
      writeDiagnosticLog('sender', 'stats', {
        width: message.width,
        height: message.height,
        fps: message.fps,
        connections: message.connections,
        audioFrames: message.audioFrames,
      });
      pushState();
    } else if (message.type === 'error') {
      state.error = String(message.error || 'Error de captura NDI');
      writeDiagnosticLog('sender', 'error', { error: state.error });
      state.starting = false;
      state.sharing = false;
      pushState();
    }
  });
  sendProc.stderr.setEncoding('utf8');
  sendProc.stderr.on('data', (data) => writeDiagnosticLog('sender', 'stderr', { text: data.trim() }));
  sendProc.on('exit', () => {
    sendProc = null;
    state.starting = false;
    state.sharing = false;
    state.video = null;
    state.stats = null;
    if (!state.error) state.status = 'Sin compartir';
    pushState();
  });
  sendProc.on('error', (err) => {
    sendProc = null;
    state.starting = false;
    state.sharing = false;
    state.error = `No se pudo iniciar el emisor NDI: ${err.message}`;
    pushState();
  });
}

function stopSharing() {
  if (sendProc) {
    try {
      sendProc.stdin.write('stop\n');
    } catch (e) {
      /* ignore */
    }
  }
}

function viewSource(source) {
  if (!source || !source.name) return;
  if (state.sharing) {
    dialog.showMessageBox({ type: 'info', buttons: ['Aceptar'], message: 'Detén la compartición antes de ver una pantalla remota.' });
    return;
  }
  if (viewProc) {
    viewProc.kill();
    viewProc = null;
  }
  const args = ['view', '--name', source.name, '--url', source.url || ''];
  viewProc = spawn(helperPath(), args, { stdio: ['ignore', 'pipe', 'pipe'], windowsHide: true });
  state.viewing = { name: source.name };
  state.error = null;
  state.status = `Abriendo visor NDI: ${source.name}`;
  pushState();
  writeDiagnosticLog('viewer', 'helper-started', { source: source.name, pid: viewProc.pid });
  attachJsonLineReader(viewProc, (message) => {
    if (message.type === 'status') {
      if (message.state === 'reconnecting') state.status = `Reconectando con ${source.name}…`;
      else if (message.state === 'connected') state.status = `Viendo ${source.name}`;
      else if (message.state === 'ended') state.status = 'La conexión con la transmisión ya no existe';
      pushState();
    } else if (message.type === 'started') {
      state.status = `Viendo ${message.name || source.name}`;
      pushState();
    } else if (message.type === 'stats') {
      state.viewStats = message;
      state.status = `Viendo ${source.name} · ${message.width}×${message.height} @ ${message.fps} fps`;
      writeDiagnosticLog('viewer', 'stats', {
        source: source.name,
        fps: message.fps,
        width: message.width,
        height: message.height,
        audio: !!message.audio,
        renderMs: message.renderMs,
        captureMs: message.captureMs,
        sourceFps: message.sourceFps,
        queue: message.queue,
        network: message.network,
      });
      pushState();
    } else if (message.type === 'error') {
      state.error = String(message.error || 'Error del visor NDI');
      writeDiagnosticLog('viewer', 'error', { error: state.error });
      pushState();
    }
  });
  viewProc.stderr.setEncoding('utf8');
  viewProc.stderr.on('data', (data) => writeDiagnosticLog('viewer', 'stderr', { text: data.trim() }));
  viewProc.on('exit', () => {
    viewProc = null;
    state.viewing = null;
    state.viewStats = null;
    if (!state.error) state.status = state.sharing ? state.status : 'Listo';
    pushState();
  });
  viewProc.on('error', (err) => {
    viewProc = null;
    state.viewing = null;
    state.error = `No se pudo abrir el visor NDI: ${err.message}`;
    pushState();
  });
}

function statePayload() {
  const current = state.displays.find((d) => d.id === state.displayId);
  const rawHost = os.hostname().toUpperCase();
  const baseHost = rawHost.replace(/\.LOCAL$/, '');
  const localPrefixes = [`${rawHost} (`, `${baseHost} (`, `${baseHost}.LOCAL (`];
  const visibleSources = state.sources.filter((source) => {
    const sourceName = String(source.name || '').toUpperCase();
    return !localPrefixes.some((prefix) => sourceName.startsWith(prefix));
  });
  return {
    hostName: state.hostName,
    sharing: state.sharing,
    starting: state.starting,
    status: state.status,
    statusText: state.sharing
      ? state.stats && state.stats.connections > 0
        ? 'Compartiendo · conectado'
        : 'Compartiendo · esperando receptor'
      : state.viewing
        ? `Viendo ${state.viewing.name}`
        : state.starting
          ? 'Iniciando captura…'
          : 'Sin compartir',
    error: state.error,
    displays: state.displays,
    displayId: state.displayId,
    displayLabel: current ? `${current.name} · ${current.width}×${current.height}` : '—',
    fps: state.fps,
    fpsOptions: FPS_OPTIONS,
    scaleMode: state.scaleMode,
    audio: state.audio,
    scaleLabel: (SCALES.find((x) => x.key === state.scaleMode) || SCALES[0]).label,
    scales: SCALES,
    sources: visibleSources,
    sharingSource: state.video ? `NDI · ${state.video.width}×${state.video.height} @ ${state.video.fps} fps` : null,
    viewing: state.viewing ? state.viewing.name : null,
    stats: state.stats,
    version: VERSION,
    availableUpdate,
    updateCheckResult,
    updatesChecking,
    platform: process.platform,
    helperPath: helperPath(),
  };
}

function pushState() {
  if (menuWin && !menuWin.isDestroyed()) menuWin.webContents.send('ndi:state', statePayload());
  if (tray) {
    tray.setImage(state.sharing ? icons.makeLive() : icons.makeMonitor());
    tray.setToolTip(state.sharing ? `GDW Mirror · compartiendo${state.video ? ` ${state.video.width}×${state.video.height}` : ''}` : 'GDW Mirror · NDI');
    if (process.platform === 'darwin') tray.setTitle(state.sharing && state.video ? `${state.video.width}×${state.video.height}` : '');
  }
}

function ensureMenu() {
  if (menuWin && !menuWin.isDestroyed()) return menuWin;
  menuWin = new BrowserWindow({
    width: 370,
    height: 420,
    show: false,
    frame: false,
    resizable: false,
    movable: false,
    minimizable: false,
    maximizable: false,
    fullscreenable: false,
    skipTaskbar: true,
    alwaysOnTop: true,
    transparent: false,
    backgroundColor: '#0b0c11',
    webPreferences: {
      preload: path.join(__dirname, 'preload-ndi-menu.js'),
      contextIsolation: true,
      nodeIntegration: false,
    },
  });
  menuWin.loadFile(path.join(__dirname, 'ndi-menu.html'));
  menuWin.on('blur', () => hideMenu());
  menuWin.on('closed', () => {
    menuWin = null;
  });
  menuWin.webContents.once('did-finish-load', pushState);
  return menuWin;
}

function positionMenu() {
  if (!menuWin || !tray) return;
  const b = menuWin.getBounds();
  const display = screen.getDisplayNearestPoint(screen.getCursorScreenPoint());
  const area = display.workArea;
  let x;
  let y;
  if (process.platform === 'darwin' && tray.getBounds && tray.getBounds().width > 0) {
    const tb = tray.getBounds();
    x = Math.round(tb.x + tb.width / 2 - b.width / 2);
    y = Math.round(tb.y + tb.height + 4);
  } else {
    x = Math.round(area.x + area.width - b.width - 12);
    y = Math.round(area.y + 12);
  }
  x = Math.max(area.x + 8, Math.min(x, area.x + area.width - b.width - 8));
  menuWin.setBounds({ x, y, width: b.width, height: b.height });
}

function showMenu() {
  const win = ensureMenu();
  positionMenu();
  win.show();
  win.focus();
  checkForUpdates(false, false);
}

function hideMenu() {
  if (menuWin && !menuWin.isDestroyed()) menuWin.hide();
}

function toggleMenu() {
  if (menuWin && menuWin.isVisible()) hideMenu();
  else showMenu();
}

function copyDiagnostics() {
  const dir = diagnosticsDirectory();
  let content = '';
  try {
    const fs = require('fs');
    const files = fs.readdirSync(dir).filter((name) => name.endsWith('.jsonl')).sort();
    content = files.map((name) => `# ${name}\n${fs.readFileSync(path.join(dir, name), 'utf8')}`).join('\n');
  } catch (e) {
    content = '';
  }
  clipboard.writeText(`GDW Mirror diagnostics\n\n${content || 'Sin registros todavía.'}`);
  state.status = 'Diagnóstico copiado al portapapeles';
  pushState();
}

function wireIpc() {
  ipcMain.on('ndi:ready', () => {
    pushState();
    checkForUpdates(false, false);
  });
  ipcMain.on('ndi:hide', hideMenu);
  ipcMain.on('ndi:action', (_e, msg) => {
    const type = msg && msg.type;
    if (!type) return;
    switch (type) {
      case 'toggle-share':
        if (state.starting) break;
        if (state.sharing) stopSharing();
        else startSharing();
        break;
      case 'set-display':
        state.displayId = msg.value;
        if (state.sharing) {
          stopSharing();
          setTimeout(() => startSharing(), 700);
        }
        pushState();
        break;
      case 'toggle-audio':
        state.audio = !state.audio;
        if (state.sharing) {
          stopSharing();
          setTimeout(() => startSharing(), 700);
        }
        pushState();
        break;
      case 'set-fps': {
        const fps = Number(msg.value);
        if (!FPS_OPTIONS.includes(fps)) break;
        state.fps = fps;
        if (state.sharing) {
          stopSharing();
          setTimeout(() => startSharing(), 700);
        }
        pushState();
        break;
      }
      case 'set-scale': {
        if (!SCALES.some((x) => x.key === msg.value)) break;
        state.scaleMode = msg.value;
        if (state.sharing) {
          stopSharing();
          setTimeout(() => startSharing(), 700);
        }
        pushState();
        break;
      }
      case 'refresh':
        applyEthernetPriority();
        refreshDisplays();
        state.status = 'Listo';
        pushState();
        break;
      case 'refresh-sources':
        stopDiscovery();
        state.sources = [];
        startDiscovery();
        pushState();
        break;
      case 'view-source':
        hideMenu();
        viewSource(msg.source);
        break;
      case 'check-updates':
        checkForUpdates(true, true);
        break;
      case 'open-url':
        if (typeof msg.url === 'string' && /^https:\/\//.test(msg.url)) shell.openExternal(msg.url);
        break;
      case 'open-diagnostics':
        hideMenu();
        shell.openPath(diagnosticsDirectory());
        break;
      case 'copy-diagnostics':
        copyDiagnostics();
        break;
      case 'quit':
        hideMenu();
        quitting = true;
        stopDiscovery();
        if (sendProc) sendProc.kill();
        if (viewProc) viewProc.kill();
        app.quit();
        break;
      default:
        break;
    }
  });
  ipcMain.on('ndi:resize', (_e, height) => {
    if (!menuWin || menuWin.isDestroyed()) return;
    const area = screen.getDisplayNearestPoint(screen.getCursorScreenPoint()).workArea;
    const h = Math.min(Math.max(Math.round(Number(height) || 420), 180), area.height - 60);
    const b = menuWin.getBounds();
    if (h === b.height) return;
    menuWin.setBounds({ x: b.x, y: b.y, width: b.width, height: h });
    positionMenu();
  });
}

function main() {
  app.setName('GDW Mirror');
  if (process.platform === 'darwin' && app.dock) app.dock.hide();

  app.whenReady().then(() => {
    writeDiagnosticLog('app', 'session-start', { version: VERSION, platform: process.platform, arch: process.arch });
    loadReleaseCache();
    refreshDisplays();
    tray = new Tray(icons.makeMonitor());
    tray.on('click', toggleMenu);
    tray.on('right-click', showMenu);
    wireIpc();
    startDiscovery();
    pushState();
    if (process.env.GDW_NDI_AUTOSTART) setTimeout(() => startSharing(), 1200);
    screen.on('display-added', () => {
      refreshDisplays();
      pushState();
    });
    screen.on('display-removed', () => {
      refreshDisplays();
      pushState();
    });
    screen.on('display-metrics-changed', () => {
      refreshDisplays();
      pushState();
    });
    app.on('window-all-closed', () => {
      /* la app vive en la barra de estado */
    });
    app.on('before-quit', () => {
      quitting = true;
      stopDiscovery();
      if (sendProc) sendProc.kill();
      if (viewProc) viewProc.kill();
    });
  });
}

module.exports = { main, statePayload };
