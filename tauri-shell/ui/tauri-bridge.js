'use strict';
(function () {
  const invoke = window.__TAURI__.core.invoke;
  const listen = window.__TAURI__.event.listen;
  window.ndi = {
    onState: (cb) => listen('ndi-state', (event) => cb(event.payload)),
    action: (msg) => invoke('ndi_action', { msg }),
    resize: (height) => invoke('ndi_resize', { height }),
    hide: () => invoke('ndi_hide'),
    ready: () => invoke('ndi_ready'),
    platform: 'darwin',
  };
})();
