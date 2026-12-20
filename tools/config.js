// Camera address resolution shared by the tools: --camera <ip> > PLUG2VIEW_CAMERA env >
// config.local.json (git-ignored; see config.local.example.json). No address is hard-coded.
'use strict';
const {spawnSync} = require('node:child_process');
const {connect} = require('node:net');
const settings = require('./configuration');

function managementReachable(address) {
  return new Promise(resolve => {
    const socket = connect(23,address);
    function finish(reachable) {
      socket.destroy();
      resolve(reachable);
    }
    socket.once('connect',()=>finish(true));
    socket.once('error',()=>finish(false));
    socket.setTimeout(1600,()=>finish(false));
  });
}

function cameraAddress(argv) {
  const i = argv.indexOf('--camera');
  if (i >= 0 && argv[i + 1]) return argv[i + 1];
  if (process.env.PLUG2VIEW_CAMERA) return process.env.PLUG2VIEW_CAMERA;
  const {camera} = settings.readLocal();
  if (settings.validCameraAddress(camera)) return camera;
  if (Array.isArray(camera) && camera.length && camera.every(settings.validCameraAddress)) {
    const addresses = [...new Set(camera)];
    if (addresses.length===1) return addresses[0];
    // Existing CLI callers resolve an address synchronously. Probe without
    // logging in and pin the result before any upload or configuration change.
    const probe = spawnSync(process.execPath,[__filename,...addresses],
      {encoding:'utf8',timeout:4000,windowsHide:true});
    const selected = probe.stdout?.trim();
    if (probe.status===0 && addresses.includes(selected)) return selected;
    console.error('No configured camera address accepted a connection on TCP port 23. Use --camera <ip> to select an address directly.');
  } else {
    console.error('Set camera in config.local.json, pass --camera <ip>, or set PLUG2VIEW_CAMERA.');
  }
  process.exit(2);
}

if (require.main===module) {
  const addresses = process.argv.slice(2);
  Promise.all(addresses.map(managementReachable)).then(reachable => {
    const address = addresses.find((_,index)=>reachable[index]);
    if (address) console.log(address);
    else process.exitCode = 1;
  });
}

function servicePort(key) { return settings.readLocal().server?.[key] ?? settings.defaults.server[key]; }
module.exports = { cameraAddress, servicePort, ...settings };
