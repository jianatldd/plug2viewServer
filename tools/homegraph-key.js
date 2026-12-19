'use strict';
const crypto = require('node:crypto');

function validateAccount(account, google) {
  if (!account || typeof account !== 'object' || Array.isArray(account))
    throw Error('Expected homegraph.serviceAccount in config.local.json');
  const {project_id,client_email,private_key} = account;
  if (account.type !== 'service_account' || !project_id || project_id !== google.PROJECT_ID ||
      typeof client_email !== 'string' || !/^[a-z0-9-]+@/.test(client_email) ||
      !client_email.endsWith('@'+project_id+'.iam.gserviceaccount.com') || client_email.split('@').length!==2)
    throw Error('Check homegraph.serviceAccount and google.PROJECT_ID');
  let key;
  try {
    if (typeof private_key !== 'string' || !private_key.startsWith('-----BEGIN PRIVATE KEY-----'))
      throw Error();
    key=crypto.createPrivateKey(private_key);
  } catch {
    throw Error('Invalid homegraph.serviceAccount.private_key');
  }
  if (key.asymmetricKeyType !== 'rsa' || key.asymmetricKeyDetails.modulusLength !== 2048)
    throw Error('A Google 2048-bit RSA service account key is required');
  return account;
}

// Seal before staging. TFTP and the removable card must never receive a plaintext key.
function seal(account, google) {
  const {project_id,client_email,private_key} = validateAccount(account,google);
  if (!/^[a-f0-9]{64}$/i.test(google.TOKEN_KEY)) throw Error('Check google.TOKEN_KEY');
  const wrap = crypto.createHmac('sha256',google.TOKEN_KEY).update('plug2view-homegraph-v1').digest();
  const iv = crypto.randomBytes(12);
  const cipher = crypto.createCipheriv('aes-256-gcm',wrap,iv);
  const data = cipher.update(JSON.stringify({project_id,client_email,private_key}));
  const tail = cipher.final();
  return Buffer.concat([iv,cipher.getAuthTag(),data,tail]);
}
module.exports={seal,validateAccount};
