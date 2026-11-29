/* SPDX-License-Identifier: GPL-3.0-or-later
 * Native CP/M Plus reader for the explicitly identified Amstrad/JCE
 * PCW180 linear disk profile. Format reference: retained cpmtools
 * amsReadSuper and cpmdir.h, e534e20c15973a9559e981efb498a102020e5db7.
 * No guessed raw CP/M geometry, OS filesystem, library or process proxy.
 */
#include <infiltratr/filesystem_module_v2.h>
#define IMAGE_BYTES 184320u
#define BASE 4608u
#define BLOCK 1024u
#define BLOCKS 175u
#define DIRECTORY_BLOCKS 2u
#define SLOTS 64u
#define EXTENTS 11u
#define EXTENT_BYTES 16384u
#define PROFILE 1u

typedef struct {
    uint8_t user, slots[EXTENTS]; /* directory slot + 1; zero is absent */
    uint32_t size;
    char name[13];
} File;
typedef struct {
    const IfsFsHostRuntimeV2 *host;
    uint8_t dir[SLOTS*32u], allocated[BLOCKS];
    File files[SLOTS];
    uint32_t count, used;
    unsigned stale, special, label_slot;
    uint64_t generation;
    void *plan;
} Volume;
static void zero(void *p,size_t n){uint8_t *b=p;while(n--)*b++=0;}
static int equal(const uint8_t *p,const uint8_t *q,uint32_t n)
{while(n--)if(*p++!=*q++)return 0;return 1;}
static int same(const char *a,const char *b)
{while(*a&&*a==*b){a++;b++;}return *a==*b;}
static char upper(char c){return c>='a'&&c<='z'?(char)(c-'a'+'A'):c;}
static int valid_char(unsigned c)
{
    /* A bounded ASCII namespace. Reject rather than alias unqualified
     * control characters, path separators and CP/M wildcard syntax. */
    return c>=33u&&c<=126u&&c!='<'&&c!='>'&&c!='.'&&c!=','&&c!=';'&&
        c!=':'&&c!='='&&c!='?'&&c!='*'&&c!='['&&c!=']'&&c!='/'&&c!='\\';
}
static int native_name(const uint8_t *d,char *name)
{
    unsigned n=0;
    for(unsigned field=0;field<2;field++){
        unsigned width=field?3u:8u,start=field?9u:1u,used=width;
        while(used&&(d[start+used-1u]&127u)==' ')used--;
        if(!field&&!used)return IFS_FS_CORRUPT;
        if(field&&used)name[n++]='.';
        for(unsigned i=0;i<used;i++){
            unsigned c=d[start+i]&127u;
            if(!valid_char(c))return IFS_FS_UNSUPPORTED;
            name[n++]=upper((char)c);
        }
    }
    name[n]=0;return IFS_FS_OK;
}
static int geometry(const IfsFsHostRuntimeV2 *h)
{
    uint8_t b[512];
    static const uint8_t spec[8]={0,0,40,9,2,1,3,2};
    if(!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    if(h->volume_bytes!=IMAGE_BYTES)return IFS_FS_NOT_FOUND;
    int rc=ifs_fs_host_read_bytes_v2(h,0,b,sizeof(b));if(rc)return rc;
    /* CP/M has no universal signature. Require the documented JCE
     * CP/M/DSK extension, which explicitly identifies the boot spec at
     * byte 128. A plausible unmarked raw directory is not sufficient. */
    /* A standard Amstrad boot spec is also self-identifying within
     * this exact profile. The JCE extension is not mandatory. */
    if(equal(b,spec,sizeof(spec)))return IFS_FS_OK;
    if((b[0]!=0xe9u&&b[0]!=0xebu)||
       !equal(b+0x2b,(const uint8_t*)"CP/M",4)||
       !equal(b+0x33,(const uint8_t*)"DSK",3)||
       !equal(b+0x7c,(const uint8_t*)"CP/M",4))return IFS_FS_NOT_FOUND;
    return equal(b+128,spec,sizeof(spec))?IFS_FS_OK:IFS_FS_UNSUPPORTED;
}
static uint32_t record_size(const uint8_t *d)
{
    /* CP/M Plus uses RC records and an optional exact last-record byte
     * count. LRC zero denotes a complete final 128-byte record. */
    return d[15]?((uint32_t)d[15]-1u)*128u+(d[13]?d[13]:128u):0u;
}
static int decode(Volume *v)
{
    int rc=ifs_fs_host_read_bytes_v2(v->host,BASE,v->dir,sizeof(v->dir));
    if(rc)return rc;
    zero(v->allocated,sizeof(v->allocated));zero(v->files,sizeof(v->files));
    v->count=0;v->special=0;v->label_slot=0;
    v->allocated[0]=v->allocated[1]=1;v->used=DIRECTORY_BLOCKS;
    for(unsigned slot=0;slot<SLOTS;slot++){
        const uint8_t *d=v->dir+slot*32u;
        if(d[0]==0xe5u)continue;
        if(d[0]==0x20u){
            if(v->label_slot)return IFS_FS_CORRUPT;
            v->label_slot=slot+1u;
            /* Password-protected labels cannot be mutated safely. */
            if(d[12]&0x80u)v->special=1;
            continue;
        }
        if(d[0]==0x21u){v->special=1;continue;}
        /* Password records and high user IDs have different semantics;
         * refusing the volume avoids exposing password-protected files. */
        if(d[0]>15u)return IFS_FS_UNSUPPORTED;
        if((d[12]&0xe0u)||(d[14]&0xc0u)||d[15]>128u||d[13]>127u||
           (!d[15]&&d[13]))return IFS_FS_CORRUPT;
        unsigned ext=(d[12]&31u)|((d[14]&63u)<<5);
        if(ext>=EXTENTS)return IFS_FS_CORRUPT;
        char name[13];rc=native_name(d,name);if(rc)return rc;
        unsigned f;
        for(f=0;f<v->count;f++)if(v->files[f].user==d[0]&&same(v->files[f].name,name))break;
        if(f==v->count){
            if(v->count==SLOTS)return IFS_FS_CORRUPT;
            v->count++;v->files[f].user=d[0];
            unsigned i=0;do{v->files[f].name[i]=name[i];}while(name[i++]);
        }
        File *file=&v->files[f];
        if(file->slots[ext])return IFS_FS_CORRUPT;
        file->slots[ext]=(uint8_t)(slot+1u);
        uint32_t bytes=record_size(d),needed=(bytes+BLOCK-1u)/BLOCK;
        for(unsigned k=0;k<16u;k++){
            unsigned block=d[16+k];
            if(!block)continue;
            if(k>=needed)return IFS_FS_UNSUPPORTED;
            if(block<DIRECTORY_BLOCKS||block>=BLOCKS||v->allocated[block])return IFS_FS_CORRUPT;
            v->allocated[block]=1;v->used++;
        }
        uint32_t end=ext*EXTENT_BYTES+bytes;
        if(end>file->size)file->size=end;
    }
    /* Missing physical extents and allocation pointers represent zero
     * records in CP/M random-record files, not allocated disk blocks. */
    for(unsigned f=0;f<v->count;f++)if(v->files[f].user==0&&same(v->files[f].name,"!!!TIME&.DAT"))v->special=1;
    return IFS_FS_OK;
}
static int load(const IfsFsHostRuntimeV2 *h,Volume **out)
{
    *out=NULL;
    int rc=geometry(h);if(rc)return rc;
    Volume *v=h->allocate(h->context,sizeof(*v));if(!v)return IFS_FS_NO_MEMORY;
    zero(v,sizeof(*v));v->host=h;
    rc=decode(v);
    if(rc){h->release(h->context,v);return rc;}
    *out=v;return IFS_FS_OK;
}
static int probe(const IfsFsHostRuntimeV2 *h,uint32_t *variant)
{
    if(!variant)return IFS_FS_INVALID;
    *variant=0;Volume *v;int rc=load(h,&v);
    if(!rc){h->release(h->context,v);*variant=PROFILE;}
    return rc;
}
static int query_volume(void *volume,IfsFsVolumeInfoV2 *info)
{
    Volume *v=volume;if(!v||!info||info->structure_bytes<sizeof(*info))return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    info->variant=PROFILE;info->max_name_bytes=12;info->block_bytes=BLOCK;
    info->total_bytes=IMAGE_BYTES;info->free_bytes=(BLOCKS-v->used)*BLOCK;
    return IFS_FS_OK;
}
static int mount_volume(const IfsFsHostRuntimeV2 *h,void **out,IfsFsVolumeInfoV2 *info)
{
    if(!out||!info||info->structure_bytes<sizeof(*info)||!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    *out=NULL;
    if(!(h->capabilities&IFS_FS_HOST_EXCLUSIVE))return IFS_FS_ACCESS;
#ifdef IFS_FREESTANDING
    if(!(h->capabilities&IFS_FS_HOST_READ_ONLY))return IFS_FS_ACCESS;
#endif
    Volume *v;int rc=load(h,&v);if(rc)return rc;
    *out=v;return query_volume(v,info);
}
static int unmount_volume(void *volume)
{
    Volume *v=volume;if(!v)return IFS_FS_INVALID;
    if(v->plan)return IFS_FS_BUSY;
    v->host->release(v->host->context,v);return IFS_FS_OK;
}
static int resolve(Volume *v,const char *path,unsigned *user,File **file)
{
    *file=NULL;*user=16;
    if(!v||!path||path[0]!='/')return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    if(!path[1])return IFS_FS_OK;
    if(!path[2]||path[1]<'0'||path[1]>'1'||path[2]<'0'||path[2]>'9')return IFS_FS_NOT_FOUND;
    *user=(unsigned)(path[1]-'0')*10u+(unsigned)(path[2]-'0');
    if(*user>=16u)return IFS_FS_NOT_FOUND;
    if(!path[3])return IFS_FS_OK;
    if(path[3]!='/')return IFS_FS_NOT_FOUND;
    char name[13];unsigned n=0;
    for(const char *p=path+4;*p;p++){
        if(n>=12u||*p=='/')return IFS_FS_INVALID;
        name[n++]=upper(*p);
    }
    if(!n)return IFS_FS_INVALID;
    name[n]=0;
    for(unsigned i=0;i<v->count;i++)
        if(v->files[i].user==*user&&same(v->files[i].name,name)){*file=&v->files[i];return IFS_FS_OK;}
    return IFS_FS_NOT_FOUND;
}
static int entry(IfsFsEntryV2 *e,const char *name,uint32_t type,uint64_t size)
{
    if(!e||e->structure_bytes<sizeof(*e)||!e->name)return IFS_FS_INVALID;
    unsigned n=0;while(name[n])n++;
    if(n>=e->name_capacity)return IFS_FS_INVALID;
    for(unsigned i=0;i<=n;i++)e->name[i]=name[i];
    e->name_bytes=n;e->type=type;e->size_bytes=size;e->attributes=0;return IFS_FS_OK;
}
static void area(unsigned user,char name[3]){name[0]=(char)('0'+user/10);name[1]=(char)('0'+user%10);name[2]=0;}
static int stat_path(void *volume,const char *path,IfsFsEntryV2 *e)
{
    unsigned user;File *f;int rc=resolve(volume,path,&user,&f);if(rc)return rc;
    if(f)return entry(e,f->name,IFS_FS_ENTRY_FILE,f->size);
    if(user==16u)return entry(e,"/",IFS_FS_ENTRY_DIRECTORY,0);
    char name[3];area(user,name);return entry(e,name,IFS_FS_ENTRY_DIRECTORY,0);
}
static int list_path(void *volume,const char *path,uint32_t index,IfsFsEntryV2 *e)
{
    Volume *v=volume;unsigned user;File *f;int rc=resolve(v,path,&user,&f);if(rc)return rc;
    if(f)return IFS_FS_INVALID;
    /* The 16 logical user areas are an interface namespace, not on-disk
     * hierarchical directories or invented file records. */
    if(user==16u){
        if(index>=16u)return IFS_FS_END;
        char name[3];area(index,name);return entry(e,name,IFS_FS_ENTRY_DIRECTORY,0);
    }
    for(unsigned i=0;i<v->count;i++)if(v->files[i].user==user){
        if(!index)return entry(e,v->files[i].name,IFS_FS_ENTRY_FILE,v->files[i].size);
        index--;
    }
    return IFS_FS_END;
}
static int read_path(void *volume,const char *path,uint64_t offset,void *destination,uint32_t length)
{
    Volume *v=volume;unsigned user;File *f;int rc=resolve(v,path,&user,&f);if(rc)return rc;
    if(!f||(!destination&&length)||offset>f->size||length>f->size-offset)return IFS_FS_INVALID;
    uint8_t *out=destination;
    while(length){
        unsigned extent=(unsigned)(offset/EXTENT_BYTES),slot=f->slots[extent];
        unsigned within=(unsigned)(offset%EXTENT_BYTES),skip=within%BLOCK;
        unsigned physical=slot?v->dir[(slot-1u)*32u+16u+within/BLOCK]:0,n=BLOCK-skip;
        if(physical>=BLOCKS)return IFS_FS_CORRUPT;
        if(n>length)n=length;
        if(physical) {
            rc=ifs_fs_host_read_bytes_v2(v->host,BASE+(uint64_t)physical*BLOCK+skip,out,n);
            if(rc)return rc;
        } else zero(out,n);
        offset+=n;out+=n;length-=n;
    }
    return IFS_FS_OK;
}
/* Physical allocation maps distinguish the reserved boot tracks, native
 * directory blocks, and unaddressable half-block at the end of the image. */
static unsigned space_state(Volume *v,uint64_t at,uint64_t *end)
{
    if(at<BASE){*end=BASE;return IFS_FS_SPACE_RESERVED;}
    if(at>=BASE+BLOCKS*BLOCK){*end=IMAGE_BYTES;return IFS_FS_SPACE_RESERVED;}
    unsigned b=(unsigned)((at-BASE)/BLOCK);
    *end=BASE+(uint64_t)(b+1)*BLOCK;
    return v->allocated[b]?IFS_FS_SPACE_ALLOCATED:IFS_FS_SPACE_FREE;
}
static int allocation(void *volume,uint64_t first,IfsFsAllocationRangeV2 *out,uint32_t cap,uint32_t *written)
{
    Volume *v=volume;
    if(!written)return IFS_FS_INVALID;
    *written=0;
    if(!v||!out||!cap||first>IMAGE_BYTES)return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    if(first==IMAGE_BYTES)return IFS_FS_END;
    while(first<IMAGE_BYTES&&*written<cap) {
        uint64_t end;unsigned state=space_state(v,first,&end);
        while(end<IMAGE_BYTES) {
            uint64_t next;if(space_state(v,end,&next)!=state)break;end=next;
        }
        out[(*written)++]=(IfsFsAllocationRangeV2){first,end-first,state,0};first=end;
    }
    return IFS_FS_OK;
}
static unsigned file_block(Volume *v,File *f,unsigned i)
{
    unsigned e=i/16u,slot=e<EXTENTS?f->slots[e]:0;
    return slot?v->dir[(slot-1u)*32u+16u+i%16u]:0;
}
#ifndef IFS_FREESTANDING
static void copy(void *dst,const void *src,size_t n)
{uint8_t *d=dst;const uint8_t *s=src;while(n--)*d++=*s++;}
static int writable(Volume *v)
{
    if(!v)return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    if(v->host->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    /* Timestamp/password conventions require their own coordinated update
     * rules. Do not overwrite a directory that contains them. */
    return v->special?IFS_FS_UNSUPPORTED:IFS_FS_OK;
}
static int encode_path(const char *path,unsigned *user,uint8_t name[11])
{
    if(!path||path[0]!='/'||!path[1]||!path[2]||path[3]!='/')return IFS_FS_INVALID;
    if(path[1]<'0'||path[1]>'1'||path[2]<'0'||path[2]>'9')return IFS_FS_INVALID;
    *user=(unsigned)(path[1]-'0')*10u+(unsigned)(path[2]-'0');
    if(*user>=16)return IFS_FS_INVALID;
    for(unsigned i=0;i<11;i++)name[i]=' ';
    unsigned n=0,ext=0;int dot=0;
    for(const char *p=path+4;*p;p++) {
        if(*p=='.'&&!dot&&n){dot=1;continue;}
        if(!valid_char((unsigned char)*p))return IFS_FS_INVALID;
        if(!dot){if(n==8)return IFS_FS_INVALID;name[n++]=(uint8_t)upper(*p);}
        else {if(ext==3)return IFS_FS_INVALID;name[8+ext++]=(uint8_t)upper(*p);}
    }
    return n&&(!dot||ext)?IFS_FS_OK:IFS_FS_INVALID;
}
static int protected_file(Volume *v,File *f)
{
    for(unsigned i=0;i<EXTENTS;i++)if(f->slots[i]&&(v->dir[(f->slots[i]-1u)*32u+9]&128u))return 1;
    return 0;
}
/* CP/M is unjournalled. Stage data in currently unowned blocks, flush,
 * then publish the directory. A failed publication fences the mount;
 * no fictitious atomicity is promised across physical sectors. */
static int publish(Volume *v,const uint8_t *dir)
{
    v->stale=1;
    int rc=ifs_fs_host_write_bytes_v2(v->host,BASE,dir,sizeof(v->dir));
    if(!rc&&v->host->flush(v->host->context))rc=IFS_FS_IO_ERROR;
    if(!rc)rc=decode(v);
    if(!rc){v->stale=0;v->generation++;}
    return rc;
}
static int create(void *volume,const char *path,uint32_t type)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    if(type!=IFS_FS_ENTRY_FILE)return IFS_FS_UNSUPPORTED;
    unsigned user;uint8_t name[11];rc=encode_path(path,&user,name);if(rc)return rc;
    File *f;rc=resolve(v,path,&user,&f);if(!rc)return IFS_FS_EXISTS;if(rc!=IFS_FS_NOT_FOUND)return rc;
    uint8_t dir[sizeof(v->dir)];copy(dir,v->dir,sizeof(dir));
    for(unsigned i=0;i<SLOTS;i++)if(dir[i*32]==0xe5){
        uint8_t *d=dir+i*32;zero(d,32);d[0]=(uint8_t)user;copy(d+1,name,11);
        return publish(v,dir);
    }
    return IFS_FS_NO_SPACE;
}
static int remove_file(void *volume,const char *path)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    unsigned u;File *f;rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f)return IFS_FS_UNSUPPORTED;
    if(protected_file(v,f))return IFS_FS_ACCESS;
    uint8_t dir[sizeof(v->dir)];copy(dir,v->dir,sizeof(dir));
    for(unsigned i=0;i<EXTENTS;i++)if(f->slots[i])dir[(f->slots[i]-1u)*32u]=0xe5;
    return publish(v,dir);
}
static int rename_file(void *volume,const char *old,const char *newpath)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    unsigned u,target;File *f,*other;uint8_t name[11];
    rc=encode_path(newpath,&target,name);if(rc)return rc;
    rc=resolve(v,old,&u,&f);if(rc)return rc;if(!f)return IFS_FS_UNSUPPORTED;
    if(protected_file(v,f))return IFS_FS_ACCESS;
    rc=resolve(v,newpath,&target,&other);
    if(!rc)return other==f?IFS_FS_OK:IFS_FS_EXISTS;
    if(rc!=IFS_FS_NOT_FOUND)return rc;
    uint8_t dir[sizeof(v->dir)];copy(dir,v->dir,sizeof(dir));
    for(unsigned i=0;i<EXTENTS;i++)if(f->slots[i]){
        uint8_t *d=dir+(f->slots[i]-1u)*32u;d[0]=(uint8_t)target;
        for(unsigned j=0;j<11;j++)d[j+1]=(d[j+1]&128u)|name[j];
    }
    return publish(v,dir);
}
/* Build a new directory using native EX/S2/RC/LRC records. Preserve
 * unmodified block pointers; allocate only written blocks. A truncate
 * extension uses native sparse pointers and clears any old EOF tail. */
static int change(Volume *v,const char *path,uint64_t offset,const void *src,uint32_t bytes,int trunc)
{
    int rc=writable(v);if(rc)return rc;
    unsigned user;File *f;rc=resolve(v,path,&user,&f);if(rc)return rc;
    if(!f)return IFS_FS_INVALID;
    if(protected_file(v,f))return IFS_FS_ACCESS;
    if((bytes&&!src)||offset>EXTENTS*EXTENT_BYTES||bytes>EXTENTS*EXTENT_BYTES-offset)return IFS_FS_INVALID;
    uint32_t old=f->size,end=(uint32_t)offset+bytes,size=trunc?(uint32_t)offset:(end>old?end:old);
    if((trunc&&old==size)||(!trunc&&!bytes))return IFS_FS_OK;
    uint8_t dir[sizeof(v->dir)],busy[BLOCKS],attrs[11],newslots[EXTENTS];
    copy(dir,v->dir,sizeof(dir));copy(busy,v->allocated,sizeof(busy));zero(newslots,sizeof(newslots));
    unsigned first=0;while(first<EXTENTS&&!f->slots[first])first++;
    if(first==EXTENTS)return IFS_FS_CORRUPT;
    copy(attrs,v->dir+(f->slots[first]-1u)*32u+1,11);
    unsigned extents=size?(size+EXTENT_BYTES-1)/EXTENT_BYTES:1;
    for(unsigned e=0;e<EXTENTS;e++)if(f->slots[e])dir[(f->slots[e]-1u)*32u]=0xe5;
    for(unsigned e=0;e<extents;e++){
        unsigned slot=f->slots[e]?f->slots[e]-1u:SLOTS;
        if(slot==SLOTS||dir[slot*32]!=0xe5) {
            for(slot=0;slot<SLOTS&&dir[slot*32]!=0xe5;slot++){}
        }
        if(slot==SLOTS)return IFS_FS_NO_SPACE;
        newslots[e]=(uint8_t)(slot+1);
        uint8_t *d=dir+slot*32u;zero(d,32);d[0]=(uint8_t)user;copy(d+1,attrs,11);
        d[12]=(uint8_t)e;
        uint32_t n=size>e*EXTENT_BYTES?size-e*EXTENT_BYTES:0;
        if(n>EXTENT_BYTES)n=EXTENT_BYTES;
        d[13]=(uint8_t)(n%128u);d[15]=(uint8_t)((n+127u)/128u);
    }
    unsigned blocks=(size+BLOCK-1u)/BLOCK;
    uint8_t staged[EXTENTS*16u];zero(staged,sizeof(staged));
    for(unsigned i=0;i<blocks;i++){
        uint32_t lo=i*BLOCK,hi=lo+BLOCK;
        unsigned b=file_block(v,f,i);
        int touched=!trunc&&offset<hi&&end>lo;
        int clear_tail=(size>old&&old>lo&&old<hi&&b)||(size<old&&size>lo&&size<hi&&b);
        if(touched||clear_tail){
            unsigned fresh;for(fresh=DIRECTORY_BLOCKS;fresh<BLOCKS&&busy[fresh];fresh++){}
            if(fresh==BLOCKS)return IFS_FS_NO_SPACE;
            busy[fresh]=1;b=fresh;staged[i]=1;
        } else if(lo>=old)b=0;
        dir[(newslots[i/16u]-1u)*32u+16u+i%16u]=(uint8_t)b;
    }
    /* Every allocation and slot is reserved before the first I/O. */
    uint8_t data[BLOCK];
    for(unsigned i=0;i<blocks;i++)if(staged[i]){
        uint32_t lo=i*BLOCK,hi=lo+BLOCK;zero(data,sizeof(data));
        unsigned b=file_block(v,f,i);
        if(b&&lo<old){
            unsigned keep=old-lo;if(keep>BLOCK)keep=BLOCK;
            rc=ifs_fs_host_read_bytes_v2(v->host,BASE+(uint64_t)b*BLOCK,data,keep);if(rc)return rc;
        }
        if(!trunc&&offset<hi&&end>lo){
            uint32_t a=offset>lo?(uint32_t)offset:lo,z=end<hi?end:hi;
            copy(data+a-lo,(const uint8_t*)src+a-(uint32_t)offset,z-a);
        }
        if(size<hi)zero(data+size-lo,hi-size);
        b=dir[(newslots[i/16u]-1u)*32u+16u+i%16u];
        rc=ifs_fs_host_write_bytes_v2(v->host,BASE+(uint64_t)b*BLOCK,data,BLOCK);if(rc)return rc;
    }
    if(v->host->flush(v->host->context))return IFS_FS_IO_ERROR;
    return publish(v,dir);
}
static int write_file(void *v,const char *p,uint64_t at,const void *s,uint32_t n){return change(v,p,at,s,n,0);}
static int truncate_file(void *v,const char *p,uint64_t size){return change(v,p,size,NULL,0,1);}
static int sync_volume(void *volume)
{
    Volume *v=volume;if(!v)return IFS_FS_INVALID;if(v->stale)return IFS_FS_BUSY;
    if(v->host->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_OK;
    return v->host->flush(v->host->context)?IFS_FS_IO_ERROR:IFS_FS_OK;
}
static int format(const IfsFsHostRuntimeV2 *h,uint32_t variant,const char *label,uint32_t flags)
{
    if(!ifs_fs_host_v2_valid(h)||flags)return IFS_FS_INVALID;
    if(variant!=PROFILE||h->volume_bytes!=IMAGE_BYTES)return IFS_FS_UNSUPPORTED;
    unsigned label_len=0;
    if(label)while(label[label_len]){
        if(label_len>=11||(label[label_len]!=' '&&!valid_char((unsigned char)label[label_len])))return IFS_FS_INVALID;
        label_len++;
    }
    if(h->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    uint8_t boot[512],dir[SLOTS*32];zero(boot,sizeof(boot));
    static const uint8_t spec[8]={0,0,40,9,2,1,3,2};
    boot[0]=0xeb;copy(boot+0x2b,"CP/M",4);copy(boot+0x33,"DSK",3);
    copy(boot+0x7c,"CP/M",4);copy(boot+128,spec,8);
    for(unsigned i=0;i<sizeof(dir);i++)dir[i]=0xe5;
    if(label_len){zero(dir,32);dir[0]=0x20;dir[12]=1;
        for(unsigned i=0;i<11;i++)dir[i+1]=(uint8_t)(i<label_len?upper(label[i]):' ');
    }
    /* Invalidate the old identity before replacing allocation metadata. */
    uint8_t invalid[512];zero(invalid,sizeof(invalid));
    int rc=ifs_fs_host_write_bytes_v2(h,0,invalid,sizeof(invalid));
    if(!rc&&h->flush(h->context))rc=IFS_FS_IO_ERROR;
    if(!rc)rc=ifs_fs_host_write_bytes_v2(h,BASE,dir,sizeof(dir));
    if(!rc&&h->flush(h->context))rc=IFS_FS_IO_ERROR;
    if(!rc)rc=ifs_fs_host_write_bytes_v2(h,0,boot,sizeof(boot));
    if(!rc&&h->flush(h->context))rc=IFS_FS_IO_ERROR;
    return rc;
}
#endif
/* A logical hole has no physical address. The current Common extent
 * contract has no hole flag; refuse sparse mappings, never invent one. */
static int map_file(void *volume,const char *path,uint64_t first,IfsFsExtentV2 *out,uint32_t cap,uint32_t *written)
{
    if(!written)return IFS_FS_INVALID;
    *written=0;if(!out||!cap)return IFS_FS_INVALID;
    Volume *v=volume;unsigned u;File *f;int rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f)return IFS_FS_INVALID;
    unsigned blocks=(f->size+BLOCK-1)/BLOCK;
    for(unsigned i=0;i<blocks;i++)if(!file_block(v,f,i))return IFS_FS_UNSUPPORTED;
    uint64_t index=0;
    for(unsigned i=0;i<blocks;){
        unsigned b=file_block(v,f,i),j=i+1;
        while(j<blocks&&file_block(v,f,j)==b+j-i)j++;
        if(index++>=first&&*written<cap){
            uint64_t end=(uint64_t)j*BLOCK;if(end>f->size)end=f->size;
            out[(*written)++]=(IfsFsExtentV2){(uint64_t)i*BLOCK,BASE+(uint64_t)b*BLOCK,end-(uint64_t)i*BLOCK,0,0};
        }
        i=j;
    }
    return *written?IFS_FS_OK:IFS_FS_END;
}
#ifndef IFS_FREESTANDING
typedef struct {
    uint64_t generation;unsigned blocks,start,done;
    uint32_t size;
    char path[17];
    uint8_t data[];
} Plan;
/* The entire medium is under 180 KiB. Keeping original bytes in the
 * opaque plan makes verification independent of a weak checksum. */
static int plan_file(void *volume,const char *path,uint32_t policy,void **out)
{
    if(!out)return IFS_FS_INVALID;
    *out=NULL;Volume *v=volume;if(!v||policy)return IFS_FS_INVALID;
    if(v->plan)return IFS_FS_BUSY;
    unsigned u;File *f;int rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f)return IFS_FS_INVALID;
    unsigned blocks=(f->size+BLOCK-1)/BLOCK,start=blocks?file_block(v,f,0):0;
    int fragmented=0;
    for(unsigned i=0;i<blocks;i++){
        unsigned b=file_block(v,f,i);if(!b)return IFS_FS_UNSUPPORTED;
        if(b!=start+i)fragmented=1;
    }
    if(fragmented){
        unsigned run=0;start=0;
        for(unsigned i=DIRECTORY_BLOCKS;i<BLOCKS;i++){
            if(v->allocated[i])run=0;else if(++run==blocks){start=i+1-blocks;break;}
        }
        if(!start)return IFS_FS_NO_SPACE;
    }
    Plan *p=v->host->allocate(v->host->context,sizeof(*p)+f->size);
    if(!p)return IFS_FS_NO_MEMORY;
    zero(p,sizeof(*p));p->size=f->size;p->blocks=blocks;p->generation=v->generation;
    p->start=start;p->done=!fragmented;
    unsigned n=0;while(path[n]&&n<sizeof(p->path)-1){p->path[n]=path[n];n++;}
    if(path[n]){v->host->release(v->host->context,p);return IFS_FS_INVALID;}
    rc=read_path(v,path,0,p->data,p->size);
    if(rc){v->host->release(v->host->context,p);return rc;}
    v->plan=p;*out=p;return IFS_FS_OK;
}
static int execute_plan(void *volume,void *plan,uint64_t *moved)
{
    if(!moved)return IFS_FS_INVALID;
    *moved=0;Volume *v=volume;int rc=writable(v);if(rc)return rc;
    if(!plan||v->plan!=plan)return IFS_FS_INVALID;
    Plan *p=plan;if(p->generation!=v->generation)return IFS_FS_BUSY;
    if(p->done)return IFS_FS_OK;
    unsigned u;File *f;rc=resolve(v,p->path,&u,&f);if(rc)return rc;
    if(!f||f->size!=p->size)return IFS_FS_CORRUPT;
    uint8_t dir[sizeof(v->dir)],data[BLOCK];copy(dir,v->dir,sizeof(dir));
    for(unsigned i=0;i<p->blocks;i++){
        unsigned b=p->start+i;if(b>=BLOCKS||v->allocated[b])return IFS_FS_BUSY;
        unsigned slot=f->slots[i/16];if(!slot)return IFS_FS_CORRUPT;
        dir[(slot-1u)*32u+16u+i%16]=(uint8_t)b;
        unsigned n=p->size-i*BLOCK;if(n>BLOCK)n=BLOCK;
        zero(data,BLOCK);copy(data,p->data+i*BLOCK,n);
        rc=ifs_fs_host_write_bytes_v2(v->host,BASE+(uint64_t)b*BLOCK,data,BLOCK);if(rc)return rc;
    }
    if(v->host->flush(v->host->context))return IFS_FS_IO_ERROR;
    rc=publish(v,dir);
    if(!rc){p->generation=v->generation;p->done=1;*moved=p->size;}
    return rc;
}
static int verify_plan(void *volume,void *plan)
{
    Volume *v=volume;if(!v||!plan||v->plan!=plan)return IFS_FS_INVALID;
    Plan *p=plan;if(!p->done||p->generation!=v->generation)return IFS_FS_BUSY;
    unsigned u;File *f;int rc=resolve(v,p->path,&u,&f);if(rc)return rc;
    if(!f||f->size!=p->size)return IFS_FS_CORRUPT;
    uint8_t data[BLOCK];
    for(unsigned i=0;i<p->blocks;i++){
        if(file_block(v,f,i)!=p->start+i)return IFS_FS_CORRUPT;
        unsigned n=p->size-i*BLOCK;if(n>BLOCK)n=BLOCK;
        rc=read_path(v,p->path,(uint64_t)i*BLOCK,data,n);
        if(rc)return rc;
        if(!equal(data,p->data+i*BLOCK,n))return IFS_FS_CORRUPT;
    }
    return IFS_FS_OK;
}
static void release_plan(void *volume,void *plan)
{
    Volume *v=volume;if(v&&plan&&v->plan==plan){v->plan=NULL;v->host->release(v->host->context,plan);}
}
static int default_profile(IfsFsFormatProfileV2 *p)
{
    if(!p||p->structure_bytes<sizeof(*p))return IFS_FS_INVALID;
    *p=(IfsFsFormatProfileV2){.structure_bytes=sizeof(*p),.flags=IFS_FS_FORMAT_REQUIRE_CHECK|IFS_FS_FORMAT_ACCEPTS_LABEL,
        .format_variant=PROFILE,.probe_variant=PROFILE,.exact_block_bytes=BLOCK,
        .layout=IFS_FS_LAYOUT_MULTI_EXTENT,.minimum_bytes=IMAGE_BYTES,
        .recommended_bytes=IMAGE_BYTES,.maximum_bytes=IMAGE_BYTES};
    return IFS_FS_OK;
}
static const IfsFsFormatProfileOpsV2 format_profile={
 .header={2,sizeof(IfsFsFormatProfileOpsV2),IFS_FS_GROUP_FORMAT_PROFILE,0,IFS_FS_FORMAT_PROFILE_DEFAULT},
 .get_default=default_profile
};
#endif
static const IfsFsDefragOpsV2 defrag_ops={
 .header={2,sizeof(IfsFsDefragOpsV2),IFS_FS_GROUP_DEFRAG,0,IFS_FS_DEFRAG_MAP
#ifndef IFS_FREESTANDING
 |IFS_FS_DEFRAG_PLAN|IFS_FS_DEFRAG_EXECUTE|IFS_FS_DEFRAG_VERIFY
#endif
 },.map=map_file
#ifndef IFS_FREESTANDING
 ,.plan=plan_file,.execute=execute_plan,.verify=verify_plan,.release_plan=release_plan
#endif
};
/* CP/M Plus disk label is an 11-character padded native directory
 * record (status 0x20, extent bit zero indicates label presence).
 * Do not confuse it with the filename extension or a DOS boot label. */
static int volume_label(void *volume,char *out,uint32_t cap,uint32_t *written)
{
    if(!written)return IFS_FS_INVALID;
    *written=0;Volume *v=volume;if(!v||!out||!cap)return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    unsigned n=0;
    const uint8_t *d=v->label_slot?v->dir+(v->label_slot-1u)*32u:NULL;
    if(d&&(d[12]&1u)){
        n=11;while(n&&(d[n]&127u)==' ')n--;
    }
    if(n>=cap)return IFS_FS_NO_SPACE;
    for(unsigned i=0;i<n;i++)out[i]=(char)(d[i+1]&127u);
    out[n]=0;*written=n;return IFS_FS_OK;
}
#ifndef IFS_FREESTANDING
static int set_volume_label(void *volume,const char *label)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    if(!label)return IFS_FS_INVALID;
    unsigned n=0;while(label[n]){
        if(n>=11||((unsigned char)label[n]!=' '&&!valid_char((unsigned char)label[n])))return IFS_FS_INVALID;
        n++;
    }
    if(!n&&!v->label_slot)return IFS_FS_OK;
    uint8_t dir[sizeof(v->dir)];copy(dir,v->dir,sizeof(dir));
    unsigned slot=v->label_slot?v->label_slot-1u:SLOTS;
    if(slot==SLOTS)for(slot=0;slot<SLOTS&&dir[slot*32]!=0xe5;slot++){}
    if(slot==SLOTS)return IFS_FS_NO_SPACE;
    uint8_t *d=dir+slot*32;
    if(!v->label_slot){zero(d,32);d[0]=0x20;}
    for(unsigned i=0;i<11;i++)d[i+1]=(uint8_t)(i<n?upper(label[i]):' ');
    if(n)d[12]|=1u;else d[12]&=(uint8_t)~1u;
    return publish(v,dir);
}
#endif
static int check_volume(void *volume,uint32_t flags,uint64_t *errors)
{
    Volume *v=volume;if(!v||!errors||flags)return IFS_FS_INVALID;
    *errors=0;Volume *fresh;int rc=load(v->host,&fresh);
    if(!rc)v->host->release(v->host->context,fresh);
    if(rc==IFS_FS_CORRUPT)*errors=1;
    return rc;
}
static const IfsFsAllocationOpsV2 allocation_ops={
 .header={2,sizeof(IfsFsAllocationOpsV2),IFS_FS_GROUP_ALLOCATION,0,IFS_FS_ALLOCATION_MAP},.map=allocation
};
static const IfsFsCoreOpsV2 core={
 .header={2,sizeof(IfsFsCoreOpsV2),IFS_FS_GROUP_CORE,0,IFS_FS_CORE_PROBE|IFS_FS_CORE_MOUNT|IFS_FS_CORE_STAT|IFS_FS_CORE_LIST|IFS_FS_CORE_READ
#ifndef IFS_FREESTANDING
 |IFS_FS_CORE_WRITE|IFS_FS_CORE_CREATE|IFS_FS_CORE_REMOVE|IFS_FS_CORE_RENAME|IFS_FS_CORE_TRUNCATE
#endif
 },
 .probe=probe,.mount=mount_volume,.unmount=unmount_volume,.stat=stat_path,.directory_entry=list_path,.read=read_path
#ifndef IFS_FREESTANDING
 ,.write=write_file,.create=create,.remove=remove_file,.rename=rename_file,.truncate=truncate_file
#endif
};
static const IfsFsVolumeOpsV2 volume_ops={
 .header={2,sizeof(IfsFsVolumeOpsV2),IFS_FS_GROUP_VOLUME,0,IFS_FS_VOLUME_QUERY|IFS_FS_VOLUME_CHECK|IFS_FS_VOLUME_LABEL_GET
#ifndef IFS_FREESTANDING
 |IFS_FS_VOLUME_FORMAT|IFS_FS_VOLUME_SYNC|IFS_FS_VOLUME_LABEL_SET
#endif
 },.query=query_volume,.check=check_volume,.label=volume_label
#ifndef IFS_FREESTANDING
 ,.format=format,.sync=sync_volume,.set_label=set_volume_label
#endif
};
static const IfsFsGroupHeaderV2 *group(uint32_t id,uint32_t min,uint32_t max)
{
    if(min>2u||max<2u)return NULL;
    if(id==IFS_FS_GROUP_CORE)return &core.header;
    if(id==IFS_FS_GROUP_ALLOCATION)return &allocation_ops.header;
    if(id==IFS_FS_GROUP_DEFRAG)return &defrag_ops.header;
#ifndef IFS_FREESTANDING
    if(id==IFS_FS_GROUP_FORMAT_PROFILE)return &format_profile.header;
#endif
    return id==IFS_FS_GROUP_VOLUME?&volume_ops.header:NULL;
}
static const IfsFsModuleApiV2 api={
 .abi_version=2,.structure_bytes=sizeof(IfsFsModuleApiV2),.format_id="cpm",
#ifdef IFS_FREESTANDING
 .runtime_profiles=IFS_FS_PROFILE_FREESTANDING,
#else
 .runtime_profiles=IFS_FS_PROFILE_HOSTED,
#endif
 .group_mask=IFS_FS_GROUP_BIT(IFS_FS_GROUP_CORE)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_VOLUME)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_ALLOCATION)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_DEFRAG)
#ifndef IFS_FREESTANDING
 |IFS_FS_GROUP_BIT(IFS_FS_GROUP_FORMAT_PROFILE)
#endif
 ,.query_group=group
};
__attribute__((visibility("default"))) const IfsFsModuleApiV2 *infiltrator_filesystem_api_v2(void){return &api;}
