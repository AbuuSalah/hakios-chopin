/*
 * Pure helpers for a future read-only UFS SCSI path.
 * This file performs no MMIO, DMA, controller setup, or device I/O.
 */
#ifndef HAKIOS_UFS_READONLY_H
#define HAKIOS_UFS_READONLY_H

#include <stdint.h>

#define UFS_READ_CDB_MAX_SIZE 16u
#define UFS_COMMAND_UPIU_SIZE 32u
#define UFS_UPIU_COMMAND 0x01u
#define UFS_UPIU_FLAG_READ 0x40u
#define UFS_UTRD_SIZE 32u
#define UFS_UCD_RESPONSE_OFFSET 512u
#define UFS_UCD_RESPONSE_SIZE 512u
#define UFS_UCD_PRDT_OFFSET 1024u
#define UFS_PRDT_ENTRY_SIZE 16u
#define UFS_PRDT_ENTRY_MAX_BYTES (256u * 1024u)
#define UFS_PRDT_MAX_ENTRIES 64u

static void ufs_put_le32(uint8_t *p, uint32_t value)
{
	p[0] = (uint8_t)value;
	p[1] = (uint8_t)(value >> 8);
	p[2] = (uint8_t)(value >> 16);
	p[3] = (uint8_t)(value >> 24);
}

static uint32_t ufs_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
	       ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint64_t ufs_be64(const uint8_t *p)
{
	return ((uint64_t)ufs_be32(p) << 32) | ufs_be32(p + 4);
}

static void ufs_put_be16(uint8_t *p, uint16_t value)
{
	p[0] = (uint8_t)(value >> 8);
	p[1] = (uint8_t)value;
}

static void ufs_put_be32(uint8_t *p, uint32_t value)
{
	p[0] = (uint8_t)(value >> 24);
	p[1] = (uint8_t)(value >> 16);
	p[2] = (uint8_t)(value >> 8);
	p[3] = (uint8_t)value;
}

static void ufs_put_be64(uint8_t *p, uint64_t value)
{
	ufs_put_be32(p, (uint32_t)(value >> 32));
	ufs_put_be32(p + 4, (uint32_t)value);
}

static int ufs_valid_logical_block_size(uint32_t block_size)
{
	return block_size >= 512u && block_size <= 65536u &&
	       (block_size & (block_size - 1u)) == 0;
}

static int ufs_validate_data_in_upiu(const uint8_t upiu[UFS_COMMAND_UPIU_SIZE],
				     uint32_t block_size, uint64_t lun_block_count,
				     uint32_t *transfer_bytes_out);

/* Return 1 for a parsed READ CAPACITY(10), 2 when READ CAPACITY(16) is required,
 * and 0 for malformed data. Capacity is reported as a block count, not last LBA.
 */
static int ufs_parse_capacity10(const uint8_t *data, uint32_t length,
				uint64_t *block_count, uint32_t *block_size)
{
	if (data == 0 || block_count == 0 || block_size == 0 || length < 8u)
		return 0;
	uint32_t last_lba = ufs_be32(data);
	uint32_t bytes_per_block = ufs_be32(data + 4);
	if (!ufs_valid_logical_block_size(bytes_per_block))
		return 0;
	if (last_lba == UINT32_MAX)
		return 2;
	*block_count = (uint64_t)last_lba + 1u;
	*block_size = bytes_per_block;
	return 1;
}

/* READ CAPACITY(16) response: 8-byte last LBA followed by 4-byte block size. */
static int ufs_parse_capacity16(const uint8_t *data, uint32_t length,
				uint64_t *block_count, uint32_t *block_size)
{
	if (data == 0 || block_count == 0 || block_size == 0 || length < 32u)
		return 0;
	uint64_t last_lba = ufs_be64(data);
	uint32_t bytes_per_block = ufs_be32(data + 8);
	if (last_lba == UINT64_MAX || !ufs_valid_logical_block_size(bytes_per_block))
		return 0;
	*block_count = last_lba + 1u;
	*block_size = bytes_per_block;
	return 1;
}

/*
 * Build a SCSI READ(10) or READ(16) CDB for a range within a known LUN.
 * Return 1 on success and 0 on any invalid or out-of-capacity request.
 * The caller must still enforce the same range at its transport boundary.
 */
static int ufs_build_read_cdb(uint64_t lba, uint32_t blocks,
			      uint64_t lun_block_count,
			      uint8_t cdb[UFS_READ_CDB_MAX_SIZE],
			      uint32_t *cdb_length)
{
	if (cdb == 0 || cdb_length == 0 || blocks == 0 || lun_block_count == 0 ||
	    lba >= lun_block_count || (uint64_t)blocks > lun_block_count - lba)
		return 0;

	for (uint32_t i = 0; i < UFS_READ_CDB_MAX_SIZE; i++)
		cdb[i] = 0;

	if (lba <= UINT32_MAX && blocks <= UINT16_MAX) {
		cdb[0] = 0x28; /* READ(10) */
		ufs_put_be32(cdb + 2, (uint32_t)lba);
		ufs_put_be16(cdb + 7, (uint16_t)blocks);
		*cdb_length = 10;
		return 1;
	}

	cdb[0] = 0x88; /* READ(16) */
	ufs_put_be64(cdb + 2, lba);
	ufs_put_be32(cdb + 10, blocks);
	*cdb_length = 16;
	return 1;
}

/*
 * Wrap a bounded READ(10)/(16) CDB in the 32-byte command UPIU used by UFSHCI.
 * This only builds bytes; it does not construct a UTRD or submit a command.
 */
static int ufs_build_read_upiu(const uint8_t *cdb, uint32_t cdb_length,
			       uint8_t lun, uint8_t task_tag, uint32_t block_size,
			       uint64_t lun_block_count,
			       uint8_t upiu[UFS_COMMAND_UPIU_SIZE])
{
	if (cdb == 0 || upiu == 0 || !ufs_valid_logical_block_size(block_size) ||
	    (cdb_length != 10u && cdb_length != 16u) || lun >= 8u ||
	    lun_block_count == 0)
		return 0;

	uint64_t lba;
	uint64_t blocks;
	if (cdb_length == 10u && cdb[0] == 0x28u && cdb[1] == 0 && cdb[6] == 0 && cdb[9] == 0) {
		lba = ufs_be32(cdb + 2);
		blocks = ((uint32_t)cdb[7] << 8) | cdb[8];
	} else if (cdb_length == 16u && cdb[0] == 0x88u && cdb[1] == 0 && cdb[14] == 0 && cdb[15] == 0) {
		lba = ufs_be64(cdb + 2);
		blocks = ufs_be32(cdb + 10);
	} else {
		return 0;
	}
	if (blocks == 0 || lba >= lun_block_count || blocks > lun_block_count - lba ||
	    blocks > UINT32_MAX / block_size)
		return 0;
	uint32_t transfer_bytes = (uint32_t)(blocks * block_size);

	for (uint32_t i = 0; i < UFS_COMMAND_UPIU_SIZE; i++)
		upiu[i] = 0;
	upiu[0] = UFS_UPIU_COMMAND;
	upiu[1] = UFS_UPIU_FLAG_READ;
	upiu[2] = lun;
	upiu[3] = task_tag;
	ufs_put_be32(upiu + 12, transfer_bytes);
	for (uint32_t i = 0; i < cdb_length; i++)
		upiu[16 + i] = cdb[i];
	return ufs_validate_data_in_upiu(upiu, block_size, lun_block_count, 0);
}

/* Build the SCSI READ CAPACITY(16) data-in command (32-byte response). */
static int ufs_build_capacity16_upiu(uint8_t lun, uint8_t task_tag,
				     uint8_t upiu[UFS_COMMAND_UPIU_SIZE])
{
	if (upiu == 0 || lun >= 8u)
		return 0;
	for (uint32_t i = 0; i < UFS_COMMAND_UPIU_SIZE; i++)
		upiu[i] = 0;
	upiu[0] = UFS_UPIU_COMMAND;
	upiu[1] = UFS_UPIU_FLAG_READ;
	upiu[2] = lun;
	upiu[3] = task_tag;
	ufs_put_be32(upiu + 12, 32u);
	upiu[16] = 0x9e; /* SERVICE ACTION IN(16) */
	upiu[17] = 0x10; /* READ CAPACITY(16) */
	upiu[29] = 32u;  /* allocation length, CDB bytes 10..13 */
	return 1;
}

/* Revalidate read/capacity command bytes immediately before transport submission. */
static int ufs_validate_data_in_upiu(const uint8_t upiu[UFS_COMMAND_UPIU_SIZE],
				     uint32_t block_size, uint64_t lun_block_count,
				     uint32_t *transfer_bytes_out)
{
	if (upiu == 0 ||
	    upiu[0] != UFS_UPIU_COMMAND || upiu[1] != UFS_UPIU_FLAG_READ ||
	    upiu[2] >= 8u || upiu[4] != 0 || upiu[5] != 0 || upiu[6] != 0 || upiu[7] != 0 ||
	    upiu[8] != 0 || upiu[9] != 0 || upiu[10] != 0 || upiu[11] != 0)
		return 0;
	const uint8_t *cdb = upiu + 16;
	uint64_t lba, blocks;
	uint32_t expected = ufs_be32(upiu + 12);
	if (cdb[0] == 0x9eu && cdb[1] == 0x10u && expected == 32u &&
	    ufs_be32(cdb + 10) == 32u && cdb[14] == 0 && cdb[15] == 0) {
		for (unsigned i = 2; i < 10; i++)
			if (cdb[i] != 0) return 0;
		for (unsigned i = 18; i < 28; i++)
			if (upiu[i] != 0) return 0;
		if (upiu[30] != 0 || upiu[31] != 0)
			return 0;
		if (transfer_bytes_out != 0)
			*transfer_bytes_out = expected;
		return 1;
	} else if (cdb[0] == 0x28u && cdb[1] == 0 && cdb[6] == 0 && cdb[9] == 0) {
		if (!ufs_valid_logical_block_size(block_size) || lun_block_count == 0)
			return 0;
		for (unsigned i = 10; i < 16; i++)
			if (cdb[i] != 0) return 0;
		lba = ufs_be32(cdb + 2);
		blocks = ((uint32_t)cdb[7] << 8) | cdb[8];
	} else if (cdb[0] == 0x88u && cdb[1] == 0 && cdb[14] == 0 && cdb[15] == 0) {
		if (!ufs_valid_logical_block_size(block_size) || lun_block_count == 0)
			return 0;
		lba = ufs_be64(cdb + 2);
		blocks = ufs_be32(cdb + 10);
	} else {
		return 0;
	}
	if (blocks == 0 || lba >= lun_block_count || blocks > lun_block_count - lba ||
	    blocks > UINT32_MAX / block_size || expected != blocks * block_size)
		return 0;
	if (transfer_bytes_out != 0)
		*transfer_bytes_out = expected;
	return 1;
}

/*
 * Serialize one read into UTRD/UCD buffers. The caller owns their physical memory,
 * alignment, cache maintenance, UTRL programming, and command submission.
 */
static int ufs_build_read_transfer(const uint8_t upiu[UFS_COMMAND_UPIU_SIZE],
				   uint32_t block_size, uint64_t lun_block_count,
				   uint64_t ucd_pa, uint64_t data_pa,
				   uint8_t *utrd, uint32_t utrd_size,
				   uint8_t *ucd, uint32_t ucd_size,
				   uint32_t *prdt_count_out)
{
	uint32_t transfer_bytes;
	if (utrd == 0 || ucd == 0 || utrd_size < UFS_UTRD_SIZE ||
	    (ucd_pa & 0x7fu) != 0 || (data_pa & 3u) != 0 ||
	    !ufs_validate_data_in_upiu(upiu, block_size, lun_block_count, &transfer_bytes) ||
	    data_pa > UINT64_MAX - (transfer_bytes - 1u))
		return 0;
	uint32_t n = (uint32_t)(((uint64_t)transfer_bytes + UFS_PRDT_ENTRY_MAX_BYTES - 1u) /
				UFS_PRDT_ENTRY_MAX_BYTES);
	if (n == 0 || n > UFS_PRDT_MAX_ENTRIES ||
	    ucd_size < UFS_UCD_PRDT_OFFSET + n * UFS_PRDT_ENTRY_SIZE)
		return 0;

	for (uint32_t i = 0; i < UFS_UTRD_SIZE; i++)
		utrd[i] = 0;
	for (uint32_t i = 0; i < ucd_size; i++)
		ucd[i] = 0;
	for (uint32_t i = 0; i < UFS_COMMAND_UPIU_SIZE; i++)
		ucd[i] = upiu[i];

	uint32_t bytes_left = transfer_bytes;
	uint64_t pa = data_pa;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t bytes = bytes_left > UFS_PRDT_ENTRY_MAX_BYTES ?
				 UFS_PRDT_ENTRY_MAX_BYTES : bytes_left;
		uint8_t *prd = ucd + UFS_UCD_PRDT_OFFSET + i * UFS_PRDT_ENTRY_SIZE;
		ufs_put_le32(prd, (uint32_t)pa);
		ufs_put_le32(prd + 4, (uint32_t)(pa >> 32));
		ufs_put_le32(prd + 8, 0);
		ufs_put_le32(prd + 12, bytes - 1u);
		if (i + 1u < n)
			pa += bytes;
		bytes_left -= bytes;
	}

	const uint32_t dd_in = 2u << 25;
	/* This is a SCSI READ command (UTP_CMD_TYPE_SCSI == 0), not native UFS. */
	ufs_put_le32(utrd, dd_in); /* device-to-host only */
	ufs_put_le32(utrd + 8, 0x0fu); /* OCS invalid until hardware completes */
	ufs_put_le32(utrd + 16, (uint32_t)ucd_pa);
	ufs_put_le32(utrd + 20, (uint32_t)(ucd_pa >> 32));
	ufs_put_le32(utrd + 24, ((UFS_UCD_RESPONSE_OFFSET / 4u) << 16) |
			       (UFS_UCD_RESPONSE_SIZE / 4u));
	ufs_put_le32(utrd + 28, ((UFS_UCD_PRDT_OFFSET / 4u) << 16) | n);
	if (prdt_count_out != 0)
		*prdt_count_out = n;
	return 1;
}

#endif
