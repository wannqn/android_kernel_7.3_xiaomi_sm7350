#!/usr/bin/env python3
"""Host regression for the actual QSMMUv500 owner-checked callback setter.

The IRQ functions are simulated: this checks pair lifetime/order and blocks
an emulated in-flight handler while unregistering; it does not emulate SMMU.
"""
import subprocess, tempfile
from pathlib import Path

kernel = Path(__file__).resolve().parents[1]
src = (kernel / "drivers/iommu/arm/arm-smmu/arm-smmu.c").read_text()
start = src.index("int qcom_iommu_set_fault_handler_sync(")
f = src[start:src.index("\n}", start) + 2]
pre = r'''
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <errno.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <pthread.h>
#include <sched.h>
#include <assert.h>
#define QCOM_SMMUV500 7
#define ARM_SMMU_INVALID_IRPTNDX 255
typedef void (*iommu_fault_handler_t)(void);
struct ops {int domain_ops;};
struct iommu_domain { void *ops; iommu_fault_handler_t handler; void *handler_token; };
struct impl { void *context_fault; };
struct arm_smmu_device { int model; struct impl *impl; unsigned num_context_irqs; int irqs[2]; };
struct cfg { unsigned irptndx; };
struct arm_smmu_domain { struct iommu_domain domain; struct arm_smmu_device *smmu; struct cfg cfg; };
static struct ops arm_smmu_ops;
static int shima=1, owner, other;
static struct impl impl;
static struct arm_smmu_device dev = { QCOM_SMMUV500, &impl, 2, {11,12} };
static struct arm_smmu_domain s = { {&arm_smmu_ops.domain_ops, NULL, NULL}, &dev, {1} };
static pthread_mutex_t qsmmuv500_fault_client_lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_rwlock_t irq_gate=PTHREAD_RWLOCK_INITIALIZER;
static atomic_int mask_enter,mask_done,unmask,reader_enter,reader_can_return,removed;
static int of_machine_is_compatible(const char *n){ return shima && strcmp(n,"qcom,shima")==0; }
static struct arm_smmu_domain *to_smmu_domain(struct iommu_domain *d){ return (void*)d; }
static void disable_irq(int irq) { assert(irq==12); atomic_fetch_add(&mask_enter,1); assert(!pthread_rwlock_wrlock(&irq_gate)); atomic_fetch_add(&mask_done,1); }
static void enable_irq(int irq){ assert(irq==12); atomic_fetch_add(&unmask,1); assert(!pthread_rwlock_unlock(&irq_gate)); }
#define mutex_lock(x) assert(!pthread_mutex_lock(x))
#define mutex_unlock(x) assert(!pthread_mutex_unlock(x))
static void iommu_set_fault_handler(struct iommu_domain *d,iommu_fault_handler_t h,void *o){d->handler=h;d->handler_token=o;}
static void cb(void){}
'''
post = r'''
static void *reader(void *unused) {
    (void)unused;
    assert(!pthread_rwlock_rdlock(&irq_gate));
    assert(s.domain.handler==cb && s.domain.handler_token==&owner);
    atomic_store(&reader_enter,1);
    while(!atomic_load(&reader_can_return)) sched_yield();
    assert(s.domain.handler==cb && s.domain.handler_token==&owner);
    assert(!pthread_rwlock_unlock(&irq_gate));
    return NULL;
}
static void *remover(void *unused) {
    (void)unused;
    assert(!qcom_iommu_set_fault_handler_sync(&s.domain, NULL, &owner));
    atomic_store(&removed,1);
    return NULL;
}
int main(void) {
    struct iommu_domain *d=&s.domain;
    assert(qcom_iommu_set_fault_handler_sync(NULL,cb,&owner)==-EINVAL);
    assert(qcom_iommu_set_fault_handler_sync(d,cb,NULL)==-EINVAL);
    d->ops=NULL; assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-EOPNOTSUPP);d->ops=&arm_smmu_ops.domain_ops;
    s.smmu=NULL;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-EOPNOTSUPP);s.smmu=&dev;
    shima=0;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-EOPNOTSUPP);shima=1;
    dev.model=0;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-EOPNOTSUPP);dev.model=QCOM_SMMUV500;
    dev.impl=NULL;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-EOPNOTSUPP);dev.impl=&impl;
    impl.context_fault=&owner;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-EOPNOTSUPP);impl.context_fault=NULL;
    s.cfg.irptndx=ARM_SMMU_INVALID_IRPTNDX;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-ENXIO);
    s.cfg.irptndx=2;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-ENXIO);s.cfg.irptndx=1;
    dev.irqs[1]=0;assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==-ENXIO);dev.irqs[1]=12;
    assert(mask_enter==0);
    assert(qcom_iommu_set_fault_handler_sync(d,cb,&owner)==0);
    assert(qcom_iommu_set_fault_handler_sync(d,cb,&other)==-EBUSY);
    assert(qcom_iommu_set_fault_handler_sync(d,NULL,&other)==-ENOENT);
    assert(d->handler==cb && d->handler_token==&owner);
    pthread_t a,b;
    assert(!pthread_create(&a,NULL,reader,NULL));while(!atomic_load(&reader_enter)) sched_yield();
    int before=atomic_load(&mask_enter);
    assert(!pthread_create(&b,NULL,remover,NULL));while(atomic_load(&mask_enter)==before)sched_yield();
    assert(!atomic_load(&removed) && mask_done==before);
    atomic_store(&reader_can_return,1);
    assert(!pthread_join(a,NULL));assert(!pthread_join(b,NULL));
    assert(removed && !d->handler && !d->handler_token);
    assert(qcom_iommu_set_fault_handler_sync(d,NULL,&owner)==-ENOENT);
    assert(mask_enter==mask_done && mask_done==unmask);
    puts("PASS: provider/IRQ gates, owner exclusivity, matching unregister, concurrent in-flight reader, balanced IRQ restore");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source, exe = Path(tmp)/"test.c", Path(tmp)/"test"
    source.write_text(pre+f+post)
    subprocess.run(["cc","-std=gnu11","-O2","-pthread","-Wall","-Wextra","-Werror",str(source),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True,timeout=10)
