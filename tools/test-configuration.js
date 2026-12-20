// Offline validation/rendering tests with synthetic credentials only.
'use strict';
const assert=require('assert/strict'),{defaults,normalize,render,parseConf,homegraphConfig}=require('./configuration');
for(const ddns of [false,true])for(const le of [false,true]) {
  const c=structuredClone(defaults);
  c.ddns={...c.ddns,enabled:ddns,HOSTNAME:'example-camera.duckdns.org',TOKEN:'example-test-token'};
  c.letsEncrypt.enabled=le;
  const files=render(c),policy=parseConf(files['maintenance.conf']);
  assert.equal(policy.DDNS_ENABLED,ddns?'1':'0');assert.equal(policy.LE_ENABLED,le?'1':'0');
  assert.equal(policy.LE_RENEW_DAYS,'30');
}
const c=structuredClone(defaults);
const cameraAddresses=['192.0.2.10','198.51.100.10'];
assert.equal(normalize({camera:cameraAddresses[0]}).camera,cameraAddresses[0]);
assert.deepEqual(normalize({camera:cameraAddresses}).camera,cameraAddresses);
assert.deepEqual(render({camera:cameraAddresses}),render({camera:cameraAddresses[0]}));
for(const camera of [[],[''],['192.0.2.10\n'],['host;command'],[42],null])
  assert.throws(()=>normalize({camera}),/Invalid config option: camera/);
assert.equal(render(c)['mqtt.conf'],'');
const mqtt={enabled:true,host:'192.168.1.2',deviceId:'bedroom',username:'sensor',password:'test $() # = value'};
assert.equal(render({mqtt})['mqtt.conf'],'192.168.1.2\n1883\nbedroom\nsensor\ntest $() # = value\n');
assert.equal(render({mqtt:{...mqtt,enabled:false}})['mqtt.conf'],'');
assert.equal(render({mqtt:{...mqtt,username:'',password:''}})['mqtt.conf'],'192.168.1.2\n1883\nbedroom\n\n\n');
for(const bad of [{host:''},{host:'8.8.8.8'},{host:'172.32.0.1'},{port:0},{port:65536},
                  {deviceId:'bad/topic'},{deviceId:'tooooooooooooooooooooooooolong'},
                  {password:'secret\nvalue'},{username:''},{password:''}])
  assert.throws(()=>normalize({mqtt:{...mqtt,...bad}}),e=>/mqtt\./.test(e.message)&&!e.message.includes('secret'));
console.log('PASS: MQTT opt-in, private LAN, topic and credential validation');
c.server.CREDENTIALS="test:space ' quote $() & ; *";
c.wifi.SSID="Example ' Wi-Fi";c.wifi.PASS="test '$()";
assert.equal(parseConf(render(c)['mjpg.conf']).CREDENTIALS,c.server.CREDENTIALS);
assert.equal(parseConf(render(c)['wifi.conf']).PASS,c.wifi.PASS);
assert.equal(parseConf(render(c)['wifi.conf.backup']).SSID,'');
const wifiBackup={SSID:"Backup ' Wi-Fi",PASS:"backup '$()"};
const wifiFiles=render({...c,wifiBackup});
assert.equal(parseConf(wifiFiles['wifi.conf']).SSID,c.wifi.SSID);
assert.deepEqual(parseConf(wifiFiles['wifi.conf.backup']),{...wifiBackup,AUTH:'WPA2PSK',ENC:'AES'});
assert.throws(()=>normalize({...c,wifiBackup:{...wifiBackup,AUTH:'invalid'}}),/wifiBackup.AUTH/);
assert.throws(()=>normalize({...c,ddns:{enabled:'false'}}),/ddns.enabled/);
assert.throws(()=>normalize({...c,letsEncrypt:{enabled:true}}),/ddns.HOSTNAME/);
assert.throws(()=>normalize({...c,letsEncrypt:{renewBeforeDays:0}}),/renewBeforeDays/);
assert.throws(()=>normalize({...c,server:{CREDENTIALS:'user:bad\nvalue'}}),/server.CREDENTIALS/);
assert.throws(()=>normalize({...c,server:{PORT:0}}),/server.PORT/);
assert.throws(()=>normalize({...c,server:{TLS_CERT:'/tmp/test.der'}}),/TLS_CERT/);
assert.throws(()=>normalize({...c,unknown:true}),/Unknown config/);
assert.throws(()=>normalize(JSON.parse('{"__proto__":{}}')),/Unknown config/);
assert.throws(()=>normalize(null),/configuration object/);
assert.equal(parseConf("H264_DEVICE='/dev/video2'\n").H264_DEVICE,'/dev/video2');
const google={enabled:true,PROJECT_ID:'example-project',PUBLIC_ORIGIN:'https://camera.example.com',CLIENT_ID:'example-client',CLIENT_SECRET:'a'.repeat(64),LOGIN_USER:'test-owner',LOGIN_PASSWORD:'test-password',TOKEN_KEY:'b'.repeat(64)};
const ready=normalize({...c,google});assert.equal(ready.google.TOKEN_KEY,google.TOKEN_KEY);
assert.equal(parseConf(render(ready)['google.conf']).TOKEN_KEY,google.TOKEN_KEY);
assert.throws(()=>normalize({...ready,google:{...google,TOKEN_KEY:'invalid'}}),/TOKEN_KEY/);
const account={type:'service_account',project_id:google.PROJECT_ID,client_email:'test@example-project.iam.gserviceaccount.com',
  private_key:require('node:crypto').generateKeyPairSync('rsa',{modulusLength:2048}).privateKey.export({format:'pem',type:'pkcs8'})};
const withAccount=serviceAccount=>({...ready,homegraph:{serviceAccount}});
assert.throws(()=>homegraphConfig(ready),/--import-homegraph/);
assert.deepEqual(homegraphConfig(withAccount(account)).serviceAccount,account);
assert.deepEqual(render(withAccount(account)),render(ready),'Home Graph credentials must never enter native config files');
assert.throws(()=>normalize(withAccount({...account,project_id:'another-project'})),/PROJECT_ID/);
assert.throws(()=>normalize(withAccount({...account,private_key:'do-not-print'})),
  e=>e.message.includes('private_key')&&!e.message.includes('do-not-print'));
assert.throws(()=>normalize(withAccount({})),/serviceAccount/);
console.log('PASS: optional Home Graph credentials, project matching, private key validation and render isolation');
console.log('PASS: independent schedule flags, defaults, secret-safe validation, shell quoting, preserved Google credentials');
