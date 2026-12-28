#!/usr/bin/env python3
"""Host test for the production MSI vector and DMA lifetime functions.

Uses software IRQ descriptors and a tracked mock resource mapping.  It does not
model an actual GIC, PCIe transactions, SMMU mappings or interrupt timing.
"""
import subprocess
import tempfile
from pathlib import Path

src = (Path(__file__).resolve().parents[1] /
       "drivers/pci/controller/pci-msm-msi.c").read_text()

def function(name):
    import re
    m = re.search(r"(?m)^static [^\n]*\b" + name + r"\([^;{]*\)\n\{", src)
    assert m, name
    return src[m.start():src.index("\n}", m.end()) + 2]

pre = r'''
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#define MSI_IRQ_PER_GRP 32
#define GFP_KERNEL 0
#define DMA_FROM_DEVICE 0
#define lower_32_bits(x) ((uint32_t)(x))
#define upper_32_bits(x) ((uint32_t)((x)>>32))
#define kzalloc(n,f) calloc(1,n)
#define kfree(p) free(p)
#define WARN_ON(x) (x)
#define dev_err(...) do {} while (0)
#define mutex_lock(x) do {} while (0)
#define mutex_unlock(x) do {} while (0)
#define is_power_of_2(x) ((x)&&!((x)&((x)-1)))
typedef uint32_t u32;
typedef uint64_t dma_addr_t;
typedef unsigned int irq_hw_number_t;
enum { MSM_MSI_TYPE_QCOM, MSM_MSI_TYPE_SNPS };
struct list_head { struct list_head *next, *prev; };
static void list_init(struct list_head *h) { h->prev=h->next=h; }
static void list_add_tail(struct list_head *n,struct list_head *h) {
 n->prev=h->prev;n->next=h;h->prev->next=n;h->prev=n;
}
static void list_del(struct list_head *n) {
 n->prev->next=n->next;n->next->prev=n->prev;
}
#define list_for_each_entry(p,h,m) for(struct list_head *n=(h)->next;n!=(h)&&((p)=(void*)((char*)n - offsetof(__typeof__(*p),m)),true);n=n->next)
struct device {int id;};
struct msm_msi;
struct msm_msi_client {struct list_head node;struct msm_msi *msi;struct device *dev;u32 nr_irqs;dma_addr_t msi_addr;};
struct msm_msi_grp;
struct msm_msi_irq {struct msm_msi_client*client; struct msm_msi_grp*grp;u32 grp_index;unsigned hwirq;u32 pos;};
struct msm_msi_grp {struct msm_msi *msi; struct msm_msi_irq irqs[MSI_IRQ_PER_GRP];};
struct msm_msi {struct list_head clients;struct device *dev;unsigned int nr_virqs;struct msm_msi_grp *grps;unsigned long *bitmap;int mutex;int type;dma_addr_t msi_addr;u32 msi_addr_size;};
struct irq_domain {void *host_data;};
struct irq_data {irq_hw_number_t hwirq;void *chip_data;};
struct msi_desc {struct device *dev;};
typedef struct {struct msi_desc *desc;} msi_alloc_info_t;
struct msi_msg {u32 address_lo,address_hi,data;};
static struct irq_data phys[128], logical[256];
static bool physical_valid[128];
static bool logical_valid[256];
static int msm_msi_bottom_irq_chip = 0, handle_simple_irq = 0;
static struct irq_data *irq_get_irq_data(unsigned n) {return n<128 && physical_valid[n]?&phys[n]:NULL;}
static struct irq_data *irq_domain_get_irq_data(struct irq_domain *d,unsigned n) { (void)d;return n<256&&logical_valid[n]?&logical[n]:NULL;}
static unsigned int irqd_to_hwirq(struct irq_data*d) {return d->hwirq;}
static void *irq_data_get_irq_chip_data(struct irq_data*d) {return d->chip_data;}
static void irq_domain_set_info(struct irq_domain*d,unsigned v,unsigned h,int*c,void*p,int handler,void*a,void*b) {
 (void)d;(void)c;(void)handler;(void)a;(void)b;assert(v<256);logical_valid[v]=true;logical[v].hwirq=h;logical[v].chip_data=p;
}
static unsigned int minbits(unsigned long *bm,unsigned p) {return (*bm>>p)&1;}
static unsigned bitmap_find_next_zero_area(unsigned long *bm,unsigned size,unsigned start,unsigned count,unsigned align) {
 unsigned p=(start+align)&~align;
 for(;p+count<=size;p+=align+1) {
  bool used=false; for(unsigned i=0;i<count;i++) if(minbits(bm,p+i)) used=true;
  if(!used)return p;
 }return size;
}
static void bitmap_set(unsigned long *bm,unsigned p,unsigned n) {for(unsigned i=0;i<n;i++)*bm|=1UL<<(p+i);}
static void bitmap_clear(unsigned long *bm,unsigned p,unsigned n) {for(unsigned i=0;i<n;i++)*bm&=~(1UL<<(p+i));}
static int maps,unmaps;static bool map_fail;
static dma_addr_t dma_map_resource(struct device*dev,dma_addr_t p,u32 sz,int d,int attr) {
 (void)d;(void)attr;assert(p==0x17a10040);assert(sz==8192);
 if(map_fail)return UINT64_MAX;
 maps++;return 0x100000000ULL + ((dma_addr_t)dev->id << 16) + 0x40;
}
static bool dma_mapping_error(struct device*d,dma_addr_t a) {(void)d;return a==UINT64_MAX;}
static void dma_unmap_resource(struct device*d,dma_addr_t a,u32 sz,int dir,int attr) {
 (void)dir;(void)attr;assert(sz==8192);assert(a==0x100000000ULL+((dma_addr_t)d->id<<16)+0x40);unmaps++;
}
'''
post = r'''
static unsigned long bitmap;
static struct msm_msi_grp grps[2];
static struct device owner={1}, guest={2};
static struct msm_msi msi={.nr_virqs=32,.grps=grps,.bitmap=&bitmap,.type=MSM_MSI_TYPE_QCOM,.msi_addr=0x17a10040,.msi_addr_size=8192};
static struct irq_domain domain={&msi};
static struct msi_desc desc={&owner};
static msi_alloc_info_t arg={&desc};
static void setup(void) {
 list_init(&msi.clients);
 for (unsigned i=0;i<64;i++) {
  struct msm_msi_irq *v=msm_msi_vector(&msi,i);
  v->grp=&grps[i/32];v->grp_index=i%32;v->pos=i;
  /* deliberately distinct Linux IRQ and GIC hwirq spaces */
  v->hwirq=10+i;physical_valid[v->hwirq]=true;phys[v->hwirq].hwirq=800+i;
 }
}
static void release(unsigned virq,unsigned n) {
 msm_msi_irq_domain_free(&domain,virq,n);
 for(unsigned i=0;i<n;i++)logical_valid[virq+i]=false;
}
int main(void) {
 struct msi_msg msg={};
 setup();
 assert(msm_msi_irq_domain_alloc(&domain,80,0,&arg)==-EINVAL);
 assert(msm_msi_irq_domain_alloc(&domain,80,3,&arg)==-EINVAL);
 map_fail=true;assert(msm_msi_irq_domain_alloc(&domain,80,4,&arg)==-ENOMEM);assert(bitmap==0&&maps==0&&msi.clients.next==&msi.clients);
 map_fail=false;
 assert(msm_msi_irq_domain_alloc(&domain,80,4,&arg)==0);
 assert(msm_msi_irq_domain_alloc(&domain,90,4,&arg)==0);
 assert(maps==1&&bitmap==255&&logical[90].hwirq==4);
 msm_msi_irq_compose_msi_msg(&logical[90],&msg);
 assert(msg.address_hi==1&&msg.address_lo==0x10040&&msg.data==804);
 desc.dev=&guest;assert(msm_msi_irq_domain_alloc(&domain,100,8,&arg)==0);
 assert(maps==2&&logical[100].hwirq==8);
 msm_msi_irq_compose_msi_msg(&logical[100],&msg);
 assert(msg.address_lo==0x20040&&msg.data==808);
 assert(msm_msi_irq_domain_alloc(&domain,120,32,&arg)==-ENOSPC&&maps==2);
 release(80,4);assert(unmaps==0&&bitmap==0xfff0);
 release(90,4);assert(unmaps==1&&bitmap==0xff00);
 release(100,8);assert(unmaps==2&&bitmap==0&&msi.clients.next==&msi.clients);
 /* A mismatched SPI data run cannot be used as multi-MSI. */
 phys[11].hwirq=970;
 desc.dev=&owner;assert(msm_msi_irq_domain_alloc(&domain,128,4,&arg)==0);
 assert(logical[128].hwirq==4);
 release(128,4);assert(maps==3&&unmaps==3);
 phys[11].hwirq=801;
 for(unsigned i=0;i<32;i++)phys[10+i].hwirq=800+i*2+1;
 assert(msm_msi_irq_domain_alloc(&domain,128,4,&arg)==-ENOSPC);
 assert(bitmap==0&&maps==3);
 /* SNPS vectors are unique within a logical multi-group domain. */
 msi.type=MSM_MSI_TYPE_SNPS;msi.nr_virqs=64;
 assert(msm_msi_irq_domain_alloc(&domain,128,32,&arg)==0);
 assert(msm_msi_irq_domain_alloc(&domain,180,16,&arg)==0);
 assert(logical[180].hwirq==32);
 msm_msi_irq_compose_msi_msg(&logical[180],&msg);
 assert(msg.data==32&&msg.address_hi==0&&msg.address_lo==0x17a10040);
 release(128,32);release(180,16);
 assert(bitmap==0&&maps==3&&unmaps==3&&msi.clients.next==&msi.clients);
 puts("PASS: multi-MSI alignment, logical/physical IRQ separation, per-client doorbell mapping and exact-size release, failed map and ENOSPC rollback, SNPS slot uniqueness");
}
'''
names = ["msm_msi_vector", "msm_msi_data_aligned",
         "msm_msi_irq_domain_alloc", "msm_msi_irq_domain_free",
         "msm_msi_irq_compose_msi_msg"]
with tempfile.TemporaryDirectory() as tmp:
    file=Path(tmp)/"test.c"; exe=Path(tmp)/"test"
    file.write_text(pre + "\n".join(function(n) for n in names) + post)
    subprocess.run(["cc","-std=gnu11","-Wall","-Wextra","-g","-fsanitize=undefined",
                    "-fno-sanitize-recover=all",str(file),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
