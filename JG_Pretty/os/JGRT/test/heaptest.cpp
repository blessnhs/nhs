#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <thread>
#include <atomic>
static std::atomic<int> bad;
static void work(int seed){ struct X{unsigned char*p;size_t n;unsigned char v;}; std::vector<X> v; unsigned r=seed*7919+1; for(int i=0;i<60000;i++){ r=r*1103515245+12345; unsigned q=r>>8; if(v.size()<60&&(q&3)!=3||v.empty()){ size_t n=(q%5==0)?q%2000000:(q%5==1)?q%70000:q%3000; X x; x.p=(unsigned char*)malloc(n); x.n=n; x.v=(unsigned char)q; if(!x.p){bad++;continue;} if(((size_t)x.p&15)) bad++; size_t k=n<64?n:64; memset(x.p,x.v,k); if(n>64){memset(x.p+n-64,x.v,64);} v.push_back(x);} else { size_t i2=q%v.size(); X x=v[i2]; v[i2]=v.back(); v.pop_back(); size_t k=x.n<64?x.n:64; for(size_t j=0;j<k;j++) if(x.p[j]!=x.v){bad++;break;} for(size_t j=0;j<k;j++) if(x.p[x.n-1-j]!=x.v){bad++;break;} if((q&31)==0){ x.p=(unsigned char*)realloc(x.p,x.n+100000); for(size_t j=0;j<k;j++) if(x.p[j]!=x.v){bad++;break;} } free(x.p);} } for(auto&x:v) free(x.p); }
int main(){ std::vector<std::thread> t; for(int i=0;i<6;i++) t.emplace_back(work,i); for(auto&x:t) x.join(); printf("heap: %d errors\n",(int)bad); return 0; }
