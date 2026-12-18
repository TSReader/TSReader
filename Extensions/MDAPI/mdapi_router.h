#ifndef TSREADER_MDAPI_ROUTER_H
#define TSREADER_MDAPI_ROUTER_H
/* Host-only transport routing. The Windows ABI record is separate.
   All table operations must be serialized by the caller. */
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include <string.h>
#define MD_FILTER_CAPACITY 4096
#define MD_PID_COUNT 8192
#define MD_WHOLE_WRITABLE 0x9fff
#define MD_WHOLE_COPY 0x2000
#define MD_WHOLE_COPY_RAW 0xa000
#ifdef _WIN32
typedef int (__cdecl *MD_STREAM_CALLBACK)(int,int,unsigned char *);
#else
typedef int (*MD_STREAM_CALLBACK)(int,int,unsigned char *);
#endif
typedef struct MD_ROUTE {
    uint16_t owner, id, pid;
    int handle, slot;
    MD_STREAM_CALLBACK callback;
} MD_ROUTE;
typedef struct MD_ROUTE_TABLE {
    MD_ROUTE entries[MD_FILTER_CAPACITY];
    int lastHandle;
} MD_ROUTE_TABLE;
static int md_whole_pid(unsigned pid) {
    return pid==MD_WHOLE_WRITABLE || pid==MD_WHOLE_COPY || pid==MD_WHOLE_COPY_RAW;
}
static int md_valid_pid(unsigned pid) {
    return md_whole_pid(pid) || pid<MD_PID_COUNT ||
        (pid>=0x8000 && pid<0x9fff);
}
static int md_route_add(MD_ROUTE_TABLE *t, unsigned owner, unsigned maxOwners,
                        unsigned id, unsigned pid, MD_STREAM_CALLBACK cb) {
    int i, freeIndex=-1;
    if(owner>=maxOwners || owner>UINT16_MAX || id>UINT16_MAX ||
       !md_valid_pid(pid) || !cb) return 0;
    for(i=0;i<MD_FILTER_CAPACITY;i++) {
        MD_ROUTE *e=&t->entries[i];
        if(!e->handle) { if(freeIndex<0)freeIndex=i; continue; }
        if(e->owner==owner && e->id==id && e->pid==pid && e->callback==cb)
            return e->handle; /* duplicate subscription is idempotent */
    }
    if(freeIndex<0 || t->lastHandle==INT_MAX)return 0;
    {
        MD_ROUTE *e=&t->entries[freeIndex];
        e->owner=(uint16_t)owner;e->id=(uint16_t)id;e->pid=(uint16_t)pid;
        e->handle=++t->lastHandle;e->slot=freeIndex;e->callback=cb;
        return e->handle;
    }
}
static int md_route_remove(MD_ROUTE_TABLE *t, int handle) {
    int i;
    if(handle<=0)return 0;
    for(i=0;i<MD_FILTER_CAPACITY;i++)
        if(t->entries[i].handle==handle) {
            memset(&t->entries[i],0,sizeof t->entries[i]);return 1;
        }
    return 0;
}
static int md_route_current(const MD_ROUTE_TABLE *t,const MD_ROUTE *e) {
    return e->handle>0 && e->slot>=0 && e->slot<MD_FILTER_CAPACITY &&
        t->entries[e->slot].handle==e->handle;
}
static int md_route_snapshot(const MD_ROUTE_TABLE *t,MD_ROUTE *snapshot) {
    int i,n=0;
    for(i=0;i<MD_FILTER_CAPACITY;i++)
        if(t->entries[i].handle)snapshot[n++]=t->entries[i];
    return n;
}
/* Returns the packet stride for legitimate writable output, or 0 if
   malformed. 0-byte output has its own explicit success case. */
static int md_output_stride(const unsigned char *data,int size,int capacity) {
    int p,stride;
    if(!data || size<=0 || size>capacity)return 0;
    if(data[0]==0x47)stride=188;
    else if(data[0]==0x1d)stride=131;
    else return 0;
    if(size%stride)return 0;
    for(p=0;p<size;p+=stride)if(data[p]!=data[0])return 0;
    return stride;
}
/* Call each whole-stream filter once per block. The input/output stream
   remains distinct from observers' scratch buffers. The caller provides
   extra writable space for legacy 131->188-byte DSS conversion. */
typedef int (*MD_ROUTE_ACTIVE)(const MD_ROUTE *route,void *context);
typedef void (*MD_BAD_OUTPUT)(const MD_ROUTE *route,int size,void *context);
static int md_process_whole(const MD_ROUTE *snapshot,int count,
                            unsigned char *data,int *size,int *stride,int capacity,
                            unsigned char *scratch,int scratchCapacity,
                            MD_ROUTE_ACTIVE active,MD_BAD_OUTPUT bad,void *context) {
    int j,changed=0;
    for(j=0;j<count && *size>0;j++){
        const MD_ROUTE *r=&snapshot[j];
        int result,newStride;
        if(!md_whole_pid(r->pid)||!active(r,context))continue;
        if(*size>capacity || *size>scratchCapacity)break;
        memcpy(scratch,data,*size);
        result=r->callback(r->id,*size,scratch);
        if(r->pid!=MD_WHOLE_WRITABLE)continue;
        if(result==0){*size=0;return 1;}
        newStride=md_output_stride(scratch,result,capacity);
        if(!newStride){
            if(bad)bad(r,result,context);
            continue;
        }
        if(result!=*size || newStride!=*stride || memcmp(data,scratch,result))changed=1;
        memcpy(data,scratch,result);
        *size=result;*stride=newStride;
    }
    return changed;
}
static void md_pid_heads(const MD_ROUTE *snapshot,int count,int *heads,int *next) {
    int i,j;
    for(i=0;i<MD_PID_COUNT;i++)heads[i]=-1;
    for(j=count-1;j>=0;j--){
        unsigned pid=snapshot[j].pid&0x1fff;
        if(md_whole_pid(snapshot[j].pid))continue;
        next[j]=heads[pid];heads[pid]=j;
    }
}
#endif
