/* SPDX-License-Identifier: GPL-3.0-or-later
 * Native CP/M Plus reader for the explicitly identified Amstrad/JCE
 * PCW180 linear disk profile. Format reference: retained cpmtools
 * amsReadSuper and cpmdir.h, e534e20c15973a9559e981efb498a102020e5db7.
 * No guessed raw CP/M geometry, OS filesystem, library or process proxy.
 */
#include <infiltratr/filesystem_module_v2.h>
#include "filesystem_partition_provider_v2.h"
#include <infiltratr/filesystem_format_choices_v2.h>
#define MAX_BLOCK 16384u
#define MAX_BLOCKS 65535u
#define MAX_SLOTS 8192u
#define MAX_EXTENTS 2048u
#define LOGICAL_EXTENT 16384u
#define PROFILE 1u
typedef struct {
    uint64_t bytes,medium_end;
    uint32_t base,block,blocks,dir_blocks,slots,pointers,factor,extent,variant;
    uint32_t sector,sectors,tracks,boot,offset,wide,os,max_extents,linear;
    uint16_t skew[256],inverse[256];
} Geometry;
enum {CPM22,CPM3,P2DOS,ISX,ZSYS};

typedef struct {
    uint8_t user;
    uint16_t password_slot,first_slot,last_slot;
    uint32_t size;
    char name[13];
} File;
#ifndef IFS_FREESTANDING
typedef struct UndoBlock {struct UndoBlock *next;unsigned block;uint8_t data[];} UndoBlock;
#endif
typedef struct {
    const IfsFsHostRuntimeV2 *host;
    Geometry g;
    uint8_t *dir,*allocated;
    uint16_t *slot_owner,*slot_group,*next_slot,*names,*extents;
    unsigned hash_size;
    File *files;
    uint32_t count, used;
    unsigned stale,label_slot,dated,ds_owner,ds_bytes;
    uint8_t *ds;
#ifndef IFS_FREESTANDING
    uint8_t *rollback_dir,*rollback_ds;
    unsigned rollback_bytes,rollback_ready;
    UndoBlock *undo;
#endif
    uint64_t generation;
    void *plan;
} Volume;
static void zero(void *p,size_t n){uint8_t *b=p;while(n--)*b++=0;}
/* All tables are bounded by build_geometry and allocated together. Place
 * naturally aligned typed arrays first, followed by byte arrays. A 64-slot
 * floppy no longer reserves storage for 8192 slots and 65535 blocks. */
static unsigned dir_bytes(const Geometry *g){return g->slots*32u;}
static unsigned date_bytes(const Geometry *g){return ((g->slots+7u)/8u)*128u;}
static unsigned bitmap_bytes(const Geometry *g){return (g->blocks+7u)/8u;}
static unsigned bit(const uint8_t *map,unsigned b){return (map[b/8u]>>(b%8u))&1u;}
static void mark(uint8_t *map,unsigned b,int used)
{
    uint8_t mask=(uint8_t)(1u<<(b%8u));
    if(used)map[b/8u]|=mask;else map[b/8u]&=(uint8_t)~mask;
}
static Volume *allocate_volume(const IfsFsHostRuntimeV2 *h,const Geometry *g)
{
    size_t db=dir_bytes(g),dates=date_bytes(g);
    unsigned hash_size=2;while(hash_size<2u*g->slots)hash_size*=2u;
    size_t bytes=sizeof(Volume)+(size_t)g->slots*(sizeof(File)+3u*sizeof(uint16_t))+
        (size_t)hash_size*2u*sizeof(uint16_t)+bitmap_bytes(g)+db+dates;
#ifndef IFS_FREESTANDING
    bytes+=db+dates;
#endif
    Volume *v=h->allocate(h->context,bytes);if(!v)return NULL;
    zero(v,bytes);v->host=h;v->g=*g;
    v->files=(File *)(v+1);v->slot_owner=(uint16_t *)(v->files+g->slots);
    v->slot_group=v->slot_owner+g->slots;v->next_slot=v->slot_group+g->slots;
    v->hash_size=hash_size;v->names=v->next_slot+g->slots;v->extents=v->names+hash_size;
    v->allocated=(uint8_t *)(v->extents+hash_size);
    v->dir=v->allocated+bitmap_bytes(g);v->ds=v->dir+db;
#ifndef IFS_FREESTANDING
    v->rollback_dir=v->ds+dates;v->rollback_ds=v->rollback_dir+db;
#endif
    return v;
}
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
            if(!valid_char(c)&&!(c==' '&&(field||i)))return IFS_FS_UNSUPPORTED;
            name[n++]=upper((char)c);
        }
    }
    name[n]=0;return IFS_FS_OK;
}
/* Self-describing Amstrad geometry follows the boot specification
 * used by cpmtools amsReadSuper. All addressing is linear; no sector
 * skew is guessed. Raw CP/M without a boot spec needs explicit external
 * diskdefs and is not safely autodetectable through this ABI. */
static const uint8_t spec180[8]={0,0,40,9,2,1,3,2};
static const uint8_t spec720[8]={3,1,80,9,2,2,4,4};
static int build_geometry(Geometry *g,uint64_t bytes,uint32_t sector,uint32_t tracks,
                          uint32_t sectors,uint32_t block,uint32_t slots,uint32_t boot,
                          uint32_t offset,uint32_t os,uint32_t factor,uint32_t reserved)
{
    if(sector<128||sector>MAX_BLOCK||(sector&(sector-1))||
       block<1024||block>MAX_BLOCK||(block&(block-1))||block%sector||
       !tracks||!sectors||sectors>256||!slots||slots>MAX_SLOTS||boot>=tracks)
        return IFS_FS_UNSUPPORTED;
    uint64_t medium_end=(uint64_t)offset+(uint64_t)tracks*sectors*sector;
    if(medium_end>UINT32_MAX||bytes<medium_end)return IFS_FS_UNSUPPORTED;
    uint64_t base=(uint64_t)offset+(uint64_t)boot*sectors*sector;
    uint32_t blocks=(uint32_t)((medium_end-base)/block),dir_blocks=(slots*32u+block-1u)/block;
    if(reserved>dir_blocks)dir_blocks=reserved;
    uint32_t wide=blocks>=256,capacity=(wide?8u:16u)*block/LOGICAL_EXTENT;
    if(!factor)factor=capacity;
    if(!blocks||blocks>MAX_BLOCKS||dir_blocks>=blocks||!factor||factor>capacity||
       capacity%factor||factor*LOGICAL_EXTENT%block)return IFS_FS_UNSUPPORTED;
    *g=(Geometry){.bytes=bytes,.medium_end=medium_end,.base=(uint32_t)base,.block=block,.blocks=blocks,
        .dir_blocks=dir_blocks,.slots=slots,.pointers=factor*LOGICAL_EXTENT/block,
        .factor=factor,.extent=factor*LOGICAL_EXTENT,.variant=4,.sector=sector,
        .sectors=sectors,.tracks=tracks,.boot=boot,.offset=offset,.wide=wide,.os=os,
        .max_extents=os==CPM22?512u:MAX_EXTENTS,.linear=1};
    for(unsigned i=0;i<sectors;i++)g->skew[i]=g->inverse[i]=(uint16_t)i;
    return IFS_FS_OK;
}
static int parse_spec(const uint8_t *s,uint64_t bytes,Geometry *g)
{
    if((s[0]!=0&&s[0]!=3)||!s[2]||!s[3]||s[4]>5||s[6]<3||s[6]>7||!s[7])
        return IFS_FS_UNSUPPORTED;
    uint32_t sector=128u<<s[4],tracks=s[2],block=128u<<s[6];
    if(s[1]&3u)tracks*=2;
    int rc=build_geometry(g,bytes,sector,tracks,s[3],block,block*s[7]/32,
                           s[5],0,CPM3,0,s[7]);
    if(!rc&&g->medium_end!=bytes)return IFS_FS_UNSUPPORTED;
    if(!rc)g->variant=equal(s,spec180,8)?1u:equal(s,spec720,8)?2u:3u;
    return rc;
}
static int whitespace(unsigned c){return c==' '||c=='\t'||c=='\r';}
static int token(const uint8_t *p,unsigned n,const char *s)
{
    unsigned i=0;while(s[i])i++;
    return i==n&&equal(p,(const uint8_t*)s,n);
}
static int number(const uint8_t *p,unsigned n,uint32_t *value,unsigned *used)
{
    uint32_t x=0;unsigned i=0;
    while(i<n&&p[i]>='0'&&p[i]<='9'){
        unsigned digit=p[i++]-'0';if(x>(UINT32_MAX-digit)/10u)return IFS_FS_INVALID;
        x=x*10u+digit;
    }
    if(!i)return IFS_FS_INVALID;
    *value=x;*used=i;return IFS_FS_OK;
}
/* One explicit cpmtools diskdef, not a heuristic search over known sizes.
 * Transport remains generic Common V2 options; only CPM interprets it.
 * Sector skew is applied by this provider, including partial native
 * sectors over a larger host I/O granularity. */
static int parse_diskdef(const void *data,uint32_t bytes,uint64_t volume,Geometry *g)
{
    const uint8_t *s=data;
    uint32_t sector=0,tracks=0,sectors=0,block=0,slots=0,boot=0,offset=0,
        skew=1,os=CPM22,factor=0,reserved=0;
    uint16_t table[256];unsigned table_count=0,seen=0,opened=0,closed=0;
    for(uint32_t at=0;at<bytes;){
        uint32_t start=at,end=at;
        while(at<bytes&&s[at]!='\n'){if(s[at]==0)return IFS_FS_INVALID;at++;}
        end=at;if(at<bytes)at++;
        for(uint32_t i=start;i<end;i++)if(s[i]=='#'||s[i]==';'){end=i;break;}
        while(start<end&&whitespace(s[start]))start++;
        while(end>start&&whitespace(s[end-1]))end--;
        if(start==end)continue;
        uint32_t key=start;while(start<end&&!whitespace(s[start]))start++;
        unsigned keylen=start-key;while(start<end&&whitespace(s[start]))start++;
        const uint8_t *v=s+start;unsigned n=end-start;
        if(token(s+key,keylen,"diskdef")){if(opened||closed||!n)return IFS_FS_INVALID;opened=1;continue;}
        if(token(s+key,keylen,"end")){if(!opened||closed||n)return IFS_FS_INVALID;closed=1;continue;}
        if(!opened||closed||!n)return IFS_FS_INVALID;
        if(token(s+key,keylen,"os")){
            if(seen&256u)return IFS_FS_INVALID;
            seen|=256u;
            if(token(v,n,"2.2"))os=CPM22;else if(token(v,n,"3"))os=CPM3;
            else if(token(v,n,"p2dos"))os=P2DOS;else if(token(v,n,"isx"))os=ISX;
            else if(token(v,n,"zsys"))os=ZSYS;else return IFS_FS_UNSUPPORTED;
            continue;
        }
        if(token(s+key,keylen,"libdsk:format"))continue; /* raw layout supplied explicitly */
        if(token(s+key,keylen,"skewtab")){
            if(seen&512u)return IFS_FS_INVALID;
            seen|=512u;unsigned i=0;
            while(i<n){
                uint32_t x;unsigned used;
                if(table_count==256||number(v+i,n-i,&x,&used)||x>255)return IFS_FS_INVALID;
                table[table_count++]=(uint16_t)x;i+=used;
                while(i<n&&whitespace(v[i]))i++;
                if(i<n&&v[i]==','){i++;while(i<n&&whitespace(v[i]))i++;}
                else if(i<n&&!(v[i]>='0'&&v[i]<='9'))return IFS_FS_INVALID;
            }
            continue;
        }
        uint32_t *field=NULL,bit=0;
        if(token(s+key,keylen,"seclen")){field=&sector;bit=1;}
        else if(token(s+key,keylen,"tracks")){field=&tracks;bit=2;}
        else if(token(s+key,keylen,"sectrk")){field=&sectors;bit=4;}
        else if(token(s+key,keylen,"blocksize")){field=&block;bit=8;}
        else if(token(s+key,keylen,"maxdir")){field=&slots;bit=16;}
        else if(token(s+key,keylen,"boottrk")){field=&boot;bit=32;}
        else if(token(s+key,keylen,"offset")){field=&offset;bit=64;}
        else if(token(s+key,keylen,"skew")){field=&skew;bit=128;}
        else if(token(s+key,keylen,"logicalextents")){field=&factor;bit=1024;}
        else if(token(s+key,keylen,"reservedblocks")){field=&reserved;bit=2048;}
        else return IFS_FS_UNSUPPORTED;
        if(seen&bit)return IFS_FS_INVALID;
        seen|=bit;uint32_t x;unsigned used;
        if(number(v,n,&x,&used))return IFS_FS_INVALID;
        if(used<n){
            if(field!=&offset)return IFS_FS_INVALID;
            unsigned ch=(unsigned)upper((char)v[used++]);uint64_t mul=1;
            if(ch=='K')mul=1024;else if(ch=='M')mul=1048576;
            else if(ch=='T'){if(!sector||!sectors)return IFS_FS_INVALID;mul=(uint64_t)sector*sectors;}
            else if(ch=='S'){if(!sector)return IFS_FS_INVALID;mul=sector;}
            else return IFS_FS_INVALID;
            /* cpmtools accepts conventional suffixes KB, MB, trk, sec. */
            while(used<n){unsigned q=v[used++];if(!((q>='A'&&q<='Z')||(q>='a'&&q<='z')))return IFS_FS_INVALID;}
            if(mul*x>UINT32_MAX)return IFS_FS_INVALID;
            x=(uint32_t)(mul*x);
        }
        *field=x;
    }
    if(!opened||!closed||(seen&31u)!=31u||((seen&128u)&&(seen&512u)))return IFS_FS_INVALID;
    int rc=build_geometry(g,volume,sector,tracks,sectors,block,slots,boot,offset,os,factor,reserved);
    if(rc)return rc;
    if(table_count&&table_count!=sectors)return IFS_FS_INVALID;
    if(!table_count&&skew>sectors)return IFS_FS_INVALID;
    uint8_t occupied[256];zero(occupied,sizeof(occupied));
    unsigned j=0;
    for(unsigned i=0;i<sectors;i++){
        if(table_count)j=table[i];
        else while(occupied[j])j=(j+1u)%sectors;
        if(j>=sectors||occupied[j])return IFS_FS_INVALID;
        occupied[j]=1;g->skew[i]=(uint16_t)j;g->inverse[j]=(uint16_t)i;
        if(j!=i)g->linear=0;
        if(!table_count)j=(j+skew)%sectors;
    }
    return IFS_FS_OK;
}
static int geometry(const IfsFsHostRuntimeV2 *h,Geometry *g)
{
    uint8_t b[512];const void *options;uint32_t bytes;
    if(!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    int rc=ifs_fs_host_options_v2(h,"cpm",&options,&bytes);
    if(rc==IFS_FS_OK)return parse_diskdef(options,bytes,h->volume_bytes,g);
    if(rc!=IFS_FS_NOT_FOUND)return rc;
    if(h->volume_bytes<512||h->volume_bytes>UINT32_MAX)return IFS_FS_NOT_FOUND;
    rc=ifs_fs_host_read_bytes_v2(h,0,b,sizeof(b));if(rc)return rc;
    if((b[0]==0xe9u||b[0]==0xebu)&&
       equal(b+0x2b,(const uint8_t*)"CP/M",4)&&
       equal(b+0x33,(const uint8_t*)"DSK",3)&&
       equal(b+0x7c,(const uint8_t*)"CP/M",4))
        return parse_spec(b+128,h->volume_bytes,g);
    if(equal(b,spec180,8)||equal(b,spec720,8))
        return parse_spec(b,h->volume_bytes,g);
    return IFS_FS_NOT_FOUND;
}
static uint64_t data_offset(const Geometry *g,uint64_t at)
{
    uint64_t logical=at/g->sector;
    uint64_t physical=(logical/g->sectors)*g->sectors+g->skew[logical%g->sectors];
    return g->base+physical*g->sector+at%g->sector;
}
/* Common already splits and aligns physical transfers. On linear media
 * submit the full logical span; on skewed media stop at the sector boundary. */
static uint32_t transfer_span(const Geometry *g,uint64_t at,uint32_t n)
{
    if(g->linear)return n;
    uint32_t chunk=g->sector-(uint32_t)(at%g->sector);
    return chunk<n?chunk:n;
}
static int data_read(Volume *v,uint64_t at,void *out,uint32_t n)
{
    if(at>(uint64_t)v->g.blocks*v->g.block||n>(uint64_t)v->g.blocks*v->g.block-at)return IFS_FS_INVALID;
    uint8_t *p=out;
    while(n){
        uint32_t chunk=transfer_span(&v->g,at,n);
        int rc=ifs_fs_host_read_bytes_v2(v->host,data_offset(&v->g,at),p,chunk);if(rc)return rc;
        p+=chunk;at+=chunk;n-=chunk;
    }
    return IFS_FS_OK;
}
#ifndef IFS_FREESTANDING
static int data_write(Volume *v,uint64_t at,const void *in,uint32_t n)
{
    if(at>(uint64_t)v->g.blocks*v->g.block||n>(uint64_t)v->g.blocks*v->g.block-at)return IFS_FS_INVALID;
    const uint8_t *p=in;
    while(n){
        uint32_t chunk=transfer_span(&v->g,at,n);
        int rc=ifs_fs_host_write_bytes_v2(v->host,data_offset(&v->g,at),p,chunk);if(rc)return rc;
        p+=chunk;at+=chunk;n-=chunk;
    }
    return IFS_FS_OK;
}
#endif
static unsigned user_count(const Geometry *g){return g->os==CPM3||g->os==ISX?16u:32u;}
static unsigned record_extent(const uint8_t *d){return (d[12]&31u)|((d[14]&63u)<<5);}
static uint32_t record_size(Volume *v,const uint8_t *d)
{
    /* Digital Research CP/M 2.2 has record counts only; S1 is reserved.
     * Ignore byte-count extensions on imported 2.2 media. */
    uint32_t tail=v->g.os==CPM22?(uint32_t)d[15]*128u:
        d[15]?((uint32_t)d[15]-1u)*128u+(v->g.os==ISX?128u-d[13]:(d[13]?d[13]:128u)):0u;
    return (record_extent(d)%v->g.factor)*LOGICAL_EXTENT+tail;
}
static unsigned pointer(Volume *v,const uint8_t *d,unsigned i)
{
    return !v->g.wide?d[16+i]:(unsigned)d[16+2*i]|((unsigned)d[17+2*i]<<8);
}
/* Hash tables are reconstructed from validated directory records. Entries
 * are one-based native slot/file indices, never guessed identity. At most
 * half full; every hash collision is resolved by comparing the exact key. */
static unsigned name_bucket(Volume *v,unsigned user,const char *name)
{
    uint32_t hash=2166136261u^user;
    for(const char *p=name;*p;p++)hash=(hash^(uint8_t)*p)*16777619u;
    unsigned mask=v->hash_size-1u,i=hash&mask;
    while(v->names[i]){
        File *f=&v->files[v->names[i]-1u];
        if(f->user==user&&same(f->name,name))break;
        i=(i+1u)&mask;
    }
    return i;
}
static File *find_file(Volume *v,unsigned user,const char *name)
{
    unsigned id=v->names[name_bucket(v,user,name)];return id?&v->files[id-1u]:NULL;
}
static unsigned extent_bucket(Volume *v,unsigned owner,unsigned group)
{
    uint32_t key=(owner<<16)|group;
    key^=key>>16;key*=0x7feb352du;key^=key>>15;key*=0x846ca68bu;key^=key>>16;
    unsigned mask=v->hash_size-1u,i=key&mask;
    while(v->extents[i]){
        unsigned slot=v->extents[i]-1u;
        if(v->slot_owner[slot]==owner&&v->slot_group[slot]==group)break;
        i=(i+1u)&mask;
    }
    return i;
}
static unsigned slot_for(Volume *v,File *f,unsigned group)
{ return v->extents[extent_bucket(v,(unsigned)(f-v->files)+1u,group)]; }
static unsigned file_block(Volume *v,File *f,unsigned i)
{
    unsigned slot=slot_for(v,f,i/v->g.pointers);
    return slot?pointer(v,v->dir+(slot-1u)*32u,i%v->g.pointers):0;
}
/* Report native coordinates through the optional Common logger without
 * exposing file contents or passwords. No host logger is required. */
static int record_error(Volume *v,unsigned slot,const char *reason,unsigned value,int status)
{
    if(v->host->log){
        char message[128],digits[12];unsigned n=0,k=0;
        const char *prefix="CP/M directory slot ";while(*prefix)message[n++]=*prefix++;
        unsigned x=slot;do{digits[k++]=(char)('0'+x%10u);x/=10u;}while(x);
        while(k)message[n++]=digits[--k];
        message[n++]=':';message[n++]=' ';
        while(*reason&&n<sizeof message-14u)message[n++]=*reason++;
        message[n++]=' ';x=value;do{digits[k++]=(char)('0'+x%10u);x/=10u;}while(x);
        while(k)message[n++]=digits[--k];
        message[n]=0;
        v->host->log(v->host->context,2u,message);
    }
    return status;
}
static int validate_record(Volume *v,unsigned slot,const uint8_t *d)
{
    if((d[12]&0xe0u)||(d[14]&0xc0u)||record_extent(d)>=v->g.max_extents)
        return record_error(v,slot,"invalid extent",record_extent(d),IFS_FS_CORRUPT);
    if(d[15]>128u||d[13]>127u||(!d[15]&&d[13]))
        return record_error(v,slot,"invalid record count",d[15],IFS_FS_CORRUPT);
    if(record_size(v,d)>v->g.extent)
        return record_error(v,slot,"extent size exceeds geometry",record_size(v,d),IFS_FS_CORRUPT);
    return IFS_FS_OK;
}
/* One ownership validator is shared by the independent decoder and the
 * mounted-session delta path. All former owners must be removed before
 * claiming a changed set, so relocation cannot see its own stale bits. */
static int claim_blocks(Volume *v,unsigned slot,const uint8_t *d)
{
    unsigned needed=(record_size(v,d)+v->g.block-1u)/v->g.block;
    for(unsigned k=0;k<(v->g.wide?8u:16u);k++){
        unsigned b=pointer(v,d,k);if(!b)continue;
        if(k>=needed||k>=v->g.pointers)
            return record_error(v,slot,"allocation outside extent",b,IFS_FS_UNSUPPORTED);
        if(b<v->g.dir_blocks||b>=v->g.blocks)
            return record_error(v,slot,"invalid allocation block",b,IFS_FS_CORRUPT);
        if(bit(v->allocated,b))return record_error(v,slot,"duplicate allocation block",b,IFS_FS_CORRUPT);
        mark(v->allocated,b,1);v->used++;
    }
    return IFS_FS_OK;
}
static int decode_cached(Volume *v)
{
    int rc;
    zero(v->allocated,bitmap_bytes(&v->g));zero(v->files,(size_t)v->g.slots*sizeof *v->files);
    zero(v->names,(size_t)v->hash_size*sizeof *v->names);zero(v->extents,(size_t)v->hash_size*sizeof *v->extents);
    zero(v->next_slot,(size_t)v->g.slots*sizeof *v->next_slot);
    zero(v->slot_owner,(size_t)v->g.slots*sizeof *v->slot_owner);
    zero(v->slot_group,(size_t)v->g.slots*sizeof *v->slot_group);
    v->count=0;v->label_slot=0;v->dated=0;v->ds_owner=0;v->ds_bytes=0;
    for(unsigned i=0;i<v->g.dir_blocks;i++)mark(v->allocated,i,1);
    v->used=v->g.dir_blocks;
    for(unsigned slot=0;slot<v->g.slots;slot++){
        const uint8_t *d=v->dir+slot*32u;
        if(d[0]==0xe5u)continue;
        if(d[0]==0x20u){
            if(v->label_slot)return record_error(v,slot,"duplicate volume label",v->label_slot-1u,IFS_FS_CORRUPT);
            v->label_slot=slot+1u;
            continue;
        }
        if(d[0]==0x21u){
            if(slot%4u!=3u)return record_error(v,slot,"misplaced timestamp record",slot,IFS_FS_CORRUPT);
            v->dated=1;continue;
        }
        /* CP/M 3 uses 16..31 for password records; older explicit
         * diskdefs use these values for real high-user files instead. */
        if(d[0]>31u)return record_error(v,slot,"unsupported status",d[0],IFS_FS_UNSUPPORTED);
        if(d[0]>=16u&&v->g.os==CPM3)continue;
        if(d[0]>=user_count(&v->g))return record_error(v,slot,"invalid user area",d[0],IFS_FS_CORRUPT);
        rc=validate_record(v,slot,d);if(rc)return rc;
        unsigned ext=record_extent(d)/v->g.factor;
        char name[13];rc=native_name(d,name);if(rc)return record_error(v,slot,"invalid filename",0,rc);
        unsigned bucket=name_bucket(v,d[0],name),id=v->names[bucket];
        if(!id){
            if(v->count==v->g.slots)return IFS_FS_CORRUPT;
            id=++v->count;v->names[bucket]=(uint16_t)id;v->files[id-1u].user=d[0];
            unsigned i=0;do{v->files[id-1u].name[i]=name[i];}while(name[i++]);
        }
        File *file=&v->files[id-1u];unsigned eb=extent_bucket(v,id,ext);
        if(v->extents[eb])return record_error(v,slot,"duplicate extent group",ext,IFS_FS_CORRUPT);
        v->slot_owner[slot]=(uint16_t)id;v->slot_group[slot]=(uint16_t)ext;v->extents[eb]=(uint16_t)(slot+1u);
        if(file->last_slot)v->next_slot[file->last_slot-1u]=(uint16_t)(slot+1u);
        else file->first_slot=(uint16_t)(slot+1u);
        file->last_slot=(uint16_t)(slot+1u);
        rc=claim_blocks(v,slot,d);if(rc)return rc;
        uint32_t end=ext*v->g.extent+record_size(v,d);
        if(end>file->size)file->size=end;
    }
    if(v->g.os==CPM3)for(unsigned slot=0;slot<v->g.slots;slot++){
        const uint8_t *d=v->dir+slot*32u;
        if(d[0]<16u||d[0]>31u)continue;
        if(d[12]&31u)return IFS_FS_CORRUPT;
        char name[13];rc=native_name(d,name);if(rc)return rc;
        File *file=find_file(v,d[0]-16u,name);
        if(!file||file->password_slot)return record_error(v,slot,"orphan or duplicate password record",d[0],IFS_FS_CORRUPT);
        file->password_slot=(uint16_t)(slot+1u);
    }
    /* Missing physical extents and allocation pointers represent zero
     * records in CP/M random-record files, not allocated disk blocks. */
    for(unsigned f=0;f<v->count;f++)if(v->files[f].user==0&&same(v->files[f].name,"!!!TIME&.DAT")){
        /* Some cpmtools mkfs -t versions leave a zero-length placeholder
         * rather than allocating and writing DateStamper. It owns no
         * timestamp records; treat it as an ordinary empty file. Never
         * infer a DateStamper extent from neighbouring file data. */
        if(!v->files[f].size)continue;
        unsigned bytes=date_bytes(&v->g);
        if(v->slot_owner[0]!=f+1u||v->files[f].size!=bytes)
            return record_error(v,v->files[f].first_slot-1u,"invalid DateStamper extent size or position",v->files[f].size,IFS_FS_CORRUPT);
        for(unsigned i=0;i<(bytes+v->g.block-1u)/v->g.block;i++)
            if(file_block(v,&v->files[f],i)!=v->g.dir_blocks+i)
                return record_error(v,v->files[f].first_slot-1u,"noncanonical DateStamper allocation",i,IFS_FS_CORRUPT);
        rc=data_read(v,(uint64_t)v->g.dir_blocks*v->g.block,v->ds,bytes);if(rc)return rc;
        const char signature[]="!!!TIME";
        for(unsigned at=0;at<bytes;at+=128u){
            unsigned sum=0;for(unsigned j=0;j<127;j++)sum+=v->ds[at+j];
            if((uint8_t)sum!=v->ds[at+127])return record_error(v,0,"DateStamper checksum at byte",at,IFS_FS_CORRUPT);
            for(unsigned j=0;j<7;j++)if(v->ds[at+j*16+15]!=(uint8_t)signature[j])
                return record_error(v,0,"DateStamper signature at byte",at+j*16u+15u,IFS_FS_CORRUPT);
        }
        v->ds_owner=f+1u;v->ds_bytes=bytes;
    }
    return IFS_FS_OK;
}
static int decode(Volume *v)
{
    int rc=data_read(v,0,v->dir,dir_bytes(&v->g));return rc?rc:decode_cached(v);
}
static int load(const IfsFsHostRuntimeV2 *h,Volume **out)
{
    *out=NULL;
    Geometry g;int rc=geometry(h,&g);if(rc)return rc;
    Volume *v=allocate_volume(h,&g);if(!v)return IFS_FS_NO_MEMORY;
    rc=decode(v);
    if(rc){h->release(h->context,v);return rc;}
    *out=v;return IFS_FS_OK;
}
static int probe(const IfsFsHostRuntimeV2 *h,uint32_t *variant)
{
    if(!variant)return IFS_FS_INVALID;
    *variant=0;Volume *v;int rc=load(h,&v);
    if(!rc){*variant=v->g.variant;h->release(h->context,v);}
    return rc;
}
static int query_volume(void *volume,IfsFsVolumeInfoV2 *info)
{
    Volume *v=volume;if(!v||!info||info->structure_bytes<sizeof(*info))return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    info->variant=v->g.variant;info->max_name_bytes=12;info->block_bytes=v->g.block;
    info->total_bytes=v->g.bytes;info->free_bytes=(v->g.blocks-v->used)*v->g.block;
    return IFS_FS_OK;
}
static int mount_volume(const IfsFsHostRuntimeV2 *h,void **out,IfsFsVolumeInfoV2 *info)
{
    if(!out||!info||info->structure_bytes<sizeof(*info)||!ifs_fs_host_v2_valid(h))return IFS_FS_INVALID;
    *out=NULL;
    /* Each read-only mount owns its own directory snapshot. The host
     * validator requires exclusive durable access for every writer. */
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
#ifndef IFS_FREESTANDING
    /* A failed in-place write retains its original bytes until recovery. */
    if(v->undo)return IFS_FS_BUSY;
#endif
    v->host->release(v->host->context,v);return IFS_FS_OK;
}
static int resolve(Volume *v,const char *path,unsigned *user,File **file)
{
    *file=NULL;*user=32;
    if(!v||!path||path[0]!='/')return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    if(!path[1])return IFS_FS_OK;
    if(!path[2]||path[1]<'0'||path[1]>'3'||path[2]<'0'||path[2]>'9')return IFS_FS_NOT_FOUND;
    *user=(unsigned)(path[1]-'0')*10u+(unsigned)(path[2]-'0');
    if(*user>=user_count(&v->g))return IFS_FS_NOT_FOUND;
    if(!path[3])return IFS_FS_OK;
    if(path[3]!='/')return IFS_FS_NOT_FOUND;
    char name[13];unsigned n=0;
    for(const char *p=path+4;*p;p++){
        if(n>=12u||*p=='/')return IFS_FS_INVALID;
        name[n++]=upper(*p);
    }
    if(!n)return IFS_FS_INVALID;
    name[n]=0;
    *file=find_file(v,*user,name);return *file?IFS_FS_OK:IFS_FS_NOT_FOUND;
}
/* Passwords are an original CP/M Plus protection mechanism, not
 * modern cryptography. Ask the authenticated host for a credential
 * only on an operation requiring it. Never expose decoded secrets. */
static void wipe(void *p,size_t n)
{volatile uint8_t *b=p;while(n--)*b++=0;}
static void canonical_path(File *f,char out[17])
{
    out[0]='/';out[1]=(char)('0'+f->user/10u);out[2]=(char)('0'+f->user%10u);out[3]='/';
    unsigned n=0;do{out[4+n]=f->name[n];}while(f->name[n++]);
}
static unsigned password_mode(Volume *v,File *f)
{
    if(f)return f->password_slot?v->dir[(f->password_slot-1u)*32u+12]&0xe0u:0;
    return v->label_slot?v->dir[(v->label_slot-1u)*32u+12]&0x80u:0;
}
static int request_password(Volume *v,const char *scope,unsigned purpose,uint8_t password[8])
{
    uint8_t secret[8];uint32_t n=0;
    int rc=ifs_fs_host_credential_v2(v->host,"cpm",scope,purpose,secret,sizeof(secret),&n);
    if(!rc)for(unsigned i=0;i<8;i++){
        unsigned ch=i<n?secret[i]:' ';
        if(ch<32u||ch>126u){rc=IFS_FS_INVALID;break;}
        password[i]=(uint8_t)upper((char)ch);
    }
    wipe(secret,sizeof(secret));
    if(rc)wipe(password,8);
    return rc;
}
static int authorize(Volume *v,File *f,unsigned operation)
{
    unsigned mode=password_mode(v,f);
    if(!(mode&operation))return IFS_FS_OK;
    char scope[17]="/";if(f)canonical_path(f,scope);
    uint8_t supplied[8];int rc=request_password(v,scope,IFS_FS_CREDENTIAL_AUTH,supplied);
    if(rc)return rc;
    unsigned slot=f?f->password_slot:v->label_slot;
    const uint8_t *d=v->dir+(slot-1u)*32u;unsigned different=0;
    for(unsigned i=0;i<8;i++)different|=supplied[i]^(d[23u-i]^d[13]);
    wipe(supplied,8);
    return different?IFS_FS_ACCESS:IFS_FS_OK;
}
/* Native CP/M Plus date entries cover three preceding directory
 * records. The first four bytes encode creation or access, the next
 * four modification; the final two are password/reserved data.
 * CP/M stores local civil time without a zone. Common has no timezone
 * callback, so conversion uses a documented UTC convention. */
static const uint8_t *stamp(const Volume *v,unsigned slot)
{
    unsigned date=slot|3u;
    if(slot%4u==3u||date>=v->g.slots||v->dir[date*32u]!=0x21u)return NULL;
    return v->dir+date*32u+1u+(slot%4u)*10u;
}
static int stamp_time(const uint8_t *p,int64_t *out)
{
    unsigned days=(unsigned)p[0]|((unsigned)p[1]<<8);
    unsigned hour=(p[2]>>4)*10u+(p[2]&15u),min=(p[3]>>4)*10u+(p[3]&15u);
    if(!days){if(p[2]||p[3])return IFS_FS_CORRUPT;*out=0;return IFS_FS_OK;}
    if((p[2]&15u)>9||(p[3]&15u)>9||hour>23||min>59)return IFS_FS_CORRUPT;
    *out=((INT64_C(2922)+days-1)*86400+hour*3600+min*60)*INT64_C(1000000000);
    return IFS_FS_OK;
}
static uint32_t attributes(Volume *v,File *f)
{
    uint32_t bits=0;
    for(unsigned slot=f->first_slot;slot;slot=v->next_slot[slot-1u]){unsigned i=slot-1u;
        const uint8_t *d=v->dir+i*32u;
        for(unsigned j=0;j<4;j++)if(d[1+j]&128u)bits|=1u<<j;
        for(unsigned j=0;j<3;j++)if(d[9+j]&128u)bits|=1u<<(8+j);
    }
    unsigned pw=password_mode(v,f);
    if(pw&0x20u)bits|=2048u;
    if(pw&0x40u)bits|=4096u;
    if(pw&0x80u)bits|=8192u;
    return bits;
}
/* DateStamper has a 1970..2069 BCD year window and minute precision.
 * Its non-clock counter encoding is not representable as an epoch time. */
static unsigned month_days(unsigned year,unsigned month)
{
    static const uint8_t days[]={31,28,31,30,31,30,31,31,30,31,30,31};
    return days[month-1]+(month==2&&year%4==0&&(year%100!=0||year%400==0));
}
static int ds_time(const uint8_t *p,int64_t *out)
{
    if(!(p[0]|p[1]|p[2]|p[3]|p[4])){*out=0;return IFS_FS_OK;}
    if(p[3]&128u)return IFS_FS_UNSUPPORTED;
    unsigned a[5];for(unsigned i=0;i<5;i++){if((p[i]&15u)>9||(p[i]>>4)>9)return IFS_FS_CORRUPT;a[i]=(p[i]>>4)*10u+(p[i]&15u);}
    unsigned year=a[0]+(a[0]>=70?1900:2000);
    if(!a[1]||a[1]>12||!a[2]||a[2]>month_days(year,a[1])||a[3]>23||a[4]>59)return IFS_FS_CORRUPT;
    uint64_t day=0;for(unsigned y=1970;y<year;y++)day+=365+(y%4==0&&(y%100!=0||y%400==0));
    for(unsigned m=1;m<a[1];m++)day+=month_days(year,m);
    day+=a[2]-1;
    *out=(int64_t)(day*86400u+a[3]*3600u+a[4]*60u)*INT64_C(1000000000);
    return IFS_FS_OK;
}
static int get_metadata(void *volume,const char *path,IfsFsMetadataV2 *m)
{
    Volume *v=volume;unsigned u;File *f;
    if(!m||m->structure_bytes<sizeof(*m))return IFS_FS_INVALID;
    int rc=resolve(v,path,&u,&f);if(rc)return rc;
    *m=(IfsFsMetadataV2){.structure_bytes=sizeof(*m),.mask=IFS_FS_METADATA_MODE,
        .mode=f?0100666u:0040555u};
    if(!f)return IFS_FS_OK;
    m->mask|=IFS_FS_METADATA_ATTRIBUTES;
    m->attributes=attributes(v,f);if(m->attributes&256u)m->mode&=~0222u;
    unsigned first=v->g.slots,lowest=MAX_EXTENTS;
    for(unsigned slot=f->first_slot;slot;slot=v->next_slot[slot-1u]){
        unsigned i=slot-1u;if(v->slot_group[i]<lowest){first=i;lowest=v->slot_group[i];}
    }
    if(v->ds_owner&&first<v->g.slots){
        const uint8_t *d=v->ds+first*16u;
        rc=ds_time(d,&m->created_ns);if(!rc)rc=ds_time(d+5,&m->accessed_ns);if(!rc)rc=ds_time(d+10,&m->modified_ns);
        if(rc)return rc;
        m->mask|=IFS_FS_METADATA_CREATED|IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_MODIFIED;return IFS_FS_OK;
    }
    const uint8_t *p=first<v->g.slots?stamp(v,first):NULL;
    if(p){
        int64_t ca,modified;rc=stamp_time(p,&ca);if(!rc)rc=stamp_time(p+4,&modified);if(rc)return rc;
        int creation=!v->label_slot||(v->dir[(v->label_slot-1u)*32u+12]&16u);
        if(creation)m->created_ns=ca;else m->accessed_ns=ca;
        m->modified_ns=modified;m->mask|=IFS_FS_METADATA_MODIFIED|
            (creation?IFS_FS_METADATA_CREATED:IFS_FS_METADATA_ACCESSED);
    }
    return IFS_FS_OK;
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
    if(f){rc=entry(e,f->name,IFS_FS_ENTRY_FILE,f->size);if(!rc)e->attributes=attributes(volume,f);return rc;}
    if(user==32u)return entry(e,"/",IFS_FS_ENTRY_DIRECTORY,0);
    char name[3];area(user,name);return entry(e,name,IFS_FS_ENTRY_DIRECTORY,0);
}
static int list_path(void *volume,const char *path,uint32_t index,IfsFsEntryV2 *e)
{
    Volume *v=volume;unsigned user;File *f;int rc=resolve(v,path,&user,&f);if(rc)return rc;
    if(f)return IFS_FS_INVALID;
    /* The 16 logical user areas are an interface namespace, not on-disk
     * hierarchical directories or invented file records. */
    if(user==32u){
        if(index>=user_count(&v->g))return IFS_FS_END;
        char name[3];area(index,name);return entry(e,name,IFS_FS_ENTRY_DIRECTORY,0);
    }
    for(unsigned i=0;i<v->count;i++)if(v->files[i].user==user){
        if(!index){rc=entry(e,v->files[i].name,IFS_FS_ENTRY_FILE,v->files[i].size);if(!rc)e->attributes=attributes(v,&v->files[i]);return rc;}
        index--;
    }
    return IFS_FS_END;
}
static int read_path(void *volume,const char *path,uint64_t offset,void *destination,uint32_t length)
{
    Volume *v=volume;unsigned user;File *f;int rc=resolve(v,path,&user,&f);if(rc)return rc;
    if(!f||(!destination&&length)||offset>f->size||length>f->size-offset)return IFS_FS_INVALID;
    rc=authorize(v,f,0x80u);if(rc)return rc;
    uint8_t *out=destination;
    while(length){
        unsigned skip=(unsigned)(offset%v->g.block);
        unsigned physical=file_block(v,f,(unsigned)(offset/v->g.block)),n=v->g.block-skip;
        if(physical>=v->g.blocks)return IFS_FS_CORRUPT;
        if(n>length)n=length;
        if(physical) {
            rc=data_read(v,(uint64_t)physical*v->g.block+skip,out,n);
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
    if(at<v->g.base){*end=v->g.base;return IFS_FS_SPACE_RESERVED;}
    if(at>=v->g.medium_end){*end=v->g.bytes;return IFS_FS_SPACE_RESERVED;}
    uint64_t physical=(at-v->g.base)/v->g.sector;
    uint64_t logical=(physical/v->g.sectors)*v->g.sectors+v->g.inverse[physical%v->g.sectors];
    uint64_t relative=logical*v->g.sector+(at-v->g.base)%v->g.sector;
    *end=v->g.base+(physical+1)*v->g.sector;
    if(*end>v->g.bytes)*end=v->g.bytes;
    unsigned b=(unsigned)(relative/v->g.block);
    if(b>=v->g.blocks)return IFS_FS_SPACE_RESERVED;
    return bit(v->allocated,b)?IFS_FS_SPACE_ALLOCATED:IFS_FS_SPACE_FREE;
}
static int allocation(void *volume,uint64_t first,IfsFsAllocationRangeV2 *out,uint32_t cap,uint32_t *written)
{
    Volume *v=volume;
    if(!written)return IFS_FS_INVALID;
    *written=0;
    if(!v||!out||!cap||first>v->g.bytes)return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    if(first==v->g.bytes)return IFS_FS_END;
    while(first<v->g.bytes&&*written<cap) {
        uint64_t end;unsigned state=space_state(v,first,&end);
        while(end<v->g.bytes) {
            uint64_t next;if(space_state(v,end,&next)!=state)break;end=next;
        }
        out[(*written)++]=(IfsFsAllocationRangeV2){first,end-first,state,0};first=end;
    }
    return IFS_FS_OK;
}
#ifndef IFS_FREESTANDING
static void copy(void *dst,const void *src,size_t n)
{uint8_t *d=dst;const uint8_t *s=src;while(n--)*d++=*s++;}
static int writable(Volume *v)
{
    if(!v)return IFS_FS_INVALID;
    if(v->stale)return IFS_FS_BUSY;
    if(v->host->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    return IFS_FS_OK;
}
static int encode_path(Volume *v,const char *path,unsigned *user,uint8_t name[11])
{
    if(!path||path[0]!='/'||!path[1]||!path[2]||path[3]!='/')return IFS_FS_INVALID;
    if(path[1]<'0'||path[1]>'3'||path[2]<'0'||path[2]>'9')return IFS_FS_INVALID;
    *user=(unsigned)(path[1]-'0')*10u+(unsigned)(path[2]-'0');
    if(*user>=user_count(&v->g))return IFS_FS_INVALID;
    for(unsigned i=0;i<11;i++)name[i]=' ';
    unsigned n=0,ext=0;int dot=0;
    for(const char *p=path+4;*p;p++) {
        if(*p=='.'&&!dot&&n){dot=1;continue;}
        if(!valid_char((unsigned char)*p)&&!(*p==' '&&(dot||n)))return IFS_FS_INVALID;
        if(!dot){if(n==8)return IFS_FS_INVALID;name[n++]=(uint8_t)upper(*p);}
        else {if(ext==3)return IFS_FS_INVALID;name[8+ext++]=(uint8_t)upper(*p);}
    }
    return n&&name[n-1]!=' '&&(!dot||(ext&&name[8+ext-1]!=' '))?IFS_FS_OK:IFS_FS_INVALID;
}
static int protected_file(Volume *v,File *f)
{
    if(v->ds_owner==(unsigned)(f-v->files)+1u)return 1;
    for(unsigned slot=f->first_slot;slot;slot=v->next_slot[slot-1u])if(v->dir[(slot-1u)*32u+9]&128u)return 1;
    return 0;
}
/* CP/M is unjournalled. Stage data in currently unowned blocks, flush,
 * then publish the directory. A failed publication fences the mount;
 * no fictitious atomicity is promised across physical sectors. */
static int encode_ds_time(int64_t ns,uint8_t *p)
{
    if(!ns){zero(p,5);return IFS_FS_OK;}
    if(ns<0)return IFS_FS_INVALID;
    uint64_t sec=(uint64_t)ns/UINT64_C(1000000000),day=sec/86400u;
    unsigned y=1970,m=1;
    while(y<=2069){unsigned n=365+(y%4==0&&(y%100!=0||y%400==0));if(day<n)break;day-=n;y++;}
    if(y>2069)return IFS_FS_INVALID;
    while(day>=month_days(y,m)){day-=month_days(y,m);m++;}
    unsigned a[5]={y%100,m,(unsigned)day+1,(unsigned)(sec/3600u%24u),(unsigned)(sec/60u%60u)};
    for(unsigned i=0;i<5;i++)p[i]=(uint8_t)((a[i]/10u)*16u+a[i]%10u);
    return IFS_FS_OK;
}
static int file_record(Volume *v,const uint8_t *d){return d[0]<user_count(&v->g);}
static int same_record(const uint8_t *a,const uint8_t *b)
{
    if(a[0]!=b[0])return 0;
    for(unsigned j=1;j<=11;j++)if((a[j]&127u)!=(b[j]&127u))return 0;
    return 1;
}
static void ds_checksums(uint8_t *d,unsigned bytes)
{
    const char sig[]="!!!TIME";
    for(unsigned at=0;at<bytes;at+=128u){
        for(unsigned j=0;j<7;j++)d[at+j*16+15]=(uint8_t)sig[j];
        unsigned sum=0;for(unsigned j=0;j<127;j++)sum+=d[at+j];
        d[at+127]=(uint8_t)sum;
    }
}
static void discard_undo(Volume *v)
{
    while(v->undo){UndoBlock *p=v->undo;v->undo=p->next;v->host->release(v->host->context,p);}
}
static void begin_rollback(Volume *v)
{
    if(v->rollback_ready)return;
    copy(v->rollback_dir,v->dir,v->g.slots*32u);
    v->rollback_bytes=v->ds_bytes;
    if(v->ds_bytes)copy(v->rollback_ds,v->ds,v->ds_bytes);
    v->rollback_ready=1;v->stale=1;
}
/* Publish only changed native sectors. The same bounded traversal reads
 * them back after the durable barrier. Unchanged media remains covered
 * by the exclusive host lease and the independent full CHECK operation. */
static int transfer_changed(Volume *v,uint64_t base,const uint8_t *old,const uint8_t *now,unsigned bytes,int verify_only)
{
    uint8_t verify[MAX_BLOCK];
    for(unsigned at=0;at<bytes;){
        unsigned n=bytes-at;if(n>v->g.sector)n=v->g.sector;
        if(!equal(old+at,now+at,n)){
            /* Coalesce adjacent changed sectors on linear media, bounded
             * by the verification buffer. Common handles host alignment. */
            if(v->g.linear)while(at+n<bytes&&n<sizeof verify){
                unsigned more=bytes-at-n;if(more>v->g.sector)more=v->g.sector;
                if(more>sizeof verify-n||equal(old+at+n,now+at+n,more))break;
                n+=more;
            }
            int rc=verify_only?data_read(v,base+at,verify,n):data_write(v,base+at,now+at,n);
            if(rc)return rc;
            if(verify_only&&!equal(verify,now+at,n))return IFS_FS_CORRUPT;
        }
        at+=n;
    }
    return IFS_FS_OK;
}
/* Namespace topology changes rebuild the index from the verified new
 * directory bytes, not from another media read. Stable identities and
 * extent groups take an exact allocation delta, retaining both indices.
 * Failed accounting leaves the mount stale and repair rebuilds from disk. */
static int refresh_published(Volume *v,const uint8_t *dir,const uint8_t *dates)
{
    unsigned bytes=dir_bytes(&v->g);
    uint8_t dirty[(MAX_SLOTS+7u)/8u];zero(dirty,sizeof dirty);
    for(unsigned i=0;i<v->g.slots;i++){
        const uint8_t *old=v->dir+i*32u,*now=dir+i*32u;
        if(equal(old,now,32))continue;
        if(!v->slot_owner[i]||!file_record(v,now)||!same_record(old,now)||
           record_extent(now)/v->g.factor!=v->slot_group[i]||v->slot_owner[i]==v->ds_owner){
            copy(v->dir,dir,bytes);return decode_cached(v);
        }
        int rc=validate_record(v,i,now);if(rc)return rc;
        mark(dirty,v->slot_owner[i]-1u,1);
    }
    for(unsigned i=0;i<v->g.slots;i++){
        const uint8_t *old=v->dir+i*32u,*now=dir+i*32u;
        if(equal(old,now,32))continue;
        for(unsigned k=0;k<v->g.pointers;k++){
            unsigned b=pointer(v,old,k);if(b){mark(v->allocated,b,0);v->used--;}
        }
    }
    for(unsigned i=0;i<v->g.slots;i++)if(!equal(v->dir+i*32u,dir+i*32u,32)){
        int rc=claim_blocks(v,i,dir+i*32u);if(rc)return rc;
    }
    copy(v->dir,dir,bytes);
    for(unsigned f=0;f<v->count;f++)if(bit(dirty,f)){
        File *file=&v->files[f];file->size=0;
        for(unsigned link=file->first_slot;link;link=v->next_slot[link-1u]){
            unsigned i=link-1u;uint32_t end=v->slot_group[i]*v->g.extent+record_size(v,v->dir+i*32u);
            if(end>file->size)file->size=end;
        }
    }
    if(v->ds_owner)copy(v->ds,dates,v->ds_bytes);
    return IFS_FS_OK;
}
static int publish_dates(Volume *v,const uint8_t *dir,const uint8_t *override,unsigned modified)
{
    uint8_t dates[date_bytes(&v->g)];
    if(v->ds_owner){
        copy(dates,override?override:v->ds,v->ds_bytes);
        if(!override)for(unsigned i=0;i<v->g.slots;i++){
            const uint8_t *old=v->dir+i*32u,*now=dir+i*32u;
            uint8_t *date=dates+i*16u;
            if(!file_record(v,now)){if(file_record(v,old))zero(date,15);continue;}
            if(v->slot_owner[i]==v->ds_owner)continue;
            unsigned from=v->g.slots;
            if(file_record(v,old)&&(same_record(old,now)||equal(old+12,now+12,20)))from=i;
            else for(unsigned j=0;j<v->g.slots;j++)if(file_record(v,v->dir+j*32u)&&same_record(v->dir+j*32u,now)){
                from=j;if(v->slot_group[j]==record_extent(now)/v->g.factor)break;
            }
            if(from<v->g.slots)copy(date,v->ds+from*16u,15);else zero(date,15);
            if(v->host->realtime_ns&&(from==v->g.slots||(modified&&from<v->g.slots&&v->slot_owner[from]==modified))){
                uint64_t clock=v->host->realtime_ns(v->host->context);if(clock>INT64_MAX)return IFS_FS_INVALID;
                int rc=IFS_FS_OK;
                if(from==v->g.slots)rc=encode_ds_time((int64_t)clock,date);
                if(!rc)rc=encode_ds_time((int64_t)clock,date+10);
                if(rc)return rc;
            }
        }
        ds_checksums(dates,v->ds_bytes);
    }
    begin_rollback(v);
    int rc=IFS_FS_OK;
    if(v->ds_owner&&!equal(v->ds,dates,v->ds_bytes)){
        uint64_t base=(uint64_t)v->g.dir_blocks*v->g.block;
        rc=transfer_changed(v,base,v->ds,dates,v->ds_bytes,0);
        if(!rc&&v->host->flush(v->host->context))rc=IFS_FS_IO_ERROR;
        if(!rc)rc=transfer_changed(v,base,v->ds,dates,v->ds_bytes,1);
    }
    if(!rc)rc=transfer_changed(v,0,v->dir,dir,dir_bytes(&v->g),0);
    if(!rc&&v->host->flush(v->host->context))rc=IFS_FS_IO_ERROR;
    if(!rc)rc=transfer_changed(v,0,v->dir,dir,dir_bytes(&v->g),1);
    if(!rc)rc=refresh_published(v,dir,dates);
    if(!rc){v->stale=0;v->rollback_ready=0;discard_undo(v);v->generation++;}
    return rc;
}
/* Restore original in-place data, then the verified pre-publication
 * directory and DateStamper records
 * while the exclusive lease and original in-memory snapshot still exist.
 * No claim of power-loss journalling is made for native CP/M. */
static int recover_volume(void *volume,uint32_t flags,uint64_t *repaired)
{
    Volume *v=volume;if(!v||!repaired||flags)return IFS_FS_INVALID;
    *repaired=0;
    if(v->host->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    if(!v->stale){Volume *fresh;int rc=load(v->host,&fresh);if(!rc)v->host->release(v->host->context,fresh);return rc;}
    if(!v->rollback_ready)return IFS_FS_CORRUPT;
    int rc=IFS_FS_OK;
    for(UndoBlock *p=v->undo;p&&!rc;p=p->next)rc=data_write(v,(uint64_t)p->block*v->g.block,p->data,v->g.block);
    if(!rc&&v->rollback_bytes)rc=data_write(v,(uint64_t)v->g.dir_blocks*v->g.block,v->rollback_ds,v->rollback_bytes);
    if(!rc&&v->host->flush(v->host->context))rc=IFS_FS_IO_ERROR;
    if(!rc)rc=data_write(v,0,v->rollback_dir,v->g.slots*32u);
    if(!rc&&v->host->flush(v->host->context))rc=IFS_FS_IO_ERROR;
    if(!rc)rc=decode(v);
    if(!rc){v->stale=0;v->rollback_ready=0;discard_undo(v);v->generation++;*repaired=1;}
    return rc;
}
static int publish(Volume *v,const uint8_t *dir){return publish_dates(v,dir,NULL,0);}
static uint8_t *mutable_stamp(Volume *v,uint8_t *dir,unsigned slot)
{
    unsigned date=slot|3u;
    if(slot%4u==3u||date>=v->g.slots||dir[date*32u]!=0x21u)return NULL;
    return dir+date*32u+1u+(slot%4u)*10u;
}
static int encode_time(int64_t ns,uint8_t *p)
{
    if(!ns){zero(p,4);return IFS_FS_OK;}
    int64_t sec=ns/INT64_C(1000000000);
    if(ns<0||sec<INT64_C(2922)*86400)return IFS_FS_INVALID;
    uint64_t days=(uint64_t)sec/86400-2922+1;
    if(days>65535)return IFS_FS_INVALID;
    unsigned hour=(unsigned)(sec/3600%24),min=(unsigned)(sec/60%60);
    p[0]=(uint8_t)days;p[1]=(uint8_t)(days>>8);
    p[2]=(uint8_t)((hour/10)*16+hour%10);p[3]=(uint8_t)((min/10)*16+min%10);
    return IFS_FS_OK;
}
static void clear_stamp(Volume *v,uint8_t *dir,unsigned slot)
{uint8_t *p=mutable_stamp(v,dir,slot);if(p)zero(p,10);}
static int update_stamp(Volume *v,uint8_t *dir,unsigned slot,const uint8_t *old,int fresh)
{
    uint8_t *p=mutable_stamp(v,dir,slot);if(!p)return IFS_FS_OK;
    if(old)copy(p,old,10);else zero(p,10);
    if(v->host->realtime_ns){
        uint64_t now=v->host->realtime_ns(v->host->context);
        if(now>INT64_MAX)return IFS_FS_INVALID;
        if(fresh){int rc=encode_time((int64_t)now,p);if(rc)return rc;}
        return encode_time((int64_t)now,p+4);
    }
    return IFS_FS_OK;
}
static int set_metadata(void *volume,const char *path,const IfsFsMetadataV2 *m)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    const uint32_t time_fields=IFS_FS_METADATA_CREATED|IFS_FS_METADATA_ACCESSED|IFS_FS_METADATA_MODIFIED;
    const uint32_t supported=IFS_FS_METADATA_MODE|IFS_FS_METADATA_ATTRIBUTES|time_fields;
    if(!m||m->structure_bytes<sizeof(*m)||!m->mask||
       (m->mask&~IFS_FS_METADATA_ALL))return IFS_FS_INVALID;
    if(m->mask&~supported)return IFS_FS_UNSUPPORTED;
    unsigned u;File *f;rc=resolve(v,path,&u,&f);if(rc)return rc;if(!f)return IFS_FS_UNSUPPORTED;
    rc=authorize(v,f,0x40u);if(rc)return rc;
    /* CP/M has one native read-only flag, not individual POSIX permissions. */
    if((m->mask&IFS_FS_METADATA_MODE)&&m->mode!=0100666u&&m->mode!=0100444u)
        return IFS_FS_UNSUPPORTED;
    if(m->mask&IFS_FS_METADATA_ATTRIBUTES){
        /* The password mode is exposed for inspection, never changed by
         * attribute assignment. Credentials use the native scoped property. */
        const uint32_t mutable=0x70fu,protection=0x3800u;
        if(m->attributes&~(mutable|protection))return IFS_FS_UNSUPPORTED;
        if((m->attributes&protection)!=(attributes(v,f)&protection))return IFS_FS_UNSUPPORTED;
        if((m->mask&IFS_FS_METADATA_MODE)&&
           (!!(m->attributes&256u)!=(m->mode==0100444u)))return IFS_FS_INVALID;
    }
    const int creation=!v->label_slot||(v->dir[(v->label_slot-1u)*32u+12]&16u);
    if(m->mask&time_fields){
        if(!v->dated&&!v->ds_owner)return IFS_FS_UNSUPPORTED;
        if(!v->ds_owner&&(m->mask&(creation?IFS_FS_METADATA_ACCESSED:IFS_FS_METADATA_CREATED)))
            return IFS_FS_UNSUPPORTED;
    }
    if(v->ds_owner==(unsigned)(f-v->files)+1u)return IFS_FS_ACCESS;
    uint8_t dir[dir_bytes(&v->g)],dates[date_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    if(v->ds_owner)copy(dates,v->ds,v->ds_bytes);
    for(unsigned link=f->first_slot;link;link=v->next_slot[link-1u]){unsigned i=link-1u;
        uint8_t *d=dir+i*32u;
        if(m->mask&IFS_FS_METADATA_MODE){
            if(m->mode&0222u)d[9]&=127u;else d[9]|=128u;
        }
        if(m->mask&IFS_FS_METADATA_ATTRIBUTES){
            for(unsigned j=0;j<4;j++)d[1+j]=(d[1+j]&127u)|((m->attributes&(1u<<j))?128u:0);
            for(unsigned j=0;j<3;j++)d[9+j]=(d[9+j]&127u)|((m->attributes&(1u<<(8+j)))?128u:0);
        }
        if((m->mask&time_fields)&&v->ds_owner){
            uint8_t *p=dates+i*16u;
            if(m->mask&IFS_FS_METADATA_CREATED){rc=encode_ds_time(m->created_ns,p);if(rc)return rc;}
            if(m->mask&IFS_FS_METADATA_ACCESSED){rc=encode_ds_time(m->accessed_ns,p+5);if(rc)return rc;}
            if(m->mask&IFS_FS_METADATA_MODIFIED){rc=encode_ds_time(m->modified_ns,p+10);if(rc)return rc;}
        }else if(m->mask&time_fields){
            uint8_t *p=mutable_stamp(v,dir,i);if(!p)return IFS_FS_UNSUPPORTED;
            if(m->mask&(creation?IFS_FS_METADATA_CREATED:IFS_FS_METADATA_ACCESSED)){
                rc=encode_time(creation?m->created_ns:m->accessed_ns,p);if(rc)return rc;
            }
            if(m->mask&IFS_FS_METADATA_MODIFIED){rc=encode_time(m->modified_ns,p+4);if(rc)return rc;}
        }
    }
    return publish_dates(v,dir,v->ds_owner?dates:NULL,0);
}
static int create(void *volume,const char *path,uint32_t type)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    if(type!=IFS_FS_ENTRY_FILE)return IFS_FS_UNSUPPORTED;
    unsigned user;uint8_t name[11];rc=encode_path(v,path,&user,name);if(rc)return rc;
    if(user==0&&equal(name,(const uint8_t*)"!!!TIME&DAT",11))return IFS_FS_ACCESS;
    File *f;rc=resolve(v,path,&user,&f);if(!rc)return IFS_FS_EXISTS;if(rc!=IFS_FS_NOT_FOUND)return rc;
    uint8_t dir[dir_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    for(unsigned i=0;i<v->g.slots;i++)if(dir[i*32]==0xe5){
        uint8_t *d=dir+i*32;zero(d,32);d[0]=(uint8_t)user;copy(d+1,name,11);
        rc=update_stamp(v,dir,i,NULL,1);if(rc)return rc;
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
    rc=authorize(v,f,0x20u);if(rc)return rc;
    uint8_t dir[dir_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    for(unsigned link=f->first_slot;link;link=v->next_slot[link-1u]){unsigned i=link-1u;dir[i*32u]=0xe5;clear_stamp(v,dir,i);}
    if(f->password_slot){unsigned slot=f->password_slot-1u;zero(dir+slot*32u,32);dir[slot*32u]=0xe5;clear_stamp(v,dir,slot);}
    return publish(v,dir);
}
static int rename_file(void *volume,const char *old,const char *newpath)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    unsigned u,target;File *f,*other;uint8_t name[11];
    rc=encode_path(v,newpath,&target,name);if(rc)return rc;
    if(target==0&&equal(name,(const uint8_t*)"!!!TIME&DAT",11))return IFS_FS_ACCESS;
    rc=resolve(v,old,&u,&f);if(rc)return rc;if(!f)return IFS_FS_UNSUPPORTED;
    if(protected_file(v,f))return IFS_FS_ACCESS;
    rc=authorize(v,f,0x60u);if(rc)return rc;
    rc=resolve(v,newpath,&target,&other);
    if(!rc)return other==f?IFS_FS_OK:IFS_FS_EXISTS;
    if(rc!=IFS_FS_NOT_FOUND)return rc;
    uint8_t dir[dir_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    for(unsigned link=f->first_slot;link;link=v->next_slot[link-1u]){unsigned i=link-1u;
        uint8_t *d=dir+i*32u;d[0]=(uint8_t)target;
        for(unsigned j=0;j<11;j++)d[j+1]=(d[j+1]&128u)|name[j];
    }
    if(f->password_slot){uint8_t *d=dir+(f->password_slot-1u)*32u;d[0]=(uint8_t)(target+16u);copy(d+1,name,11);}
    return publish(v,dir);
}
/* Build a new directory using native EX/S2/RC/LRC records. Preserve
 * unmodified block pointers; allocate only written blocks. A truncate
 * extension uses native sparse pointers and clears any old EOF tail. */
static void set_pointer(Volume *v,uint8_t *d,unsigned i,unsigned block)
{
    if(!v->g.wide)d[16+i]=(uint8_t)block;
    else{d[16+2*i]=(uint8_t)block;d[17+2*i]=(uint8_t)(block>>8);}
}
static void set_extent(Volume *v,uint8_t *d,unsigned group,uint32_t size)
{
    unsigned e=group*v->g.factor;
    if(size)e+=(size-1u)/LOGICAL_EXTENT;
    unsigned tail=size?((size-1u)%LOGICAL_EXTENT)+1u:0;
    d[12]=(uint8_t)(e&31u);d[14]=(uint8_t)(e>>5);
    d[13]=(uint8_t)(v->g.os==CPM22?0u:v->g.os==ISX?(128u-tail%128u)%128u:tail%128u);d[15]=(uint8_t)((tail+127u)/128u);
}
/* Allocate close to the preceding logical block, preferring its successor.
 * If none exists, start at the first data block. Search both sides with
 * bounded unsigned arithmetic, preserving all preflight reservations. */
static unsigned nearby(const Geometry *g,const uint8_t *map,unsigned previous)
{
    if(previous<g->dir_blocks||previous>=g->blocks){
        for(unsigned b=g->dir_blocks;b<g->blocks;b++)if(!bit(map,b))return b;
        return 0;
    }
    for(unsigned d=1;d<g->blocks;d++){
        if(d<g->blocks-previous&&!bit(map,previous+d))return previous+d;
        if(d<=previous-g->dir_blocks&&!bit(map,previous-d))return previous-d;
        if(d>=g->blocks-previous&&d>previous-g->dir_blocks)break;
    }
    return 0;
}
static int change(Volume *v,const char *path,uint64_t offset,const void *src,uint32_t bytes,int trunc)
{
    int rc=writable(v);if(rc)return rc;
    unsigned user;File *f;rc=resolve(v,path,&user,&f);if(rc)return rc;
    if(!f)return IFS_FS_INVALID;
    if(protected_file(v,f))return IFS_FS_ACCESS;
    rc=authorize(v,f,0x40u);if(rc)return rc;
    uint64_t maximum=(uint64_t)v->g.max_extents*LOGICAL_EXTENT;
    if((bytes&&!src)||offset>maximum||bytes>maximum-offset)return IFS_FS_INVALID;
    uint32_t old=f->size,end=(uint32_t)offset+bytes,size=trunc?(uint32_t)offset:(end>old?end:old);
    /* The original CP/M 2.2 BDOS exposes only complete 128-byte records. */
    if(v->g.os==CPM22)size=(size+127u)&~127u;
    if((trunc&&old==size)||(!trunc&&!bytes))return IFS_FS_OK;
    const unsigned block=v->g.block,pointers=v->g.pointers;
    unsigned blocks=(size+block-1)/block,groups=size?(size+v->g.extent-1)/v->g.extent:1;
    uint16_t *next=v->host->allocate(v->host->context,(blocks?blocks:1)*sizeof(*next));
    uint8_t *staged=v->host->allocate(v->host->context,blocks?blocks:1);
    uint8_t *busy=v->host->allocate(v->host->context,bitmap_bytes(&v->g));
    uint8_t *dir=v->host->allocate(v->host->context,v->g.slots*32u);
    uint8_t *data=v->host->allocate(v->host->context,block);
    if(!next||!staged||!busy||!dir||!data){rc=IFS_FS_NO_MEMORY;goto done;}
    copy(dir,v->dir,v->g.slots*32u);copy(busy,v->allocated,bitmap_bytes(&v->g));zero(staged,blocks);
    uint8_t attrs[11],old_stamp[10];zero(old_stamp,10);
    unsigned owner=(unsigned)(f-v->files)+1u,found=0;
    for(unsigned link=f->first_slot;link;link=v->next_slot[link-1u]){unsigned i=link-1u;
        if(!found){copy(attrs,v->dir+i*32u+1,11);const uint8_t *p=stamp(v,i);if(p)copy(old_stamp,p,10);}
        found=1;dir[i*32u]=0xe5;clear_stamp(v,dir,i);
    }
    if(!found){rc=IFS_FS_CORRUPT;goto done;}
    /* Reserve free blocks for genuinely new allocations first. If a
     * full-volume overwrite cannot afford copy-on-write, use the existing
     * allocation with an exact in-memory undo image. No new on-disk format. */
    unsigned needed=0;
    for(unsigned i=0;i<blocks;i++){
        uint32_t lo=i*block,hi=lo+block;
        /* Fill gaps in new logical files: the original BDOS stops at holes. */
        (void)lo;(void)hi;
        if(!file_block(v,f,i))needed++;
    }
    unsigned free_count=v->g.blocks-v->used;
    if(needed>free_count){rc=IFS_FS_NO_SPACE;goto done;}
    unsigned cow_budget=free_count-needed,previous_block=0;
    for(unsigned i=0;i<blocks;i++){
        uint32_t lo=i*block,hi=lo+block;
        unsigned b=file_block(v,f,i);
        int touched=(!trunc&&offset<hi&&end>lo)||!b;
        int clear_tail=(size>old&&old>lo&&old<hi&&b)||(size<old&&size>lo&&size<hi&&b);
        if(touched||clear_tail){
            if(b&&!cow_budget){next[i]=(uint16_t)b;staged[i]=2;previous_block=b;continue;}
            if(b)cow_budget--;
            unsigned fresh=nearby(&v->g,busy,previous_block?previous_block:b);
            if(!fresh){rc=IFS_FS_NO_SPACE;goto done;}
            mark(busy,fresh,1);b=fresh;staged[i]=1;
        } else if(lo>=old)b=0;
        next[i]=(uint16_t)b;if(b)previous_block=b;
    }
    /* New writes materialize zero-filled gaps as native allocated blocks.
     * Imported native sparse extents remain readable through the API. */
    for(unsigned e=0;e<groups;e++){
        unsigned first=e*pointers,stop=first+pointers;if(stop>blocks)stop=blocks;
        int present=e+1==groups;
        for(unsigned i=first;i<stop;i++)present|=next[i]!=0;
        if(!present)continue;
        unsigned slot=slot_for(v,f,e);slot=slot?slot-1u:v->g.slots;
        if(slot==v->g.slots||dir[slot*32]!=0xe5)
            for(slot=0;slot<v->g.slots&&dir[slot*32]!=0xe5;slot++){}
        if(slot==v->g.slots){rc=IFS_FS_NO_SPACE;goto done;}
        uint8_t *d=dir+slot*32;zero(d,32);d[0]=(uint8_t)user;copy(d+1,attrs,11);
        uint32_t n=size>e*v->g.extent?size-e*v->g.extent:0;if(n>v->g.extent)n=v->g.extent;
        set_extent(v,d,e,n);
        d[11]&=127u; /* native archive flag cleared after modification */
        unsigned previous=slot_for(v,f,e);
        const uint8_t *p=previous?stamp(v,previous-1u):NULL;
        rc=update_stamp(v,dir,slot,p?p:old_stamp,0);if(rc)goto done;
        uint8_t *date=mutable_stamp(v,dir,slot);if(date)date[8]=(uint8_t)password_mode(v,f);
        for(unsigned i=first;i<stop;i++)set_pointer(v,d,i-first,next[i]);
    }
    /* Preflight every undo allocation and read before writing anything. */
    for(unsigned i=0;i<blocks;i++)if(staged[i]==2){
        UndoBlock *p=v->host->allocate(v->host->context,sizeof(*p)+block);
        if(!p){rc=IFS_FS_NO_MEMORY;goto done;}
        p->block=next[i];p->next=v->undo;v->undo=p;
        rc=data_read(v,(uint64_t)p->block*block,p->data,block);if(rc)goto done;
    }
    if(v->undo)begin_rollback(v);
    /* Every destination is reserved before any data write. */
    for(unsigned i=0;i<blocks;i++)if(staged[i]){
        uint32_t lo=i*block,hi=lo+block;zero(data,block);
        unsigned b=file_block(v,f,i);
        if(b&&lo<old){
            unsigned keep=old-lo;if(keep>block)keep=block;
            rc=data_read(v,(uint64_t)b*block,data,keep);if(rc)goto done;
        }
        if(!trunc&&offset<hi&&end>lo){
            uint32_t a=offset>lo?(uint32_t)offset:lo,z=end<hi?end:hi;
            copy(data+a-lo,(const uint8_t*)src+a-(uint32_t)offset,z-a);
        }
        if(size<hi)zero(data+size-lo,hi-size);
        rc=data_write(v,(uint64_t)next[i]*block,data,block);if(rc)goto done;
    }
    if(v->host->flush(v->host->context)){rc=IFS_FS_IO_ERROR;goto done;}
    rc=publish_dates(v,dir,NULL,owner);
done:
    if(!v->stale)discard_undo(v);
    if(next)v->host->release(v->host->context,next);
    if(staged)v->host->release(v->host->context,staged);
    if(busy)v->host->release(v->host->context,busy);
    if(dir)v->host->release(v->host->context,dir);
    if(data)v->host->release(v->host->context,data);
    return rc;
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
    const uint8_t *spec=(variant==1||variant==5)?spec180:(variant==2||variant==6)?spec720:NULL;
    Geometry g;
    if(variant==4||variant==7||variant==8){const void *options;uint32_t n;int rc=ifs_fs_host_options_v2(h,"cpm",&options,&n);
        if(rc)return IFS_FS_UNSUPPORTED;
        rc=parse_diskdef(options,n,h->volume_bytes,&g);if(rc)return rc;
    }else if(!spec||parse_spec(spec,h->volume_bytes,&g))return IFS_FS_UNSUPPORTED;
    unsigned label_len=0;
    if(label)while(label[label_len]){
        if(label_len>=11||(label[label_len]!=' '&&!valid_char((unsigned char)label[label_len])))return IFS_FS_INVALID;
        label_len++;
    }
    if(h->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    uint8_t boot[512],dir[dir_bytes(&g)];zero(boot,sizeof(boot));
    if(spec){boot[0]=0xeb;copy(boot+0x2b,"CP/M",4);copy(boot+0x33,"DSK",3);
        copy(boot+0x7c,"CP/M",4);copy(boot+128,spec,8);}
    for(unsigned i=0;i<sizeof(dir);i++)dir[i]=0xe5;
    if(label_len&&g.os!=CPM3)return IFS_FS_UNSUPPORTED;
    if(variant==8&&g.os!=CPM3&&g.os!=P2DOS)return IFS_FS_UNSUPPORTED;
    if(variant==5||variant==6||variant==8){
        if(g.slots%4u)return IFS_FS_UNSUPPORTED;
        for(unsigned i=3;i<g.slots;i+=4){zero(dir+i*32u,32);dir[i*32u]=0x21;}
    }
    if(label_len){zero(dir,32);dir[0]=0x20;dir[12]=(uint8_t)((variant==5||variant==6||variant==8)?17:1);
        for(unsigned i=0;i<11;i++)dir[i+1]=(uint8_t)(i<label_len?upper(label[i]):' ');
    }
    /* Invalidate the old identity before replacing allocation metadata. */
    uint8_t invalid[512];zero(invalid,sizeof(invalid));
    Volume *temporary=allocate_volume(h,&g);if(!temporary)return IFS_FS_NO_MEMORY;
    if(variant==7){
        unsigned bytes=date_bytes(&g),blocks=(bytes+g.block-1u)/g.block;
        if(g.os==CPM3||g.os==P2DOS||g.dir_blocks+blocks>g.blocks||((bytes+g.extent-1u)/g.extent)>g.slots){h->release(h->context,temporary);return IFS_FS_UNSUPPORTED;}
        for(unsigned group=0;group<(bytes+g.extent-1u)/g.extent;group++){
            uint8_t *d=dir+group*32u;zero(d,32);copy(d+1,"!!!TIME&DAT",11);
            unsigned length=bytes-group*g.extent;if(length>g.extent)length=g.extent;
            set_extent(temporary,d,group,length);
            unsigned count=(length+g.block-1u)/g.block;
            for(unsigned i=0;i<count;i++)set_pointer(temporary,d,i,g.dir_blocks+group*g.pointers+i);
        }
        temporary->ds_bytes=bytes;ds_checksums(temporary->ds,bytes);
    }
    int rc=spec?ifs_fs_host_write_bytes_v2(h,0,invalid,sizeof(invalid)):IFS_FS_OK;
    if(!rc&&h->flush(h->context))rc=IFS_FS_IO_ERROR;
    if(!rc&&variant==7)rc=data_write(temporary,(uint64_t)g.dir_blocks*g.block,temporary->ds,temporary->ds_bytes);
    if(!rc)rc=data_write(temporary,0,dir,g.slots*32u);
    if(!rc&&h->flush(h->context))rc=IFS_FS_IO_ERROR;
    if(!rc&&spec)rc=ifs_fs_host_write_bytes_v2(h,0,boot,sizeof(boot));
    if(!rc&&h->flush(h->context))rc=IFS_FS_IO_ERROR;
    h->release(h->context,temporary);return rc;
}
#endif
/* Logical holes use the canonical Common V2 hole flag. */
static int map_file(void *volume,const char *path,uint64_t first,IfsFsExtentV2 *out,uint32_t cap,uint32_t *written)
{
    if(!written)return IFS_FS_INVALID;
    *written=0;if(!out||!cap)return IFS_FS_INVALID;
    Volume *v=volume;unsigned u;File *f;int rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f)return IFS_FS_INVALID;
    rc=authorize(v,f,0x80u);if(rc)return rc;
    /* Emit complete logical coverage, with explicit holes instead of
     * fabricated physical ranges. Merge only consecutive native blocks
     * or consecutive hole ranges. Skewed media exposes physical sectors. */
    uint64_t index=0,at=0;int linear=v->g.linear;
    while(at<f->size&&*written<cap){
        unsigned b=file_block(v,f,(unsigned)(at/v->g.block));
        uint64_t n=v->g.block-at%v->g.block,physical=0;
        uint32_t flags=b?0:IFS_FS_EXTENT_HOLE;
        if(b){
            physical=data_offset(&v->g,(uint64_t)b*v->g.block+at%v->g.block);
            if(!linear)n=v->g.sector-at%v->g.sector;
        }
        if(n>f->size-at)n=f->size-at;
        if(!b||linear)while(at+n<f->size){
            unsigned next=file_block(v,f,(unsigned)((at+n)/v->g.block));
            if(b?(!next||next!=b+n/v->g.block):next!=0)break;
            uint64_t more=v->g.block;if(more>f->size-at-n)more=f->size-at-n;
            n+=more;
        }
        if(index++>=first)out[(*written)++]=(IfsFsExtentV2){at,physical,n,flags,0};
        at+=n;
    }
    return *written?IFS_FS_OK:IFS_FS_END;
}
#ifndef IFS_FREESTANDING
typedef struct {
    unsigned kind;
    uint64_t generation;
    unsigned blocks,allocated,start,done,gap;
    uint32_t size;
    char path[17];
    /* One byte per logical block records holes. The proof contains only
     * allocated bytes, in logical order, including the short final block. */
    uint8_t payload[];
} Plan;
/* Allocation-order fragmentation ignores genuine sparse holes. Both
 * single-file and volume planning must make the same determination. */
static int allocation_order(Volume *v,File *f,unsigned blocks,unsigned *start,unsigned *count)
{
    int fragmented=0;*start=*count=0;
    for(unsigned i=0;i<blocks;i++){
        unsigned b=file_block(v,f,i);if(!b)continue;
        if(!*count)*start=b;
        if(b!=*start+*count)fragmented=1;
        ++*count;
    }
    return fragmented;
}
static int growth_free(const Volume *v,const uint8_t *map,unsigned at,unsigned gap)
{
    if(at>v->g.blocks || gap>v->g.blocks-at)return 0;
    for(unsigned i=0;i<gap;i++)if(bit(map,at+i))return 0;
    return 1;
}
static int plan_one(void *volume,const char *path,uint32_t policy,void **out,const uint8_t *busy)
{
    if(!out)return IFS_FS_INVALID;
    *out=NULL;Volume *v=volume;if(!v||(policy!=0&&policy!=10))return IFS_FS_INVALID;
    if(v->plan)return IFS_FS_BUSY;
    unsigned u;File *f;int rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f)return IFS_FS_INVALID;
    if(v->ds_owner==(unsigned)(f-v->files)+1u)return IFS_FS_ACCESS;
    rc=authorize(v,f,0x80u);if(rc)return rc;
    unsigned blocks=(f->size+v->g.block-1)/v->g.block,start=0,count=0;
    int fragmented=allocation_order(v,f,blocks,&start,&count);
    const unsigned gap=policy?(count+9u)/10u:0;
    if(gap&&!growth_free(v,busy?busy:v->allocated,start+count,gap))fragmented=1;
    if(fragmented){
        /* The smallest suitable run leaves larger holes available for
         * pending relocations. Never use a block still owned by the source. */
        unsigned best=v->g.blocks+1u;start=0;
        const uint8_t *map=busy?busy:v->allocated;
        for(unsigned i=v->g.dir_blocks;i<v->g.blocks;){
            if(bit(map,i)){i++;continue;}
            unsigned first=i++;
            while(i<v->g.blocks&&!bit(map,i))i++;
            unsigned run=i-first;
            if(run>=count+gap&&run<best){start=first;best=run;if(run==count+gap)break;}
        }
        if(!start)return IFS_FS_NO_SPACE;
    }
    size_t proof=(size_t)count*v->g.block;
    Plan *p=v->host->allocate(v->host->context,sizeof(*p)+blocks+proof);
    if(!p)return IFS_FS_NO_MEMORY;
    zero(p,sizeof(*p));p->size=f->size;p->blocks=blocks;p->allocated=count;
    p->generation=v->generation;p->start=start;p->done=!fragmented;p->gap=gap;
    unsigned n=0;while(path[n]&&n<sizeof(p->path)-1){p->path[n]=path[n];n++;}
    if(path[n]){v->host->release(v->host->context,p);return IFS_FS_INVALID;}
    uint8_t *data=p->payload+blocks;unsigned rank=0;
    for(unsigned i=0;i<blocks;i++){
        unsigned block=file_block(v,f,i);p->payload[i]=(uint8_t)(block!=0);
        if(!block)continue;
        unsigned bytes=p->size-i*v->g.block;if(bytes>v->g.block)bytes=v->g.block;
        zero(data+(size_t)rank*v->g.block,v->g.block);
        rc=data_read(v,(uint64_t)block*v->g.block,data+(size_t)rank*v->g.block,bytes);
        if(rc){v->host->release(v->host->context,p);return rc;}
        rank++;
    }
    v->plan=p;*out=p;return IFS_FS_OK;
}
/* CP/M has no native journal. On linear PCW media update two dense
 * directory extents in their own native sector order. The first record
 * remains readable together with the old continuation if power is lost.
 * No temporary directory entry, reserved byte or hidden block is used. */
static int two_sectors(Volume *v,File *f,unsigned blocks)
{
    const unsigned group=v->g.pointers;
    if((v->g.variant!=1&&v->g.variant!=2)||!v->g.linear||v->ds_owner||
       v->g.sector!=512||v->host->logical_sector_bytes>v->g.sector||
       v->g.block>2048||blocks<=group||blocks>2*group||f->password_slot||
       protected_file(v,f))return 0;
    unsigned first=slot_for(v,f,0),last=slot_for(v,f,1);
    if(!first||!last||(first-1)/16==(last-1)/16)return 0;
    for(unsigned i=0;i<blocks;i++)if(!file_block(v,f,i))return 0;
    return 1;
}
static int publish_extent(Volume *v,File *f,const uint8_t *dir)
{
    unsigned at=(slot_for(v,f,0)-1u)*32u;
    uint8_t first[8192];
    if(dir_bytes(&v->g)>sizeof(first))return IFS_FS_UNSUPPORTED;
    copy(first,v->dir,dir_bytes(&v->g));copy(first+at,dir+at,32);
    return publish(v,first);
}
/* A completed head points at the start of the new run. Only resume
 * when the complete continuation, including padding, has already been
 * copied beside it. Reject constant-fill evidence and ambiguous matches.
 * This operation is explicit DEFRAG.RECOVER only, never mount or repair. */
static int staged_continuation(Volume *v,File *f,unsigned blocks,int *match)
{
    *match=0;
    unsigned start=file_block(v,f,0),group=v->g.pointers;
    if(start<v->g.dir_blocks||start>=v->g.blocks||blocks>v->g.blocks-start)
        return IFS_FS_OK;
    for(unsigned i=0;i<group;i++)if(file_block(v,f,i)!=start+i)return IFS_FS_OK;
    if(!growth_free(v,v->allocated,start+group,blocks-group))return IFS_FS_OK;
    uint8_t original[2048],staged[2048];
    unsigned varied=0;
    for(unsigned i=group;i<blocks;i++){
        unsigned n=f->size-i*v->g.block;if(n>v->g.block)n=v->g.block;
        unsigned old=file_block(v,f,i);
        zero(original,v->g.block);
        int rc=data_read(v,(uint64_t)old*v->g.block,original,n);if(rc)return rc;
        rc=data_read(v,(uint64_t)(start+i)*v->g.block,staged,v->g.block);if(rc)return rc;
        if(!equal(original,staged,v->g.block))return IFS_FS_OK;
        for(unsigned j=1;j<n;j++)if(original[0]!=original[j]){varied=1;break;}
    }
    *match=(int)varied;return IFS_FS_OK;
}
static int resume_relocation(void *volume,uint32_t flags,uint64_t *repaired)
{
    Volume *v=volume;
    if(!v||!repaired||flags)return IFS_FS_INVALID;
    *repaired=0;
    if(v->host->capabilities&IFS_FS_HOST_READ_ONLY)return IFS_FS_ACCESS;
    if(v->stale)return recover_volume(volume,flags,repaired);
    if(v->plan)return IFS_FS_BUSY;
    Volume *fresh=NULL;int rc=load(v->host,&fresh);if(rc)return rc;
    int same_dir=dir_bytes(&fresh->g)==dir_bytes(&v->g)&&
        fresh->g.block==v->g.block&&fresh->g.base==v->g.base&&
        fresh->g.variant==v->g.variant&&equal(v->dir,fresh->dir,dir_bytes(&v->g));
    v->host->release(v->host->context,fresh);
    if(!same_dir)return IFS_FS_BUSY;
    File *candidate=NULL;
    for(unsigned i=0;i<v->count;i++){
        File *f=v->files+i;
        unsigned blocks=(f->size+v->g.block-1)/v->g.block;
        if(!two_sectors(v,f,blocks))continue;
        int match=0;rc=staged_continuation(v,f,blocks,&match);if(rc)return rc;
        if(!match)continue;
        if(candidate)return IFS_FS_BUSY;
        candidate=f;
    }
    if(!candidate)return IFS_FS_OK;
    rc=authorize(v,candidate,0xc0u);if(rc)return rc;
    unsigned start=file_block(v,candidate,0);
    unsigned blocks=(candidate->size+v->g.block-1)/v->g.block;
    unsigned slot=slot_for(v,candidate,1);
    if(!slot||dir_bytes(&v->g)>8192u)return IFS_FS_CORRUPT;
    uint8_t dir[8192];copy(dir,v->dir,dir_bytes(&v->g));
    for(unsigned i=v->g.pointers;i<blocks;i++)
        set_pointer(v,dir+(slot-1)*32,i-v->g.pointers,start+i);
    rc=publish(v,dir);
    if(!rc)*repaired=1;
    return rc;
}
static int execute_one(void *volume,void *plan,uint64_t *moved)
{
    if(!moved)return IFS_FS_INVALID;
    *moved=0;Volume *v=volume;int rc=writable(v);if(rc)return rc;
    if(!plan||v->plan!=plan)return IFS_FS_INVALID;
    Plan *p=plan;if(p->generation!=v->generation)return IFS_FS_BUSY;
    if(p->done)return IFS_FS_OK;
    unsigned u;File *f;rc=resolve(v,p->path,&u,&f);if(rc)return rc;
    if(!f||f->size!=p->size)return IFS_FS_CORRUPT;
    if(protected_file(v,f))return IFS_FS_ACCESS;
    rc=authorize(v,f,0xc0u);if(rc)return rc;
    uint8_t dir[dir_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    uint8_t *data=p->payload+p->blocks;unsigned rank=0;uint64_t total=0;
    for(unsigned i=0;i<p->blocks;i++){
        unsigned old=file_block(v,f,i);
        if((old!=0)!=p->payload[i])return IFS_FS_CORRUPT;
        if(!old)continue;
        unsigned b=p->start+rank;if(b>=v->g.blocks||bit(v->allocated,b))return IFS_FS_BUSY;
        unsigned slot=slot_for(v,f,i/v->g.pointers);if(!slot)return IFS_FS_CORRUPT;
        set_pointer(v,dir+(slot-1u)*32u,i%v->g.pointers,b);
        unsigned n=p->size-i*v->g.block;if(n>v->g.block)n=v->g.block;
        rc=data_write(v,(uint64_t)b*v->g.block,data+(size_t)rank*v->g.block,v->g.block);
        if(rc)return rc;
        total+=n;rank++;
    }
    if(rank!=p->allocated)return IFS_FS_CORRUPT;
    if(v->host->flush(v->host->context))return IFS_FS_IO_ERROR;
    /* Verify all staged bytes before any directory pointer changes. */
    uint8_t check[MAX_BLOCK];
    for(unsigned j=0;j<rank;j++){
        rc=data_read(v,(uint64_t)(p->start+j)*v->g.block,check,v->g.block);
        if(rc)return rc;
        if(!equal(check,data+(size_t)j*v->g.block,v->g.block))return IFS_FS_CORRUPT;
    }
    if(two_sectors(v,f,p->blocks)){rc=publish_extent(v,f,dir);if(rc)return rc;}
    rc=publish(v,dir);
    if(!rc){p->generation=v->generation;p->done=1;*moved=total;}
    return rc;
}
static int verify_one(void *volume,void *plan)
{
    Volume *v=volume;if(!v||!plan||v->plan!=plan)return IFS_FS_INVALID;
    Plan *p=plan;if(!p->done||p->generation!=v->generation)return IFS_FS_BUSY;
    unsigned u;File *f;int rc=resolve(v,p->path,&u,&f);if(rc)return rc;
    if(!f||f->size!=p->size)return IFS_FS_CORRUPT;
    rc=authorize(v,f,0x80u);if(rc)return rc;
    uint8_t data[MAX_BLOCK];unsigned rank=0;
    for(unsigned i=0;i<p->blocks;i++){
        unsigned b=file_block(v,f,i);
        if(!p->payload[i]){if(b)return IFS_FS_CORRUPT;continue;}
        if(b!=p->start+rank)return IFS_FS_CORRUPT;
        unsigned n=p->size-i*v->g.block;if(n>v->g.block)n=v->g.block;
        rc=data_read(v,(uint64_t)b*v->g.block,data,n);
        if(rc)return rc;
        if(!equal(data,p->payload+p->blocks+(size_t)rank*v->g.block,n))return IFS_FS_CORRUPT;
        rank++;
    }
    if(!growth_free(v,v->allocated,p->start+p->allocated,p->gap))return IFS_FS_CORRUPT;
    return rank==p->allocated?IFS_FS_OK:IFS_FS_CORRUPT;
}
/* A volume plan is an immutable sequence of independently verified
 * file plans. Simulate the free map before any write; each step can
 * reuse only blocks released by an earlier completed publication. */
typedef struct {unsigned kind,count,done;uint64_t generation;Plan *files[];} VolumePlan;
static void free_volume_plan(Volume *v,VolumePlan *p)
{
    for(unsigned i=0;i<p->count;i++)v->host->release(v->host->context,p->files[i]);
    v->host->release(v->host->context,p);
}
static int plan_file(void *volume,const char *path,uint32_t policy,void **out)
{
    if(!out)return IFS_FS_INVALID;
    *out=NULL;Volume *v=volume;if(!v||!path||(policy!=0&&policy!=10))return IFS_FS_INVALID;
    if(v->plan)return IFS_FS_BUSY;
    if(!same(path,"/"))return plan_one(v,path,policy,out,NULL);
    if(v->stale)return IFS_FS_BUSY;
    VolumePlan *p=v->host->allocate(v->host->context,sizeof(*p)+v->count*sizeof(Plan*));
    uint8_t *busy=v->host->allocate(v->host->context,bitmap_bytes(&v->g));
    if(!p||!busy){if(p)v->host->release(v->host->context,p);if(busy)v->host->release(v->host->context,busy);return IFS_FS_NO_MEMORY;}
    zero(p,sizeof(*p));p->kind=1;p->generation=v->generation;
    /* Reserve long extents before shorter files can split the last
     * suitable free run. Stable order also makes replanning repeatable. */
    unsigned *order=v->count?v->host->allocate(v->host->context,v->count*sizeof(*order)):NULL;
    if(v->count&&!order){v->host->release(v->host->context,busy);free_volume_plan(v,p);return IFS_FS_NO_MEMORY;}
    for(unsigned i=0;i<v->count;i++){
        unsigned j=i;
        while(j&&v->files[order[j-1]].size<v->files[i].size){order[j]=order[j-1];j--;}
        order[j]=i;
    }
    copy(busy,v->allocated,bitmap_bytes(&v->g));
    int rc=IFS_FS_OK;
    /* Retry deferred long files immediately after a shorter move opens
     * another hole. Each successful iteration retires exactly one file. */
    unsigned next=0;
    while(next<v->count){
        const unsigned n=next++,i=order[n];
        if(i==v->count)continue;
        order[n]=v->count;
        File *f=&v->files[i];
        if(v->ds_owner==i+1u)continue; /* fixed-format metadata, never relocate */
        unsigned count=0,start=0,blocks=(f->size+v->g.block-1)/v->g.block;
        int fragmented=allocation_order(v,f,blocks,&start,&count);
        unsigned gap=policy?(count+9u)/10u:0;
        if(!count)continue;
        if(!fragmented&&growth_free(v,busy,start+count,gap)){
            for(unsigned j=0;j<gap;j++)mark(busy,start+count+j,1);
            continue;
        }
        if(protected_file(v,f)){rc=IFS_FS_ACCESS;break;}
        rc=authorize(v,f,0xc0u);if(rc)break;
        char pathbuf[17];canonical_path(f,pathbuf);void *one=NULL;
        rc=plan_one(v,pathbuf,policy,&one,busy);
        if(rc==IFS_FS_NO_SPACE){order[n]=i;rc=IFS_FS_OK;continue;}
        if(rc)break;
        next=0;
        Plan *file=one;v->plan=NULL;p->files[p->count++]=file;
        for(unsigned j=0;j<blocks;j++){unsigned b=file_block(v,f,j);if(b)mark(busy,b,0);}
        for(unsigned j=0;j<count+gap;j++)mark(busy,file->start+j,1);
    }
    for(unsigned j=0;j<v->count&&!rc;j++)
        if(order[j]!=v->count)rc=IFS_FS_NO_SPACE;
    if(order)v->host->release(v->host->context,order);
    v->host->release(v->host->context,busy);
    if(rc){free_volume_plan(v,p);return rc;}
    v->plan=p;*out=p;return IFS_FS_OK;
}
static int execute_plan(void *volume,void *plan,uint64_t *moved)
{
    if(!moved)return IFS_FS_INVALID;
    *moved=0;Volume *v=volume;if(!v||!plan||v->plan!=plan)return IFS_FS_INVALID;
    if(!*(const unsigned*)plan)return execute_one(v,plan,moved);
    VolumePlan *p=plan;
    if(p->generation!=v->generation)return IFS_FS_BUSY;
    int rc=writable(v);if(rc)return rc;
    while(p->done<p->count){
        Plan *one=p->files[p->done];one->generation=v->generation;v->plan=one;
        uint64_t n=0;rc=execute_one(v,one,&n);
        if(!rc)rc=verify_one(v,one);
        v->plan=p;p->generation=v->generation;
        *moved+=n;
        if(rc)return rc;
        p->done++;
    }
    return IFS_FS_OK;
}
static int verify_plan(void *volume,void *plan)
{
    Volume *v=volume;if(!v||!plan||v->plan!=plan)return IFS_FS_INVALID;
    if(!*(const unsigned*)plan)return verify_one(v,plan);
    VolumePlan *p=plan;
    if(p->generation!=v->generation||p->done!=p->count)return IFS_FS_BUSY;
    for(unsigned i=0;i<p->count;i++){
        Plan *one=p->files[i];one->generation=v->generation;v->plan=one;
        int rc=verify_one(v,one);v->plan=p;if(rc)return rc;
    }
    return IFS_FS_OK;
}
static void release_plan(void *volume,void *plan)
{
    Volume *v=volume;if(v&&plan&&v->plan==plan){
        v->plan=NULL;
        if(*(const unsigned*)plan)free_volume_plan(v,plan);
        else v->host->release(v->host->context,plan);
    }
}
static int default_profile(IfsFsFormatProfileV2 *p)
{
    if(!p||p->structure_bytes<sizeof(*p))return IFS_FS_INVALID;
    *p=(IfsFsFormatProfileV2){.structure_bytes=sizeof(*p),.flags=IFS_FS_FORMAT_REQUIRE_CHECK|IFS_FS_FORMAT_ACCEPTS_LABEL,
        .format_variant=PROFILE,.probe_variant=PROFILE,.exact_block_bytes=1024,
        .layout=IFS_FS_LAYOUT_MULTI_EXTENT,.minimum_bytes=184320,
        .recommended_bytes=184320,.maximum_bytes=184320};
    return IFS_FS_OK;
}
static int format_choice(uint32_t index,IfsFsFormatChoiceV2 *out)
{
    static const char names[][80]={
        "PCW180",
        "PCW720",
        "PCW180 with CP/M Plus timestamps",
        "PCW720 with CP/M Plus timestamps"
    };
    if(!out||out->structure_bytes<sizeof(*out))return IFS_FS_INVALID;
    if(index>=sizeof(names)/sizeof(names[0]))return IFS_FS_END;
    *out=(IfsFsFormatChoiceV2){.structure_bytes=sizeof(*out),
                               .profile={.structure_bytes=sizeof(out->profile)}};
    IfsFsFormatProfileV2 *p=&out->profile;
    int rc=default_profile(p);
    if(rc)return rc;
    /* Diskdef-dependent formats need their caller's geometry. These
     * four self-describing formats can be offered without host options. */
    p->probe_variant=1u+(index&1u);
    p->format_variant=p->probe_variant+(index>=2u?4u:0u);
    if(index&1u){
        p->exact_block_bytes=2048;
        p->minimum_bytes=p->maximum_bytes=p->recommended_bytes=737280;
    }
    out->alternate_probe_variant=p->probe_variant;
    copy(out->name,names[index],sizeof(out->name));
    return IFS_FS_OK;
}
static const IfsFsFormatChoicesOpsV2 format_profile={
    .base={
        .header={IFS_FS_GROUP_ABI_V2,sizeof(IfsFsFormatChoicesOpsV2),
                 IFS_FS_GROUP_FORMAT_PROFILE,0,IFS_FS_FORMAT_PROFILE_DEFAULT},
        .get_default=default_profile
    },
    .get_choice=format_choice
};
#endif
static const IfsFsDefragOpsV2 defrag_ops={
 .header={2,sizeof(IfsFsDefragOpsV2),IFS_FS_GROUP_DEFRAG,0,IFS_FS_DEFRAG_MAP
#ifndef IFS_FREESTANDING
 |IFS_FS_DEFRAG_PLAN|IFS_FS_DEFRAG_EXECUTE|IFS_FS_DEFRAG_VERIFY|IFS_FS_DEFRAG_RECOVER
#endif
 },.map=map_file
#ifndef IFS_FREESTANDING
 ,.plan=plan_file,.execute=execute_plan,.verify=verify_plan,.recover=resume_relocation,.release_plan=release_plan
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
    if(v->g.os!=CPM3)return IFS_FS_UNSUPPORTED;
    rc=authorize(v,NULL,0x80u);if(rc)return rc;
    unsigned n=0;while(label[n]){
        if(n>=11||((unsigned char)label[n]!=' '&&!valid_char((unsigned char)label[n])))return IFS_FS_INVALID;
        n++;
    }
    if(!n&&!v->label_slot)return IFS_FS_OK;
    uint8_t dir[dir_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    unsigned slot=v->label_slot?v->label_slot-1u:v->g.slots;
    if(slot==v->g.slots)for(slot=0;slot<v->g.slots&&dir[slot*32]!=0xe5;slot++){}
    if(slot==v->g.slots)return IFS_FS_NO_SPACE;
    uint8_t *d=dir+slot*32;
    if(!v->label_slot){zero(d,32);d[0]=0x20;d[12]=16u;}
    for(unsigned i=0;i<11;i++)d[i+1]=(uint8_t)(i<n?upper(label[i]):' ');
    if(n)d[12]|=1u;else d[12]&=(uint8_t)~1u;
    return publish(v,dir);
}
#endif
/* Common's named-metadata operations carry this native protection
 * property. Its value is one mode byte, not the password. Setting a
 * nonzero mode asks the host for a new secret; removing/changing a
 * protected record first authenticates the existing secret. */
static int get_password_property(void *volume,const char *path,const char *key,
                                 void *data,uint32_t capacity,uint32_t *bytes)
{
    if(!bytes)return IFS_FS_INVALID;
    *bytes=0;Volume *v=volume;
    if(!v||!key||!same(key,"cpm.password"))return IFS_FS_NOT_FOUND;
    if(v->g.os!=CPM3)return IFS_FS_UNSUPPORTED;
    unsigned u;File *f;int rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f&&u!=32)return IFS_FS_UNSUPPORTED;
    if(!data||capacity<1)return IFS_FS_NO_SPACE;
    *(uint8_t*)data=(uint8_t)password_mode(v,f);*bytes=1;return IFS_FS_OK;
}
#ifndef IFS_FREESTANDING
static int set_password_property(void *volume,const char *path,const char *key,
                                 const void *data,uint32_t bytes,uint32_t flags)
{
    Volume *v=volume;int rc=writable(v);if(rc)return rc;
    if(!key||!same(key,"cpm.password"))return IFS_FS_NOT_FOUND;
    if(v->g.os!=CPM3)return IFS_FS_UNSUPPORTED;
    if(!data||bytes!=1||flags)return IFS_FS_INVALID;
    unsigned mode=*(const uint8_t*)data,u;File *f;
    rc=resolve(v,path,&u,&f);if(rc)return rc;
    if(!f&&u!=32)return IFS_FS_UNSUPPORTED;
    if(mode&~(f?0xe0u:0x80u))return IFS_FS_INVALID;
    rc=authorize(v,f,0xe0u);if(rc)return rc;
    unsigned slot=f?f->password_slot:v->label_slot;
    if(!mode&&!slot)return IFS_FS_OK;
    uint8_t dir[dir_bytes(&v->g)];copy(dir,v->dir,sizeof(dir));
    if(!slot){
        for(unsigned i=0;i<v->g.slots;i++)if(dir[i*32u]==0xe5){slot=i+1u;break;}
        if(!slot)return IFS_FS_NO_SPACE;
        uint8_t *d=dir+(slot-1u)*32u;zero(d,32);clear_stamp(v,dir,slot-1u);
        if(f){
            d[0]=(uint8_t)(f->user+16u);
            unsigned i=f->first_slot-1u;
            for(unsigned j=0;j<11;j++)d[1+j]=v->dir[i*32u+1u+j]&127u;
        }else{d[0]=0x20;d[12]=16u;for(unsigned i=0;i<11;i++)d[1+i]=' ';}
    }
    uint8_t *d=dir+(slot-1u)*32u;
    if(mode){
        char scope[17]="/";if(f)canonical_path(f,scope);
        uint8_t password[8];rc=request_password(v,scope,IFS_FS_CREDENTIAL_NEW,password);
        if(rc)return rc;
        unsigned sum=0;for(unsigned i=0;i<8;i++)sum+=password[i];
        d[13]=(uint8_t)sum;
        for(unsigned i=0;i<8;i++)d[23u-i]=password[i]^d[13];
        wipe(password,8);
        d[12]=(uint8_t)((d[12]&31u)|mode);
    }else if(f){zero(d,32);d[0]=0xe5;clear_stamp(v,dir,slot-1u);}
    else{d[12]&=127u;d[13]=0;zero(d+16,8);}
    if(f)for(unsigned link=f->first_slot;link;link=v->next_slot[link-1u]){unsigned i=link-1u;
        uint8_t *p=mutable_stamp(v,dir,i);if(p)p[8]=(uint8_t)mode;
    }
    return publish(v,dir);
}
#endif
static int check_volume(void *volume,uint32_t flags,uint64_t *errors)
{
    Volume *v=volume;if(!v||!errors||flags)return IFS_FS_INVALID;
    *errors=0;Volume *fresh;int rc=load(v->host,&fresh);
    if(!rc){
        /* Never certify the cache alone. Under a live exclusive lease,
         * validated disk records and the incremental state must agree. */
        if(!v->stale){
            const Geometry *a=&v->g,*b=&fresh->g;
            if(a->slots!=b->slots||a->blocks!=b->blocks||a->block!=b->block||a->base!=b->base||
               a->medium_end!=b->medium_end||a->sector!=b->sector||a->sectors!=b->sectors||
               a->factor!=b->factor||a->os!=b->os||a->dir_blocks!=b->dir_blocks||
               !equal((const uint8_t *)a->skew,(const uint8_t *)b->skew,a->sectors*sizeof(uint16_t))||
               v->used!=fresh->used||v->count!=fresh->count||v->ds_bytes!=fresh->ds_bytes||
               !equal(v->dir,fresh->dir,dir_bytes(a))||!equal(v->allocated,fresh->allocated,bitmap_bytes(a))||
               !equal(v->ds,fresh->ds,v->ds_bytes))
                rc=record_error(v,0,"mounted state differs from independently checked media",0,IFS_FS_CORRUPT);
        }
        v->host->release(v->host->context,fresh);
    }
    if(rc==IFS_FS_CORRUPT)*errors=1;
    return rc;
}
/* Scrub all referenced data blocks as well as allocation metadata.
 * Native CP/M has no payload checksum, so successful reads alone do
 * not imply cryptographic integrity. */
static int scrub_volume(void *volume,uint32_t flags,uint64_t *errors)
{
    Volume *v=volume;if(!v||!errors||flags)return IFS_FS_INVALID;
    *errors=0;if(v->stale)return IFS_FS_BUSY;
    Volume *fresh;int rc=load(v->host,&fresh);if(rc){if(rc==IFS_FS_CORRUPT)*errors=1;return rc;}
    uint8_t block[MAX_BLOCK];
    for(unsigned b=0;b<fresh->g.blocks;b++)if(bit(fresh->allocated,b)){
        rc=data_read(fresh,(uint64_t)b*fresh->g.block,block,fresh->g.block);
        if(rc){*errors=1;break;}
    }
    v->host->release(v->host->context,fresh);return rc;
}
static const IfsFsMetadataOpsV2 metadata_ops={
 .header={2,sizeof(IfsFsMetadataOpsV2),IFS_FS_GROUP_METADATA,0,IFS_FS_META_GET_MODE|IFS_FS_META_GET_TIMES|IFS_FS_META_GET_XATTR
#ifndef IFS_FREESTANDING
 |IFS_FS_META_SET_MODE|IFS_FS_META_SET_TIMES|IFS_FS_META_SET_XATTR
#endif
 },.get=get_metadata,.get_xattr=get_password_property
#ifndef IFS_FREESTANDING
 ,.set=set_metadata,.set_xattr=set_password_property
#endif
};
static const IfsFsAllocationOpsV2 allocation_ops={
 .header={2,sizeof(IfsFsAllocationOpsV2),IFS_FS_GROUP_ALLOCATION,0,IFS_FS_ALLOCATION_MAP},.map=allocation
};
#include "filesystem_identity_v2.h"

/* Only self-describing PCW or JCE media can be identified without an explicit
 * disk definition. */
static int identify_format_v2(const IfsFsHostRuntimeV2 *h)
{
    uint8_t b[132];
    int rc = ifs_id_read(h, 0u, b, sizeof b);
    if (rc) return rc;
    return ifs_id_bytes(b, "\000\000\050\011\002\001\003\002", 8) ||
           ifs_id_bytes(b, "\003\001\120\011\002\002\004\004", 8) ||
           ((b[0] == 0xe9 || b[0] == 0xeb) && ifs_id_bytes(b+43, "CP/M", 4) &&
            ifs_id_bytes(b+51, "DSK", 3) && ifs_id_bytes(b+124, "CP/M", 4)) ? IFS_FS_OK : IFS_FS_NOT_FOUND;
}

static const IfsFsIdentityCoreV2 core={
    {
        .header={2,sizeof(IfsFsIdentityCoreV2),IFS_FS_GROUP_CORE,0,IFS_FS_CORE_PROBE|IFS_FS_CORE_MOUNT|IFS_FS_CORE_STAT|IFS_FS_CORE_LIST|IFS_FS_CORE_READ
#ifndef IFS_FREESTANDING
        |IFS_FS_CORE_WRITE|IFS_FS_CORE_CREATE|IFS_FS_CORE_REMOVE|IFS_FS_CORE_RENAME|IFS_FS_CORE_TRUNCATE
#endif
        },
        .probe=probe,.mount=mount_volume,.unmount=unmount_volume,.stat=stat_path,.directory_entry=list_path,.read=read_path
#ifndef IFS_FREESTANDING
        ,.write=write_file,.create=create,.remove=remove_file,.rename=rename_file,.truncate=truncate_file
#endif
    },
    IFS_FS_IDENTITY_TAG_V2, identify_format_v2
};
static const IfsFsVolumeOpsV2 volume_ops={
 .header={2,sizeof(IfsFsVolumeOpsV2),IFS_FS_GROUP_VOLUME,0,IFS_FS_VOLUME_QUERY|IFS_FS_VOLUME_CHECK|IFS_FS_VOLUME_SCRUB|IFS_FS_VOLUME_LABEL_GET
#ifndef IFS_FREESTANDING
 |IFS_FS_VOLUME_FORMAT|IFS_FS_VOLUME_SYNC|IFS_FS_VOLUME_LABEL_SET|IFS_FS_VOLUME_REPAIR
#endif
 },.query=query_volume,.check=check_volume,.scrub=scrub_volume,.label=volume_label
#ifndef IFS_FREESTANDING
 ,.format=format,.sync=sync_volume,.set_label=set_volume_label,.repair=recover_volume
#endif
};
static const IfsFsGroupHeaderV2 *group(uint32_t id,uint32_t min,uint32_t max)
{
    if(min>2u||max<2u)return NULL;
    if(id==IFS_FS_GROUP_CORE)return &core.base.header;
    if(id==IFS_FS_GROUP_METADATA)return &metadata_ops.header;
    if(id==IFS_FS_GROUP_ALLOCATION)return &allocation_ops.header;
    if(id==IFS_FS_GROUP_DEFRAG)return &defrag_ops.header;
#ifndef IFS_FREESTANDING
    if(id==IFS_FS_GROUP_FORMAT_PROFILE)return &format_profile.base.header;
#endif
    return id==IFS_FS_GROUP_VOLUME?&volume_ops.header:NULL;
}
static const IfsPartitionModuleV2 api = {
    {
 .abi_version=2,.structure_bytes=sizeof(IfsPartitionModuleV2),.format_id="cpm",
    .runtime_profiles = IFS_FS_PROFILE_HOSTED | IFS_FS_PROFILE_FREESTANDING | IFS_FS_PROFILE_FIRMWARE,
 .group_mask=IFS_FS_GROUP_BIT(IFS_FS_GROUP_CORE)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_VOLUME)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_ALLOCATION)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_DEFRAG)|IFS_FS_GROUP_BIT(IFS_FS_GROUP_METADATA)
#ifndef IFS_FREESTANDING
 |IFS_FS_GROUP_BIT(IFS_FS_GROUP_FORMAT_PROFILE)
#endif
 ,.query_group=group
},
    IFS_PARTITION_PROVIDER_V2
};
__attribute__((visibility("default"))) const IfsFsModuleApiV2 *infiltrator_filesystem_api_v2(void){return &api.base;}
