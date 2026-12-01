/* Adapt a prepared read-only UFSHCI session to the loader's block interface. */
#ifndef HAKIOS_UFS_HCI_BLOCK_PROVIDER_H
#define HAKIOS_UFS_HCI_BLOCK_PROVIDER_H

#include <stdint.h>
#include "block_storage.h"
#include "ufs_hci_readonly.h"

struct ufshc_block_provider {
	struct ufshc_readonly *hc;
	int (*to_dma)(void *opaque, const void *buffer, uint64_t length, uint64_t *pa);
	void *dma_opaque;
	uint64_t block_count;
	uint32_t block_size;
	uint8_t active;
};

/* The platform's DMA translation must validate the entire contiguous range. */
static int ufshc_block_provider_read(void *context, uint64_t lba,
				     uint32_t count, void *dst)
{
	struct ufshc_block_provider *provider = context;
	if (provider == 0 || !provider->active || provider->hc == 0 ||
	    provider->to_dma == 0 || dst == 0 || count == 0 ||
	    provider->block_size == 0 || lba >= provider->block_count ||
	    count > provider->block_count - lba ||
	    (uint64_t)count > UINT64_MAX / provider->block_size)
		return 0;
	uint64_t length = (uint64_t)count * provider->block_size;
	uint64_t pa;
	if (!provider->to_dma(provider->dma_opaque, dst, length, &pa) ||
	    pa > UINT64_MAX - length)
		return 0;
	return ufshc_readonly_blocks(provider->hc, provider->block_count,
				     provider->block_size, lba, count, dst, pa);
}

static int ufshc_block_provider_set(struct ufshc_block_provider *provider,
				    struct block_storage *storage,
				    struct ufshc_readonly *hc,
				    uint64_t block_count, uint32_t block_size,
				    int (*to_dma)(void *, const void *, uint64_t, uint64_t *),
				    void *dma_opaque)
{
	if (provider == 0 || storage == 0 || hc == 0 || !hc->opened ||
	    !hc->switched || hc->poisoned || block_count == 0 ||
	    !ufs_valid_logical_block_size(block_size) || to_dma == 0)
		return 0;
	provider->hc = hc;
	provider->to_dma = to_dma;
	provider->dma_opaque = dma_opaque;
	provider->block_count = block_count;
	provider->block_size = block_size;
	provider->active = 1;
	storage->read_blocks = ufshc_block_provider_read;
	storage->context = provider;
	storage->block_size = block_size;
	storage->block_count = block_count;
	return 1;
}

/*
 * Attach to a preinitialized controller, issue READ CAPACITY(16), and publish
 * the block interface only after geometry is validated. scratch must be a
 * writable DMA buffer of at least 32 bytes. No link/clock/reset setup occurs.
 */
static int ufshc_block_provider_open(struct ufshc_block_provider *provider,
				     struct block_storage *storage,
				     struct ufshc_readonly *hc,
				     const struct ufshc_readonly_ops *ops, void *controller_opaque,
				     uint8_t *utrl, uint64_t utrl_pa, uint32_t utrl_size,
				     uint8_t *ucd, uint64_t ucd_pa, uint32_t ucd_size,
				     uint8_t lun, uint32_t poll_limit,
				     uint8_t *scratch, uint32_t scratch_size,
				     int (*to_dma)(void *, const void *, uint64_t, uint64_t *),
				     void *dma_opaque)
{
	uint64_t scratch_pa, block_count;
	uint32_t block_size;
	if (provider == 0 || storage == 0 || hc == 0 || scratch == 0 ||
	    scratch_size < 32u || to_dma == 0 ||
	    !to_dma(dma_opaque, scratch, 32u, &scratch_pa))
		return 0;
	if (!ufshc_readonly_open(hc, ops, controller_opaque, utrl, utrl_pa,
				 utrl_size, ucd, ucd_pa, ucd_size, lun, poll_limit))
		return 0;
	if (!ufshc_readonly_claim(hc)) {
		if (hc->switched)
			(void)ufshc_readonly_close(hc);
		return 0;
	}
	if (!ufshc_readonly_capacity(hc, scratch, scratch_pa, scratch_size,
				      &block_count, &block_size)) {
		(void)ufshc_readonly_close(hc);
		return 0;
	}
	if (!ufshc_block_provider_set(provider, storage, hc, block_count,
				      block_size, to_dma, dma_opaque)) {
		(void)ufshc_readonly_close(hc);
		return 0;
	}
	return 1;
}

static int ufshc_block_provider_close(struct ufshc_block_provider *provider)
{
	if (provider == 0 || !provider->active || provider->hc == 0)
		return 0;
	if (!ufshc_readonly_close(provider->hc))
		return 0;
	provider->active = 0;
	return 1;
}

#endif
