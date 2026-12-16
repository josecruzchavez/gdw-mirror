'use strict';
(function () {
  const invoke = window.__TAURI__.core.invoke;
  const listen = window.__TAURI__.event.listen;
  const listeners = [];
  let latestState = null;
  const readyPromise = listen('ndi-state', (event) => {
    latestState = event.payload;
    listeners.forEach((cb) => {
      try { cb(latestState); } catch (e) { /* ignore */ }
    });
  });
  window.ndi = {
    onState: (cb) => {
      listeners.push(cb);
      if (latestState) cb(latestState);
    },
    action: (msg) => invoke('ndi_action', { msg }),
    resize: (height) => invoke('ndi_resize', { height }),
    hide: () => invoke('ndi_hide'),
    ready: () => readyPromise.then(() => invoke('ndi_ready')),
    platform: navigator.userAgent.includes('Windows') ? 'win32' : 'darwin',
  };
})();
