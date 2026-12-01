/*
 * Shared APFS NXSB validation used by the freestanding loader and host-side tests.
 * The caller supplies a block device, its aligned scratch buffer, and the candidate
 * container geometry. No storage command is issued except read_blocks().
 */
#ifndef HAKIOS_APFS_SUPERBLOCK_H
#define HAKIOS_APFS_SUPERBLOCK_H

static uint32_t apfs_sb_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t apfs_sb_le64(const uint8_t *p)
{
	return (uint64_t)apfs_sb_le32(p) | ((uint64_t)apfs_sb_le32(p + 4) << 32);
}

/* Enforce the media capacity whenever a block provider reports it. */
static int storage_read_blocks(const struct block_storage *storage, uint64_t lba,
			       uint32_t count, void *dst)
{
	if (storage == NULL || storage->read_blocks == NULL || count == 0 || dst == NULL)
		return 0;
	if (storage->block_count != 0 &&
	    (lba >= storage->block_count || count > storage->block_count - lba))
		return 0;
	return storage->read_blocks(storage->context, lba, count, dst);
}

static int storage_apfs_superblock_ok(const struct block_storage *storage, uint64_t lba,
				      uint64_t at, uint32_t apfs_block_size,
				      uint64_t apfs_block_count, uint8_t *buffer,
				      uint32_t buffer_size)
{
	const uint64_t mod = 0xffffffffULL;
	uint64_t sum1 = 0, sum2 = 0, expected = 0, done = 0;

	if (storage == NULL || storage->read_blocks == NULL || storage->block_size == 0 ||
	    buffer == NULL || buffer_size < storage->block_size ||
	    buffer_size % storage->block_size || apfs_block_size < 8 ||
	    (apfs_block_size & 3) || apfs_block_size % storage->block_size ||
	    at % storage->block_size)
		return 0;

	while (done < apfs_block_size) {
		uint64_t left_blocks = (apfs_block_size - done) / storage->block_size;
		uint32_t chunk_blocks = buffer_size / storage->block_size;
		if (chunk_blocks > left_blocks)
			chunk_blocks = (uint32_t)left_blocks;
		uint32_t chunk_bytes = chunk_blocks * storage->block_size;
		uint64_t offset_blocks = at / storage->block_size + done / storage->block_size;
		if (chunk_blocks == 0 || offset_blocks > UINT64_MAX - (chunk_blocks - 1) ||
		    lba > UINT64_MAX - offset_blocks - (chunk_blocks - 1) ||
		    !storage_read_blocks(storage, lba + offset_blocks, chunk_blocks, buffer))
			return 0;

		if (done == 0) {
			if (apfs_sb_le32(buffer + 32) != 0x4253584eu ||
			    apfs_sb_le32(buffer + 36) != apfs_block_size ||
			    apfs_sb_le64(buffer + 40) != apfs_block_count)
				return 0;
			expected = apfs_sb_le64(buffer);
		}
		for (uint32_t i = done == 0 ? 8 : 0; i < chunk_bytes; i += 4) {
			sum1 = (sum1 + apfs_sb_le32(buffer + i)) % mod;
			sum2 = (sum2 + sum1) % mod;
		}
		done += chunk_bytes;
	}

	uint64_t c1 = mod - ((sum1 + sum2) % mod);
	uint64_t c2 = mod - ((sum1 + c1) % mod);
	return ((c2 << 32) | c1) == expected;
}

#endif
