// Request discovery and read back the camera sensor from Home Graph. Never send
// synthetic motion reports or print a key, bearer token or Google account ID.
'use strict';
const crypto=require('node:crypto');
const {serviceAccount:sa}=require('./config').homegraphConfig();
const agentUserId='plug2view-owner',id='plug2view-motion-active';
async function post(url,body,token) {
 const headers=token?{authorization:'Bearer '+token,'content-type':'application/json'}:{};
 const r=await fetch(url,{method:'POST',headers,body,redirect:'error',signal:AbortSignal.timeout(20000)});
 const result=await r.json();
 if(!r.ok)throw Error('HTTP '+r.status+' '+(result.error?.status||'request failed'));
 return result;
}
async function main(){
 const iat=Math.floor(Date.now()/1000),aud='https://oauth2.googleapis.com/token';
 const enc=obj=>Buffer.from(JSON.stringify(obj)).toString('base64url');
 const text=enc({alg:'RS256',typ:'JWT'})+'.'+enc({iss:sa.client_email,scope:'https://www.googleapis.com/auth/homegraph',aud,iat,exp:iat+3600});
 const assertion=text+'.'+crypto.sign('RSA-SHA256',Buffer.from(text),sa.private_key).toString('base64url');
 const {access_token}=await post(aud,new URLSearchParams({assertion,grant_type:'urn:ietf:params:oauth:grant-type:jwt-bearer'}));
 if(!access_token)throw Error('No access token');
 const graph=(method,params)=>post('https://homegraph.googleapis.com/v1/devices:'+method,JSON.stringify({agentUserId,...params}),access_token);
 if(process.argv.includes('--sync')){await graph('requestSync',{});console.log('Home Graph requested SYNC');await new Promise(resolve=>setTimeout(resolve,4000));}
 if(process.argv.includes('--devices')){const sync=await graph('sync',{requestId:crypto.randomUUID()});for(const d of sync.payload.devices)console.log(d.id,d.type,d.traits,d.willReportState,d.roomHint||'no room hint');}
 const result=await graph('query',{requestId:crypto.randomUUID(),inputs:[{payload:{devices:[{id}]}}]});
 const state=result.payload?.devices?.[id];
 console.log('Home Graph sensor online='+state?.online+' on='+state?.on);
 if(!state?.online||typeof state.on!=='boolean')process.exitCode=1;
}
main().catch(e=>{console.error(e.message);process.exitCode=1});
