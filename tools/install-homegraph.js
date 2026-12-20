// Install/rotate the optional reporter without restarting the video service.
'use strict';
const fs=require('node:fs'),path=require('node:path'),crypto=require('node:crypto'),os=require('node:os');
const {spawn,spawnSync}=require('node:child_process');
const config=require('./config'),camera=config.cameraAddress(process.argv.slice(2)),pc=config.readLocal().pc||
  Object.values(os.networkInterfaces()).flat().find(a=>a.family==='IPv4'&&!a.internal&&a.address.startsWith(camera.split('.').slice(0,3).join('.')+'.'))?.address;
if(!require('node:net').isIPv4(pc))throw Error('Missing LAN address');
const {serviceAccount,google}=config.homegraphConfig();
const sealed=require('./homegraph-key').seal(serviceAccount,google);
const bin=fs.readFileSync('.build/certificates/p2v-report');
const stage=fs.mkdtempSync('.build/graph-install-');
let script='#!/bin/sh\nset -e\numask 077\nB=/mnt/sif/owrt\nD=/media/sda1/plug2view/.certificates\ngrep -q " /media/sda1 " /proc/mounts\n[ -s "$B/certificates/ca.pem" ]\nmkdir -p "$D"\n';
for(const [file,data,dir] of [['p2v-report',bin,'$D'],['homegraph.enc',sealed,'$B']]) {
 fs.writeFileSync(path.join(stage,file),data);
 const sum=crypto.createHash('md5').update(data).digest('hex');
 script+='cd '+dir+'\ntftp -g -r '+file+' -l '+file+'.next '+pc+'\nset -- $(md5sum '+file+'.next)\n[ "$1" = '+sum+' ]\n';
}
script+='chmod 700 "$D/p2v-report.next"\nchmod 600 "$B/homegraph.enc.next"\n'+
  '"$D/p2v-report.next" "$B/homegraph.enc.next"\necho OAUTH_OK\n'+
  'killall p2v-report 2>/dev/null || true\n'+
  'mv "$D/p2v-report.next" "$D/p2v-report"\nmv "$B/homegraph.enc.next" "$B/homegraph.enc"\n'+
  '"$B/start.sh" check\nsleep 2\npgrep p2v-report >/dev/null\necho REPORTER_READY\n';
fs.writeFileSync(path.join(stage,'install-graph.sh'),script);
const server=spawn(process.execPath,['tools/tftp-server.js',stage,'69',camera],{stdio:['ignore','ignore','inherit']});
setTimeout(()=>{try{
 const r=spawnSync(process.execPath,['tools/camera-shell.js','--camera',camera,'--timeout','120000','-c',
   'cd /tmp && tftp -g -r install-graph.sh '+pc+' && sh install-graph.sh'],{encoding:'utf8',timeout:125000});
 console.log(r.stdout.split(/\r?\n/).filter(l=>/^(OAUTH_OK|REPORTER_READY|homegraph:|.*: (not found|Permission denied|No such file or directory))/.test(l)).join('\n'));
 if(r.status||!r.stdout.includes('REPORTER_READY'))throw Error('Reporter installation failed. Check camera connectivity, SD, CA bundle, clock and credentials.');
}finally{
 server.kill();
 for(const name of fs.readdirSync(stage))fs.unlinkSync(path.join(stage,name));
 fs.rmdirSync(stage);
}},600);
