// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal Xiaomi hardware-detection userspace ABI for Renoir.
 * Based on the observed ianchb 6.12 contract, not the old hardware drivers.
 * These are status attributes only; they never program the switch/haptics.
 */
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/kobject.h>
#include <linux/sysfs.h>
#include <linux/errno.h>
#include <linux/string.h>
#include "mmhardware_others.h"

struct mmhardware_status {
	struct kobj_attribute attr;
	enum hardware_id id;
	int registered;
};

static struct kobject *others_kobj;

static ssize_t status_show(struct kobject *kobj, struct kobj_attribute *attr,
			   char *buf)
{
	struct mmhardware_status *s =
		container_of(attr, struct mmhardware_status, attr);

	return sysfs_emit(buf, "%d\n", READ_ONCE(s->registered));
}

/* Preserve the existing 0644 detection-attribute ABI. Writes historically
 * acknowledge receipt but never change registered hardware status.
 */
static ssize_t status_store(struct kobject *kobj, struct kobj_attribute *attr,
			    const char *buf, size_t count)
{
	return count;
}
#define MM_STATUS(id_, name_) { \
	.attr = __ATTR(name_, 0644, status_show, status_store), \
	.id = id_, \
}
static struct mmhardware_status statuses[] = {
	MM_STATUS(MM_HW_HAPTIC_1, haptic1),
	MM_STATUS(MM_HW_HAPTIC_2, haptic2),
	MM_STATUS(MM_HW_AS, audioswitch),
};
static struct attribute *mm_attrs[] = {
	&statuses[0].attr.attr,
	&statuses[1].attr.attr,
	&statuses[2].attr.attr,
	NULL,
};
static const struct attribute_group mm_group = {
	.attrs = mm_attrs,
};

static struct mmhardware_status *find_status(enum hardware_id id)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(statuses); i++)
		if (statuses[i].id == id)
			return &statuses[i];
	return NULL;
}

int register_otherkobj_under_mmsysfs(enum hardware_id id, const char *name)
{
	struct mmhardware_status *s;

	/* ianchb's public interface returned -2/-3/-4 in these three cases. */
	if (!name)
		return -2;
	s = find_status(id);
	if (!s)
		return -3;
	if (cmpxchg(&s->registered, 0, 1))
		return -4;
	return 0;
}
EXPORT_SYMBOL(register_otherkobj_under_mmsysfs);

/* New lifetime-safe counterpart for the native 7.3 FSA probe/remove pair.
 * No fabricated haptic registration; only a real consumer changes status.
 */
int unregister_otherkobj_under_mmsysfs(enum hardware_id id)
{
	struct mmhardware_status *s = find_status(id);

	if (!s)
		return -EINVAL;
	if (cmpxchg(&s->registered, 1, 0) != 1)
		return -ENOENT;
	return 0;
}
EXPORT_SYMBOL_GPL(unregister_otherkobj_under_mmsysfs);

static int __init mmhardware_others_init(void)
{
	int ret;

	others_kobj = kobject_create_and_add("others", kernel_kobj->parent);
	if (!others_kobj)
		return -ENOMEM;
	ret = sysfs_create_group(others_kobj, &mm_group);
	if (ret) {
		kobject_put(others_kobj);
		others_kobj = NULL;
		return ret;
	}
	return 0;
}
module_init(mmhardware_others_init);

static void __exit mmhardware_others_exit(void)
{
	sysfs_remove_group(others_kobj, &mm_group);
	kobject_put(others_kobj);
	others_kobj = NULL;
}
module_exit(mmhardware_others_exit);
MODULE_DESCRIPTION("Renoir Xiaomi hardware detection status");
MODULE_LICENSE("GPL v2");
