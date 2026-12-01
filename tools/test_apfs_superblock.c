/* Host-side tests for the exact APFS NXSB checker included by mtkloader.c. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../mtkloader/block_storage.h"

static uint8_t *device_image;
static size_t device_image_size;
static uint32_t device_block_size;
static uint32_t read_calls;

static int mock_read_blocks(void *context, uint64_t lba, uint32_t count, void *dst)
{
	if (context != &read_calls)
		return 0;
	read_calls++;
	if (count == 0 || lba > SIZE_MAX / device_block_size ||
	    count > SIZE_MAX / device_block_size)
		return 0;
	size_t offset = (size_t)lba * device_block_size;
	size_t bytes = (size_t)count * device_block_size;
	if (offset > device_image_size || bytes > device_image_size - offset)
		return 0;
	memcpy(dst, device_image + offset, bytes);
	return 1;
}

#include "../mtkloader/apfs_superblock.h"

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

static uint64_t make_fletcher64(const uint8_t *block, uint32_t size)
{
	const uint64_t mod = 0xffffffffULL;
	uint64_t sum1 = 0, sum2 = 0;
	for (uint32_t i = 8; i < size; i += 4) {
		sum1 = (sum1 + apfs_sb_le32(block + i)) % mod;
		sum2 = (sum2 + sum1) % mod;
	}
	uint64_t c1 = mod - ((sum1 + sum2) % mod);
	uint64_t c2 = mod - ((sum1 + c1) % mod);
	return (c2 << 32) | c1;
}

static void make_superblock(uint8_t *block, uint32_t size, uint64_t count)
{
	for (uint32_t i = 0; i < size; i++)
		block[i] = (uint8_t)(i * 37u + 11u);
	put_le64(block, 0);
	put_le32(block + 32, 0x4253584eu); /* NXSB */
	put_le32(block + 36, size);
	put_le64(block + 40, count);
	put_le64(block, make_fletcher64(block, size));
}

static int run_case(const char *name, uint32_t logical_block_size,
		    uint32_t apfs_block_size, uint64_t apfs_block_count,
		    int expected)
{
	struct block_storage storage = { .read_blocks = mock_read_blocks,
					 .context = &read_calls,
					 .block_size = logical_block_size,
					 .block_count = device_image_size / logical_block_size };
	uint8_t scratch[4096] __attribute__((aligned(4096)));
	int got = storage_apfs_superblock_ok(&storage, 0, 0, apfs_block_size,
					     apfs_block_count, scratch, sizeof(scratch));
	if (!!got != !!expected) {
		fprintf(stderr, "FAIL %s: got %d, expected %d\n", name, got, expected);
		return 1;
	}
	printf("PASS %s\n", name);
	return 0;
}

static int test_capacity_bounds(void)
{
	struct block_storage storage = { .read_blocks = mock_read_blocks,
					 .context = &read_calls,
					 .block_size = 512, .block_count = 1 };
	uint8_t scratch[512] __attribute__((aligned(16)));
	device_block_size = 512;
	int ok = storage_read_blocks(&storage, 0, 1, scratch);
	int reject_start = !storage_read_blocks(&storage, 1, 1, scratch);
	int reject_crossing = !storage_read_blocks(&storage, 0, 2, scratch);
	if (!ok || !reject_start || !reject_crossing) {
		fprintf(stderr, "FAIL capacity bounds: valid=%d reject_start=%d reject_crossing=%d\n",
			ok, reject_start, reject_crossing);
		return 1;
	}
	puts("PASS reported LUN capacity bounds");
	return 0;
}

static int read_file(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return 0;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return 0;
	}
	long n = ftell(f);
	if (n < 0 || fseek(f, 0, SEEK_SET) != 0) {
		fclose(f);
		return 0;
	}
	device_image = malloc((size_t)n);
	device_image_size = (size_t)n;
	int ok = device_image && fread(device_image, 1, device_image_size, f) == device_image_size;
	fclose(f);
	return ok;
}

int main(int argc, char **argv)
{
	if (argc != 2 || !read_file(argv[1]) || device_image_size < 65536) {
		fprintf(stderr, "usage: %s APFS_IMAGE\n", argv[0]);
		return 2;
	}
	device_block_size = 512;
	int failures = 0;
	failures += test_capacity_bounds();
	failures += run_case("actual 4 KiB APFS superblock via 512-byte blocks", 512, 4096, 1024, 1);
	device_block_size = 4096;
	failures += run_case("actual 4 KiB APFS superblock via 4 KiB blocks", 4096, 4096, 1024, 1);

	device_block_size = 512;
	device_image[1000] ^= 0x80;
	failures += run_case("reject corrupted actual superblock", 512, 4096, 1024, 0);
	device_image[1000] ^= 0x80;
	failures += run_case("reject inconsistent APFS block count", 512, 4096, 1023, 0);

	uint8_t *large = calloc(1, 65536);
	if (!large)
		return 2;
	device_image = large;
	device_image_size = 65536;
	device_block_size = 512;
	make_superblock(large, 65536, 16);
	failures += run_case("synthetic 64 KiB superblock via 512-byte blocks", 512, 65536, 16, 1);
	large[60000] ^= 1;
	failures += run_case("reject corrupted 64 KiB superblock tail", 512, 65536, 16, 0);

	free(large);
	if (failures)
		return 1;
	puts("All APFS superblock checks passed.");
	return 0;
}
