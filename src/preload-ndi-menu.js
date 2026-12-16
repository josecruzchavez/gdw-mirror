'use strict';

const { contextBridge, ipcRenderer } = require('electron');

contextBridge.exposeInMainWorld('ndi', {
  onState: (cb) => ipcRenderer.on('ndi:state', (_e, payload) => cb(payload)),
  action: (msg) => ipcRenderer.send('ndi:action', msg),
  resize: (height) => ipcRenderer.send('ndi:resize', height),
  hide: () => ipcRenderer.send('ndi:hide'),
  ready: () => ipcRenderer.send('ndi:ready'),
  platform: process.platform,
});
