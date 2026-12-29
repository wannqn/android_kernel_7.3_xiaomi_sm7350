/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef RENOIR_MMHARDWARE_OTHERS_H
#define RENOIR_MMHARDWARE_OTHERS_H
/* Stable IDs from the working Renoir 6.12 Xiaomi detection interface. */
enum hardware_id {
	MM_HW_AS = 0x800,
	MM_HW_HAPTIC_1 = 0x1000,
	MM_HW_HAPTIC_2 = 0x2000,
};
int register_otherkobj_under_mmsysfs(enum hardware_id id, const char *name);
int unregister_otherkobj_under_mmsysfs(enum hardware_id id);
#endif
