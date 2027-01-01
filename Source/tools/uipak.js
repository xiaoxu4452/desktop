'use strict';
// MGPK0003 | 12-byte nonce | 16-byte GCM tag | AES-256-GCM payload | P-256 signature
const crypto = require('node:crypto');
const path = require('node:path');
const fs = require('node:fs');
const {execFileSync} = require('node:child_process');
const magic = Buffer.from('MGPK0003');
function publicKey() {
  const header=fs.readFileSync(path.join(__dirname,'../desktop-connect/src/pak_public.h'),'ascii');
  const pub=Buffer.from(header.match(/\{([0-9,]+)\}/)[1].split(',').map(Number));
  if(pub.length!==72) throw Error('Invalid public key');
  return crypto.createPublicKey({format:'jwk',key:{kty:'EC',crv:'P-256',
    x:pub.subarray(8,40).toString('base64url'),y:pub.subarray(40).toString('base64url')}});
}
function buildPak(entries) {
  const parts=[];
  for(const {name,text} of entries){
    if(!/^[a-zA-Z0-9_.-]{1,30}$/.test(name))throw Error('Invalid resource name');
    const data=Buffer.from(text),hdr=Buffer.alloc(36);
    hdr.write(name);hdr.writeUInt32LE(data.length,32);parts.push(hdr,data);
  }
  const nonce=crypto.randomBytes(12);
  const cipher=crypto.createCipheriv('aes-256-gcm',Buffer.from(entries[0].key),nonce);
  cipher.setAAD(magic);
  const body=Buffer.concat([cipher.update(Buffer.concat(parts)),cipher.final()]);
  const signed=Buffer.concat([magic,nonce,cipher.getAuthTag(),body]);
  const sig=Buffer.from(execFileSync('powershell.exe',['-NoProfile','-ExecutionPolicy','Bypass','-File',path.join(__dirname,'sign-ui.ps1')],
    {input:signed,windowsHide:true,encoding:'ascii'}),'base64');
  if(sig.length!==64)throw Error('Signing failed');
  return Buffer.concat([signed,sig]);
}
function readPak(buf,key){
  if(buf.length<137||buf.length>16777216||!buf.subarray(0,8).equals(magic)||
    !crypto.verify('sha256',buf.subarray(0,-64),{key:publicKey(),dsaEncoding:'ieee-p1363'},buf.subarray(-64)))throw Error('Invalid signature');
  const cipher=crypto.createDecipheriv('aes-256-gcm',Buffer.from(key),buf.subarray(8,20));
  cipher.setAAD(magic);cipher.setAuthTag(buf.subarray(20,36));
  const data=Buffer.concat([cipher.update(buf.subarray(36,-64)),cipher.final()]);
  const result=Object.create(null);
  for(let i=0;i<data.length;){
    const name=data.toString('ascii',i,i+32).split('\0')[0],len=data.readUInt32LE(i+32);i+=36;
    if(!len||len>data.length-i||name in result)throw Error('Invalid resource');
    result[name]=data.toString('utf8',i,i+len);i+=len;
  }
  return result;
}
module.exports={buildPak,readPak};
