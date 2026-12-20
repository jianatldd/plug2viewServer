// On-camera acceptance test. Isolated state, ephemeral LAN broker, no installed services changed.
// npm install --prefix .build/mqtt-tools --ignore-scripts aedes@0.51.3 yaml@2
'use strict';
const fs=require('node:fs'), net=require('node:net'), dgram=require('node:dgram');
const crypto=require('node:crypto'), assert=require('node:assert/strict');
const {spawn}=require('node:child_process'),{once}=require('node:events');
const aedes=require('../.build/mqtt-tools/node_modules/aedes');
const config=require('./configuration'), camera=require('./config').cameraAddress([]);
const id='test_'+crypto.randomBytes(5).toString('hex'), password=crypto.randomBytes(16).toString('hex');
const events=[];
async function test(){
  const route=dgram.createSocket('udp4');
  route.connect(9,camera); await once(route,'connect');
  const pc=route.address().address; route.close();
  const broker=aedes(),server=net.createServer(s=>{
    if(s.remoteAddress!==camera) return s.destroy();
    broker.handle(s);
  });
  broker.authenticate=(client,user,pw,done)=>done(null,client.id===id&&user==='test'&&pw?.toString()===password);
  let connections=0;
  broker.on('client',()=>connections++);
  broker.on('publish',(packet,client)=>{
    if(!packet.topic.includes('/'+id+'/'))return;
    const value=packet.payload.toString();
    events.push({topic:packet.topic,value,retain:packet.retain,qos:packet.qos});
    if(client && value==='online' && connections===1) setTimeout(()=>client.close(),100);
  });
  const dir=fs.mkdtempSync('.build/mqtt-test-');
  let tftp;
  try {
    server.listen(0,pc);await once(server,'listening');
    const mqtt={enabled:true,host:pc,port:server.address().port,username:'test',password,deviceId:id};
    fs.writeFileSync(dir+'/fixture',config.mqttConfig({mqtt}));
    const binary=fs.readFileSync('.build/p2v-mqtt');
    fs.writeFileSync(dir+'/p2v-probe',binary);
    fs.writeFileSync(dir+'/start-check.sh',fs.readFileSync('camera/start.sh','utf8').replace(/\r/g,''));
    fs.writeFileSync(dir+'/empty.conf','');
    const md5=crypto.createHash('md5').update(binary).digest('hex');
    const script=[
      '#!/bin/sh','set -e','umask 077','D=/tmp/'+id,'mkdir "$D"','cd "$D"',
      'cleanup() { if [ -n "$child" ]; then kill "$child" 2>/dev/null || true; fi; rm -f p2v-probe fixture state next empty.conf start-check.sh; cd /tmp; if [ -x /mnt/sif/owrt/certificates/cert-util ]; then /mnt/sif/owrt/certificates/cert-util rmdir "$D"; else rmdir "$D"; fi; }',
      'trap cleanup EXIT','trap "exit 1" HUP INT TERM',
      'tftp -g -r start-check.sh '+pc,'sh -n start-check.sh',
      'tftp -g -r empty.conf '+pc,'[ -f empty.conf ] && [ ! -s empty.conf ] || exit 1',
      'tftp -g -r p2v-probe '+pc,'tftp -g -r fixture '+pc,
      'set -- $(md5sum p2v-probe)','[ "$1" = '+md5+' ]','chmod 700 p2v-probe',
      'sample() { read uptime rest < /proc/uptime; stamp=$'+'{uptime%%.*}000;',
      'printf \'{"enabled":true,"active":%s,"mask":0,"suppressed":%s,"sample_ms":%s}\\n\' "$1" "$2" "$stamp" > next; mv next state; }',
      'sample false false','if ./p2v-probe empty.conf state; then exit 1; fi',
      './p2v-probe fixture state &','child=$!',
      'sleep 3','sample true false','sleep 2','sample true true','sleep 2',
      'grep -e VmRSS -e VmHWM -e VmSize /proc/$child/status',
      'sleep 5','sample false false','sleep 2','kill "$child"','wait "$child" || true','child=',
      'echo MQTT_TEST_FINISHED'
    ].join('\n')+'\n';
    fs.writeFileSync(dir+'/probe.sh',script);
    tftp=spawn(process.execPath,['tools/tftp-server.js',dir,'69',camera],{windowsHide:true,stdio:['ignore','pipe','inherit']});
    await Promise.race([once(tftp.stdout,'data'),once(tftp,'exit').then(()=>{throw Error('TFTP unavailable')})]);
    const cmd='cd /tmp && tftp -g -r probe.sh -l '+id+'.sh '+pc+' && sh '+id+'.sh; rm -f '+id+'.sh';
    const shell=spawn(process.execPath,['tools/camera-shell.js','--timeout','45000','-c',cmd],{windowsHide:true,stdio:['ignore','pipe','inherit']});
    let out='';shell.stdout.on('data',d=>out+=d);
    const [code]=await once(shell,'close');
    await new Promise(r=>setTimeout(r,500));
    console.log(out.split('\n').filter(l=>/^Vm|^MQTT_TEST|error|not found|timeout/i.test(l)).join('\n'));
    console.log('Connections:',connections,'publications:',events.map(e=>e.topic.endsWith('/config')?'config':e.value).join(' '));
    assert.equal(code,0);assert.match(out,/MQTT_TEST_FINISHED/);assert.ok(connections>=2);
    const configs=events.filter(e=>e.topic==='homeassistant/binary_sensor/'+id+'/motion/config');
    assert.ok(configs.length>=2 && configs.every(e=>e.retain&&e.qos===1));
    const sensor=JSON.parse(configs.at(-1).value);
    assert.equal(sensor.device_class,'motion');assert.equal(sensor.unique_id,id+'_motion');
    assert.equal(sensor.state_topic,'plug2view/'+id+'/motion');
    assert.equal(sensor.availability_topic,'plug2view/'+id+'/availability');
    assert.ok(!JSON.stringify(events).includes(password));
    const states=events.filter(e=>e.topic===sensor.state_topic);
    assert.ok(states.every(e=>!e.retain&&e.qos===1));
    assert.deepEqual(states.map(e=>e.value).slice(-4),['OFF','ON','OFF','OFF']);
    assert.deepEqual(events.filter(e=>e.topic===sensor.availability_topic).map(e=>e.value).slice(-4),['online','offline','online','offline']);
    console.log('PASS: discovery, authentication, reconnect, motion, suppression, stale detector, recovery and offline will');
  } finally {
    if(tftp)tftp.kill();
    server.close();broker.close();
    for(const name of fs.readdirSync(dir))fs.unlinkSync(dir+'/'+name);
    fs.rmdirSync(dir);
  }
}
test().catch(e=>{console.error(e.message);process.exitCode=1});
