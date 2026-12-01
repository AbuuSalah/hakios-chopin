/*
 * Single-command UFSHCI attach path. It reuses an already initialized host/link,
 * substitutes only the transfer-request list while the host is idle, sends
 * data-in SCSI commands, then restores the original list. It never resets the
 * host/PHY or sends a SCSI write/query/task-management command.
 *
 * This is deliberately callback-driven for host simulation and offline review.
 * A platform wrapper must supply correct MMIO, DMA cache maintenance, physical
 * addresses, MMU/EL checks, and a reviewed timeout/recovery policy before use.
 */
#ifndef HAKIOS_UFS_HCI_READONLY_H
#define HAKIOS_UFS_HCI_READONLY_H

#include <stdint.h>
#include "ufs_readonly.h"

#define UFSHC_CAP       0x00u
#define UFSHC_IS        0x20u /* Never read here: some error fields are clear-on-read. */
#define UFSHC_HCS       0x30u
#define UFSHC_HCE       0x34u
#define UFSHC_UTRLBA    0x50u
#define UFSHC_UTRLBAU   0x54u
#define UFSHC_UTRLDBR   0x58u
#define UFSHC_UTRLRSR   0x60u

#define UFSHC_CAP_NUTRS_MASK 0x1fu
#define UFSHC_CAP_64AS       (1u << 24)
#define UFSHC_HCS_DP         (1u << 0)
#define UFSHC_HCS_UTRLRDY    (1u << 1)
#define UFSHC_UTRL_RUN       (1u << 0)
#define UFSHC_OCS_SUCCESS    0u
#define UFSHC_UPIU_RESPONSE  0x21u

#define UFSHC_UTRL_ALIGN     1024u
#define UFSHC_UCD_ALIGN      128u
#define UFSHC_SLOT_INDEX     0u
#define UFSHC_SLOT_BYTES     32u
#define UFSHC_DEFAULT_POLLS  1000000u

struct ufshc_readonly_ops {
	uint32_t (*read32)(void *opaque, uint32_t reg);
	void (*write32)(void *opaque, uint32_t reg, uint32_t value);
	void (*cache_clean)(void *opaque, uint64_t pa, uint32_t length);
	void (*cache_invalidate)(void *opaque, uint64_t pa, uint32_t length);
	void (*barrier)(void *opaque);
	void (*relax)(void *opaque);
};

struct ufshc_readonly {
	struct ufshc_readonly_ops ops;
	void *opaque;
	uint8_t *utrl;
	uint64_t utrl_pa;
	uint32_t utrl_size;
	uint8_t *ucd;
	uint64_t ucd_pa;
	uint32_t ucd_size;
	uint32_t poll_limit;
	uint32_t cap;
	uint32_t nutrs;
	uint32_t old_utrl_lo;
	uint32_t old_utrl_hi;
	uint32_t old_run;
	uint8_t lun;
	uint8_t opened;
	uint8_t switched;
	uint8_t poisoned;
};

static uint32_t ufshc_ro_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int ufshc_ro_range_fits_32(uint64_t pa, uint32_t length)
{
	return length != 0 && pa <= UINT32_MAX && (uint64_t)length - 1u <= UINT32_MAX - pa;
}

static int ufshc_ro_ranges_overlap(uint64_t a, uint64_t a_length,
				   uint64_t b, uint64_t b_length)
{
	if (a_length == 0 || b_length == 0 ||
	    a > UINT64_MAX - a_length || b > UINT64_MAX - b_length)
		return 1;
	return a < b + b_length && b < a + a_length;
}

static int ufshc_ro_wait_reg(struct ufshc_readonly *hc, uint32_t reg,
			     uint32_t mask, uint32_t wanted)
{
	for (uint32_t i = 0; i < hc->poll_limit; i++) {
		if ((hc->ops.read32(hc->opaque, reg) & mask) == wanted)
			return 1;
		if (hc->ops.relax != 0)
			hc->ops.relax(hc->opaque);
	}
	return 0;
}

static int ufshc_ro_addresses_fit(const struct ufshc_readonly *hc,
				  uint64_t data_pa, uint32_t data_length)
{
	if (data_length == 0 || data_pa > UINT64_MAX - (data_length - 1u))
		return 0;
	if ((hc->cap & UFSHC_CAP_64AS) != 0)
		return 1;
	return ufshc_ro_range_fits_32(hc->utrl_pa, hc->nutrs * UFSHC_SLOT_BYTES) &&
	       ufshc_ro_range_fits_32(hc->ucd_pa, hc->ucd_size) &&
	       ufshc_ro_range_fits_32(data_pa, data_length);
}

/* Open only if LK left a live, ready, idle UFS transfer list. No writes occur here. */
static int ufshc_readonly_open(struct ufshc_readonly *hc,
			       const struct ufshc_readonly_ops *ops, void *opaque,
			       uint8_t *utrl, uint64_t utrl_pa, uint32_t utrl_size,
			       uint8_t *ucd, uint64_t ucd_pa, uint32_t ucd_size,
			       uint8_t lun, uint32_t poll_limit)
{
	if (hc == 0 || ops == 0 || ops->read32 == 0 || ops->write32 == 0 ||
	    ops->cache_clean == 0 || ops->cache_invalidate == 0 || ops->barrier == 0 ||
	    utrl == 0 || ucd == 0 || lun >= 8u ||
	    (utrl_pa & (UFSHC_UTRL_ALIGN - 1u)) != 0 ||
	    (ucd_pa & (UFSHC_UCD_ALIGN - 1u)) != 0 ||
	    ucd_size < UFS_UCD_PRDT_OFFSET + UFS_PRDT_ENTRY_SIZE || poll_limit == 0)
		return 0;
	if (utrl_pa > UINT64_MAX - utrl_size || ucd_pa > UINT64_MAX - ucd_size ||
	    ufshc_ro_ranges_overlap(utrl_pa, utrl_size, ucd_pa, ucd_size))
		return 0;

	uint32_t cap = ops->read32(opaque, UFSHC_CAP);
	uint32_t hce = ops->read32(opaque, UFSHC_HCE);
	uint32_t hcs = ops->read32(opaque, UFSHC_HCS);
	uint32_t run = ops->read32(opaque, UFSHC_UTRLRSR) & UFSHC_UTRL_RUN;
	uint32_t doorbell = ops->read32(opaque, UFSHC_UTRLDBR);
	uint32_t old_lo = ops->read32(opaque, UFSHC_UTRLBA);
	uint32_t old_hi = ops->read32(opaque, UFSHC_UTRLBAU);
	uint32_t nutrs = (cap & UFSHC_CAP_NUTRS_MASK) + 1u;
	if ((hce & 1u) == 0 || (hcs & (UFSHC_HCS_DP | UFSHC_HCS_UTRLRDY)) !=
	    (UFSHC_HCS_DP | UFSHC_HCS_UTRLRDY) || run != UFSHC_UTRL_RUN ||
	    doorbell != 0 || nutrs == 0 || nutrs > 32u ||
	    utrl_size < nutrs * UFSHC_SLOT_BYTES || (old_lo & (UFSHC_UTRL_ALIGN - 1u)) != 0)
		return 0;
	if ((cap & UFSHC_CAP_64AS) == 0 &&
	    (old_hi != 0 || !ufshc_ro_range_fits_32(utrl_pa, nutrs * UFSHC_SLOT_BYTES) ||
	     !ufshc_ro_range_fits_32(ucd_pa, ucd_size)))
		return 0;
	if (ufshc_ro_ranges_overlap(utrl_pa, nutrs * UFSHC_SLOT_BYTES,
				    ((uint64_t)old_hi << 32) | old_lo,
				    nutrs * UFSHC_SLOT_BYTES))
		return 0;

	hc->ops = *ops;
	hc->opaque = opaque;
	hc->utrl = utrl;
	hc->utrl_pa = utrl_pa;
	hc->utrl_size = utrl_size;
	hc->ucd = ucd;
	hc->ucd_pa = ucd_pa;
	hc->ucd_size = ucd_size;
	hc->poll_limit = poll_limit;
	hc->cap = cap;
	hc->nutrs = nutrs;
	hc->old_utrl_lo = old_lo;
	hc->old_utrl_hi = old_hi;
	hc->old_run = run;
	hc->lun = lun;
	hc->opened = 1;
	hc->switched = 0;
	hc->poisoned = 0;
	return 1;
}

/* Claim a private list after a read-only snapshot proved the original list idle. */
static int ufshc_readonly_claim(struct ufshc_readonly *hc)
{
	if (hc == 0 || !hc->opened || hc->switched || hc->poisoned ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLDBR) != 0 ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLBA) != hc->old_utrl_lo ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLBAU) != hc->old_utrl_hi)
		return 0;

	hc->ops.write32(hc->opaque, UFSHC_UTRLRSR, 0);
	hc->ops.barrier(hc->opaque);
	if (!ufshc_ro_wait_reg(hc, UFSHC_UTRLRSR, UFSHC_UTRL_RUN, 0)) {
		/* Best effort: keep LK's original list selected if stop never completed. */
		if (hc->ops.read32(hc->opaque, UFSHC_UTRLBA) == hc->old_utrl_lo &&
		    hc->ops.read32(hc->opaque, UFSHC_UTRLBAU) == hc->old_utrl_hi) {
			hc->ops.write32(hc->opaque, UFSHC_UTRLRSR, hc->old_run);
			hc->ops.barrier(hc->opaque);
		} else {
			hc->poisoned = 1;
		}
		return 0;
	}
	hc->switched = 1;
	hc->ops.write32(hc->opaque, UFSHC_UTRLBA, (uint32_t)hc->utrl_pa);
	hc->ops.write32(hc->opaque, UFSHC_UTRLBAU, (uint32_t)(hc->utrl_pa >> 32));
	hc->ops.barrier(hc->opaque);
	hc->ops.write32(hc->opaque, UFSHC_UTRLRSR, UFSHC_UTRL_RUN);
	hc->ops.barrier(hc->opaque);
	if (!ufshc_ro_wait_reg(hc, UFSHC_UTRLRSR, UFSHC_UTRL_RUN, UFSHC_UTRL_RUN) ||
	    !ufshc_ro_wait_reg(hc, UFSHC_HCS, UFSHC_HCS_UTRLRDY, UFSHC_HCS_UTRLRDY)) {
		hc->poisoned = 1;
		return 0;
	}
	return 1;
}

static int ufshc_readonly_transfer(struct ufshc_readonly *hc,
				   const uint8_t upiu[UFS_COMMAND_UPIU_SIZE],
				   uint32_t block_size, uint64_t lun_block_count,
				   void *data, uint64_t data_pa, uint32_t data_capacity)
{
	uint32_t data_bytes;
	if (hc == 0 || !hc->opened || !hc->switched || hc->poisoned || data == 0 ||
	    !ufs_validate_data_in_upiu(upiu, block_size, lun_block_count, &data_bytes) ||
	    data_bytes > data_capacity || !ufshc_ro_addresses_fit(hc, data_pa, data_bytes) ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLRSR) != UFSHC_UTRL_RUN ||
	    (hc->ops.read32(hc->opaque, UFSHC_HCS) & UFSHC_HCS_UTRLRDY) == 0 ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLDBR) != 0 ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLBA) != (uint32_t)hc->utrl_pa ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLBAU) != (uint32_t)(hc->utrl_pa >> 32))
		return 0;
	if (ufshc_ro_ranges_overlap(data_pa, data_bytes, hc->utrl_pa,
				    hc->nutrs * UFSHC_SLOT_BYTES) ||
	    ufshc_ro_ranges_overlap(data_pa, data_bytes, hc->ucd_pa, hc->ucd_size))
		return 0;

	uint32_t prdt_count = 0;
	if (!ufs_build_read_transfer(upiu, block_size, lun_block_count, hc->ucd_pa,
				     data_pa, hc->utrl, hc->utrl_size, hc->ucd,
				     hc->ucd_size, &prdt_count))
		return 0;
	uint32_t used_ucd = UFS_UCD_PRDT_OFFSET + prdt_count * UFS_PRDT_ENTRY_SIZE;
	hc->ops.cache_clean(hc->opaque, hc->utrl_pa, UFSHC_SLOT_BYTES);
	hc->ops.cache_clean(hc->opaque, hc->ucd_pa, used_ucd);
	hc->ops.cache_clean(hc->opaque, data_pa, data_bytes);
	hc->ops.cache_invalidate(hc->opaque, data_pa, data_bytes);
	hc->ops.barrier(hc->opaque);
	/* UPIU task tag is the active UTRL slot index (slot zero only). */
	hc->ops.write32(hc->opaque, UFSHC_UTRLDBR, 1u << UFSHC_SLOT_INDEX);
	hc->ops.barrier(hc->opaque);
	if (!ufshc_ro_wait_reg(hc, UFSHC_UTRLDBR, 1u, 0)) {
		hc->poisoned = 1;
		return 0;
	}
	hc->ops.barrier(hc->opaque);
	hc->ops.cache_invalidate(hc->opaque, hc->utrl_pa, UFSHC_SLOT_BYTES);
	hc->ops.cache_invalidate(hc->opaque, hc->ucd_pa + UFS_UCD_RESPONSE_OFFSET,
				 UFS_UCD_RESPONSE_SIZE);
	hc->ops.cache_invalidate(hc->opaque, data_pa, data_bytes);
	hc->ops.barrier(hc->opaque);

	if ((ufshc_ro_le32(hc->utrl + 8) & 0xffu) != UFSHC_OCS_SUCCESS)
		return 0;
	const uint8_t *response = hc->ucd + UFS_UCD_RESPONSE_OFFSET;
	/* UPIU header bytes 4/5 carry response/status; 6 is EHS length. */
	if (response[0] != UFSHC_UPIU_RESPONSE || response[1] != 0 ||
	    response[2] != upiu[2] || response[3] != upiu[3] ||
	    response[4] != 0 || response[5] != 0 || response[6] != 0 ||
	    response[7] != 0 || response[8] != 0 || response[9] != 0 ||
	    response[12] != 0 || response[13] != 0 ||
	    response[14] != 0 || response[15] != 0)
		return 0;
	uint16_t response_data_bytes = ((uint16_t)response[10] << 8) | response[11];
	uint16_t expected_response_bytes =
		(upiu[16] == 0x9eu && upiu[17] == 0x10u) ? 32u : 0u;
	if (response_data_bytes != expected_response_bytes)
		return 0;
	return 1;
}

static int ufshc_readonly_capacity(struct ufshc_readonly *hc,
				   uint8_t *data, uint64_t data_pa,
				   uint32_t data_capacity,
				   uint64_t *block_count, uint32_t *block_size)
{
	uint8_t upiu[UFS_COMMAND_UPIU_SIZE];
	if (!ufs_build_capacity16_upiu(hc ? hc->lun : 0, UFSHC_SLOT_INDEX, upiu) ||
	    !ufshc_readonly_transfer(hc, upiu, 0, 0, data, data_pa, data_capacity) ||
	    !ufs_parse_capacity16(data, 32, block_count, block_size))
		return 0;
	return 1;
}

static int ufshc_readonly_blocks(struct ufshc_readonly *hc,
				 uint64_t block_count, uint32_t block_size,
				 uint64_t lba, uint32_t blocks,
				 void *dst, uint64_t dst_pa)
{
	if (hc == 0 || !hc->switched || hc->poisoned || block_count == 0 ||
	    !ufs_valid_logical_block_size(block_size) || blocks == 0 || dst == 0 ||
	    lba >= block_count || blocks > block_count - lba)
		return 0;
	uint32_t max_blocks = (UFS_PRDT_MAX_ENTRIES * UFS_PRDT_ENTRY_MAX_BYTES) / block_size;
	if (max_blocks == 0)
		return 0;
	uint8_t *out = dst;
	while (blocks != 0) {
		uint32_t chunk = blocks > max_blocks ? max_blocks : blocks;
		uint8_t cdb[UFS_READ_CDB_MAX_SIZE], upiu[UFS_COMMAND_UPIU_SIZE];
		uint32_t cdb_len;
		if (!ufs_build_read_cdb(lba, chunk, block_count, cdb, &cdb_len) ||
		    !ufs_build_read_upiu(cdb, cdb_len, hc->lun, UFSHC_SLOT_INDEX, block_size,
					 block_count, upiu))
			return 0;
		uint32_t bytes = chunk * block_size;
		if (dst_pa > UINT64_MAX - (bytes - 1u))
			return 0;
		if (!ufshc_readonly_transfer(hc, upiu, block_size, block_count,
					     out, dst_pa, bytes))
			return 0;
		out += bytes;
		dst_pa += bytes;
		lba += chunk;
		blocks -= chunk;
	}
	return 1;
}

/* Restore LK's list only while no command is in flight; never reset the host to force it. */
static int ufshc_readonly_close(struct ufshc_readonly *hc)
{
	if (hc == 0 || !hc->opened || !hc->switched ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLDBR) != 0 ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLBA) != (uint32_t)hc->utrl_pa ||
	    hc->ops.read32(hc->opaque, UFSHC_UTRLBAU) != (uint32_t)(hc->utrl_pa >> 32))
		return 0;
	/* A timeout may poison the session; restore only after hardware is idle. */
	hc->ops.write32(hc->opaque, UFSHC_UTRLRSR, 0);
	hc->ops.barrier(hc->opaque);
	if (!ufshc_ro_wait_reg(hc, UFSHC_UTRLRSR, UFSHC_UTRL_RUN, 0)) {
		hc->poisoned = 1;
		return 0;
	}
	hc->ops.write32(hc->opaque, UFSHC_UTRLBA, hc->old_utrl_lo);
	hc->ops.write32(hc->opaque, UFSHC_UTRLBAU, hc->old_utrl_hi);
	hc->ops.barrier(hc->opaque);
	hc->ops.write32(hc->opaque, UFSHC_UTRLRSR, hc->old_run);
	hc->ops.barrier(hc->opaque);
	if (!ufshc_ro_wait_reg(hc, UFSHC_UTRLRSR, UFSHC_UTRL_RUN, hc->old_run) ||
	    !ufshc_ro_wait_reg(hc, UFSHC_HCS, UFSHC_HCS_UTRLRDY, UFSHC_HCS_UTRLRDY)) {
		hc->poisoned = 1;
		return 0;
	}
	hc->switched = 0;
	hc->opened = 0;
	return 1;
}

#endif
