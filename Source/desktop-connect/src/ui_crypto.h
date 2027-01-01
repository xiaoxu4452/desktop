#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <fstream>
#include <string>
#include <vector>
#include <cstdint>
#include <cstring>
#include "pak_public.h"
#pragma comment(lib,"bcrypt.lib")
static const char* GB_CALC_UI_KEY = "";

namespace MeterPak {
struct Session {
  BCRYPT_ALG_HANDLE alg=nullptr;
  BCRYPT_KEY_HANDLE pub=nullptr, aes=nullptr;
  std::vector<uint8_t> data;
  ~Session(){
    if(!data.empty())SecureZeroMemory(data.data(),data.size());
    if(aes)BCryptDestroyKey(aes);
    if(pub)BCryptDestroyKey(pub);
    if(alg)BCryptCloseAlgorithmProvider(alg,0);
  }
  bool open(std::vector<uint8_t>& bytes){
    if(bytes.size()<137 || bytes.size()>16777216 || memcmp(bytes.data(),"MGPK0003",8)
       || strlen(GB_CALC_UI_KEY)!=32)return false;
    auto b=bytes.data();ULONG end=ULONG(bytes.size()-64);
    BYTE digest[32];
    if(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,b,end,digest,32)
      || BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE,nullptr,BCRYPT_ECCPUBLIC_BLOB,
           &pub,(PUCHAR)PakPublicKey,sizeof(PakPublicKey),0)
      || BCryptVerifySignature(pub,nullptr,digest,32,b+end,64,0))return false;
    if(BCryptOpenAlgorithmProvider(&alg,BCRYPT_AES_ALGORITHM,nullptr,0)
      || BCryptSetProperty(alg,BCRYPT_CHAINING_MODE,(PUCHAR)BCRYPT_CHAIN_MODE_GCM,sizeof(BCRYPT_CHAIN_MODE_GCM),0)
      || BCryptGenerateSymmetricKey(alg,&aes,nullptr,0,(PUCHAR)GB_CALC_UI_KEY,32,0))return false;
    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth;
    BCRYPT_INIT_AUTH_MODE_INFO(auth);
    auth.pbAuthData=b;auth.cbAuthData=8;
    auth.pbNonce=b+8;auth.cbNonce=12;
    auth.pbTag=b+20;auth.cbTag=16;
    data.resize(end-36);ULONG written=0;
    return BCryptDecrypt(aes,b+36,end-36,&auth,nullptr,0,data.data(),end-36,&written,0)==0 && written==data.size();
  }
};
}
// Immutable resource snapshot, verified once after device activation.
static bool gbCalcEntry(const std::vector<uint8_t>& data,const std::string& name,std::vector<uint8_t>& out){
  out.clear();
  size_t start=0,length=0;
  for(size_t i=0;i<data.size();){
    if(data.size()-i<36||data[i+31])return false;
    const char* entry=(const char*)data.data()+i;
    uint32_t n=0;memcpy(&n,entry+32,4);i+=36;
    if(!n||n>data.size()-i)return false;
    if(name==entry){if(length)return false;start=i;length=n;}
    i+=n;
  }
  if(!length)return false;
  out.assign(data.begin()+start,data.begin()+start+length);
  return true;
}

static const std::vector<uint8_t>& gbUiData(){
  static const MeterPak::Session& ui=[]() -> MeterPak::Session& {
    static MeterPak::Session verified;
    auto mod=GetModuleHandleW(nullptr);
    auto res=FindResourceW(mod,MAKEINTRESOURCEW(710),RT_RCDATA);
    if(!res)return verified;
    DWORD size=SizeofResource(mod,res);
    if(size<137||size>16777216)return verified;
    auto ptr=(const uint8_t*)LockResource(LoadResource(mod,res));
    if(!ptr)return verified;
    std::vector<uint8_t> bytes(ptr,ptr+size);
    if(!verified.open(bytes)){
      if(!verified.data.empty())SecureZeroMemory(verified.data.data(),verified.data.size());
      verified.data.clear();
    }
    return verified;
  }();
  return ui.data;
}
static bool gbCalcReadUiPak(const std::string& name,std::vector<uint8_t>& out){
  return gbCalcEntry(gbUiData(),name,out);
}
