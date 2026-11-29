/* SPDX-License-Identifier: GPL-3.0-or-later */
#define _POSIX_C_SOURCE 200809L
#include <infiltratr/filesystem_module_v2.h>
#include <assert.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define SIZE 184320u
#define SIZE720 737280u
#define BASE 4608u
#define LENGTH 17003u
static uint8_t image[SIZE720],proof[LENGTH],actual[LENGTH];
static uint8_t large[600u*1024u],large_read[600u*1024u];
static int fail_write_after=-1;
struct context{int fd,fail;unsigned sector,allocs,bytes;const char *secret;};
static int rd(void *p,uint64_t off,void *out,uint32_t n){
 struct context*c=p;assert(n&&n<=4096u&&!(off%c->sector)&&!(n%c->sector)&&off<=c->bytes&&n<=c->bytes-off);
 if(c->fail)return -1;
 if(c->fd>=0)return pread(c->fd,out,n,(off_t)off)==(ssize_t)n?0:-1;
 memcpy(out,image+off,n);return 0;
}
static int wr(void *p,uint64_t off,const void *in,uint32_t n){
 struct context*c=p;assert(n&&n<=4096u&&!(off%c->sector)&&!(n%c->sector)&&off<=c->bytes&&n<=c->bytes-off);
 if(c->fail||fail_write_after==0)return -1;
 if(fail_write_after>0)fail_write_after--;
 if(c->fd>=0)return pwrite(c->fd,in,n,(off_t)off)==(ssize_t)n?0:-1;
 memcpy(image+off,in,n);return 0;
}
static int flush(void *p){struct context*c=p;return c->fd>=0?fsync(c->fd):0;}
static int credential(void *ctx,const char *format,const char *scope,uint32_t purpose,void *out,uint32_t cap,uint32_t *n)
{
 struct context *c=ctx;
 assert(!strcmp(format,"cpm")&&scope[0]=='/'&&(purpose==IFS_FS_CREDENTIAL_AUTH||purpose==IFS_FS_CREDENTIAL_NEW));
 if(!c->secret||strlen(c->secret)>cap)return -1;
 *n=(uint32_t)strlen(c->secret);memcpy(out,c->secret,*n);return 0;
}
static void *allocate(void*p,size_t n){struct context*c=p;void*m=malloc(n);if(m)c->allocs++;return m;}
static void release(void*p,void*m){struct context*c=p;assert(m&&c->allocs);c->allocs--;free(m);}
static void header(void){
 static const uint8_t spec[]={0,0,40,9,2,1,3,2};
 image[0]=0xeb;memcpy(image+0x2b,"CP/M",4);memcpy(image+0x33,"DSK",3);memcpy(image+0x7c,"CP/M",4);memcpy(image+128,spec,8);
}
static void record(unsigned slot,unsigned user,const char *name,unsigned ext,unsigned bytes){
 uint8_t*p=image+BASE+slot*32;memset(p,0,32);p[0]=(uint8_t)user;memcpy(p+1,name,11);p[12]=(uint8_t)ext;
 p[13]=(uint8_t)(bytes%128);p[15]=(uint8_t)((bytes+127)/128);
}
static void fixture(void){
 memset(image,0,sizeof(image));header();memset(image+BASE,0xe5,2048);
 record(0,0,"PROOF   BIN",0,16384);record(1,0,"PROOF   BIN",1,LENGTH-16384);
 record(2,3,"NOTE    TXT",0,3);
 for(unsigned i=0;i<16;i++){unsigned b=2+i*2;image[BASE+16+i]=(uint8_t)b;memcpy(image+BASE+b*1024,proof+i*1024,1024);}
 image[BASE+32+16]=3;memcpy(image+BASE+3*1024,proof+16384,LENGTH-16384);
 image[BASE+64+16]=5;memcpy(image+BASE+5*1024,"yes",3);
}
static void expect(const IfsFsCoreOpsV2*core,IfsFsHostRuntimeV2*h,struct context*c,int want){
 uint32_t variant=99;int rc=core->probe(h,&variant);if(rc!=want)fprintf(stderr,"probe expected %d got %d\n",want,rc);assert(rc==want&&variant==(want==0?1u:0u)&&!c->allocs);
}
int main(int argc,char **argv){
 assert(argc>=2&&argc<=7);
 if(argc==4){int fd=open(argv[3],O_RDONLY);assert(fd>=0&&read(fd,proof,LENGTH)==LENGTH&&!close(fd));}
 else for(unsigned i=0;i<LENGTH;i++)proof[i]=(uint8_t)(i*31u+i/7u);
 void *lib=dlopen(argv[1],RTLD_NOW|RTLD_LOCAL);assert(lib);
 IfsFsModuleApiEntryV2 get=(IfsFsModuleApiEntryV2)dlsym(lib,IFS_FS_COMMON_EXPORT_V2);assert(get);
 const IfsFsModuleApiV2*a=get();assert(ifs_fs_api_v2_valid(a,"cpm"));
 const IfsFsCoreOpsV2*core=(const void*)ifs_fs_group_v2(a,IFS_FS_GROUP_CORE);
 assert(core&&core->mount&&core->read);
 const IfsFsVolumeOpsV2*vol=(const void*)ifs_fs_group_v2(a,IFS_FS_GROUP_VOLUME);
 const IfsFsAllocationOpsV2*alloc=(const void*)ifs_fs_group_v2(a,IFS_FS_GROUP_ALLOCATION);
 assert(vol&&vol->check&&alloc&&alloc->map);
 const IfsFsMetadataOpsV2 *meta=(const void*)ifs_fs_group_v2(a,IFS_FS_GROUP_METADATA);
 assert(meta&&meta->get);
 const IfsFsDefragOpsV2*defrag=(const void*)ifs_fs_group_v2(a,IFS_FS_GROUP_DEFRAG);
 assert(defrag&&defrag->map);
 int hosted=(a->runtime_profiles&IFS_FS_PROFILE_HOSTED)!=0;
 assert(!!core->write==hosted&&!!vol->format==hosted);
 struct context c={.fd=-1,.bytes=SIZE};
 if(argc==3||argc==5||argc==6){
  assert(hosted);if(argc==5)c.bytes=SIZE720;
  if(argc==6)c.bytes=266752;
  c.fd=open(argv[2],O_CREAT|O_TRUNC|O_RDWR,0600);
  assert(c.fd>=0&&!ftruncate(c.fd,c.bytes));
 }
 if(argc==4){struct stat st;c.fd=open(argv[2],O_RDONLY);assert(c.fd>=0&&!fstat(c.fd,&st)&&st.st_size==SIZE);}
 IfsFsHostRuntimeV2 h={.abi_version=2,.structure_bytes=sizeof(h),.capabilities=IFS_FS_HOST_READ_ONLY,.volume_bytes=SIZE,.maximum_transfer_bytes=4096,.context=&c,.read_at=rd,.allocate=allocate,.release=release};
 if(argc==7){
  /* Independent diskdefs and media: both directions are checked by
   * cpmtools. Format selector zero opens the foreign image unchanged. */
  char options[2048];FILE *df=fopen(argv[4],"rb");assert(df);
  size_t optionbytes=fread(options,1,sizeof options,df);assert(optionbytes&&optionbytes<sizeof options&&!fclose(df));
  unsigned format_selector=(unsigned)strtoul(argv[5],NULL,10);
  unsigned media_bytes=(unsigned)strtoul(argv[6],NULL,10);
  assert(media_bytes&&media_bytes%512==0);
  c.bytes=media_bytes;c.sector=512;
  h.volume_bytes=media_bytes;h.logical_sector_bytes=h.physical_sector_bytes=512;
  h.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;h.write_at=wr;h.flush=flush;
  h.options_format_id="cpm";h.options_data=options;h.options_bytes=(uint32_t)optionbytes;
  c.fd=open(argv[2],O_RDWR|(format_selector?(O_CREAT|O_TRUNC):0),0600);assert(c.fd>=0);
  if(format_selector)assert(!ftruncate(c.fd,c.bytes)&&vol->format(&h,format_selector,"",0)==0);
  void *v=NULL;IfsFsVolumeInfoV2 info={.structure_bytes=sizeof info};
  assert(core->mount(&h,&v,&info)==0&&v);
  if(!format_selector){
      FILE *p=fopen(argv[3],"rb");assert(p&&fread(proof,1,LENGTH,p)==LENGTH&&!fclose(p));
      assert(core->read(v,"/03/PROOF.BIN",0,actual,LENGTH)==0&&!memcmp(actual,proof,LENGTH));
      assert(core->write(v,"/03/PROOF.BIN",1023,"XYZ",3)==0);
      memcpy(proof+1023,"XYZ",3);
  }else{
      assert(core->create(v,"/03/PROOF.BIN",IFS_FS_ENTRY_FILE)==0);
      assert(core->write(v,"/03/PROOF.BIN",0,proof,LENGTH)==0);
  }
  uint64_t errors=99;assert(vol->check(v,0,&errors)==0&&!errors);
  assert(core->unmount(v)==0&&!c.allocs);
  assert(core->mount(&h,&v,&info)==0&&v);
  assert(core->read(v,"/03/PROOF.BIN",0,actual,LENGTH)==0&&!memcmp(actual,proof,LENGTH));
  assert(core->unmount(v)==0&&!c.allocs&&!close(c.fd));
  FILE *expected=fopen(argv[3],"wb");assert(expected&&fwrite(proof,1,LENGTH,expected)==LENGTH&&!fclose(expected));
  assert(!dlclose(lib));return 0;
 }
 if(argc==6){
  static const char diskdef[]="diskdef native-skew\nseclen 128\ntracks 80\nsectrk 26\nblocksize 1024\nmaxdir 64\nskew 6\nboottrk 2\noffset 512\nos 2.2\nend\n";
  c.sector=512;h.logical_sector_bytes=h.physical_sector_bytes=512;h.volume_bytes=c.bytes;
  h.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;h.write_at=wr;h.flush=flush;
  h.options_format_id="cpm";h.options_data=diskdef;h.options_bytes=sizeof(diskdef)-1;
  assert(vol->format(&h,4,"",0)==0);
  uint32_t variant=0;assert(core->probe(&h,&variant)==0&&variant==4);
  void *v=NULL;IfsFsVolumeInfoV2 info={.structure_bytes=sizeof(info)};
  assert(core->mount(&h,&v,&info)==0&&info.variant==4&&info.block_bytes==1024);
  assert(core->create(v,"/20/HIGH.BIN",IFS_FS_ENTRY_FILE)==0);
  assert(core->write(v,"/20/HIGH.BIN",0,proof,LENGTH)==0);
  assert(core->read(v,"/20/HIGH.BIN",0,actual,LENGTH)==0&&!memcmp(proof,actual,LENGTH));
  assert(core->remove(v,"/20/HIGH.BIN")==0);
  assert(core->create(v,"/03/RAW.BIN",IFS_FS_ENTRY_FILE)==0);
  assert(core->write(v,"/03/RAW.BIN",0,proof,LENGTH)==0);
  assert(core->read(v,"/03/RAW.BIN",0,actual,LENGTH)==0&&!memcmp(proof,actual,LENGTH));
  uint64_t logical=0,first=0;IfsFsExtentV2 runs[5];uint32_t n;
  while(logical<LENGTH){
    assert(defrag->map(v,"/03/RAW.BIN",first,runs,5,&n)==0&&n);
    for(unsigned i=0;i<n;i++){
      assert(runs[i].logical_offset==logical&&runs[i].length<=128&&runs[i].length>0);
      assert(pread(c.fd,actual,(size_t)runs[i].length,(off_t)runs[i].physical_offset)==(ssize_t)runs[i].length);
      assert(!memcmp(actual,proof+logical,(size_t)runs[i].length));logical+=runs[i].length;
    }first+=n;
  }
  assert(defrag->map(v,"/03/RAW.BIN",first,runs,5,&n)==IFS_FS_END&&!n);
  assert(core->unmount(v)==0&&!c.allocs);
  h.options_format_id=NULL;h.options_data=NULL;h.options_bytes=0;
  assert(core->probe(&h,&variant)==IFS_FS_NOT_FOUND&&!variant);
  assert(!close(c.fd));
  FILE *expected=fopen(argv[3],"wb");assert(expected&&fwrite(proof,1,LENGTH,expected)==LENGTH&&!fclose(expected));
  assert(!dlclose(lib));return 0;
 }
 if(argc==5){
  c.sector=512;h.logical_sector_bytes=h.physical_sector_bytes=512;h.volume_bytes=c.bytes;
  h.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;h.write_at=wr;h.flush=flush;
  assert(vol->format(&h,2,"CPM720",0)==0);
  void *v=NULL;IfsFsVolumeInfoV2 info={.structure_bytes=sizeof(info)};
  assert(core->mount(&h,&v,&info)==0&&info.variant==2&&info.block_bytes==2048);
  for(unsigned i=0;i<sizeof(large);i++)large[i]=(uint8_t)(i*17u+i/251u);
  assert(core->create(v,"/00/LARGE.BIN",IFS_FS_ENTRY_FILE)==0);
  assert(core->write(v,"/00/LARGE.BIN",0,large,sizeof(large))==0);
  assert(core->read(v,"/00/LARGE.BIN",0,large_read,sizeof(large_read))==0&&!memcmp(large,large_read,sizeof(large)));
  assert(core->write(v,"/00/LARGE.BIN",550001,"abc",3)==0);memcpy(large+550001,"abc",3);
  assert(core->unmount(v)==0&&!c.allocs);
  assert(!close(c.fd));
  FILE *expected=fopen(argv[3],"wb");assert(expected&&fwrite(large,1,sizeof(large),expected)==sizeof(large)&&!fclose(expected));
  assert(!dlclose(lib));return 0;
 }
 if(argc==3){
  c.sector=512;h.logical_sector_bytes=h.physical_sector_bytes=512;
  h.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;h.write_at=wr;h.flush=flush;
  assert(vol->format(&h,1,"",0)==0);
  void *v=NULL;IfsFsVolumeInfoV2 info={.structure_bytes=sizeof(info)};
  assert(core->mount(&h,&v,&info)==0&&v);
  assert(core->create(v,"/00/PROOF.BIN",IFS_FS_ENTRY_FILE)==0);
  assert(core->write(v,"/00/PROOF.BIN",0,proof,LENGTH)==0);
  assert(core->create(v,"/03/NOTE.TXT",IFS_FS_ENTRY_FILE)==0);
  assert(core->write(v,"/03/NOTE.TXT",0,"yes",3)==0);
  assert(core->unmount(v)==0&&!c.allocs);
  assert(!close(c.fd)&&!dlclose(lib));return 0;
 }
 for(c.sector=512;c.sector<=4096;c.sector*=8){
  h.logical_sector_bytes=h.physical_sector_bytes=c.sector;
  if(argc==2)fixture();
  expect(core,&h,&c,0);
  void*v=NULL;IfsFsVolumeInfoV2 info={.structure_bytes=sizeof(info)};
  assert(core->mount(&h,&v,&info)==IFS_FS_ACCESS&&!v);h.capabilities|=IFS_FS_HOST_EXCLUSIVE;
  assert(core->mount(&h,&v,&info)==0&&v&&info.block_bytes==1024&&info.free_bytes==155u*1024u);
  char name[16];IfsFsEntryV2 e={.structure_bytes=sizeof(e),.name=name,.name_capacity=sizeof(name)};
  assert(core->stat(v,"/00/proof.bin",&e)==0&&e.size_bytes==LENGTH&&e.type==IFS_FS_ENTRY_FILE);
  assert(core->directory_entry(v,"/00",0,&e)==0&&!strcmp(name,"PROOF.BIN"));
  assert(core->directory_entry(v,"/00",1,&e)==IFS_FS_END);
  assert(core->stat(v,"/03/NOTE.TXT",&e)==0&&e.size_bytes==3);
  assert(core->read(v,"/00/proof.bin",0,actual,LENGTH)==0&&!memcmp(proof,actual,LENGTH));
  assert(core->read(v,"/00/proof.bin",16001,actual,1002)==0&&!memcmp(proof+16001,actual,1002));
  assert(core->read(v,"/03/NOTE.TXT",0,actual,3)==0&&!memcmp(actual,"yes",3));
  assert(core->read(v,"/00/proof.bin",LENGTH,actual,1)==IFS_FS_INVALID);
  assert(core->unmount(v)==0&&!c.allocs);h.capabilities&=~IFS_FS_HOST_EXCLUSIVE;
  if(argc==2){
    c.fail=1;expect(core,&h,&c,IFS_FS_IO_ERROR);c.fail=0;
    image[BASE+32+16]=2;expect(core,&h,&c,IFS_FS_CORRUPT);
    fixture();image[BASE+32+16]=0;expect(core,&h,&c,IFS_FS_OK);
    assert(core->mount(&h,&v,&info)==IFS_FS_ACCESS&&!v);
    fixture();
    fixture();image[0x2b]=0;expect(core,&h,&c,IFS_FS_NOT_FOUND);
    fixture();image[128+4]=9;expect(core,&h,&c,IFS_FS_UNSUPPORTED);
    if(hosted){
      fixture();
      h.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;h.write_at=wr;h.flush=flush;
      assert(core->mount(&h,&v,&info)==0&&v);
      IfsFsExtentV2 extents[20];uint32_t extent_count;
      assert(defrag->map(v,"/00/PROOF.BIN",0,extents,20,&extent_count)==0&&extent_count>1);
      void *plan=NULL;uint64_t moved=0;
      assert(defrag->plan(v,"/00/PROOF.BIN",0,&plan)==0&&plan);
      assert(defrag->execute(v,plan,&moved)==0&&moved==LENGTH);
      assert(defrag->verify(v,plan)==0);
      defrag->release_plan(v,plan);
      assert(defrag->map(v,"/00/PROOF.BIN",0,extents,20,&extent_count)==0&&extent_count==1);
      assert(core->read(v,"/00/PROOF.BIN",0,actual,LENGTH)==0&&!memcmp(proof,actual,LENGTH));
      assert(core->unmount(v)==0&&!c.allocs);
      h.capabilities=IFS_FS_HOST_EXCLUSIVE|IFS_FS_HOST_DURABLE;h.write_at=wr;h.flush=flush;
      assert(vol->format(&h,1,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v&&info.free_bytes==173u*1024u);
      assert(vol->set_label(v,"CPM PLUS")==0);
      char label[12];uint32_t label_n;
      assert(vol->label(v,label,sizeof(label),&label_n)==0&&label_n==8&&!strcmp(label,"CPM PLUS"));
      assert(core->create(v,"/00/NEW.BIN",IFS_FS_ENTRY_FILE)==0);
      assert(core->create(v,"/00/new.bin",IFS_FS_ENTRY_FILE)==IFS_FS_EXISTS);
      assert(core->write(v,"/00/NEW.BIN",0,proof,LENGTH)==0);
      assert(core->read(v,"/00/NEW.BIN",0,actual,LENGTH)==0&&!memcmp(proof,actual,LENGTH));
      assert(core->write(v,"/00/NEW.BIN",1021,"hello",5)==0);
      assert(core->read(v,"/00/NEW.BIN",1021,actual,5)==0&&!memcmp(actual,"hello",5));
      assert(core->truncate(v,"/00/NEW.BIN",1023)==0);
      assert(core->truncate(v,"/00/NEW.BIN",50000)==0);
      assert(core->truncate(v,"/00/NEW.BIN",32000000)==0);
      assert(core->write(v,"/00/NEW.BIN",31999997,"end",3)==0);
      assert(core->read(v,"/00/NEW.BIN",31999990,actual,10)==0);
      for(unsigned j=0;j<7;j++)assert(!actual[j]);
      assert(!memcmp(actual+7,"end",3));
      assert(core->truncate(v,"/00/NEW.BIN",50000)==0);
      assert(core->read(v,"/00/NEW.BIN",1021,actual,5000)==0);
      assert(!memcmp(actual,"he",2));for(unsigned i=2;i<5000;i++)assert(!actual[i]);
      assert(core->write(v,"/00/NEW.BIN",49997,"end",3)==0);
      assert(core->rename(v,"/00/NEW.BIN","/03/MOVED.BIN")==0);
      assert(core->stat(v,"/00/NEW.BIN",&e)==IFS_FS_NOT_FOUND);
      assert(core->stat(v,"/03/MOVED.BIN",&e)==0&&e.size_bytes==50000);
      uint64_t cursor=0,freebytes=0;uint32_t n;IfsFsAllocationRangeV2 ranges[3];
      while(cursor<SIZE){
        assert(alloc->map(v,cursor,ranges,3,&n)==0&&n);
        for(unsigned i=0;i<n;i++){assert(ranges[i].physical_offset==cursor&&ranges[i].length);cursor+=ranges[i].length;if(ranges[i].state==IFS_FS_SPACE_FREE)freebytes+=ranges[i].length;}
      }
      assert(alloc->map(v,cursor,ranges,3,&n)==IFS_FS_END&&!n);
      assert(vol->query(v,&info)==0&&freebytes==info.free_bytes);
      assert(core->unmount(v)==0&&!c.allocs);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->read(v,"/03/MOVED.BIN",49997,actual,3)==0&&!memcmp(actual,"end",3));
      assert(core->remove(v,"/03/MOVED.BIN")==0);
      assert(core->stat(v,"/03/MOVED.BIN",&e)==IFS_FS_NOT_FOUND);
      assert(vol->query(v,&info)==0&&info.free_bytes==173u*1024u);
      assert(core->unmount(v)==0&&!c.allocs);
      /* Sparse relocation must preserve allocation count, all holes and EOF. */
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->create(v,"/00/SPARSE.BIN",IFS_FS_ENTRY_FILE)==0);
      assert(core->create(v,"/00/FILL.BIN",IFS_FS_ENTRY_FILE)==0);
      assert(core->truncate(v,"/00/SPARSE.BIN",4097)==0);
      assert(core->write(v,"/00/SPARSE.BIN",0,"A",1)==0);
      assert(core->write(v,"/00/FILL.BIN",0,"F",1)==0);
      assert(core->write(v,"/00/SPARSE.BIN",4096,"B",1)==0);
      assert(vol->query(v,&info)==0);
      uint64_t sparse_free=info.free_bytes,sparse_moved=0;void *sparse_plan=NULL;
      assert(defrag->plan(v,"/",0,&sparse_plan)==0&&sparse_plan);
      assert(defrag->execute(v,sparse_plan,&sparse_moved)==0&&sparse_moved==1025);
      assert(defrag->verify(v,sparse_plan)==0);defrag->release_plan(v,sparse_plan);
      IfsFsExtentV2 sparse_ext[3];uint32_t sparse_count;
      assert(defrag->map(v,"/00/SPARSE.BIN",0,sparse_ext,3,&sparse_count)==0&&sparse_count==3);
      assert(sparse_ext[0].logical_offset==0&&sparse_ext[0].length==1024&&!sparse_ext[0].flags);
      assert(sparse_ext[1].logical_offset==1024&&sparse_ext[1].length==3072&&sparse_ext[1].flags==IFS_FS_EXTENT_HOLE&&!sparse_ext[1].physical_offset);
      assert(sparse_ext[2].logical_offset==4096&&sparse_ext[2].length==1&&!sparse_ext[2].flags&&sparse_ext[2].physical_offset==sparse_ext[0].physical_offset+1024);
      assert(defrag->map(v,"/00/SPARSE.BIN",3,sparse_ext,3,&sparse_count)==IFS_FS_END&&!sparse_count);
      assert(vol->query(v,&info)==0&&info.free_bytes==sparse_free);
      assert(core->read(v,"/00/SPARSE.BIN",0,actual,4097)==0&&actual[0]=='A'&&actual[4096]=='B');
      for(unsigned j=1;j<4096;j++)assert(actual[j]==0);
      assert(core->remove(v,"/00/SPARSE.BIN")==0&&core->remove(v,"/00/FILL.BIN")==0);
      assert(core->unmount(v)==0&&!c.allocs);
      /* A genuinely full native disk must still support overwrites and
       * shrinking. Failure must preserve the old data for explicit repair. */
      assert(vol->format(&h,1,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->create(v,"/00/FULL.BIN",IFS_FS_ENTRY_FILE)==0);
      for(unsigned j=0;j<173u*1024u;j++)large[j]=(uint8_t)(j*13u+7);
      assert(core->write(v,"/00/FULL.BIN",0,large,173u*1024u)==0);
      assert(vol->query(v,&info)==0&&!info.free_bytes);
      assert(core->write(v,"/00/FULL.BIN",1023,"ABC",3)==0);
      memcpy(large+1023,"ABC",3);
      assert(core->read(v,"/00/FULL.BIN",0,large_read,173u*1024u)==0&&!memcmp(large,large_read,173u*1024u));
      fail_write_after=1;
      assert(core->write(v,"/00/FULL.BIN",1023,"XYZ",3)==IFS_FS_IO_ERROR);
      fail_write_after=-1;
      assert(core->unmount(v)==IFS_FS_BUSY);
      uint64_t full_repaired=0;
      assert(vol->repair(v,0,&full_repaired)==0&&full_repaired==1);
      assert(core->read(v,"/00/FULL.BIN",0,large_read,173u*1024u)==0&&!memcmp(large,large_read,173u*1024u));
      assert(core->write(v,"/00/FULL.BIN",173u*1024u,"X",1)==IFS_FS_NO_SPACE);
      assert(core->truncate(v,"/00/FULL.BIN",172u*1024u-1)==0);
      assert(vol->query(v,&info)==0&&info.free_bytes==1024);
      assert(core->unmount(v)==0&&!c.allocs);
      /* An explicitly selected raw region must not alter any surrounding
       * carrier bytes. Canonical diskdefs permit skew 0 (linear). */
      static const char region[]="diskdef region\nseclen 512\ntracks 40\nsectrk 9\nblocksize 1024\nmaxdir 64\nskew 0\nboottrk 1\noffset 4096\nos 2.2\nend\n";
      c.bytes=SIZE720;h.volume_bytes=c.bytes;
      memset(image,0x6a,sizeof image);
      h.options_format_id="cpm";h.options_data=region;h.options_bytes=sizeof(region)-1;
      assert(vol->format(&h,4,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v&&info.total_bytes==SIZE720);
      assert(core->create(v,"/00/A B.TXT",IFS_FS_ENTRY_FILE)==0);
      assert(core->create(v,"/00/A B .TXT",IFS_FS_ENTRY_FILE)==IFS_FS_INVALID);
      assert(core->write(v,"/00/A B.TXT",0,"region",6)==0);
      assert(core->read(v,"/00/A B.TXT",0,actual,6)==0&&!memcmp(actual,"region",6));
      uint32_t region_count=0;IfsFsAllocationRangeV2 region_map[2];
      assert(alloc->map(v,SIZE+4096,region_map,2,&region_count)==0&&region_count==1&&region_map[0].state==IFS_FS_SPACE_RESERVED&&region_map[0].length==SIZE720-SIZE-4096);
      assert(core->unmount(v)==0&&!c.allocs);
      for(unsigned j=0;j<4096;j++)assert(image[j]==0x6a);
      for(unsigned j=SIZE+4096;j<SIZE720;j++)assert(image[j]==0x6a);
      /* Use a canonical large-directory geometry: 8192 records on a
       * 720K raw disk with 2KiB blocks, including multiple DS extents. */
      static const char dslarge[]="diskdef large\nseclen 512\ntracks 160\nsectrk 9\nblocksize 2048\nmaxdir 8192\nskew 0\nboottrk 0\nos 2.2\nend\n";
      h.options_data=dslarge;h.options_bytes=sizeof(dslarge)-1;
      assert(vol->format(&h,7,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->stat(v,"/00/!!!TIME&.DAT",&e)==0&&e.size_bytes==131072);
      assert(core->create(v,"/00/LARGE.TXT",IFS_FS_ENTRY_FILE)==0);
      assert(core->write(v,"/00/LARGE.TXT",0,"large",5)==0);
      assert(core->unmount(v)==0&&!c.allocs);
      c.bytes=SIZE;h.volume_bytes=SIZE;
      /* Raw P2DOS format uses native date slots, not DateStamper. */
      static const char p2def[]="diskdef p2\nseclen 512\ntracks 40\nsectrk 9\nblocksize 1024\nmaxdir 64\nskew 1\nboottrk 1\nos p2dos\nend\n";
      h.options_format_id="cpm";h.options_data=p2def;h.options_bytes=sizeof(p2def)-1;
      assert(vol->format(&h,8,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->create(v,"/00/P2.BIN",IFS_FS_ENTRY_FILE)==0);
      IfsFsMetadataV2 p2meta={.structure_bytes=sizeof(p2meta),.mask=IFS_FS_META_SET_TIMES,.created_ns=INT64_C(1700000040000000000),.modified_ns=INT64_C(1700000100000000000)};
      assert(meta->set(v,"/00/P2.BIN",&p2meta)==0);
      assert(meta->get(v,"/00/P2.BIN",&p2meta)==0&&p2meta.created_ns==INT64_C(1700000040000000000));
      assert(core->unmount(v)==0&&!c.allocs);
      h.options_format_id=NULL;h.options_data=NULL;h.options_bytes=0;
      /* Native date records, not a synthetic metadata sidecar. */
      assert(vol->format(&h,5,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->create(v,"/00/DATE.BIN",IFS_FS_ENTRY_FILE)==0);
      assert(core->write(v,"/00/DATE.BIN",0,proof,LENGTH)==0);
      IfsFsMetadataV2 m={.structure_bytes=sizeof(m),.mask=IFS_FS_META_SET_TIMES,
          .created_ns=INT64_C(1700000040000000000),.modified_ns=INT64_C(1700000100000000000)};
      assert(meta->set(v,"/00/DATE.BIN",&m)==0);
      assert(meta->get(v,"/00/DATE.BIN",&m)==0&&m.created_ns==INT64_C(1700000040000000000)&&m.modified_ns==INT64_C(1700000100000000000));
      assert(core->write(v,"/00/DATE.BIN",50000,"x",1)==0);
      assert(core->rename(v,"/00/DATE.BIN","/03/DATE.BIN")==0);
      assert(meta->get(v,"/03/DATE.BIN",&m)==0&&m.created_ns==INT64_C(1700000040000000000));
      m.mask=IFS_FS_META_SET_MODE;m.mode=0100444;m.attributes=512u|1024u|1u;
      assert(meta->set(v,"/03/DATE.BIN",&m)==0);
      assert(core->stat(v,"/03/DATE.BIN",&e)==0&&e.attributes==(256u|512u|1024u|1u));
      assert(core->write(v,"/03/DATE.BIN",0,"x",1)==IFS_FS_ACCESS);
      assert(core->remove(v,"/03/DATE.BIN")==IFS_FS_ACCESS);
      assert(core->unmount(v)==0&&!c.allocs);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(meta->get(v,"/03/DATE.BIN",&m)==0&&m.mode==0100444&&m.created_ns==INT64_C(1700000040000000000));
      m.mask=IFS_FS_META_SET_MODE;m.mode=0100666;m.attributes=0;
      assert(meta->set(v,"/03/DATE.BIN",&m)==0);
      h.credential=credential;c.secret="ALPHA";
      uint8_t mode=0xe0;
      assert(meta->set_xattr(v,"/03/DATE.BIN","cpm.password",&mode,1,0)==0);
      uint32_t modebytes=0;mode=0;
      assert(meta->get_xattr(v,"/03/DATE.BIN","cpm.password",&mode,1,&modebytes)==0&&modebytes==1&&mode==0xe0);
      assert(core->read(v,"/03/DATE.BIN",0,actual,3)==0&&!memcmp(actual,proof,3));
      c.secret="WRONG";
      assert(core->read(v,"/03/DATE.BIN",0,actual,3)==IFS_FS_ACCESS);
      assert(core->write(v,"/03/DATE.BIN",0,"x",1)==IFS_FS_ACCESS);
      assert(core->remove(v,"/03/DATE.BIN")==IFS_FS_ACCESS);
      assert(core->rename(v,"/03/DATE.BIN","/02/SECRET.BIN")==IFS_FS_ACCESS);
      c.secret="ALPHA";
      assert(core->rename(v,"/03/DATE.BIN","/02/SECRET.BIN")==0);
      assert(core->unmount(v)==0&&!c.allocs);
      h.credential=NULL;
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->read(v,"/02/SECRET.BIN",0,actual,3)==IFS_FS_ACCESS);
      h.credential=credential;
      assert(core->read(v,"/02/SECRET.BIN",0,actual,3)==0&&!memcmp(actual,proof,3));
      mode=0;assert(meta->set_xattr(v,"/02/SECRET.BIN","cpm.password",&mode,1,0)==0);
      h.credential=NULL;assert(core->read(v,"/02/SECRET.BIN",0,actual,3)==0);
      h.credential=credential;mode=0x80;
      assert(meta->set_xattr(v,"/","cpm.password",&mode,1,0)==0);
      c.secret="WRONG";assert(vol->set_label(v,"DENIED")==IFS_FS_ACCESS);
      c.secret="ALPHA";assert(vol->set_label(v,"PROTECTED")==0);
      mode=0;assert(meta->set_xattr(v,"/","cpm.password",&mode,1,0)==0);
      h.credential=NULL;c.secret=NULL;
      assert(core->remove(v,"/02/SECRET.BIN")==0);
      assert(core->unmount(v)==0&&!c.allocs);
      /* Native DateStamper backing file, checksums and three BCD dates. */
      static const char dsdef[]="diskdef ds\nseclen 512\ntracks 40\nsectrk 9\nblocksize 1024\nmaxdir 64\nskew 1\nboottrk 1\nos 2.2\nend\n";
      h.options_format_id="cpm";h.options_data=dsdef;h.options_bytes=sizeof(dsdef)-1;
      assert(vol->format(&h,7,"",0)==0);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(core->stat(v,"/00/!!!TIME&.DAT",&e)==0&&e.size_bytes==1024);
      assert(core->remove(v,"/00/!!!TIME&.DAT")==IFS_FS_ACCESS);
      assert(core->create(v,"/00/DS.BIN",IFS_FS_ENTRY_FILE)==0);
      assert(core->write(v,"/00/DS.BIN",0,proof,LENGTH)==0);
      m=(IfsFsMetadataV2){.structure_bytes=sizeof(m),.mask=IFS_FS_META_SET_TIMES,
       .created_ns=INT64_C(1700000040000000000),.accessed_ns=INT64_C(1700000100000000000),.modified_ns=INT64_C(1700000160000000000)};
      assert(meta->set(v,"/00/DS.BIN",&m)==0);
      assert(core->write(v,"/00/DS.BIN",50000,"x",1)==0);
      assert(core->rename(v,"/00/DS.BIN","/03/DS.BIN")==0);
      assert(core->unmount(v)==0&&!c.allocs);
      assert(core->mount(&h,&v,&info)==0&&v);
      assert(meta->get(v,"/03/DS.BIN",&m)==0&&m.created_ns==INT64_C(1700000040000000000)&&m.accessed_ns==INT64_C(1700000100000000000)&&m.modified_ns==INT64_C(1700000160000000000));
      uint64_t errors=99,repaired=99;
      assert(vol->scrub(v,0,&errors)==0&&!errors);
      fail_write_after=1;
      assert(core->rename(v,"/03/DS.BIN","/03/FAIL.BIN")==IFS_FS_IO_ERROR);
      fail_write_after=-1;
      assert(core->stat(v,"/03/DS.BIN",&e)==IFS_FS_BUSY);
      assert(vol->repair(v,0,&repaired)==0&&repaired==1);
      assert(core->stat(v,"/03/FAIL.BIN",&e)==IFS_FS_NOT_FOUND);
      assert(core->read(v,"/03/DS.BIN",0,actual,LENGTH)==0&&!memcmp(actual,proof,LENGTH));
      assert(meta->get(v,"/03/DS.BIN",&m)==0&&m.modified_ns==INT64_C(1700000160000000000));
      assert(defrag->recover(v,0,&repaired)==0&&!repaired);
      assert(core->remove(v,"/03/DS.BIN")==0);
      assert(core->unmount(v)==0&&!c.allocs);
      image[BASE+2048+127]^=1;
      uint32_t dv=99;assert(core->probe(&h,&dv)==IFS_FS_CORRUPT&&!dv&&!c.allocs);
      image[BASE+2048+127]^=1;
      h.options_format_id=NULL;h.options_data=NULL;h.options_bytes=0;
      h.capabilities=IFS_FS_HOST_READ_ONLY;h.write_at=NULL;h.flush=NULL;
    }
  }
 }
 if(c.fd>=0)assert(!close(c.fd));
 assert(!dlclose(lib));puts("CPM native profile, exact file bytes, extent rollover and allocation refusal PASS");return 0;
}
