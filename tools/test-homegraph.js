// Run isolated MIPS tests under /tmp. No real credentials or Google requests.
'use strict';
const crypto=require('node:crypto'),fs=require('node:fs'),path=require('node:path');
const {spawn,spawnSync}=require('node:child_process'),assert=require('node:assert/strict');
const config=require('./config'),camera=config.cameraAddress([]),pc=config.readLocal().pc||Object.values(require('os').networkInterfaces()).flat().find(a=>a.family==='IPv4'&&!a.internal&&a.address.startsWith(camera.split('.').slice(0,3).join('.')+'.'))?.address;
assert.ok(require('node:net').isIPv4(pc));
const stage=fs.mkdtempSync('.build/graph-tests-');
const {privateKey,publicKey}=crypto.generateKeyPairSync('rsa',{modulusLength:2048});
const google={PROJECT_ID:'example-test',TOKEN_KEY:crypto.randomBytes(32).toString('hex')};
const account={type:'service_account',project_id:google.PROJECT_ID,client_email:'test@example-test.iam.gserviceaccount.com',
  private_key:privateKey.export({format:'pem',type:'pkcs8'})};
const sealed=require('./homegraph-key').seal(account,google);
fs.writeFileSync(path.join(stage,'fixture.conf'),'PROJECT_ID=example-test\nTOKEN_KEY='+google.TOKEN_KEY+'\n');
fs.writeFileSync(path.join(stage,'fixture.enc'),sealed);
sealed[40]^=1;
fs.writeFileSync(path.join(stage,'bad.enc'),sealed);
for(const name of ['test-homegraph','test-google-controls'])fs.copyFileSync('.build/'+name,path.join(stage,name));
let script='#!/bin/sh\nset -e\nD=/tmp/graph-test-$$\nmkdir "$D"\ncd "$D"\n';
for(const name of fs.readdirSync(stage)) {
 const digest=crypto.createHash('md5').update(fs.readFileSync(path.join(stage,name))).digest('hex');
 script+='tftp -g -r '+name+' '+pc+'\nset -- $(md5sum '+name+')\n[ "$1" = '+digest+' ]\n';
}
script+='chmod 700 test-homegraph test-google-controls\n./test-homegraph\n./test-google-controls\n./test-google-controls --sync\nrm -f fixture.conf fixture.enc bad.enc test-homegraph test-google-controls sample\ncd /tmp\nrmdir "$D"\n';
fs.writeFileSync(path.join(stage,'graph-test.sh'),script);
const server=spawn(process.execPath,['tools/tftp-server.js',stage,'69',camera],{stdio:['ignore','ignore','inherit']});
setTimeout(()=>{try{
 const run=spawnSync(process.execPath,['tools/camera-shell.js','--timeout','60000','-c','cd /tmp && tftp -g -r graph-test.sh '+pc+' && sh graph-test.sh'],{encoding:'utf8',timeout:65000});
 const lines=run.stdout.replace(/\r/g,'').split('\n');
 if(run.status || !lines.includes('PASS: homegraph') || !lines.some(l=>l.startsWith('PASS: single camera')))
   throw Error(run.stderr+lines.filter(l=>!l.startsWith('eyJ')).join('\n'));
 const [head,body,sig]=lines.find(l=>l.startsWith('eyJ')).split('.');
 assert.ok(crypto.verify('RSA-SHA256',Buffer.from(head+'.'+body),publicKey,Buffer.from(sig,'base64url')));
 const claims=JSON.parse(Buffer.from(body,'base64url'));
 assert.equal(claims.scope,'https://www.googleapis.com/auth/homegraph');
 assert.equal(claims.iss,account.client_email); assert.equal(claims.exp-claims.iat,3600);
 const data=lines.filter(l=>l.startsWith('{"requestId"')).map(l=>JSON.parse(l).payload.devices);
 assert.deepEqual(data.slice(0,3).map(d=>d.states['plug2view-motion-active']),[{online:false},{online:true,on:false},{online:true,on:true}]);
 assert.deepEqual(data[3].map(d=>d.id),['plug2view','plug2view-motion-active']);
 assert.equal(data[3][1].willReportState,false);
 console.log('PASS: MIPS credential decryption, tamper rejection, verified JWT, OAuth parsing, stale/suppressed/active motion, three report payloads, SYNC, QUERY, controls and streaming');
} finally {
 server.kill();
 for(const name of fs.readdirSync(stage))fs.unlinkSync(path.join(stage,name));
 fs.rmdirSync(stage);
}},600);
