#!/usr/bin/env python3
"""Verify the current port's source, generated config, and offline ARM64 builds.

Run from any directory. --out is an ARM64 Kbuild output; --config points to
the release Kconfig, which may come from a separate pinned-toolchain build.
This does not test firmware calls, MMIO or the handset.
"""
import argparse
import hashlib
import json
import re
import struct
import subprocess
from pathlib import Path

HERE = Path(__file__).resolve().parents[1]
DONOR = "2def367fc074042753b206fcd03f5300bc1b29df"
def cmd(*args, **kwargs):
    return subprocess.check_output([str(x) for x in args], **kwargs)
def digest(data):
    return hashlib.sha256(data).hexdigest()
def require(ok, why):
    if not ok:
        raise SystemExit("FAIL: " + why)
def c_body(text, name):
    pattern = r"(?m)^(?:static )?[^;\n]*?\b" + name + r"\s*\([^;{]*\)\s*\n\{"
    m = re.search(pattern, text)
    require(m is not None, "function " + name)
    return text[m.start():text.index("\n}", m.end())+2]
def uncomment(text):
    return re.sub(r"/\*.*?\*/|//[^\n]*|\s+", "", text, flags=re.S)
def arg_parser():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--ref", type=Path, default=HERE.parent/"ref-kernel")
    p.add_argument("--out", type=Path, required=True)
    p.add_argument("--config", type=Path, required=True)
    p.add_argument("--json", type=Path)
    return p.parse_args()
def main():
    args=arg_parser()
    def ref(p):
        return cmd("git", "-C", args.ref, "show", DONOR+":"+p)
    files=["drivers/clk/qcom/"+x+"-shima.c" for x in ("camcc","dispcc","gcc","gpucc","videocc")]
    files+=["drivers/pinctrl/qcom/pinctrl-shima.c","drivers/interconnect/qcom/shima.c"]
    files+=["include/dt-bindings/clock/qcom,"+x+"-shima.h" for x in ("camcc","dispcc","gcc","gpucc","videocc")]
    files+=["include/dt-bindings/interconnect/qcom,shima.h"]
    source={}
    for p in files:
        data=ref(p)
        if p=="drivers/interconnect/qcom/shima.c":
            require(data.count(b".remove_new = qcom_icc_rpmh_remove")==1, "donor ICC callback")
            data=data.replace(b".remove_new = qcom_icc_rpmh_remove",b".remove = qcom_icc_rpmh_remove")
        target=(HERE/p).read_bytes()
        if p=="drivers/clk/qcom/dispcc-shima.c":
            require(digest(target)=="46a4e88db9824751e1bdc7953d414f511f56a349dfa2192dc25407df0fb4c0b9", "accepted V10 DISPCC source")
        else:
            require(data==target, "donor platform data "+p)
        source[p]=digest(target)
    fn_files={"drivers/iommu/arm/arm-smmu/arm-smmu.c":
              "arm_smmu_handoff_cbs arm_smmu_enable_s1_translation arm_smmu_device_reset arm_smmu_write_context_bank arm_smmu_test_smr_masks",
              "drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c":
              "qsmmuv500_cfg_probe qsmmuv500_read_actlr_tbl qsmmuv500_tbu_register qsmmuv500_create qsmmuv500_impl_init",
              "drivers/soc/qcom/rpmh-rsc.c":"rpmh_probe_tcs_config"}
    functions={}
    for p,names in fn_files.items():
        old=ref(p).decode();new=(HERE/p).read_text()
        for n in names.split():
            body=uncomment(c_body(old,n))
            require(body==uncomment(c_body(new,n)),"runtime body differs from Renoir reference: "+n)
            functions[n]=digest(body.encode())
    required={
        "ARM64_4K_PAGES":"y","ARM64_VA_BITS_39":"y","ARM64_PA_BITS_48":"y","ARCH_SHIMA":"y","ARCH_YUPIK":"n",
        "MODVERSIONS":"y","GENDWARFKSYMS":"y","EXTENDED_MODVERSIONS":"y","BASIC_MODVERSIONS":"y","RUST":"y",
        "ANDROID_BINDER_IPC_RUST":"y","CFI":"y","DEBUG_INFO_BTF":"y","ARM_SMMU_DISABLE_BYPASS_BY_DEFAULT":"y",
        "QCOM_SECURE_BUFFER":"m","QCOM_DMABUF_HEAPS":"m","QCOM_DMABUF_HEAPS_CMA":"y","SM_GCC_7350":"m",
        "SM_DISPCC_7350":"m","SM_CAMCC_7350":"m","SM_GPUCC_7350":"m","SM_VIDEOCC_7350":"m",
        "INTERCONNECT_QCOM_SHIMA":"m","PINCTRL_SHIMA":"m","PHY_QCOM_UFS_V4_LAHAINA":"m","QCOM_Q6V5_PAS":"m",
        "PCI_MSM":"m","MHI_BUS":"m","SCHED_WALT":"n","SCHED_BORE":"n",
        "QCOM_MMHARDWARE_OTHERS":"m","QCOM_FSA4480_I2C":"m","REGULATOR_QCOM_PM8008_LEGACY":"m",
    }
    cfg=args.config.read_text();config={}
    for removed in ("REDWOOD_SPLASHCON", "REDWOOD_NETMGRD_QGKI"):
        require(not re.search(r"(?m)^(?:# )?CONFIG_"+removed+r"(?:=| is not set)", cfg), "removed board option "+removed)
    for key,value in required.items():
        m=re.search(r"^CONFIG_"+key+r'=(.*)$',cfg,re.M)
        actual=m.group(1) if m else ("n" if "# CONFIG_"+key+" is not set" in cfg.splitlines() else None)
        require(actual==value, f"{key} expected {value}, found {actual}")
        config[key]=actual
    groups={
        "clk/qcom":"gcc-shima camcc-shima dispcc-shima gpucc-shima videocc-shima clk-rpmh clk-rcg2 gdsc-regulator",
        "interconnect/qcom":"shima icc-rpmh bcm-voter","pinctrl/qcom":"pinctrl-shima pinctrl-msm",
        "phy/qualcomm":"phy-qcom-ufs-qmp-v4-lahaina phy-qcom-ufs","ufs/host":"ufs-qcom",
        "soc/qcom":"llcc-qcom rpmh-rsc panel_event_notifier smp2p","regulator":"rpmh-regulator",
        "remoteproc":"qcom_q6v5_pas","pci/controller":"pci-msm","pci/pcie":"aer",
        "usb/phy":"phy-msm-snps-hs","usb/dwc3":"dwc3-msm-core","tty/serial":"msm_geni_serial",
        "iommu/arm/arm-smmu":"arm-smmu arm-smmu-qcom",
        "dma-buf/heaps":"qcom_system_heap qcom_secure_system_heap qcom_cma_heap qcom_dma_heap qcom_dma_heap_secure_utils qcom_carveout_heap",
    }
    objects={}
    for sub,names in groups.items():
        for n in names.split():
            key=f"drivers/{sub}/{n}.o";data=(args.out/key).read_bytes()
            require(data[:6]==b'\x7fELF\x02\x01' and struct.unpack_from("<HH",data,16)==(1,183), "not AArch64 ET_REL: "+key)
            objects[key]=digest(data)
    checks={
        'drivers/dma-buf/heaps/qcom_system_heap.o':'qcom_system_heap_alloc_fresh',
        'drivers/dma-buf/heaps/qcom_secure_system_heap.o':'qcom_secure_system_heap_alloc_fresh',
        'drivers/dma-buf/heaps/qcom_cma_heap.o':'qcom_secure_cma_heap_alloc',
        'drivers/iommu/arm/arm-smmu/arm-smmu.o':'qcom_iommu_set_fault_handler_sync'}
    for p,n in checks.items():
        syms=cmd("nm","--defined-only",args.out/p).decode()
        require(re.search(r"(?m)^\w+ T "+n+r"$",syms) and "__export_symbol_"+n in syms,"expected function and export "+n)
    result={"scope":"offline reference, C ARM64 object and selected release config; not final module loading or hardware",
            "reference":DONOR,"source_files":source,"reference_function_bodies":functions,"target_config":config,
            "arm64_objects":objects,"confirmed_export_symbols":list(checks.values())}
    if args.json:
        args.json.write_text(json.dumps(result,indent=2,sort_keys=True)+"\n")
    print(f"PASS: {len(source)} platform sources/bindings, {len(functions)} runtime functions, {len(config)} config options, {len(objects)} ARM64 objects, {len(checks)} exports")
if __name__=="__main__":
    main()
