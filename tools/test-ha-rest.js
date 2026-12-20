// Read-only validation of the package's expected inputs on a configured camera.
// npm install --prefix .build/mqtt-tools --ignore-scripts yaml@2
'use strict';
const fs=require('node:fs'),https=require('node:https'),assert=require('node:assert/strict');
const {setTimeout:delay}=require('node:timers/promises');
const yaml=require('../.build/mqtt-tools/node_modules/yaml');
const config=require('./config'),cfg=config.readLocal();
const doc=yaml.parseDocument(fs.readFileSync('home-assistant/plug2view.yaml','utf8'),{
  customTags:[{tag:'!secret',resolve:v=>v}]
});
assert.deepEqual(doc.errors,[]);assert.deepEqual(doc.warnings,[]);
const [sensor]=doc.toJS().binary_sensor;
assert.equal(sensor.platform,'rest');assert.equal(sensor.device_class,'motion');
assert.equal(sensor.resource,'plug2view_motion_url');assert.equal(sensor.username,'plug2view_username');
assert.equal(sensor.password,'plug2view_password');assert.equal(sensor.verify_ssl,true);
assert.equal(sensor.authentication,'basic');assert.equal(sensor.scan_interval,2);
function poll(){
  const host=new URL(cfg.google.PUBLIC_ORIGIN).hostname;
  return new Promise((resolve,reject)=>{
    const req=https.get({host:config.cameraAddress([]),port:cfg.server.TLS_PORT,servername:host,
      headers:{host},path:'/api/motion',auth:cfg.server.CREDENTIALS,timeout:sensor.timeout*1000},res=>{
      let data='';res.on('data',d=>data+=d);res.on('end',()=>{
        if(res.statusCode!==200)return reject(Error('HTTP '+res.statusCode));
        try{resolve(JSON.parse(data))}catch{reject(Error('Invalid camera response'))}
      });
      res.on('aborted',()=>reject(Error('Response interrupted')));
    });
    req.on('timeout',()=>req.destroy(Error('Timeout')));req.on('error',reject);
  });
}
(async()=>{
  let stamp=0;
  for(let i=0;i<3;i++){
    if(i)await delay(sensor.scan_interval*1000);
    const {config_enabled,state}=await poll();
    assert.equal(typeof config_enabled,'boolean');
    for(const key of ['enabled','active','suppressed'])assert.equal(typeof state[key],'boolean');
    assert.ok(state.sample_ms>stamp,'Detector snapshot did not advance');
    stamp=state.sample_ms;
  }
  console.log('PASS: package YAML and three fresh authenticated HTTPS motion samples. Home Assistant itself was not started.');
})().catch(e=>{console.error(e.code||e.message);process.exitCode=1});
