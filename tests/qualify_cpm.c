/* SPDX-License-Identifier: GPL-3.0-or-later
 * Independent CP/M acceptance harness. Only the public ABI is called;
 * the linear-media oracle decodes directory records directly, and the
 * companion exchange script uses cpmtools as a separate implementation.
 */
#define _POSIX_C_SOURCE 200809L
#include <infiltratr/filesystem_module_v2.h>
#include <infiltratr/filesystem_format_choices_v2.h>
#include <assert.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define SMALL 184320u
#define LARGE 737280u
#define FILES 6u
#define LIMIT 22000u
#define OK(x) do {int status_=(x);if(status_!=IFS_FS_OK){fprintf(stderr,"%s:%d: %s returned %d\n",__FILE__,__LINE__,#x,status_);abort();}}while(0)
typedef struct {
    uint8_t *bytes;
    unsigned size,sector,reads,writes,events,fail,live,peak;
    unsigned damage_after_flush,barrier;
    uint8_t *snapshot;
    const char *definition,*secret;
    unsigned logged;
    char diagnostic[128];
} Medium;
static const IfsFsCoreOpsV2 *core;
static const IfsFsVolumeOpsV2 *vol;
static const IfsFsMetadataOpsV2 *meta;
static const IfsFsAllocationOpsV2 *alloc;
static const IfsFsDefragOpsV2 *defrag;
static int hosted;
static int read_at(void *ctx,uint64_t off,void *out,uint32_t n)
{
    Medium *m=ctx;assert(n&&n<=4096&&off%m->sector==0&&n%m->sector==0&&off<=m->size&&n<=m->size-off);
    ++m->reads;memcpy(out,m->bytes+off,n);return 0;
}
static int write_at(void *ctx,uint64_t off,const void *in,uint32_t n)
{
    Medium *m=ctx;assert(n&&n<=4096&&off%m->sector==0&&n%m->sector==0&&off<=m->size&&n<=m->size-off);
    if(++m->events==m->fail)return -1;
    ++m->writes;memcpy(m->bytes+off,in,n);return 0;
}
static int flush(void *ctx)
{
    Medium *m=ctx;
    if(++m->events==m->fail)return -1;
    if(m->barrier&&!--m->barrier)memcpy(m->snapshot,m->bytes,m->size);
    if(m->events==m->damage_after_flush)m->bytes[4608+15]^=1;
    return 0;
}
static void *allocate(void *ctx,size_t n)
{
    Medium *m=ctx;void *p=malloc(n);if(p){++m->live;if(n>m->peak)m->peak=(unsigned)n;}return p;
}
static void release(void *ctx,void *p){Medium *m=ctx;assert(p&&m->live);--m->live;free(p);}
static int credential(void *ctx,const char *format,const char *scope,uint32_t purpose,void *out,uint32_t cap,uint32_t *n)
{
    Medium *m=ctx;assert(!strcmp(format,"cpm")&&scope[0]=='/'&&(purpose==IFS_FS_CREDENTIAL_AUTH||purpose==IFS_FS_CREDENTIAL_NEW));
    if(!m->secret||strlen(m->secret)>cap)return -1;
    *n=(uint32_t)strlen(m->secret);memcpy(out,m->secret,*n);return 0;
}
static void diagnostic(void *ctx,uint32_t severity,const char *message)
{
    Medium *m=ctx;(void)severity;++m->logged;snprintf(m->diagnostic,sizeof m->diagnostic,"%s",message);
}
static Medium media(unsigned size,unsigned sector,const char *def)
{
    Medium m={.bytes=calloc(1,size),.size=size,.sector=sector,.definition=def};assert(m.bytes);return m;
}
static IfsFsHostRuntimeV2 runtime(Medium *m,int ro)
{
    IfsFsHostRuntimeV2 h={.abi_version=2,.structure_bytes=sizeof h,.capabilities=IFS_FS_HOST_EXCLUSIVE|
        (ro?IFS_FS_HOST_READ_ONLY:IFS_FS_HOST_DURABLE),.volume_bytes=m->size,.logical_sector_bytes=m->sector,
        .physical_sector_bytes=m->sector,.maximum_transfer_bytes=4096,.context=m,.read_at=read_at,
        .write_at=ro?NULL:write_at,.flush=ro?NULL:flush,.allocate=allocate,.release=release,.credential=credential};
    if(m->definition){h.options_format_id="cpm";h.options_data=m->definition;h.options_bytes=(uint32_t)strlen(m->definition);}
    return h;
}
static void *mount(IfsFsHostRuntimeV2 *h)
{
    void *v=NULL;IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};OK(core->mount(h,&v,&info));assert(v);return v;
}
static void close_media(Medium *m,void *v)
{OK(core->unmount(v));assert(!m->live);free(m->bytes);}
static uint32_t rng(uint32_t *s){*s=*s*1664525u+1013904223u;return *s^(*s>>16);}
static void path(char p[24],unsigned i){snprintf(p,24,"/%02u/D%02u.DAT",i%4u,i);}
static void pattern(uint8_t *p,unsigned n,uint32_t seed){for(unsigned i=0;i<n;i++)p[i]=(uint8_t)(rng(&seed)>>12);}
static uint64_t length(void *v,const char *p)
{
    char name[32];IfsFsEntryV2 e={.structure_bytes=sizeof e,.name=name,.name_capacity=sizeof name};OK(core->stat(v,p,&e));return e.size_bytes;
}
static void payload(void *v,const char *p,const uint8_t *expected,unsigned n)
{
    assert(length(v,p)==n);uint8_t *got=malloc(n?n:1);assert(got);
    OK(core->read(v,p,0,got,n));assert(!memcmp(got,expected,n));free(got);
}
static void integrity(void *v)
{
    uint64_t errors=99;OK(vol->check(v,0,&errors));assert(!errors);
    OK(vol->scrub(v,0,&errors));assert(!errors);
}
/* Independent linear PCW180 oracle. Its constants are native disk
 * geometry, not copied from the provider's in-memory structures. */
static void raw_oracle(Medium *m,void *v)
{
    enum {BASE=4608,BLOCK=1024,SLOTS=64,COUNT=(SMALL-BASE)/BLOCK};
    uint8_t used[COUNT];memset(used,0,sizeof used);used[0]=used[1]=1;
    for(unsigned i=0;i<SLOTS;i++){
        const uint8_t *d=m->bytes+BASE+i*32u;
        if(d[0]==0xe5||d[0]>=16)continue;
        assert(d[15]<=128);
        for(unsigned j=16;j<32;j++)if(d[j]){
            unsigned b=d[j];assert(b>=2&&b<COUNT&&!used[b]);used[b]=1;
        }
    }
    uint64_t free_bytes=0;for(unsigned b=0;b<COUNT;b++)if(!used[b])free_bytes+=BLOCK;
    IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};OK(vol->query(v,&info));assert(info.free_bytes==free_bytes);
    uint64_t at=0;unsigned pages=0;
    while(at<m->size){
        IfsFsAllocationRangeV2 page[5];uint32_t count=0;OK(alloc->map(v,at,page,1+pages++%5,&count));assert(count);
        for(unsigned i=0;i<count;i++){
            assert(page[i].physical_offset==at&&page[i].length&&page[i].length<=m->size-at);
            uint64_t end=at+page[i].length;
            for(uint64_t pos=at;pos<end;){
                unsigned expected=IFS_FS_SPACE_RESERVED;uint64_t next=BASE;
                if(pos>=BASE){
                    unsigned b=(unsigned)((pos-BASE)/BLOCK);
                    if(b<COUNT)expected=used[b]?IFS_FS_SPACE_ALLOCATED:IFS_FS_SPACE_FREE;
                    next=BASE+(uint64_t)(b+1)*BLOCK;
                }
                assert(page[i].state==expected);pos=next<end?next:end;
            }
            at=end;
        }
    }
}
typedef struct {unsigned present,size;uint8_t data[LIMIT];} Expected;
static void model_run(unsigned steps,uint32_t seed,unsigned sector)
{
    Medium m=media(SMALL,sector,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);OK(vol->format(&h,1,NULL,0));void *v=mount(&h);
    Expected *model=calloc(FILES,sizeof *model);assert(model);
    for(unsigned step=0;step<steps;step++){
        unsigned f=rng(&seed)%FILES,op=rng(&seed)%5;Expected *e=&model[f];char p[24];path(p,f);
        if(!e->present){OK(core->create(v,p,IFS_FS_ENTRY_FILE));e->present=1;}
        else if(op==0){OK(core->remove(v,p));memset(e,0,sizeof *e);}
        else if(op==1){
            unsigned n=rng(&seed)%LIMIT;OK(core->truncate(v,p,n));
            if(n>e->size)memset(e->data+e->size,0,n-e->size);
            e->size=n;
        }else{
            uint8_t b[701];unsigned n=1+rng(&seed)%sizeof b,off=rng(&seed)%(LIMIT-n);
            pattern(b,n,rng(&seed));OK(core->write(v,p,off,b,n));
            if(off>e->size)memset(e->data+e->size,0,off-e->size);
            memcpy(e->data+off,b,n);if(off+n>e->size)e->size=off+n;
        }
        if(step%31==0){
            for(unsigned i=0;i<FILES;i++)if(model[i].present){path(p,i);payload(v,p,model[i].data,model[i].size);}
            raw_oracle(&m,v);
        }
        if(step%113==0){OK(core->unmount(v));assert(!m.live);v=mount(&h);}
    }
    for(unsigned i=0;i<FILES;i++)if(model[i].present){char p[24];path(p,i);payload(v,p,model[i].data,model[i].size);}
    raw_oracle(&m,v);integrity(v);free(model);close_media(&m,v);
    printf("PASS: %u seeded operations, %u-byte host sectors, independent bytes and allocation\n",steps,sector);
}
static void manual_image(Medium *m)
{
    const uint8_t spec[]={0,0,40,9,2,1,3,2};memcpy(m->bytes,spec,sizeof spec);memset(m->bytes+4608,0xe5,2048);
    uint8_t *d=m->bytes+4608;memset(d,0,32);d[0]=5;memcpy(d+1,"EXTERN  BIN",11);d[13]=7;d[15]=1;d[16]=9;
    memcpy(m->bytes+4608+9*1024,"NATIVE!",7);
}
static void reader(void)
{
    Medium m=media(SMALL,512,NULL);manual_image(&m);IfsFsHostRuntimeV2 h=runtime(&m,1);
    uint32_t variant=0;OK(core->probe(&h,&variant));assert(variant==1&&!m.live);
    void *v=mount(&h);payload(v,"/05/extern.bin",(const uint8_t*)"NATIVE!",7);raw_oracle(&m,v);integrity(v);
    IfsFsExtentV2 e;uint32_t n=0;OK(defrag->map(v,"/05/EXTERN.BIN",0,&e,1,&n));
    assert(n==1&&e.physical_offset==4608+9*1024&&e.length==7);
    char name[16];IfsFsEntryV2 entry={.structure_bytes=sizeof entry,.name=name,.name_capacity=sizeof name};
    for(unsigned i=0;i<16;i++){OK(core->directory_entry(v,"/",i,&entry));assert(entry.type==IFS_FS_ENTRY_DIRECTORY);}
    assert(core->directory_entry(v,"/",16,&entry)==IFS_FS_END);
    OK(core->directory_entry(v,"/05",0,&entry));assert(!strcmp(name,"EXTERN.BIN"));
    assert(core->directory_entry(v,"/05",1,&entry)==IFS_FS_END);
    if(hosted)assert(core->create(v,"/00/NO.BIN",1)==IFS_FS_ACCESS);
    assert(!m.writes);OK(core->unmount(v));
    h.capabilities=IFS_FS_HOST_READ_ONLY;
    v=mount(&h);payload(v,"/05/extern.bin",(const uint8_t*)"NATIVE!",7);
    if(hosted)assert(core->create(v,"/00/NO.BIN",1)==IFS_FS_ACCESS);
    OK(core->unmount(v));assert(!m.writes);
    /* Duplicate allocation, impossible record count and invalid geometry. */
    uint8_t *d=m.bytes+4608;memcpy(d+32,d,32);d[33]='X';
    assert(core->probe(&h,&variant)!=0&&!m.live);memset(d+32,0xe5,32);
    d[15]=129;assert(core->probe(&h,&variant)!=0&&!m.live);d[15]=1;
    m.bytes[0]=0xff;assert(core->probe(&h,&variant)!=0&&!m.live);
    free(m.bytes);puts("PASS: hand-encoded foreign image, namespace, allocation, read-only and corruption rejection");
}
static const char raw22[]="diskdef test\nseclen 512\ntracks 40\nsectrk 9\nblocksize 1024\nmaxdir 64\nskew 0\nboottrk 1\nos 2.2\nend\n";
static const char rawplus[]="diskdef test\nseclen 512\ntracks 40\nsectrk 9\nblocksize 1024\nmaxdir 64\nskew 0\nboottrk 1\nos 3\nend\n";
static void original_cpm22_records(void)
{
    Medium m=media(SMALL,512,raw22);IfsFsHostRuntimeV2 h=runtime(&m,0);
    OK(vol->format(&h,4,NULL,0));void *v=mount(&h);
    uint8_t expected[2176]={0};expected[0]='A';expected[2100]='Z';
    OK(core->create(v,"/03/NATIVE.BIN",1));OK(core->write(v,"/03/NATIVE.BIN",0,"A",1));
    payload(v,"/03/NATIVE.BIN",expected,128);
    OK(core->write(v,"/03/NATIVE.BIN",2100,"Z",1));
    payload(v,"/03/NATIVE.BIN",expected,sizeof expected);
    OK(core->unmount(v));v=mount(&h);payload(v,"/03/NATIVE.BIN",expected,sizeof expected);
    const uint8_t *d=m.bytes+4608;
    assert(d[0]==3 && d[13]==0 && d[15]==17 && d[16] && d[17] && d[18]);
    integrity(v);close_media(&m,v);
    puts("PASS: original CP/M 2.2 reserved S1, complete records, no sequential-read holes");
}
static void dates_and_credentials(void)
{
    for(unsigned variant=7;variant<=8;variant++){
        Medium m=media(SMALL,512,variant==7?raw22:rawplus);IfsFsHostRuntimeV2 h=runtime(&m,0);
        OK(vol->format(&h,variant,NULL,0));void *v=mount(&h);OK(core->create(v,"/03/DATED.BIN",1));
        OK(core->write(v,"/03/DATED.BIN",0,"abc",3));
        const int64_t time=INT64_C(1704067200)*1000000000;
        IfsFsMetadataV2 md={.structure_bytes=sizeof md,.mask=IFS_FS_METADATA_CREATED|IFS_FS_METADATA_MODIFIED,.created_ns=time,.modified_ns=time+60000000000LL};
        if(variant==7){md.mask|=IFS_FS_METADATA_ACCESSED;md.accessed_ns=time;}
        OK(meta->set(v,"/03/DATED.BIN",&md));md.structure_bytes=sizeof md;OK(meta->get(v,"/03/DATED.BIN",&md));
        const uint32_t expected_mask=IFS_FS_METADATA_MODE|IFS_FS_METADATA_ATTRIBUTES|
            IFS_FS_METADATA_CREATED|IFS_FS_METADATA_MODIFIED|(variant==7?IFS_FS_METADATA_ACCESSED:0u);
        assert(md.mask==expected_mask&&md.created_ns==time&&md.modified_ns==time+60000000000LL);
        /* Independent field masks: changing mtime must preserve creation,
         * access and attributes; changing mode must preserve other flags. */
        IfsFsMetadataV2 change={.structure_bytes=sizeof change,.mask=IFS_FS_METADATA_MODIFIED,
            .modified_ns=time+120000000000LL};
        OK(meta->set(v,"/03/DATED.BIN",&change));md.structure_bytes=sizeof md;
        OK(meta->get(v,"/03/DATED.BIN",&md));
        assert(md.mask==expected_mask&&md.created_ns==time&&md.modified_ns==time+120000000000LL);
        if(variant==7)assert(md.accessed_ns==time);
        change.mask=IFS_FS_METADATA_ATTRIBUTES;change.attributes=512u|1u;
        OK(meta->set(v,"/03/DATED.BIN",&change));
        change.mask=IFS_FS_METADATA_MODE;change.mode=0100444u;
        OK(meta->set(v,"/03/DATED.BIN",&change));md.structure_bytes=sizeof md;
        OK(meta->get(v,"/03/DATED.BIN",&md));
        assert(md.mode==0100444u&&md.attributes==(512u|256u|1u)&&md.created_ns==time);
        unsigned before=m.writes;
        assert(core->write(v,"/03/DATED.BIN",0,"X",1)==IFS_FS_ACCESS);
        change.mask=IFS_FS_METADATA_OWNER;change.owner=1;
        assert(meta->set(v,"/03/DATED.BIN",&change)==IFS_FS_UNSUPPORTED);
        if(variant==8){change.mask=IFS_FS_METADATA_ACCESSED;change.accessed_ns=0;
            assert(meta->set(v,"/03/DATED.BIN",&change)==IFS_FS_UNSUPPORTED);}
        assert(m.writes==before);
        change.mask=IFS_FS_METADATA_MODE;change.mode=0100666u;
        OK(meta->set(v,"/03/DATED.BIN",&change));md.structure_bytes=sizeof md;
        OK(meta->get(v,"/03/DATED.BIN",&md));assert(md.attributes==(512u|1u)&&md.mode==0100666u);
        if(variant==8){
            m.secret="ABACUS";uint8_t mode=0xe0;OK(meta->set_xattr(v,"/03/DATED.BIN","cpm.password",&mode,1,0));
            uint32_t bytes=0;mode=0;OK(meta->get_xattr(v,"/03/DATED.BIN","cpm.password",&mode,1,&bytes));assert(mode==0xe0&&bytes==1);
            m.secret="WRONG";char b[3];assert(core->read(v,"/03/DATED.BIN",0,b,3)==IFS_FS_ACCESS);
            m.secret="ABACUS";payload(v,"/03/DATED.BIN",(const uint8_t*)"abc",3);
            mode=0;OK(meta->set_xattr(v,"/03/DATED.BIN","cpm.password",&mode,1,0));
        }
        OK(core->rename(v,"/03/DATED.BIN","/04/MOVED.BIN"));OK(core->unmount(v));v=mount(&h);
        if(variant==7){uint8_t record[128]={0};memcpy(record,"abc",3);payload(v,"/04/MOVED.BIN",record,128);}else payload(v,"/04/MOVED.BIN",(const uint8_t*)"abc",3);md.structure_bytes=sizeof md;OK(meta->get(v,"/04/MOVED.BIN",&md));assert(md.created_ns==time);
        integrity(v);close_media(&m,v);
    }
    puts("PASS: native Plus and DateStamper time records, scoped password enforcement, rename/remount");
}
static void sparse_and_capacity(void)
{
    Medium m=media(LARGE,4096,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);OK(vol->format(&h,2,"QUALIFY",0));void *v=mount(&h);
    uint8_t expected[52003]={0};pattern(expected,317,77);pattern(expected+51000,1003,19);
    OK(core->create(v,"/02/SPARSE.BIN",1));OK(core->write(v,"/02/SPARSE.BIN",0,expected,317));
    OK(core->create(v,"/03/OTHER.BIN",1));OK(core->write(v,"/03/OTHER.BIN",0,expected,317));
    OK(core->write(v,"/02/SPARSE.BIN",51000,expected+51000,1003));payload(v,"/02/SPARSE.BIN",expected,sizeof expected);
    IfsFsExtentV2 ex[16];uint32_t n=0;OK(defrag->map(v,"/02/SPARSE.BIN",0,ex,16,&n));unsigned holes=0;uint64_t off=0;
    for(unsigned i=0;i<n;i++){assert(ex[i].logical_offset==off);off+=ex[i].length;holes+=!!(ex[i].flags&IFS_FS_EXTENT_HOLE);}
    assert(!holes&&off==sizeof expected); /* original BDOS can read every record sequentially */
    void *plan=NULL;uint64_t moved=0;OK(defrag->plan(v,"/",0,&plan));OK(defrag->execute(v,plan,&moved));OK(defrag->verify(v,plan));defrag->release_plan(v,plan);
    payload(v,"/02/SPARSE.BIN",expected,sizeof expected);
    char label[20];OK(vol->label(v,label,sizeof label,&n));assert(!strcmp(label,"QUALIFY"));
    OK(vol->set_label(v,"REVISED"));OK(vol->sync(v));OK(core->unmount(v));v=mount(&h);
    OK(vol->label(v,label,sizeof label,&n));assert(!strcmp(label,"REVISED"));integrity(v);close_media(&m,v);
    m=media(SMALL,512,NULL);h=runtime(&m,0);OK(vol->format(&h,1,NULL,0));v=mount(&h);
    for(unsigned i=0;i<64;i++){char p[24];snprintf(p,sizeof p,"/00/N%03u",i);OK(core->create(v,p,1));}
    assert(core->create(v,"/00/OVER",1)==IFS_FS_NO_SPACE);
    OK(core->remove(v,"/00/N003"));OK(core->create(v,"/00/REUSE",1));raw_oracle(&m,v);close_media(&m,v);
    puts("PASS: wide allocation pointers, zero-filled native gap allocation and whole-volume defrag, labels and directory exhaustion");
}
static void faults(void)
{
    Medium m=media(SMALL,512,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);OK(vol->format(&h,1,NULL,0));void *v=mount(&h);
    uint8_t before[2400],after[2400],patch[800];pattern(before,sizeof before,71);memcpy(after,before,sizeof before);pattern(patch,sizeof patch,99);memcpy(after+700,patch,sizeof patch);
    OK(core->create(v,"/00/FAULT.BIN",1));OK(core->write(v,"/00/FAULT.BIN",0,before,sizeof before));OK(core->unmount(v));
    uint8_t *snapshot=malloc(m.size);assert(snapshot);memcpy(snapshot,m.bytes,m.size);
    v=mount(&h);m.events=0;OK(core->write(v,"/00/FAULT.BIN",700,patch,sizeof patch));unsigned events=m.events;
    payload(v,"/00/FAULT.BIN",after,sizeof after);OK(core->unmount(v));
    for(unsigned fault=1;fault<=events;fault++){
        memcpy(m.bytes,snapshot,m.size);v=mount(&h);m.events=0;m.fail=fault;
        assert(core->write(v,"/00/FAULT.BIN",700,patch,sizeof patch)!=0);m.fail=0;
        uint64_t repaired=0;OK(vol->repair(v,0,&repaired));payload(v,"/00/FAULT.BIN",before,sizeof before);
        raw_oracle(&m,v);OK(core->unmount(v));assert(!m.live);
    }
    free(snapshot);free(m.bytes);printf("PASS: %u individual mutation write/flush failures, mounted-session rollback\n",events);
}

/* Exercise the full disk, where the provider cannot use copy-on-write.
 * Inject each write/flush failure into the same mounted-session transaction
 * and independently check every byte of the old file after explicit repair. */
static void full_disk(void)
{
    Medium m=media(SMALL,512,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);
    OK(vol->format(&h,1,NULL,0));void *v=mount(&h);
    IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};OK(vol->query(v,&info));
    unsigned n=(unsigned)info.free_bytes;uint8_t *before=malloc(n),*after=malloc(n),*snapshot=malloc(m.size);
    assert(before&&after&&snapshot);pattern(before,n,201);memcpy(after,before,n);
    uint8_t patch[511];pattern(patch,sizeof patch,99);memcpy(after+1333,patch,sizeof patch);
    OK(core->create(v,"/00/FULL.BIN",1));OK(core->write(v,"/00/FULL.BIN",0,before,n));
    OK(vol->query(v,&info));assert(!info.free_bytes);
    OK(core->create(v,"/00/EMPTY.BIN",1));
    assert(core->write(v,"/00/EMPTY.BIN",0,"X",1)==IFS_FS_NO_SPACE);
    OK(core->unmount(v));memcpy(snapshot,m.bytes,m.size);v=mount(&h);
    m.events=0;OK(core->write(v,"/00/FULL.BIN",1333,patch,sizeof patch));unsigned events=m.events;
    payload(v,"/00/FULL.BIN",after,n);OK(core->unmount(v));
    for(unsigned k=1;k<=events;k++){
        memcpy(m.bytes,snapshot,m.size);v=mount(&h);m.events=0;m.fail=k;
        assert(core->write(v,"/00/FULL.BIN",1333,patch,sizeof patch)!=0);m.fail=0;
        uint64_t repaired=0;OK(vol->repair(v,0,&repaired));payload(v,"/00/FULL.BIN",before,n);
        raw_oracle(&m,v);OK(core->unmount(v));assert(!m.live);
    }
    free(before);free(after);free(snapshot);free(m.bytes);
    printf("PASS: full disk, allocation exhaustion and %u individual in-place rollback faults\n",events);
}
static void geometry_resources(void)
{
    Medium m=media(SMALL,512,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);OK(vol->format(&h,1,NULL,0));
    m.peak=0;m.reads=0;void *v=mount(&h);unsigned mount_peak=m.peak,mount_reads=m.reads;
    uint8_t b[4000];pattern(b,sizeof b,21);OK(core->create(v,"/02/LINEAR.BIN",1));OK(core->write(v,"/02/LINEAR.BIN",0,b,sizeof b));
    m.reads=0;payload(v,"/02/LINEAR.BIN",b,sizeof b);unsigned reads=m.reads;
    printf("METRIC: PCW180 mount largest allocation %u bytes; mount reads %u; 4000-byte file read %u host reads\n",mount_peak,mount_reads,reads);
    close_media(&m,v);
    const char skew[]="diskdef independent\nseclen 128\ntracks 80\nsectrk 26\nblocksize 1024\nmaxdir 64\nskew 6\nboottrk 2\noffset 4096\nos 2.2\nend\n";
    /* Exact region ends at 270336, inside a larger 4096-aligned carrier.
     * Sentinels protect unrelated regions before and after the filesystem. */
    m=media(278528,4096,skew);memset(m.bytes,0xa6,m.size);h=runtime(&m,0);
    OK(vol->format(&h,4,NULL,0));v=mount(&h);
    uint8_t aligned[4096]={0};memcpy(aligned,b,sizeof b);
    OK(core->create(v,"/31/SKEW.BIN",1));OK(core->write(v,"/31/SKEW.BIN",0,aligned,sizeof aligned));
    OK(core->unmount(v));v=mount(&h);payload(v,"/31/SKEW.BIN",aligned,sizeof aligned);integrity(v);
    for(unsigned i=0;i<4096+2*26*128;i++)assert(m.bytes[i]==0xa6);
    for(unsigned i=4096+80*26*128;i<m.size;i++)assert(m.bytes[i]==0xa6);
    close_media(&m,v);
    /* 8192-entry directory exercises the original upper bound, including
     * allocation alignment and date records at the far end of the table. */
    const char large[]="diskdef independent\nseclen 512\ntracks 256\nsectrk 32\nblocksize 4096\nmaxdir 8192\nskew 0\nboottrk 1\nos 3\nend\n";
    m=media(4194304,4096,large);h=runtime(&m,0);OK(vol->format(&h,8,NULL,0));v=mount(&h);
    OK(core->create(v,"/15/LARGE.BIN",1));OK(core->write(v,"/15/LARGE.BIN",0,b,sizeof b));integrity(v);
    OK(core->unmount(v));v=mount(&h);payload(v,"/15/LARGE.BIN",b,sizeof b);close_media(&m,v);
    puts("PASS: skewed raw region with 4096-byte host sectors, carrier sentinels and 8192-slot geometry");
}


/* A raw linear fixture places the first block well away from the first
 * available block. The successor should be selected rather than block 2.
 * A blocked successor exercises the equally close predecessor. */
static void locality_and_diagnostics(void)
{
    for(unsigned obstruct=0;obstruct<2;obstruct++){
        Medium m=media(SMALL,512,NULL);manual_image(&m);
        uint8_t *d=m.bytes+4608;d[13]=0;d[15]=8;d[16]=120;
        uint8_t expected[2048];pattern(expected,sizeof expected,718);
        memcpy(m.bytes+4608+120*1024,expected,1024);
        if(obstruct){memset(d+32,0,32);d[32]=2;memcpy(d+33,"BLOCK   DAT",11);d[47]=8;d[48]=121;}
        IfsFsHostRuntimeV2 h=runtime(&m,0);h.capabilities|=IFS_FS_HOST_LOG;h.log=diagnostic;
        void *v=mount(&h);m.writes=0;
        OK(core->write(v,"/05/EXTERN.BIN",1024,expected+1024,1024));
        assert(d[17]==(obstruct?119:121));payload(v,"/05/EXTERN.BIN",expected,sizeof expected);
        raw_oracle(&m,v);integrity(v);
        /* Conflicting ownership on actual medium, not only in RAM. */
        uint8_t saved=d[17];d[17]=d[16];uint64_t errors=0;
        assert(vol->check(v,0,&errors)==IFS_FS_CORRUPT&&errors==1);
        assert(m.logged&&strstr(m.diagnostic,"slot 0")&&strstr(m.diagnostic,"duplicate allocation block 120"));
        d[17]=saved;integrity(v);
        /* A valid external change is not the same as a valid mounted cache. */
        d[9]^=0x80;assert(vol->check(v,0,&errors)==IFS_FS_CORRUPT&&errors==1);
        assert(strstr(m.diagnostic,"mounted state differs"));d[9]^=0x80;
        close_media(&m,v);
    }
    puts("PASS: contiguous successor, nearby predecessor, exact corruption coordinates and cache/media divergence");
}
/* Native 8192-slot fixture: raw names are generated independently of the
 * provider's hashes. Probe every name, reuse a slot, and check that changing
 * one record publishes only its sector, rather than the 256 KiB directory. */
static void directory_intelligence(void)
{
    const char def[]="diskdef independent\nseclen 512\ntracks 256\nsectrk 32\nblocksize 4096\nmaxdir 8192\nskew 0\nboottrk 1\nos 3\nend\n";
    Medium m=media(4194304,512,def);IfsFsHostRuntimeV2 h=runtime(&m,0);
    OK(vol->format(&h,4,NULL,0));
    const unsigned base=16384,slots=8192;
    for(unsigned i=0;i<slots-1;i++){
        uint8_t *d=m.bytes+base+i*32u;char name[12];
        snprintf(name,sizeof name,"F%07u",i);memset(d,0,32);d[0]=(uint8_t)(i%16u);
        memcpy(d+1,name,8);memset(d+9,' ',3);
    }
    void *v=mount(&h);
    for(unsigned i=0;i<slots-1;i++){
        char p[24];snprintf(p,sizeof p,"/%02u/F%07u",i%16u,i);assert(!length(v,p));
    }
    OK(core->create(v,"/00/LAST.DAT",1));
    assert(core->create(v,"/00/EXCESS",1)==IFS_FS_NO_SPACE);
    uint8_t data[4096],changed[4096];pattern(data,sizeof data,619);pattern(changed,sizeof changed,718);
    OK(core->write(v,"/00/LAST.DAT",0,data,sizeof data));
    unsigned previous=m.bytes[base+(slots-1)*32u+16]+256u*m.bytes[base+(slots-1)*32u+17];
    assert(previous>=64);
    m.reads=m.writes=0;
    OK(core->write(v,"/00/LAST.DAT",0,changed,sizeof changed));
    unsigned reads=m.reads,writes=m.writes;
    unsigned target=m.bytes[base+(slots-1)*32u+16]+256u*m.bytes[base+(slots-1)*32u+17];
    assert(target!=previous&&target>=64);
    assert(!memcmp(m.bytes+base+target*4096u,changed,sizeof changed));
    /* One full allocation block plus one directory sector, not 512
     * directory sectors; Common can group the eight data sectors. */
    assert(writes<=3&&reads<=4);
    payload(v,"/00/LAST.DAT",changed,sizeof changed);integrity(v);
    OK(core->remove(v,"/07/F0000007"));
    OK(core->rename(v,"/00/LAST.DAT","/07/RENAMED.DAT"));
    OK(core->create(v,"/07/F0000007",1));assert(!length(v,"/07/F0000007"));
    OK(core->unmount(v));v=mount(&h);payload(v,"/07/RENAMED.DAT",changed,sizeof changed);integrity(v);
    close_media(&m,v);
    printf("PASS: 8191 indexed filenames, directory exhaustion/reuse and rename; stable-extent overwrite %u reads / %u writes\n",reads,writes);
}


/* A host that falsely reports a successful write/flush must not advance
 * the verified mounted index. Corrupt the newly published directory after
 * its barrier, then require the original payload and directory on repair. */
/* Snapshot the second durable barrier of a move between native directory
 * sectors. Restart with no plan or rollback memory. A single bad staged
 * byte, constant fill or multiple complete candidates prohibit publication. */
static void restart_extent_move(void)
{
    Medium m=media(SMALL,512,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);
    OK(vol->format(&h,1,NULL,0));void *v=mount(&h);
    const char *name="/00/RESUME.BIN";
    uint8_t data[24576];pattern(data,sizeof(data),12);
    OK(core->create(v,name,1));OK(core->write(v,name,0,data,16384));
    for(unsigned i=1;i<=15;i++){
        char pathbuf[24];snprintf(pathbuf,sizeof(pathbuf),"/00/B%u",i);
        OK(core->create(v,pathbuf,1));
        if(i==1)OK(core->write(v,pathbuf,0,data,2048));
    }
    OK(core->write(v,name,16384,data+16384,8192));
    void *plan=NULL;uint64_t moved=0,fixed=0;
    OK(defrag->plan(v,name,10,&plan));
    uint8_t *checkpoint=malloc(SMALL);assert(checkpoint);m.snapshot=checkpoint;m.barrier=2;
    OK(defrag->execute(v,plan,&moved));assert(moved==sizeof(data)&&!m.barrier);
    OK(defrag->verify(v,plan));defrag->release_plan(v,plan);OK(core->unmount(v));
    m.snapshot=NULL;memcpy(m.bytes,checkpoint,SMALL);
    unsigned head=m.bytes[4608+16],tail=m.bytes[4608+512+16];
    assert(tail!=head+16&&head>1&&head+24<=175);
    unsigned dest=4608+(head+16)*1024;
    assert(!memcmp(m.bytes+dest,data+16384,8192));
    m.bytes[dest]^=0x55;v=mount(&h);unsigned writes=m.writes;
    OK(defrag->recover(v,0,&fixed));assert(!fixed&&m.writes==writes);
    payload(v,name,data,sizeof(data));OK(core->unmount(v));
    memcpy(m.bytes,checkpoint,SMALL);
    memset(m.bytes+dest,0,8192);memset(m.bytes+4608+tail*1024,0,8192);
    v=mount(&h);OK(defrag->recover(v,0,&fixed));assert(!fixed&&m.writes==writes);
    OK(core->unmount(v));memcpy(m.bytes,checkpoint,SMALL);
    /* A second independent continuation also matches. Recovery may not
     * guess which of the two moves was interrupted. */
    assert(head+24<100);
    unsigned char *extra=m.bytes+4608+32*32;
    memcpy(extra,checkpoint+4608,32);memcpy(extra+512,checkpoint+4608+512,32);
    memcpy(extra+1,"SECOND  BIN",11);memcpy(extra+513,"SECOND  BIN",11);
    for(unsigned i=0;i<16;i++)extra[16+i]=(unsigned char)(100+i);
    for(unsigned i=0;i<8;i++)extra[528+i]=(unsigned char)(124+i);
    memcpy(m.bytes+4608+100*1024,data,sizeof(data));
    memcpy(m.bytes+4608+124*1024,data+16384,8192);
    v=mount(&h);assert(defrag->recover(v,0,&fixed)==IFS_FS_BUSY&&!fixed&&m.writes==writes);
    OK(core->unmount(v));memcpy(m.bytes,checkpoint,SMALL);
    v=mount(&h);OK(vol->repair(v,0,&fixed));assert(!fixed&&m.writes==writes);
    OK(defrag->recover(v,0,&fixed));assert(fixed==1&&m.writes==writes+1);
    assert(m.bytes[4608+512+16]==head+16);
    OK(defrag->recover(v,0,&fixed));assert(!fixed&&m.writes==writes+1);
    OK(core->unmount(v));v=mount(&h);payload(v,name,data,sizeof(data));integrity(v);
    close_media(&m,v);free(checkpoint);
    puts("PASS: native CP/M split extent recovery, staged byte and fill refusal, idempotence");
}
static void publication_verification(void)
{
    Medium m=media(SMALL,512,NULL);IfsFsHostRuntimeV2 h=runtime(&m,0);
    OK(vol->format(&h,1,NULL,0));void *v=mount(&h);
    uint8_t old[1024],next[1024];pattern(old,sizeof old,531);pattern(next,sizeof next,932);
    OK(core->create(v,"/00/VERIFY.BIN",1));OK(core->write(v,"/00/VERIFY.BIN",0,old,sizeof old));
    OK(core->unmount(v));uint8_t saved[2048];memcpy(saved,m.bytes+4608,sizeof saved);
    v=mount(&h);m.events=0;
    /* data write, data flush, directory write, directory flush */
    m.damage_after_flush=4;
    assert(core->write(v,"/00/VERIFY.BIN",0,next,sizeof next)!=IFS_FS_OK);
    assert(m.events==4);m.damage_after_flush=0;
    char name[32];IfsFsEntryV2 e={.structure_bytes=sizeof e,.name=name,.name_capacity=sizeof name};
    assert(core->stat(v,"/00/VERIFY.BIN",&e)==IFS_FS_BUSY);
    uint64_t repaired=0;OK(vol->repair(v,0,&repaired));assert(repaired==1);
    assert(!memcmp(saved,m.bytes+4608,sizeof saved));payload(v,"/00/VERIFY.BIN",old,sizeof old);
    raw_oracle(&m,v);integrity(v);close_media(&m,v);
    puts("PASS: post-barrier metadata damage detected, stale mount blocked, exact rollback verified");
}

static char *slurp(const char *p,unsigned *n)
{
    FILE *f=fopen(p,"rb");assert(f&&!fseek(f,0,SEEK_END));long bytes=ftell(f);assert(bytes>=0&&bytes<100000000);rewind(f);
    char *b=calloc(1,(size_t)bytes+1);assert(b&&fread(b,1,(size_t)bytes,f)==(size_t)bytes&&!fclose(f));*n=(unsigned)bytes;return b;
}
static void save(const char *p,const void *b,unsigned n)
{FILE *f=fopen(p,"wb");assert(f&&fwrite(b,1,n,f)==n&&!fclose(f));}
/* Generic media CLI used only by the independent exchange script. */
static void exchange(int argc,char **argv)
{
    assert(argc>=7);unsigned size=(unsigned)strtoul(argv[4],NULL,10),n=0;
    char *definition=strcmp(argv[5],"-")?slurp(argv[5],&n):NULL;
    Medium m=media(size,512,definition);const char *cmd=argv[3],*image=argv[6];
    int formatting=!strcmp(cmd,"format"),put=!strcmp(cmd,"put");
    if(!formatting){char *data=slurp(image,&n);assert(n==size);memcpy(m.bytes,data,n);free(data);}
    IfsFsHostRuntimeV2 h=runtime(&m,!formatting&&!put);
    if(formatting){assert(argc==8);OK(vol->format(&h,(uint32_t)strtoul(argv[7],NULL,10),NULL,0));}
    else {
        void *v=mount(&h);
        if(put){assert(argc==9);char *data=slurp(argv[8],&n);
            int rc=core->create(v,argv[7],1);assert(!rc||rc==IFS_FS_EXISTS);
            OK(core->truncate(v,argv[7],0));OK(core->write(v,argv[7],0,data,n));free(data);
        }else if(!strcmp(cmd,"get")){assert(argc==9);n=(unsigned)length(v,argv[7]);char *data=malloc(n?n:1);assert(data);OK(core->read(v,argv[7],0,data,n));save(argv[8],data,n);free(data);}
        else assert(!strcmp(cmd,"check"));
        integrity(v);OK(core->unmount(v));
    }
    if(formatting||put)save(image,m.bytes,size);
    assert(!m.live);free(m.bytes);free(definition);
}
typedef struct {unsigned steps,sector;uint32_t seed;} Worker;
static void *worker(void *p){Worker *w=p;model_run(w->steps,w->seed,w->sector);return NULL;}
static void check_choices(const IfsFsModuleApiV2 *api)
{
    const IfsFsFormatChoicesOpsV2 *ops=ifs_fs_format_choices_v2(api);
    assert(ops);
    IfsFsFormatChoiceV2 choice={0};
    assert(ops->get_choice(0,NULL)==IFS_FS_INVALID);
    assert(ops->get_choice(0,&choice)==IFS_FS_INVALID);
    choice.structure_bytes=sizeof choice;
    const unsigned ids[]={1,2,5,6};
    for(unsigned i=0;i<4;i++){
        OK(ops->get_choice(i,&choice));
        const IfsFsFormatProfileV2 *p=&choice.profile;
        const unsigned size=(i%2)?LARGE:SMALL,base=(i%2)?9216:4608;
        assert(ifs_fs_format_choice_v2_valid(&choice)&&p->format_variant==ids[i]);
        assert(p->probe_variant==i%2+1&&p->probe_variant==choice.alternate_probe_variant);
        assert(p->minimum_bytes==size&&p->maximum_bytes==size&&p->recommended_bytes==size);
        assert(p->exact_block_bytes==((i%2)?2048u:1024u));
        for(unsigned sector=512;sector<=4096;sector*=8){
            Medium m=media(size,sector,NULL);
            IfsFsHostRuntimeV2 h=runtime(&m,0);
            OK(vol->format(&h,p->format_variant,"QA",0));
            assert(m.bytes[base]==0x20&&m.bytes[base+12]==(i>=2?17:1));
            assert(m.bytes[base+3*32]==(i>=2?0x21:0xe5));
            uint32_t id=0;OK(core->probe(&h,&id));assert(id==p->probe_variant);
            void *v=mount(&h);OK(core->create(v,"/03/TEST.BIN",IFS_FS_ENTRY_FILE));
            OK(core->write(v,"/03/TEST.BIN",0,"PCW",3));
            close_media(&m,v);
        }
    }
    assert(ops->get_choice(4,&choice)==IFS_FS_END);
    assert(ops->get_choice(UINT32_MAX,&choice)==IFS_FS_END);
}
int main(int argc,char **argv)
{
    setvbuf(stdout,NULL,_IONBF,0);assert(argc>=2);
    void *lib=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);if(!lib){fprintf(stderr,"%s\n",dlerror());return 1;}
    IfsFsModuleApiEntryV2 get=(IfsFsModuleApiEntryV2)dlsym(lib,IFS_FS_COMMON_EXPORT_V2);assert(get);
    const IfsFsModuleApiV2 *api=get();assert(ifs_fs_api_v2_valid(api,"cpm"));
    core=(const void*)ifs_fs_group_v2(api,IFS_FS_GROUP_CORE);vol=(const void*)ifs_fs_group_v2(api,IFS_FS_GROUP_VOLUME);
    meta=(const void*)ifs_fs_group_v2(api,IFS_FS_GROUP_METADATA);alloc=(const void*)ifs_fs_group_v2(api,IFS_FS_GROUP_ALLOCATION);
    defrag=(const void*)ifs_fs_group_v2(api,IFS_FS_GROUP_DEFRAG);assert(core&&vol&&meta&&alloc&&defrag);
    hosted=!!(api->runtime_profiles&IFS_FS_PROFILE_HOSTED);assert(!!core->write==hosted&&!!vol->format==hosted);
    if(argc>2&&!strcmp(argv[2],"--image"))exchange(argc,argv);
    else if(argc==3&&!strcmp(argv[2],"--stress")){
        assert(hosted);for(unsigned i=0;i<4;i++)model_run(50000,0x8392ab17u+i*7919u,i%2?4096:512);
        puts("PASS: 200000 independent model operations");
    }else if(argc==3&&!strcmp(argv[2],"--intelligence")){
        assert(hosted);locality_and_diagnostics();directory_intelligence();publication_verification();
    }else if(argc==3&&!strcmp(argv[2],"--metrics")){
        assert(hosted);geometry_resources();
    }else if(argc==3&&!strcmp(argv[2],"--concurrent")){
        assert(hosted);pthread_t threads[8];Worker w[8];
        for(unsigned i=0;i<8;i++){w[i]=(Worker){2000,i%2?4096:512,0x993a21u+i*31};assert(!pthread_create(&threads[i],NULL,worker,&w[i]));}
        for(unsigned i=0;i<8;i++)assert(!pthread_join(threads[i],NULL));
        puts("PASS: eight concurrent independent mounts, 16000 operations");
    }else{
        assert(argc==2);reader();if(hosted){check_choices(api);model_run(1000,1234567,512);model_run(1000,0x221193u,4096);original_cpm22_records();dates_and_credentials();sparse_and_capacity();restart_extent_move();faults();full_disk();geometry_resources();locality_and_diagnostics();directory_intelligence();publication_verification();}
        puts("PASS: independent native CP/M qualification");
    }
    assert(!dlclose(lib));return 0;
}
