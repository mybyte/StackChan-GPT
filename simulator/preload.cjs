const { contextBridge, ipcRenderer } = require('electron');
// Transfer one private channel per boot. No Node networking API is exposed
// to the page and no localhost relay port is opened.
window.addEventListener('message', event => {
  if (event.source === window && event.origin === 'stackchan://desktop' &&
      event.data?.type === 'board:network' && event.ports.length === 1) {
    ipcRenderer.postMessage('board:network', event.data.local === true, event.ports);
  }
});
contextBridge.exposeInMainWorld('desktop', {
  rawFixtureMic: process.argv.includes('--stackchan-raw-fixture-mic'),
  selectFirmware: () => ipcRenderer.invoke('firmware:select'),
  openPortal: () => ipcRenderer.send('portal:open'),
  closePortal: () => ipcRenderer.send('portal:close'),
  onClose: function (save) {
    ipcRenderer.once('board:save', async () => {
      try { await save(); } finally { ipcRenderer.send('board:saved'); }
    });
  }
});
