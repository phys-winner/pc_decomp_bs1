"""BC1 mask transcoding, reference ASTC decode and production pack transitions."""
import ctypes as C
import importlib.util
from pathlib import Path
import random
import re
import struct
import subprocess
import tempfile
import unittest
from tests.host_environment import CLANG, environment

ROOT = Path(__file__).resolve().parents[1]

HARNESS = r'''
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
#include "android/texconv/ut3tx.h"
#define R10_CONVERTED_BC1_ASTC 2u
#define R10_PACK_BLOCK_BYTES 16u
#define R10_PACK_ETC2 1
#define R10_PACK_ASTC 2
#define R10_FMT_BC 1
#define R10_DIM_TEXTURE2D 2
#define R10_DIM_BUFFER 1
#define D3D10_USAGE_DEFAULT 0
#define D3D10_USAGE_IMMUTABLE 1
#define D3D10_USAGE_STAGING 3
#define D3D10_BIND_SHADER_RESOURCE 8
#define D3D10_RESOURCE_MISC_GENERATE_MIPS 1
#define CLOCK_MONOTONIC 0
static int fake_clock(int c, struct timespec *t) { t->tv_sec=t->tv_nsec=0; return 0; }
#define clock_gettime fake_clock
static int no_atexit(void (*fn)(void)) { return 0; }
#define atexit no_atexit
static char last_log[256];
#define R10_LOG(...) snprintf(last_log,sizeof last_log,__VA_ARGS__)
typedef struct { int kind,bc,bytes; const char *name; } r10_format;
typedef struct { unsigned dim,samples,cpu,usage,bind,misc,width,height,mips; } test_desc;
typedef struct r10_resource { test_desc desc; const r10_format *fmt; unsigned subresources; uint8_t pack_eligible,converted,mask_fallback; const uint8_t **pack_raw; } r10_resource;
typedef struct r10_device r10_device;
typedef struct {
    int pack_formats;
    int (*samples)(const r10_format*);
    int (*resource_store)(r10_device*,r10_resource*);
    void (*resource_update)(r10_device*,r10_resource*,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t,const void*,uint32_t,uint32_t);
    void (*copy)(r10_device*,r10_resource*,uint32_t,uint32_t,uint32_t,uint32_t,r10_resource*,uint32_t,const uint32_t*);
} test_backend;
struct r10_device { test_backend *be; };
static r10_device *r10_dev;
static void r10_subresource_size(const r10_resource *r,unsigned s,uint32_t *w,uint32_t *h,uint32_t *dep) {
    unsigned l=s%r->desc.mips; *w=r->desc.width>>l;*h=r->desc.height>>l; if(!*w)*w=1;if(!*h)*h=1;*dep=1;
}
static unsigned r10_format_row_pitch(const r10_format *f,unsigned w) { return ((w+3)/4)*f->bytes; }
static unsigned r10_format_rows(const r10_format *f,unsigned h) { return (h+3)/4; }
static uint8_t *pack;
static size_t pack_size;
static utx_entry *entries;
static uint32_t count;
static tvtx_crc_tables tables;
static uint8_t unused_etc[16*65536];
int void_texture_cache_family(void) { return 1; }
const uint8_t *void_texture_cache_raw(const utx_entry *e) { return pack+e->raw_offset; }
const uint8_t *void_texture_cache_data(const utx_entry *e) { return unused_etc; }
void void_texture_cache_done(const uint8_t *p,size_t n) {}
void void_texture_cache_prefault_time(uint64_t ns) {}
const utx_entry *void_texture_cache_find(uint32_t f,uint32_t w,uint32_t h,uint32_t levels,const uint8_t *raw,uint32_t pitch) {
    return utx_find(entries,count,utx_key(&tables,f,w,h,raw,(size_t)pitch*((h+3)/4)));
}
__declspec(dllexport) void r10_bc_decode(int,int,const uint8_t*,uint32_t,uint32_t,uint32_t,uint8_t*,uint32_t);
__declspec(dllexport) int r10_bc1_astc(const uint8_t*,size_t,uint8_t*);
__declspec(dllexport) int r10_bc1_astc_mode(const uint8_t*,size_t,uint8_t*,int,size_t*);
'''

WRAPPER = r'''
static uint8_t *captured;
static unsigned capture_at[16], modes[16], stores, copies;
static int create_storage(r10_device *d,r10_resource *r) { ++stores; return 1; }
static void update_storage(r10_device *d,r10_resource *r,unsigned sub,unsigned x,unsigned y,unsigned z,unsigned w,unsigned h,unsigned dep,const void *data,unsigned row,unsigned bytes) {
    modes[sub]=r->converted;
    if(r->converted) memcpy(captured+capture_at[sub],data,bytes);
    else r10_bc_decode(1,0,data,w,h,row,captured+capture_at[sub],w*4);
}
static void copy_storage(r10_device *d,r10_resource *dst,unsigned ds,unsigned x,unsigned y,unsigned z,r10_resource *src,unsigned ss,const uint32_t *box) {
    if(src->converted!=dst->converted) abort(); ++copies;
}
static int key_order(const void *a,const void *b) {
    uint64_t x=((const utx_entry*)a)->key,y=((const utx_entry*)b)->key;return x<y?-1:x>y;
}
static void setup_chain(const uint8_t *raw,unsigned n,unsigned w,unsigned h,unsigned levels) {
    unsigned alpha=0;
    for(unsigned i=0;i<n;i+=8) {
        unsigned a=raw[i]|raw[i+1]<<8,b=raw[i+2]|raw[i+3]<<8;
        if(a<=b)for(unsigned j=0;j<16;j++)alpha|=((raw[i+4+j/4]>>(2*(j%4)))&3)==3;
    }
    pack=malloc(72+n); pack_size=72+n;memcpy(pack+72,raw,n); count=levels;entries=calloc(levels,sizeof *entries);tvtx_crc_init(&tables);
    unsigned at=72,remain=n;
    for(unsigned l=0;l<levels;l++) {
        unsigned bytes=((w+3)/4)*((h+3)/4)*8;
        utx_entry e={utx_key(&tables,0x31545844u,w,h,pack+at,bytes),at,0,remain,0,(alpha?TVTX_GL_ETC2_RGBA8:TVTX_GL_ETC2_RGB8),w,h,levels-l,1,0};entries[l]=e;
        at+=bytes;remain-=bytes;w=w>1?w/2:1;h=h>1?h/2:1;
    }
    qsort(entries,levels,sizeof *entries,key_order);
}
__declspec(dllexport) unsigned run_chain(const uint8_t *raw,unsigned n,unsigned w,unsigned h,unsigned levels,unsigned astc,uint8_t *out,unsigned reverse) {
    setup_chain(raw,n,w,h,levels);
    if(astc&2)for(unsigned i=0;i<count;i++)entries[i].gl_format=TVTX_GL_ETC2_RGB8;
    if(astc&4)for(unsigned i=0;i<count;i++)if(entries[i].width==w && entries[i].height==h) {
        entries[i].levels=1;entries[i].raw_bytes=((w+3)/4)*((h+3)/4)*8;
    }
    captured=out; stores=copies=0;memset(modes,0,sizeof modes);
    test_backend be={1|(astc?2:0),NULL,create_storage,update_storage,copy_storage};r10_device d={&be};r10_dev=&d;
    r10_format f={R10_FMT_BC,1,8,"BC1"};r10_resource r={{2,1,0,0,8,0,w,h,levels},&f,levels,0,0,0,NULL};r10_pack_prepare(&d,&r);
    unsigned offsets[16],at=0,capture=0;
    for(unsigned l=0;l<levels;l++) { unsigned lw,lh,dep;r10_subresource_size(&r,l,&lw,&lh,&dep); offsets[l]=at;at+=((lw+3)/4)*((lh+3)/4)*8;capture_at[l]=capture;capture+=lw*lh*4; }
    for(unsigned i=0;i<levels;i++) {unsigned l=reverse?levels-1-i:i,lw,lh,dep;r10_subresource_size(&r,l,&lw,&lh,&dep);unsigned pitch=((lw+3)/4)*8;
        r10_texture_write(&d,&r,l,0,0,0,lw,lh,1,raw+offsets[l],pitch,pitch*((lh+3)/4)); }
    unsigned result=r.converted;r10_pack_release(&r);free(entries);free(pack);pack=NULL;return result;
}
__declspec(dllexport) unsigned copy_case(unsigned source_mode,unsigned dest_mode) {
    uint8_t raw[8]={0xe0,7,0x20,0,0xe4,0xe4,0xe4,0xe4},out[64]={0};
    setup_chain(raw,8,4,4,1);captured=out;capture_at[0]=0;copies=stores=0;
    test_backend be={3,NULL,create_storage,update_storage,copy_storage};r10_device d={&be};r10_dev=&d;
    r10_format f={R10_FMT_BC,1,8,"BC1"};const uint8_t *sr[1]={pack+72},*dr[1]={NULL};
    r10_resource src={{2,1,0,0,8,0,4,4,1},&f,1,1,source_mode,0,sr};
    r10_resource dst={{2,1,0,0,8,0,4,4,1},&f,1,1,dest_mode,0,dr};
    r10_texture_copy(&d,&dst,0,0,0,0,&src,0,NULL);
    unsigned result=dst.converted;free(entries);free(pack);pack=NULL;return result;
}
__declspec(dllexport) unsigned mutation_case(void) {
    uint8_t raw[40],bad[32],out[320]={0};
    const uint8_t block[8]={0xe0,7,0x20,0,0xe4,0xe4,0xe4,0xe4};
    for(unsigned i=0;i<5;i++)memcpy(raw+i*8,block,8);
    memcpy(bad,raw,32);bad[0]=0;bad[1]=0;bad[4]=3;
    setup_chain(raw,40,8,8,2);captured=out;capture_at[0]=0;capture_at[1]=256;stores=0;
    test_backend be={3,NULL,create_storage,update_storage,copy_storage};r10_device d={&be};r10_dev=&d;
    r10_format f={R10_FMT_BC,1,8,"BC1"};r10_resource r={{2,1,0,0,8,0,8,8,2},&f,2,0,0,0,NULL};
    r10_pack_prepare(&d,&r);
    r10_texture_write(&d,&r,1,0,0,0,4,4,1,raw+32,8,8);
    r10_texture_write(&d,&r,0,0,0,0,8,8,1,raw,16,32);
    if(r.converted!=2)abort();
    r10_texture_write(&d,&r,0,0,0,0,8,8,1,bad,16,32);
    unsigned result=r.converted;r10_pack_release(&r);free(entries);free(pack);pack=NULL;return result;
}
__declspec(dllexport) unsigned get_copies(void) { return copies; }
__declspec(dllexport) unsigned get_mode(unsigned l) { return modes[l]; }
__declspec(dllexport) unsigned get_stores(void) { return stores; }
__declspec(dllexport) unsigned long long get_approximated(void) { return mask_approximated_blocks; }
__declspec(dllexport) const char *get_log(void) { r10_pack_mask_totals();return last_log; }
'''

def build_native(directory):
    out = Path(directory)
    source = (ROOT/'android/render10/r10_pack.c').read_text()
    source = re.sub(r'^#include .*\n', '', source, flags=re.M)
    cache = (ROOT/'android/host/texture_cache.c').read_text()
    start = cache.index('const utx_entry *void_texture_cache_chain(')
    cache = cache[start:cache.index('\n}',start)+2]
    decoder = (ROOT/'android/render10/r10_format.c').read_text()
    decoder = decoder[decoder.index('static void bc_colors('):]
    decoder = decoder.replace('void r10_bc_decode(', '__declspec(dllexport) void r10_bc_decode(')
    decoder = decoder.replace('int r10_bc1_astc(', '__declspec(dllexport) int r10_bc1_astc(')
    decoder = decoder.replace('int r10_bc1_astc_mode(', '__declspec(dllexport) int r10_bc1_astc_mode(')
    c=out/'mask.c';c.write_text(HARNESS+cache+source+decoder+WRAPPER)
    env,linker=environment('x64');obj=out/'mask.obj';dll=out/'mask.dll'
    subprocess.run([str(CLANG),'/nologo','/O2','/MD','/c',str(c),'/I'+str(ROOT),'/Fo'+str(obj)],env=env,check=True,timeout=60)
    subprocess.run([str(linker),'/nologo','/dll','/noentry','ucrt.lib','vcruntime.lib','msvcrt.lib','kernel32.lib',str(obj),'/OUT:'+str(dll)],env=env,check=True,timeout=60)
    return dll

def build_reference(directory):
    out=Path(directory);cpp=out/'reference.cpp';obj=out/'reference.obj';dll=out/'reference.dll'
    cpp.write_text(r'''
#include "reference/astcenc/Source/astcenc.h"
extern "C" __declspec(dllexport) int reference_decode(int srgb,const unsigned char *blocks,unsigned long long size,unsigned w,unsigned h,unsigned char *out) {
    astcenc_config config;
    astcenc_error rc=astcenc_config_init(srgb?ASTCENC_PRF_LDR_SRGB:ASTCENC_PRF_LDR,4,4,1,ASTCENC_PRE_FAST,0,&config);
    if(rc) return rc;
    astcenc_context *context=nullptr;rc=astcenc_context_alloc(&config,1,&context,nullptr);if(rc)return rc;
    void *slices[]={out};astcenc_image image={w,h,1,ASTCENC_TYPE_U8,slices};
    const astcenc_swizzle swizzle={ASTCENC_SWZ_R,ASTCENC_SWZ_G,ASTCENC_SWZ_B,ASTCENC_SWZ_A};
    rc=astcenc_decompress_image(context,blocks,size,&image,&swizzle,0);astcenc_context_free(context);return rc;
}
''')
    objects=sorted((ROOT/'build/texture-codec').glob('astcenc_*.obj'))
    if not objects:raise RuntimeError('Build tools/build_texture_codec.py for reference ASTC objects')
    env,linker=environment('x64')
    subprocess.run([str(linker.with_name('cl.exe')),'/nologo','/O2','/MD','/std:c++17','/c',str(cpp),'/I'+str(ROOT),'/Fo'+str(obj)],env=env,check=True,timeout=60)
    subprocess.run([str(linker),'/nologo','/dll','/noentry',str(obj),*map(str,objects),'ucrt.lib','vcruntime.lib','msvcrt.lib','msvcprt.lib','kernel32.lib','/OUT:'+str(dll)],env=env,check=True,timeout=60)
    return dll

class Etc2Mask(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp=tempfile.TemporaryDirectory();cls.addClassCleanup(cls.tmp.cleanup)
        cls.native=C.CDLL(str(build_native(cls.tmp.name)))
        cls.addClassCleanup(C.windll.kernel32.FreeLibrary,C.c_void_p(cls.native._handle))
        cls.native.r10_bc1_astc.argtypes=[C.c_void_p,C.c_size_t,C.c_void_p]
        cls.native.r10_bc1_astc_mode.argtypes=[C.c_void_p,C.c_size_t,C.c_void_p,C.c_int,C.POINTER(C.c_size_t)]
        cls.native.r10_bc_decode.argtypes=[C.c_int,C.c_int,C.c_void_p,C.c_uint32,C.c_uint32,C.c_uint32,C.c_void_p,C.c_uint32]
        cls.native.run_chain.argtypes=[C.c_void_p,C.c_uint32,C.c_uint32,C.c_uint32,C.c_uint32,C.c_uint32,C.c_void_p,C.c_uint32]
        cls.native.get_log.restype=C.c_char_p
        cls.native.get_approximated.restype=C.c_uint64
        cls.reference=C.CDLL(str(build_reference(cls.tmp.name)))
        cls.addClassCleanup(C.windll.kernel32.FreeLibrary,C.c_void_p(cls.reference._handle))
        cls.reference.reference_decode.argtypes=[C.c_int,C.c_void_p,C.c_uint64,C.c_uint32,C.c_uint32,C.c_void_p]
        codec_path=ROOT/'build/texture-codec/texconv.dll'
        if not codec_path.exists():raise RuntimeError('Build tools/build_texture_codec.py for the reference ASTC decoder')
        spec=importlib.util.spec_from_file_location('textures',ROOT/'tools/bioshock_textures.py');t=importlib.util.module_from_spec(spec);spec.loader.exec_module(t)
        cls.codec=t.Codec(codec_path)
        cls.codec.lib.texconv_decode_converted.argtypes=[C.c_uint32,C.c_void_p,C.c_uint32,C.c_uint32,C.c_void_p]
    def compare(self,raw,w,h):
        blocks=((w+3)//4)*((h+3)//4);encoded=(C.c_ubyte*(blocks*16))();source=(C.c_ubyte*(w*h*4))();decoded=(C.c_ubyte*(w*h*4))()
        self.assertEqual(self.native.r10_bc1_astc(raw,blocks,encoded),1)
        self.native.r10_bc_decode(1,0,raw,w,h,((w+3)//4)*8,source,w*4)
        maxima=[0]*4
        for srgb in (0,1):
            self.assertEqual(self.reference.reference_decode(srgb,encoded,blocks*16,w,h,decoded),0)
            maxima=[max(maxima[c],max(abs(source[i]-decoded[i]) for i in range(c,len(source),4))) for c in range(4)]
            for c in range(4):self.assertLessEqual(maxima[c],2)
            for i,v in enumerate(source):
                if v==0:self.assertEqual(decoded[i],0)
        return maxima
    def test_synthetic_reference_decode(self):
        rng=random.Random(92012);blocks=[]
        for _ in range(5000):
            a,b=sorted((rng.randrange(65536),rng.randrange(65536)),reverse=True)
            if a==b:a=min(a+1,65535);b=max(b-1,0)
            blocks.append(struct.pack('<HHI',a,b,rng.getrandbits(32)))
        for a,b in ((0x7e0,0x20),(0xf800,0x800),(0x1f,1),(0xffff,0),(0,0),(0x7e0,0x7e0)):
            bits=0xe4e4e4e4 if a>b else 0x55555555
            blocks.append(struct.pack('<HHI',a,b,bits))
        # One block per row also checks weight orientation and partial edge texels.
        print('Synthetic ASTC max RGBA error:',self.compare(b''.join(blocks),4,len(blocks)*4))
        self.compare(blocks[0],1,3)
        self.assertEqual(self.native.r10_bc1_astc(struct.pack('<HHI',1,2,2),1,None),1)
        self.assertEqual(self.native.r10_bc1_astc(struct.pack('<HHI',1,2,3),1,None),0)
        self.assertEqual(self.native.r10_bc1_astc(struct.pack('<HHI',1,2,0x55555555),1,None),1)
    def test_synthetic_mask_encode_and_storage_choice(self):
        mask=struct.pack('<HHI',0x7e0,0x20,0xe4e4e4e4)
        # 8x8 + 4x4; process lower mip first to exercise real parent-chain lookup.
        raw=mask*5;out=(C.c_ubyte*320)()
        self.assertEqual(self.native.run_chain(raw,len(raw),8,8,2,1,out,1),2)
        self.assertEqual([self.native.get_mode(i) for i in range(2)],[2,2])
        self.assertEqual(self.native.get_stores(),1)
        # A deduplicated parent may have only a one-level index entry; the
        # source DDS's RGB8 format still guarantees full-chain opacity.
        for reverse in (0,1):
            self.assertEqual(self.native.run_chain(raw,len(raw),8,8,2,5,out,reverse),2)
            self.assertEqual([self.native.get_mode(i) for i in range(2)],[2,2])
        self.assertEqual(self.native.run_chain(raw,len(raw),8,8,2,0,out,1),0)
        self.assertEqual([self.native.get_mode(i) for i in range(2)],[0,0])
        ordinary=struct.pack('<HHI',0xffff,0x0841,0xe4e4e4e4)
        mixed=ordinary*4+mask
        for reverse in (0,1):
            self.assertEqual(self.native.run_chain(mixed,len(mixed),8,8,2,1,out,reverse),2)
            self.assertEqual([self.native.get_mode(i) for i in range(2)],[2,2])
        # A bad palette anywhere rejects the whole chain even if top is safe.
        bad=mask*4+struct.pack('<HHI',0,0x7e0,3)
        self.assertEqual(self.native.run_chain(bad,len(bad),8,8,2,1,out,0),0)
        self.assertEqual([self.native.get_mode(i) for i in range(2)],[0,0])
        # Explicit opaque metadata permits the black-palette approximation;
        # the same BC1 bytes with normal EAC metadata above must preserve alpha.
        previous=self.native.get_approximated()
        self.assertEqual(self.native.run_chain(bad,len(bad),8,8,2,3,out,1),2)
        self.assertEqual([self.native.get_mode(i) for i in range(2)],[2,2])
        self.assertGreater(self.native.get_approximated(),previous)
        self.assertRegex(self.native.get_log().decode(),r'^etc2 mask fallback: astc=\d+ rgba8=\d+ approx_blocks=\d+$')
    def test_later_write_restores_entire_resource(self):
        self.assertEqual(self.native.mutation_case(),0)
        self.assertEqual(self.native.get_stores(),2)
        self.assertEqual([self.native.get_mode(i) for i in range(2)],[0,0])

    def test_mixed_storage_copies(self):
        # Source ASTC -> destination ETC2 and the reverse must re-upload source
        # blocks, never issue a raw copy between different compression formats.
        for source,dest in ((2,1),(1,2),(0,2)):
            self.assertEqual(self.native.copy_case(source,dest),2)
            self.assertEqual(self.native.get_copies(),0)
        self.assertEqual(self.native.copy_case(2,2),2)
        self.assertEqual(self.native.get_copies(),1)

    def test_real_rosie_reference_decode(self):
        path=ROOT/'work/relay-20261209/etc2/RosieBody_ES.dds'
        if not path.exists():self.skipTest('Private Rosie fixture not extracted')
        dds=path.read_bytes();raw=dds[128:];safe=[];rejected=0
        for at in range(0,len(raw),8):
            block=raw[at:at+8]
            if self.native.r10_bc1_astc(block,1,None):safe.append(block)
            else:rejected+=1
        maxima=[0]*4
        for at in range(0,len(safe),1024):
            batch=safe[at:at+1024]
            maxima=[max(a,b) for a,b in zip(maxima,self.compare(b''.join(batch),4,len(batch)*4))]
        self.assertEqual(self.native.r10_bc1_astc(raw,len(raw)//8,None),1)
        self.assertEqual(rejected,0)
        print('Rosie ASTC blocks:',len(safe),'rejected:',rejected,'max RGBA error:',maxima)
        out=(C.c_ubyte*(len(raw)*8))()
        for reverse in (0,1):
            self.assertEqual(self.native.run_chain(raw,len(raw),512,512,8,1,out,reverse),2)
            self.assertEqual([self.native.get_mode(i) for i in range(8)],[2]*8)
        # Decode the actual recorded production uploads, including both trit and
        # four-weight blocks, at their real mip dimensions.
        w=h=512;raw_at=out_at=0
        for _ in range(8):
            n=((w+3)//4)*((h+3)//4)*8;pixels=w*h*4;expected=(C.c_ubyte*pixels)();decoded=(C.c_ubyte*pixels)()
            self.native.r10_bc_decode(1,0,raw[raw_at:raw_at+n],w,h,((w+3)//4)*8,expected,w*4)
            payload=bytes(out)[out_at:out_at+n*2]
            for srgb in (0,1):
                self.assertEqual(self.reference.reference_decode(srgb,payload,len(payload),w,h,decoded),0)
                self.assertLessEqual(max(abs(a-b) for a,b in zip(expected,decoded)),2)
                self.assertTrue(all(b==0 for a,b in zip(expected,decoded) if a==0))
            raw_at+=n;out_at+=pixels;w=max(1,w//2);h=max(1,h//2)

    def test_trit_permutation_and_midpoints(self):
        import itertools
        rng=random.Random(301)
        blocks=[]
        for trits in itertools.product(range(3),repeat=5):
            values=list(trits)+[rng.randrange(3) for _ in range(11)]
            bits=sum(({0:0,1:2,2:1}[value])<<(2*i) for i,value in enumerate(values))
            blocks.append(struct.pack('<HHI',0,0x7e0,bits))
            blocks.append(struct.pack('<HHI',0x1f,0x400,bits))
        for _ in range(2000):
            a,b=sorted((rng.randrange(65536),rng.randrange(65536)))
            bits=sum(rng.randrange(3)<<(2*i) for i in range(16))
            blocks.append(struct.pack('<HHI',a,b,bits))
        print('Trit ASTC max RGBA error:',self.compare(b''.join(blocks),4,len(blocks)*4))

    def test_opaque_black_approximation(self):
        rng=random.Random(302);blocks=[]
        for i in range(2000):
            a,b=sorted((rng.randrange(65536),rng.randrange(65536)))
            if i%2:a,b=sorted((a&0x7ff,b&0x7ff)) # zero red throughout this half of the blocks
            bits=3|sum(rng.randrange(4)<<(2*j) for j in range(1,16))
            blocks.append(struct.pack('<HHI',a,b,bits))
        raw=b''.join(blocks);n=len(blocks);encoded=(C.c_ubyte*(n*16))();approx=C.c_size_t()
        self.assertEqual(self.native.r10_bc1_astc_mode(raw,n,None,0,None),0)
        self.assertEqual(self.native.r10_bc1_astc_mode(raw,n,encoded,1,C.byref(approx)),1)
        self.assertEqual(approx.value,n)
        expected=(C.c_ubyte*(n*64))();decoded=(C.c_ubyte*(n*64))()
        self.native.r10_bc_decode(1,0,raw,4,n*4,8,expected,16)
        maxima=[0]*3;sums=[0]*3
        for srgb in (0,1):
            self.assertEqual(self.reference.reference_decode(srgb,encoded,n*16,4,n*4,decoded),0)
            self.assertTrue(all(decoded[i]==255 for i in range(3,len(decoded),4)))
            for block in range(n):
                for c in range(3):
                    zero=all(expected[block*64+i*4+c]==0 for i in range(16))
                    if zero:self.assertTrue(all(decoded[block*64+i*4+c]==0 for i in range(16)))
            for c in range(3):
                errors=[abs(expected[i]-decoded[i]) for i in range(c,len(expected),4)]
                maxima[c]=max(maxima[c],max(errors));sums[c]+=sum(errors)
        print('Opaque black approximation max RGB error:',maxima,'mean:',[s/(n*16*2) for s in sums])




if __name__=='__main__':unittest.main()
