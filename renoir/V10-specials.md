# Renoir V10 special provider source provenance

The following exact source files produced the accepted V10 test modules.
They are now native Kbuild targets rather than out-of-tree replacements.
The common kernel source and modern PM8008 regulator remain; the legacy
provider binds the DT's separate legacy platform children. This is source
consolidation, not a new on-device runtime validation.

| Native source | Expected module | Source SHA256 |
|---|---|---|
| drivers/clk/qcom/dispcc-shima.c | dispcc-shima.ko | 46a4e88db9824751e1bdc7953d414f511f56a349dfa2192dc25407df0fb4c0b9 |
| drivers/regulator/qcom_pm8008_legacy.c | qcom_pm8008_legacy.ko | c3d487606b99b4acaab5a77181b1f3e6811fbe31862091426937f5dff88ff2c8 |
| drivers/soc/qcom/fsa4480-i2c.c | fsa4480_i2c.ko | 1073358efec591177dbae4b16f075673b7385f19920c51b728568af716bee4c1 |
| drivers/soc/qcom/mmhardware_others.c | mmhardware_others.ko | 36a2053d325f682baae35316add08a21122d4a22a7e04aa1e88f8a03491599f3 |
| drivers/soc/qcom/mmhardware_others.h | FSA/status shared header | 1aba05a411fec78f539117c4d4eed9741efc6341c6d50c8a9c051f62a55a4464 |

Native module metadata must preserve the previously validated board-specific
camera startup order: qcom_i2c_pmic before qcom_pm8008_legacy and both before
camera; FSA4480 has its normal hard dependency on mmhardware_others. A new
full build and release-module validation are required before installation.
