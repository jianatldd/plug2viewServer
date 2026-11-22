/* Exercise the installed HTTPS server directly on the LAN. For private PKI,
 * set NODE_EXTRA_CA_CERTS to the trusted CA in PEM format. */
'use strict';
const https = require('https');
const assert = require('assert/strict');
const {readLocal, cameraAddress, servicePort} = require('./config');
const config = readLocal();
const host = cameraAddress(process.argv.slice(2));
const servername = process.env.PLUG2VIEW_TLS_NAME ||
  (config.google?.PUBLIC_ORIGIN ? new URL(config.google.PUBLIC_ORIGIN).hostname : undefined);

function get(version, path, stream = false) {
  return new Promise((resolve, reject) => {
    const req = https.get({host, port: servicePort('TLS_PORT'), servername, path, agent: false,
      auth: config.server?.CREDENTIALS, minVersion: version, maxVersion: version}, res => {
      const protocol = res.socket.getProtocol(), cipher = res.socket.getCipher().standardName;
      if (protocol !== version || res.statusCode !== 200) {
        req.destroy(new Error(`${path}: negotiated ${protocol}, HTTP ${res.statusCode}`));
        return;
      }
      const chunks = [];
      let bytes = 0;
      res.on('error', reject);
      res.on('data', chunk => {
        chunks.push(chunk);
        bytes += chunk.length;
        if (stream && bytes >= 512 * 1024) {
          const body = Buffer.concat(chunks);
          if (body.subarray(4, 8).toString() !== 'ftyp' || !body.includes('moof')) {
            reject(new Error('Invalid fragmented MP4 stream'));
          } else resolve({bytes, protocol, cipher});
          req.destroy();
        }
      });
      res.on('end', () => {
        if (stream) reject(new Error('Video ended early'));
        else resolve({body: Buffer.concat(chunks), bytes, protocol, cipher});
      });
    });
    const timer = setTimeout(() => req.destroy(new Error('HTTPS request timed out')), 30000);
    req.on('close', () => clearTimeout(timer));
    req.on('error', reject);
  });
}

(async () => {
  for (const version of ['TLSv1.2', 'TLSv1.3']) {
    const status = await get(version, '/?action=status');
    const age = JSON.parse(status.body).frame_age_ms;
    assert.ok(age >= 0 && age < 2000, 'camera capture must be active');
    const page = await get(version, '/');
    assert.ok(page.body.includes('</html>'));
    const controls = await get(version, '/api/status');
    assert.ok(JSON.parse(controls.body).range);
    console.log(`PASS ${version} ${status.cipher}, verified certificate, status, viewer (${page.bytes} bytes), control proxy`);
  }
  const media = await get('TLSv1.3', '/?action=fmp4', true);
  console.log(`PASS TLSv1.3 live fragmented MP4 (${media.bytes} bytes)`);
})().catch(e => { console.error(e.message); process.exitCode = 1; });
