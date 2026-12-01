/* Synthetic GPT tests for the exact read-only parser used by mtkloader. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../mtkloader/block_storage.h"

static uint8_t *disk;
static uint32_t logical_block_size;
static uint64_t logical_block_count = 64;
static uint32_t read_calls;

static int mock_read(void *context, uint64_t lba, uint32_t count, void *dst)
{
	if (context != &read_calls)
		return 0;
	read_calls++;
	if (count == 0 || lba >= logical_block_count || count > logical_block_count - lba)
		return 0;
	memcpy(dst, disk + lba * logical_block_size,
	       (size_t)count * logical_block_size);
	return 1;
}

static int storage_read_blocks(const struct block_storage *storage, uint64_t lba,
			       uint32_t count, void *dst)
{
	if (storage == 0 || storage->read_blocks == 0 || count == 0 || dst == 0)
		return 0;
	if (storage->block_count != 0 &&
	    (lba >= storage->block_count || count > storage->block_count - lba))
		return 0;
	return storage->read_blocks(storage->context, lba, count, dst);
}

#include "../mtkloader/gpt_readonly.h"

static void put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void put_le64(uint8_t *p, uint64_t v)
{
	put_le32(p, (uint32_t)v);
	put_le32(p + 4, (uint32_t)(v >> 32));
}

static void build_disk(uint32_t block_size)
{
	logical_block_size = block_size;
	free(disk);
	disk = calloc(logical_block_count, block_size);
	if (!disk) {
		perror("calloc");
		exit(2);
	}
	uint8_t *header = disk + block_size;
	uint8_t *entries = disk + (uint64_t)2 * block_size;
	memcpy(header, "EFI PART", 8);
	put_le32(header + 8, 0x00010000u);
	put_le32(header + 12, 92);
	put_le64(header + 24, 1);
	put_le64(header + 32, 63);
	put_le64(header + 40, 4);
	put_le64(header + 48, 62);
	for (unsigned i = 0; i < 16; i++)
		header[56 + i] = (uint8_t)(i + 1u);
	put_le64(header + 72, 2);
	put_le32(header + 80, 4);
	put_le32(header + 84, GPT_ENTRY_SIZE);
	uint8_t *entry = entries;
	entry[0] = 0x28; /* Nonzero synthetic type GUID. */
	entry[16] = 0x39; /* Nonzero synthetic unique GUID. */
	put_le64(entry + 32, 8);
	put_le64(entry + 40, 15);
	const char *name = "xnusys";
	for (unsigned i = 0; name[i]; i++)
		entry[56 + i * 2] = (uint8_t)name[i];
	put_le32(header + 88, gpt_ro_crc32(entries, 4 * GPT_ENTRY_SIZE));
	put_le32(header + 16, 0);
	put_le32(header + 16, gpt_ro_crc32(header, 92));
}

static void refresh_crcs(void)
{
	uint8_t *header = disk + logical_block_size;
	uint8_t *entries = disk + (uint64_t)2 * logical_block_size;
	put_le32(header + 88, gpt_ro_crc32(entries, 4 * GPT_ENTRY_SIZE));
	put_le32(header + 16, 0);
	put_le32(header + 16, gpt_ro_crc32(header, 92));
}

static int check_lookup(uint32_t block_size, int expected, uint64_t expected_lba,
			uint64_t expected_blocks)
{
	struct block_storage storage = { mock_read, &read_calls, block_size, logical_block_count };
	uint8_t sector[4096] __attribute__((aligned(16)));
	uint8_t entries[GPT_ENTRY_COUNT_MAX * GPT_ENTRY_SIZE] __attribute__((aligned(16)));
	uint64_t lba = 0, blocks = 0;
	int found = gpt_find_partition(&storage, "xnusys", sector, sizeof(sector),
				       entries, sizeof(entries), &lba, &blocks);
	if (!!found != !!expected || (found && (lba != expected_lba || blocks != expected_blocks)))
		return 0;
	return 1;
}

static int report(const char *name, int passed)
{
	printf("%s %s\n", passed ? "PASS" : "FAIL", name);
	return passed ? 0 : 1;
}

int main(void)
{
	int failures = 0;
	build_disk(512);
	failures += report("GPT lookup with 512-byte logical blocks",
			   check_lookup(512, 1, 8, 8));

	build_disk(4096);
	failures += report("GPT lookup with Chopin 4-KiB logical blocks",
			   check_lookup(4096, 1, 8, 8));

	/* Bad array CRC. */
	disk[2u * logical_block_size + 100] ^= 0x80;
	failures += report("reject GPT entry-array CRC mismatch",
			   check_lookup(4096, 0, 0, 0));

	build_disk(4096);
	/* Bad header CRC. */
	disk[logical_block_size + 56] ^= 0x40;
	failures += report("reject GPT header CRC mismatch",
			   check_lookup(4096, 0, 0, 0));

	build_disk(4096);
	/* Entry extends beyond last_usable_lba; update CRCs so range checking is exercised. */
	put_le64(disk + (uint64_t)2 * logical_block_size + 40, 63);
	refresh_crcs();
	failures += report("reject partition beyond last usable LBA",
			   check_lookup(4096, 0, 0, 0));

	build_disk(4096);
	/* Put the entry array outside the primary metadata area and usable range. */
	put_le64(disk + logical_block_size + 72, 63);
	refresh_crcs();
	failures += report("reject entry array outside primary metadata bounds",
			   check_lookup(4096, 0, 0, 0));

	free(disk);
	if (failures)
		return 1;
	puts("All read-only GPT checks passed.");
	return 0;
}
