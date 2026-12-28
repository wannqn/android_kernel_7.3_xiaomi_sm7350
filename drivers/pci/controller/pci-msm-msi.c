// SPDX-License-Identifier: GPL-2.0-only
/* Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries. */

#include <linux/interrupt.h>
#include <linux/iommu.h>
#include <linux/ipc_logging.h>
#include <linux/irqchip/chained_irq.h>
#include <linux/irqchip/irq-msi-lib.h>
#include <linux/irqdomain.h>
#include <linux/msi.h>
#include <linux/msm_pcie.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/of_pci.h>
#include <linux/pci.h>
#include <linux/platform_device.h>

#define PCIE_MSI_CTRL_BASE (0x820)
#define PCIE_MSI_CTRL_ADDR_OFFS (PCIE_MSI_CTRL_BASE)
#define PCIE_MSI_CTRL_UPPER_ADDR_OFFS (PCIE_MSI_CTRL_BASE + 0x4)
#define PCIE_MSI_CTRL_INT_N_EN_OFFS(n) (PCIE_MSI_CTRL_BASE + 0x8 + 0xc * (n))
#define PCIE_MSI_CTRL_INT_N_MASK_OFFS(n) (PCIE_MSI_CTRL_BASE + 0xc + 0xc * (n))
#define PCIE_MSI_CTRL_INT_N_STATUS_OFFS(n) \
	(PCIE_MSI_CTRL_BASE + 0x10 + 0xc * (n))

#define MSI_IRQ_PER_GRP (32)

enum msi_type {
	MSM_MSI_TYPE_QCOM,
	MSM_MSI_TYPE_SNPS,
};

struct msm_msi_irq {
	struct msm_msi_client *client;
	struct msm_msi_grp *grp; /* group the irq belongs to */
	u32 grp_index; /* index in the group */
	unsigned int hwirq; /* MSI controller hwirq */
	u32 pos; /* position in MSI bitmap */
};

struct msm_msi_grp {
	struct msm_msi *msi;
	/* registers for SNPS only */
	void __iomem *int_en_reg;
	void __iomem *int_mask_reg;
	void __iomem *int_status_reg;
	u32 mask; /* tracks masked/unmasked MSI */

	struct msm_msi_irq irqs[MSI_IRQ_PER_GRP];
};

struct msm_msi {
	struct list_head clients;
	struct device *dev;
	struct device_node *of_node;
	unsigned int nr_hwirqs;
	unsigned int nr_virqs;
	unsigned int nr_grps;
	struct msm_msi_grp *grps;
	unsigned long *bitmap; /* tracks used/unused MSI */
	struct mutex mutex; /* mutex for modifying MSI client list and bitmap */
	struct irq_domain *msi_domain; /* MSI parent; PCI creates child domains */
	phys_addr_t msi_addr;
	u32 msi_addr_size;
	enum msi_type type;
	spinlock_t cfg_lock; /* lock for configuring Synopsys MSI registers */
	bool cfg_access; /* control access to MSI registers */
	void __iomem *pcie_cfg;

	void (*mask_irq)(struct irq_data *data);
	void (*unmask_irq)(struct irq_data *data);
};

/* structure for each client of MSI controller */
struct msm_msi_client {
	struct list_head node;
	struct msm_msi *msi;
	struct device *dev; /* client's dev of pci_dev */
	u32 nr_irqs; /* nr_irqs allocated for client */
	dma_addr_t msi_addr;
};

static void msm_msi_snps_handler(struct irq_desc *desc)
{
	struct irq_chip *chip = irq_desc_get_chip(desc);
	struct msm_msi_grp *msi_grp;
	int i;
	u32 status, mask;

	chained_irq_enter(chip, desc);

	msi_grp = irq_desc_get_handler_data(desc);

	status = readl_relaxed(msi_grp->int_status_reg);

	/* Mask state is maintained by the parent irqchip. */
	mask = READ_ONCE(msi_grp->mask);
	status &= ~mask;
	writel_relaxed(status, msi_grp->int_status_reg);

	for (i = 0; status; i++, status >>= 1)
		if (status & 0x1)
			generic_handle_domain_irq(msi_grp->msi->msi_domain,
						  msi_grp->irqs[i].pos);

	chained_irq_exit(chip, desc);
}

static void msm_msi_qgic_handler(struct irq_desc *desc)
{
	struct irq_chip *chip = irq_desc_get_chip(desc);
	struct msm_msi_irq *msi_irq = irq_desc_get_handler_data(desc);

	chained_irq_enter(chip, desc);
	generic_handle_domain_irq(msi_irq->grp->msi->msi_domain, msi_irq->pos);
	chained_irq_exit(chip, desc);
}

static void msm_msi_snps_mask_irq(struct irq_data *data)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);
	struct msm_msi_grp *msi_grp = msi_irq->grp;
	struct msm_msi *msi = msi_grp->msi;
	unsigned long flags;

	spin_lock_irqsave(&msi->cfg_lock, flags);
	msi_grp->mask |= BIT(msi_irq->grp_index);
	if (msi->cfg_access)
		writel_relaxed(msi_grp->mask, msi_grp->int_mask_reg);
	spin_unlock_irqrestore(&msi->cfg_lock, flags);
}

static void msm_msi_qgic_mask_irq(struct irq_data *data)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);
	struct irq_data *parent_data = irq_get_irq_data(msi_irq->hwirq);

	if (parent_data && parent_data->chip->irq_mask)
		parent_data->chip->irq_mask(parent_data);
}

static void msm_msi_snps_unmask_irq(struct irq_data *data)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);
	struct msm_msi_grp *msi_grp = msi_irq->grp;
	struct msm_msi *msi = msi_grp->msi;
	unsigned long flags;

	spin_lock_irqsave(&msi->cfg_lock, flags);

	msi_grp->mask &= ~BIT(msi_irq->grp_index);
	if (msi->cfg_access)
		writel_relaxed(msi_grp->mask, msi_grp->int_mask_reg);

	spin_unlock_irqrestore(&msi->cfg_lock, flags);
}

static void msm_msi_qgic_unmask_irq(struct irq_data *data)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);
	struct irq_data *parent_data = irq_get_irq_data(msi_irq->hwirq);

	if (parent_data && parent_data->chip->irq_unmask)
		parent_data->chip->irq_unmask(parent_data);
}

static void msm_msi_mask_irq(struct irq_data *data)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);

	msi_irq->grp->msi->mask_irq(data);
}

static void msm_msi_unmask_irq(struct irq_data *data)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);

	msi_irq->grp->msi->unmask_irq(data);
}

/*
 * The PCI core owns each per-device MSI/MSI-X domain and endpoint masks.
 * The QGIC/SNPS parent owns actual interrupt masking, including during LPM.
 */
static bool msm_msi_init_dev_info(struct device *dev, struct irq_domain *domain,
				   struct irq_domain *real_parent,
				   struct msi_domain_info *info)
{
	struct msm_msi *msi = domain->host_data;

	if (msi->type == MSM_MSI_TYPE_SNPS)
		info->flags |= MSI_FLAG_NO_AFFINITY;
	return msi_lib_init_dev_msi_info(dev, domain, real_parent, info);
}

static const struct msi_parent_ops msm_msi_parent_ops = {
	.required_flags = MSI_FLAG_USE_DEF_DOM_OPS | MSI_FLAG_USE_DEF_CHIP_OPS |
			  MSI_FLAG_PCI_MSI_MASK_PARENT,
	.supported_flags = MSI_GENERIC_FLAGS_MASK | MSI_FLAG_MULTI_PCI_MSI |
			   MSI_FLAG_PCI_MSIX | MSI_FLAG_NO_AFFINITY,
	.bus_select_token = DOMAIN_BUS_PCI_MSI,
	.prefix = "MSM-",
	.init_dev_msi_info = msm_msi_init_dev_info,
};

static int msm_msi_irq_set_affinity(struct irq_data *data,
				      const struct cpumask *mask, bool force)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);
	struct irq_data *parent_data = irq_get_irq_data(msi_irq->hwirq);
	int ret;

	if (!parent_data || !parent_data->chip->irq_set_affinity)
		return -EINVAL;

	ret = parent_data->chip->irq_set_affinity(parent_data, mask, force);
	if (ret >= 0)
		irq_data_update_effective_affinity(data,
			irq_data_get_effective_affinity_mask(parent_data));
	return ret;
}

static void msm_msi_irq_compose_msi_msg(struct irq_data *data,
					  struct msi_msg *msg)
{
	struct msm_msi_irq *msi_irq = irq_data_get_irq_chip_data(data);
	struct irq_data *parent_data = irq_get_irq_data(msi_irq->hwirq);
	struct msm_msi_client *client = msi_irq->client;
	struct msm_msi *msi = client->msi;

	msg->address_lo = lower_32_bits(client->msi_addr);
	msg->address_hi = upper_32_bits(client->msi_addr);
	msg->data = msi->type == MSM_MSI_TYPE_QCOM ?
			irqd_to_hwirq(parent_data) : msi_irq->pos;
}

static struct irq_chip msm_msi_bottom_irq_chip = {
	.name = "msm_msi",
	.irq_set_affinity = msm_msi_irq_set_affinity,
	.irq_compose_msi_msg = msm_msi_irq_compose_msi_msg,
	.irq_mask = msm_msi_mask_irq,
	.irq_unmask = msm_msi_unmask_irq,
};

static struct msm_msi_irq *msm_msi_vector(struct msm_msi *msi, unsigned int pos)
{
	return &msi->grps[pos / MSI_IRQ_PER_GRP].irqs[pos % MSI_IRQ_PER_GRP];
}

/* Multi-MSI requires a naturally aligned run of consecutive MSI data. */
static bool msm_msi_data_aligned(struct msm_msi *msi, unsigned int pos,
				 unsigned int nr_irqs)
{
	struct irq_data *data;
	irq_hw_number_t first;
	unsigned int i;

	if (msi->type == MSM_MSI_TYPE_SNPS)
		return true;

	data = irq_get_irq_data(msm_msi_vector(msi, pos)->hwirq);
	if (!data)
		return false;
	first = irqd_to_hwirq(data);
	if (first & (nr_irqs - 1))
		return false;

	for (i = 1; i < nr_irqs; i++) {
		data = irq_get_irq_data(msm_msi_vector(msi, pos + i)->hwirq);
		if (!data || irqd_to_hwirq(data) != first + i)
			return false;
	}
	return true;
}

static int msm_msi_irq_domain_alloc(struct irq_domain *domain,
				      unsigned int virq, unsigned int nr_irqs,
				      void *args)
{
	struct msm_msi *msi = domain->host_data;
	msi_alloc_info_t *arg = args;
	struct msm_msi_client *tmp, *client = NULL;
	struct device *dev;
	unsigned int i, pos = 0;
	int ret = 0;

	if (!arg || !arg->desc || !arg->desc->dev ||
	    !is_power_of_2(nr_irqs) || nr_irqs > msi->nr_virqs)
		return -EINVAL;
	dev = arg->desc->dev;
	mutex_lock(&msi->mutex);
	do {
		pos = bitmap_find_next_zero_area(msi->bitmap, msi->nr_virqs,
						pos, nr_irqs, nr_irqs - 1);
		if (pos > msi->nr_virqs - nr_irqs) {
			ret = -ENOSPC;
			goto out;
		}
		if (msm_msi_data_aligned(msi, pos, nr_irqs))
			break;
		pos += nr_irqs;
	} while (true);

	list_for_each_entry(tmp, &msi->clients, node) {
		if (tmp->dev == dev) {
			client = tmp;
			break;
		}
	}
	/* Map on first successful allocation, not at child-domain creation. */
	if (!client) {
		client = kzalloc(sizeof(*client), GFP_KERNEL);
		if (!client) {
			ret = -ENOMEM;
			goto out;
		}
		client->msi = msi;
		client->dev = dev;
		client->msi_addr = msi->msi_addr;

		/* QGIC doorbells are reached through the endpoint's PCIe SMMU. */
		if (msi->type == MSM_MSI_TYPE_QCOM) {
			client->msi_addr = dma_map_resource(dev, msi->msi_addr,
				msi->msi_addr_size, DMA_FROM_DEVICE, 0);
			if (dma_mapping_error(dev, client->msi_addr)) {
				dev_err(msi->dev, "MSI: failed to map doorbell\n");
				kfree(client);
				ret = -ENOMEM;
				goto out;
			}
		}
		list_add_tail(&client->node, &msi->clients);
	}
	bitmap_set(msi->bitmap, pos, nr_irqs);
	for (i = 0; i < nr_irqs; i++) {
		struct msm_msi_irq *msi_irq = msm_msi_vector(msi, pos + i);

		msi_irq->client = client;
		irq_domain_set_info(domain, virq + i, msi_irq->pos,
				    &msm_msi_bottom_irq_chip, msi_irq,
				    handle_simple_irq, NULL, NULL);
		client->nr_irqs++;
	}
out:
	mutex_unlock(&msi->mutex);
	return ret;
}

static void msm_msi_irq_domain_free(struct irq_domain *domain,
				      unsigned int virq, unsigned int nr_irqs)
{
	struct irq_data *data = irq_domain_get_irq_data(domain, virq);
	struct msm_msi *msi = domain->host_data;
	struct msm_msi_irq *msi_irq;
	struct msm_msi_client *client;
	unsigned int i, pos;

	if (WARN_ON(!data))
		return;
	msi_irq = irq_data_get_irq_chip_data(data);
	if (WARN_ON(!msi_irq || !msi_irq->client))
		return;
	client = msi_irq->client;
	pos = msi_irq->pos;
	mutex_lock(&msi->mutex);
	if (WARN_ON(nr_irqs > msi->nr_virqs - pos ||
		    nr_irqs > client->nr_irqs))
		goto out;
	for (i = 0; i < nr_irqs; i++) {
		if (WARN_ON(msm_msi_vector(msi, pos + i)->client != client))
			goto out;
	}
	for (i = 0; i < nr_irqs; i++)
		msm_msi_vector(msi, pos + i)->client = NULL;
	bitmap_clear(msi->bitmap, pos, nr_irqs);
	client->nr_irqs -= nr_irqs;

	if (!client->nr_irqs) {
		if (msi->type == MSM_MSI_TYPE_QCOM)
			dma_unmap_resource(client->dev, client->msi_addr,
					   msi->msi_addr_size, DMA_FROM_DEVICE, 0);
		list_del(&client->node);
		kfree(client);
	}
out:
	mutex_unlock(&msi->mutex);
}

static const struct irq_domain_ops msi_domain_ops = {
	.alloc = msm_msi_irq_domain_alloc,
	.free = msm_msi_irq_domain_free,
};

static int msm_msi_alloc_domains(struct msm_msi *msi)
{
	struct irq_domain_info info = {
		.fwnode = of_fwnode_handle(msi->of_node),
		.ops = &msi_domain_ops,
		.size = msi->nr_virqs,
		.host_data = msi,
	};

	msi->msi_domain = msi_create_parent_irq_domain(&info, &msm_msi_parent_ops);
	if (!msi->msi_domain) {
		dev_err(msi->dev, "MSI: failed to create parent IRQ domain\n");
		return -ENOMEM;
	}
	return 0;
}

static int msm_msi_snps_irq_setup(struct msm_msi *msi)
{
	int i, index, ret;
	struct msm_msi_grp *msi_grp;
	struct msm_msi_irq *msi_irq;
	unsigned int irq = 0;

	/* setup each MSI group. nr_hwirqs == nr_grps */
	for (i = 0; i < msi->nr_hwirqs; i++) {
		irq = irq_of_parse_and_map(msi->of_node, i);
		if (!irq) {
			dev_err(msi->dev,
				"MSI: failed to parse/map interrupt\n");
			ret = -ENODEV;
			goto free_irqs;
		}

		msi_grp = &msi->grps[i];
		msi_grp->msi = msi;
		msi_grp->mask = ~0U;
		msi_grp->int_en_reg = msi->pcie_cfg +
				PCIE_MSI_CTRL_INT_N_EN_OFFS(i);
		msi_grp->int_mask_reg = msi->pcie_cfg +
				PCIE_MSI_CTRL_INT_N_MASK_OFFS(i);
		msi_grp->int_status_reg = msi->pcie_cfg +
				PCIE_MSI_CTRL_INT_N_STATUS_OFFS(i);

		for (index = 0; index < MSI_IRQ_PER_GRP; index++) {
			msi_irq = &msi_grp->irqs[index];

			msi_irq->grp = msi_grp;
			msi_irq->grp_index = index;
			msi_irq->pos = (i * MSI_IRQ_PER_GRP) + index;
			msi_irq->hwirq = irq;
		}

		irq_set_chained_handler_and_data(irq, msm_msi_snps_handler,
						msi_grp);
	}

	return 0;

free_irqs:
	for (--i; i >= 0; i--) {
		irq = msi->grps[i].irqs[0].hwirq;

		irq_set_chained_handler_and_data(irq, NULL, NULL);
		synchronize_irq(irq);
		irq_dispose_mapping(irq);
	}

	return ret;
}

static int msm_msi_qgic_irq_setup(struct msm_msi *msi)
{
	int i, ret;
	u32 index, grp;
	struct msm_msi_grp *msi_grp;
	struct msm_msi_irq *msi_irq;
	unsigned int irq = 0;

	for (i = 0; i < msi->nr_hwirqs; i++) {
		irq = irq_of_parse_and_map(msi->of_node, i);
		if (!irq) {
			dev_err(msi->dev,
				"MSI: failed to parse/map interrupt\n");
			ret = -ENODEV;
			goto free_irqs;
		}

		grp = i / MSI_IRQ_PER_GRP;
		index = i % MSI_IRQ_PER_GRP;
		msi_grp = &msi->grps[grp];
		msi_grp->msi = msi;
		msi_irq = &msi_grp->irqs[index];

		msi_irq->grp = msi_grp;
		msi_irq->grp_index = index;
		msi_irq->pos = i;
		msi_irq->hwirq = irq;

		irq_set_chained_handler_and_data(irq, msm_msi_qgic_handler,
						msi_irq);

		/* Chained setup enables the SPI; keep unused vectors masked. */
		irq_get_irq_data(irq)->chip->irq_mask(irq_get_irq_data(irq));
	}

	return 0;

free_irqs:
	for (--i; i >= 0; i--) {
		grp = i / MSI_IRQ_PER_GRP;
		index = i % MSI_IRQ_PER_GRP;
		irq = msi->grps[grp].irqs[index].hwirq;

		irq_set_chained_handler_and_data(irq, NULL, NULL);
		synchronize_irq(irq);
		irq_dispose_mapping(irq);
	}

	return ret;
}

/* control access to PCIe MSI registers */
void msm_msi_config_access(struct irq_domain *domain, bool allow)
{
	struct msm_msi *msi = domain->host_data;
	unsigned long flags;

	spin_lock_irqsave(&msi->cfg_lock, flags);
	msi->cfg_access = allow;
	spin_unlock_irqrestore(&msi->cfg_lock, flags);
}
EXPORT_SYMBOL(msm_msi_config_access);

void msm_msi_config(struct irq_domain *domain)
{
	struct msm_msi *msi;
	int i;

	msi = domain->host_data;

	/* PCIe core driver sets to false during LPM */
	msm_msi_config_access(domain, true);

	if (msi->type == MSM_MSI_TYPE_QCOM)
		return;

	/* program Synopsys MSI termination address */
	writel_relaxed(msi->msi_addr, msi->pcie_cfg + PCIE_MSI_CTRL_ADDR_OFFS);
	writel_relaxed(0, msi->pcie_cfg + PCIE_MSI_CTRL_UPPER_ADDR_OFFS);

	/* restore mask and enable all interrupts for each group */
	for (i = 0; i < msi->nr_grps; i++) {
		struct msm_msi_grp *msi_grp = &msi->grps[i];

		writel_relaxed(msi_grp->mask, msi_grp->int_mask_reg);
		writel_relaxed(~0, msi_grp->int_en_reg);
	}
}
EXPORT_SYMBOL(msm_msi_config);

static void msm_msi_unconfig(struct irq_domain *domain)
{
	struct msm_msi *msi;
	int i;

	if (!domain || domain->ops != &msi_domain_ops || !domain->host_data)
		return;

	msi = domain->host_data;

	/* Disable MSI configuration access */
	msm_msi_config_access(domain, false);

	if (msi->type == MSM_MSI_TYPE_QCOM)
		return;

	/* Disable and mask all interrupts for each group (Synopsys only) */
	for (i = 0; i < msi->nr_grps; i++) {
		struct msm_msi_grp *msi_grp = &msi->grps[i];

		/* Disable all interrupts */
		writel_relaxed(0, msi_grp->int_en_reg);
		/* Mask all interrupts */
		writel_relaxed(~0, msi_grp->int_mask_reg);
	}
}

void msm_msi_deinit(struct device *dev)
{
	struct device_node *of_node;
	struct irq_domain *domain;
	struct msm_msi *msi;
	unsigned int irq;
	u32 index, grp;
	int i;

	if (!dev || !dev->of_node)
		return;

	domain = dev_get_msi_domain(dev);
	if (!domain || domain->ops != &msi_domain_ops || !domain->host_data)
		return;

	msi = domain->host_data;
	/* PCI child domains and their vectors must already be released. */
	if (WARN_ON(msi->dev != dev || !list_empty(&msi->clients)))
		return;
	of_node = msi->of_node;
	dev_set_msi_domain(dev, NULL);

	msm_msi_unconfig(msi->msi_domain);

	if (msi->type == MSM_MSI_TYPE_SNPS) {
		/* SNPS: nr_hwirqs == nr_grps */
		for (i = 0; i < msi->nr_hwirqs; i++) {
			irq = msi->grps[i].irqs[0].hwirq;
			if (irq) {
				irq_set_chained_handler_and_data(irq, NULL, NULL);
				synchronize_irq(irq);
				irq_dispose_mapping(irq);
			}
		}
	} else {
		/* QGIC */
		for (i = 0; i < msi->nr_hwirqs; i++) {
			grp = i / MSI_IRQ_PER_GRP;
			index = i % MSI_IRQ_PER_GRP;
			irq = msi->grps[grp].irqs[index].hwirq;
			if (irq) {
				irq_set_chained_handler_and_data(irq, NULL, NULL);
				synchronize_irq(irq);
				irq_dispose_mapping(irq);
			}
		}
	}

	if (msi->msi_domain) {
		irq_domain_remove(msi->msi_domain);
		msi->msi_domain = NULL;
	}

	if (msi->type == MSM_MSI_TYPE_SNPS && msi->pcie_cfg) {
		iounmap(msi->pcie_cfg);
		msi->pcie_cfg = NULL;
	}

	of_node_put(of_node);
	kfree(msi->bitmap);
	kfree(msi->grps);
	kfree(msi);
}
EXPORT_SYMBOL_GPL(msm_msi_deinit);

int msm_msi_init(struct device *dev)
{
	int ret;
	struct msm_msi *msi;
	struct device_node *of_node;
	struct resource msi_res;
	u32 size_exp = 0;
	struct resource *res;
	int (*msi_irq_setup)(struct msm_msi *msi);

	if (!dev->of_node) {
		dev_err(dev, "MSI: missing DT node\n");
		return -EINVAL;
	}

	of_node = of_parse_phandle(dev->of_node, "msi-parent", 0);
	if (!of_node) {
		dev_err(dev, "MSI: no phandle for MSI found\n");
		return -ENODEV;
	}

	if (!of_device_is_compatible(of_node, "qcom,pci-msi")) {
		dev_err(dev, "MSI: no compatible qcom,pci-msi found\n");
		ret = -ENODEV;
		goto err;
	}

	if (!of_find_property(of_node, "msi-controller", NULL)) {
		ret = -ENODEV;
		goto err;
	}

	msi = kzalloc(sizeof(*msi), GFP_KERNEL);
	if (!msi) {
		ret = -ENOMEM;
		goto err;
	}

	msi->dev = dev;
	msi->of_node = of_node;
	mutex_init(&msi->mutex);
	spin_lock_init(&msi->cfg_lock);
	INIT_LIST_HEAD(&msi->clients);

	if (of_address_to_resource(msi->of_node, 0, &msi_res)) {
		dev_err(msi->dev, "MSI: missing 'reg' devicetree\n");
		ret = -EINVAL;
		goto free_msi;
	}

	msi->msi_addr = msi_res.start;
	if (!msi->msi_addr) {
		dev_err(msi->dev, "MSI: failed to get MSI address\n");
		ret = -EINVAL;
		goto free_msi;
	}

	of_property_read_u32(of_node, "qcom,msi-addr-size-exp", &size_exp);

	size_exp = (size_exp > PAGE_SHIFT) ? size_exp : PAGE_SHIFT;

	if (size_exp >= 32) {
		ret = -EINVAL;
		goto free_msi;
	}
	msi->msi_addr_size = 1U << size_exp;

	msi->type = of_property_read_bool(msi->of_node, "qcom,snps") ?
			MSM_MSI_TYPE_SNPS : MSM_MSI_TYPE_QCOM;
	dev_info(msi->dev, "MSI: %s controller is present\n",
		msi->type == MSM_MSI_TYPE_SNPS ? "synopsys" : "qgic");

	msi->nr_hwirqs = of_irq_count(msi->of_node);

	if (!msi->nr_hwirqs) {
		dev_err(msi->dev, "MSI: found no MSI interrupts\n");
		ret = -ENODEV;
		goto free_msi;
	}

	if (msi->type == MSM_MSI_TYPE_SNPS) {
		res = platform_get_resource_byname(to_platform_device(dev),
						IORESOURCE_MEM, "dm_core");
		if (!res) {
			dev_err(msi->dev,
				"MSI: failed to get PCIe register base\n");
			ret = -ENODEV;
			goto free_msi;
		}

		msi->pcie_cfg = ioremap(res->start, resource_size(res));
		if (!msi->pcie_cfg) {
			ret = -ENOMEM;
			goto free_msi;
		}

		msi->nr_virqs = msi->nr_hwirqs * MSI_IRQ_PER_GRP;
		msi->nr_grps = msi->nr_hwirqs;
		msi->mask_irq = msm_msi_snps_mask_irq;
		msi->unmask_irq = msm_msi_snps_unmask_irq;
		msi_irq_setup = msm_msi_snps_irq_setup;
	} else {
		msi->nr_virqs = msi->nr_hwirqs;
		msi->nr_grps = DIV_ROUND_UP(msi->nr_hwirqs, MSI_IRQ_PER_GRP);
		msi->mask_irq = msm_msi_qgic_mask_irq;
		msi->unmask_irq = msm_msi_qgic_unmask_irq;
		msi_irq_setup = msm_msi_qgic_irq_setup;
	}

	msi->grps = kcalloc(msi->nr_grps, sizeof(*msi->grps), GFP_KERNEL);
	if (!msi->grps) {
		ret = -ENOMEM;
		goto unmap_cfg;
	}

	msi->bitmap = kcalloc(BITS_TO_LONGS(msi->nr_virqs),
			      sizeof(*msi->bitmap), GFP_KERNEL);
	if (!msi->bitmap) {
		ret = -ENOMEM;
		goto free_grps;
	}

	ret = msm_msi_alloc_domains(msi);
	if (ret) {
		dev_err(msi->dev, "MSI: failed to allocate MSI domains\n");
		goto free_bitmap;
	}

	ret = msi_irq_setup(msi);
	if (ret)
		goto remove_domains;

	msm_msi_config(msi->msi_domain);
	dev_set_msi_domain(dev, msi->msi_domain);

	return 0;

remove_domains:
	irq_domain_remove(msi->msi_domain);
free_bitmap:
	kfree(msi->bitmap);
free_grps:
	kfree(msi->grps);
unmap_cfg:
	if (msi->pcie_cfg)
		iounmap(msi->pcie_cfg);
free_msi:
	kfree(msi);
err:
	of_node_put(of_node);

	return ret;
}
EXPORT_SYMBOL(msm_msi_init);
