/* Compile: cc -std=c11 -O2 Extensions/Tests/mdapi_router_test.c -o mdapi-test && ./mdapi-test */
#include "../MDAPI/mdapi_router.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
static MD_ROUTE_TABLE table;
static MD_ROUTE snapshot[MD_FILTER_CAPACITY];
static unsigned char ts[188*32],scratch[188*64],original[188*32];
static int calls,badCalls,expectedLength;
static int expectedPidCount;
static int active(const MD_ROUTE *r,void *ctx){return md_route_current((MD_ROUTE_TABLE*)ctx,r);}
static void bad(const MD_ROUTE*r,int n,void*ctx){(void)r;(void)n;(void)ctx;badCalls++;}
static int observe(int id,int n,unsigned char *p){
    int i;assert(id==1);assert(n==expectedLength);
    for(i=0;i<n;i+=188){assert(p[i]==0x47);assert((((p[i+1]&0x1f)<<8)|p[i+2])==i/188);}
    assert(n/188==expectedPidCount);calls++;
    p[0]=0;return 0; /* read-only callbacks cannot corrupt output */
}
static int pass(int id,int n,unsigned char*p){(void)id;(void)p;return n;}
static int bad_size(int id,int n,unsigned char*p){(void)id;(void)n;p[0]=0;return INT_MAX;}
static int bad_sync(int id,int n,unsigned char*p){(void)id;p[0]=0;return n;}
static int shrink(int id,int n,unsigned char*p){(void)id;(void)p;return n-188;}
static int zero(int id,int n,unsigned char*p){(void)id;(void)n;(void)p;return 0;}
static int convert(int id,int n,unsigned char*p){
    int i,packets=n/131;(void)id;
    for(i=packets-1;i>=0;i--){memmove(p+i*188,p+i*131,131);memset(p+i*188+131,0xff,57);p[i*188]=0x47;}
    return packets*188;
}
int main(void){
    int i,n,sz,stride,h,old,n2,heads[MD_PID_COUNT],next[MD_FILTER_CAPACITY];
    for(i=0;i<32;i++){ts[i*188]=0x47;ts[i*188+1]=0;ts[i*188+2]=(unsigned char)i;}
    memcpy(original,ts,sizeof ts);
    for(i=0;i<64;i++)assert(md_route_add(&table,i,64,1,i%2?MD_WHOLE_COPY:MD_WHOLE_COPY_RAW,observe)>0);
    calls=0;sz=expectedLength=sizeof ts;stride=188;expectedPidCount=32;
    n=md_route_snapshot(&table,snapshot);assert(n==64);
    assert(md_process_whole(snapshot,n,ts,&sz,&stride,sizeof ts,scratch,sizeof scratch,active,bad,&table)==0);
    assert(calls==64 && sz==sizeof ts && !memcmp(ts,original,sizeof ts));
    for(i=0;i<n;i++)assert(md_route_remove(&table,snapshot[i].handle));
    assert(!md_route_remove(&table,0)&&!md_route_remove(&table,-1)&&!md_route_remove(&table,INT_MAX));
    assert(!md_route_add(&table,64,64,0,0x9fff,pass));
    assert(!md_route_add(&table,0,64,0,0x4000,pass));
    assert(!md_route_add(&table,0,64,0,0x9fff,NULL));
    old=md_route_add(&table,0,64,500,0x8001,pass);
    assert(old>0&&old==md_route_add(&table,0,64,500,0x8001,pass));
    h=md_route_add(&table,0,64,500,0x8002,pass);
    assert(h>0&&h!=old);
    n=md_route_snapshot(&table,snapshot);assert(n==2);
    md_pid_heads(snapshot,n,heads,next);assert(heads[1]>=0&&heads[2]>=0&&heads[3]==-1);
    assert(md_route_remove(&table,old)&&!md_route_remove(&table,old));
    n2=md_route_add(&table,1,64,42,0x8001,pass);assert(n2>h);
    assert(!md_route_current(&table,&snapshot[0])); /* stale snapshot rejected even on slot reuse */
    assert(md_route_remove(&table,h)&&md_route_remove(&table,n2));
    /* Writable chain: malformed output is discarded, 188-aligned shrink and
       deliberate suppression propagate. Downstream sees the new length. */
    md_route_add(&table,0,64,1,MD_WHOLE_WRITABLE,bad_size);
    md_route_add(&table,1,64,1,MD_WHOLE_WRITABLE,bad_sync);
    md_route_add(&table,2,64,1,MD_WHOLE_WRITABLE,shrink);
    md_route_add(&table,3,64,1,MD_WHOLE_COPY,observe);
    n=md_route_snapshot(&table,snapshot);sz=sizeof ts;stride=188;
    expectedLength=sizeof ts-188;expectedPidCount=31;calls=badCalls=0;
    assert(md_process_whole(snapshot,n,ts,&sz,&stride,sizeof ts,scratch,sizeof scratch,active,bad,&table)==1);
    assert(badCalls==2 && calls==1 && sz==expectedLength && !memcmp(ts,original,sz));
    for(i=0;i<n;i++)md_route_remove(&table,snapshot[i].handle);
    md_route_add(&table,0,64,1,MD_WHOLE_WRITABLE,zero);
    md_route_add(&table,1,64,1,MD_WHOLE_COPY,observe);
    n=md_route_snapshot(&table,snapshot);calls=0;
    assert(md_process_whole(snapshot,n,ts,&sz,&stride,sizeof ts,scratch,sizeof scratch,active,bad,&table)==1);
    assert(sz==0 && calls==0);
    for(i=0;i<n;i++)md_route_remove(&table,snapshot[i].handle);
    /* DSS expansion into the same bounded source buffer. */
    memset(ts,0,sizeof ts);sz=131*16;stride=131;
    for(i=0;i<16;i++)ts[i*131]=0x1d;
    md_route_add(&table,0,64,0,MD_WHOLE_WRITABLE,convert);
    n=md_route_snapshot(&table,snapshot);
    assert(md_process_whole(snapshot,n,ts,&sz,&stride,sizeof ts,scratch,sizeof scratch,active,bad,&table)==1);
    assert(sz==188*16 && stride==188 && md_output_stride(ts,sz,sizeof ts)==188);
    for(i=0;i<n;i++)md_route_remove(&table,snapshot[i].handle);
    /* Exercise every filter slot, including IDs above the legacy eight. */
    for(i=0;i<MD_FILTER_CAPACITY;i++)assert(md_route_add(&table,i%64,64,i,0x8000+(i%8191),pass)>0);
    assert(md_route_snapshot(&table,snapshot)==MD_FILTER_CAPACITY);
    assert(!md_route_add(&table,0,64,65000,0x8001,pass));
    for(i=0;i<MD_FILTER_CAPACITY;i++)assert(md_route_remove(&table,snapshot[i].handle));
    assert(md_route_snapshot(&table,snapshot)==0);
    puts("MDAPI routing PASS: 64 whole-TS subscribers, all 32 PIDs, 4096 filters, invalid/stale handles, copy isolation, replacement chain, zero output, DSS expansion.");
    return 0;
}
