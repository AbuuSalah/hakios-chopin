/* Host tests for pure UFS capacity and read-CDB helpers; no hardware access. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../mtkloader/ufs_readonly.h"

static void put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static void put_be64(uint8_t *p, uint64_t v)
{
	put_be32(p, (uint32_t)(v >> 32));
	put_be32(p + 4, (uint32_t)v);
}

static uint32_t get_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int expect(int ok, const char *name)
{
	if (!ok) {
		fprintf(stderr, "FAIL %s\n", name);
		return 1;
	}
	printf("PASS %s\n", name);
	return 0;
}

int main(void)
{
	int failures = 0;
	uint8_t capacity[32] = {0};
	uint8_t cdb[UFS_READ_CDB_MAX_SIZE];
	uint8_t upiu[UFS_COMMAND_UPIU_SIZE];
	uint8_t utrd[UFS_UTRD_SIZE];
	uint8_t ucd[2048];
	uint32_t cdb_length = 0, block_size = 0;
	uint64_t block_count = 0;

	put_be32(capacity, 62480383u); /* saved Chopin LUN geometry: count - 1 */
	put_be32(capacity + 4, 4096u);
	failures += expect(ufs_parse_capacity10(capacity, 8, &block_count, &block_size) == 1 &&
			  block_count == 62480384u && block_size == 4096u,
			  "parse Chopin-sized READ CAPACITY(10) geometry");
	failures += expect(!ufs_parse_capacity10(capacity, 7, &block_count, &block_size),
			  "reject truncated READ CAPACITY(10)");

	put_be32(capacity, UINT32_MAX);
	failures += expect(ufs_parse_capacity10(capacity, 8, &block_count, &block_size) == 2,
			  "request READ CAPACITY(16) for sentinel last LBA");
	put_be64(capacity, 0x100000123ULL);
	put_be32(capacity + 8, 4096u);
	failures += expect(ufs_parse_capacity16(capacity, 32, &block_count, &block_size) == 1 &&
			  block_count == 0x100000124ULL && block_size == 4096u,
			  "parse READ CAPACITY(16) large LUN");
	failures += expect(!ufs_parse_capacity16(capacity, 12, &block_count, &block_size),
			  "reject truncated READ CAPACITY(16) response");
	put_be64(capacity, UINT64_MAX);
	failures += expect(!ufs_parse_capacity16(capacity, 32, &block_count, &block_size),
			  "reject READ CAPACITY(16) count overflow");
	put_be32(capacity + 8, 1000u);
	failures += expect(!ufs_parse_capacity16(capacity, 32, &block_count, &block_size),
			  "reject non-power-of-two block size");

	failures += expect(ufs_build_read_cdb(0x12345678ULL, 2, 0x12345680ULL,
						 cdb, &cdb_length) && cdb_length == 10 &&
				  cdb[0] == 0x28 && cdb[2] == 0x12 && cdb[5] == 0x78 &&
				  cdb[7] == 0 && cdb[8] == 2,
			  "encode READ(10) LBA and transfer count");
	failures += expect(ufs_build_read_cdb(0x100000000ULL, 3, 0x100000100ULL,
						 cdb, &cdb_length) && cdb_length == 16 &&
				  cdb[0] == 0x88 && cdb[9] == 0 && cdb[10] == 0 && cdb[13] == 3,
			  "encode READ(16) above 32-bit LBA");
	failures += expect(ufs_build_read_cdb(5, 65536, 70000, cdb, &cdb_length) &&
				  cdb_length == 16 && cdb[0] == 0x88 && cdb[13] == 0 &&
				  cdb[14] == 0 && cdb[15] == 0,
			  "encode READ(16) large transfer count");
	failures += expect(!ufs_build_read_cdb(62480384, 1, 62480384, cdb, &cdb_length),
			  "reject read starting at LUN end");
	failures += expect(!ufs_build_read_cdb(62480383, 2, 62480384, cdb, &cdb_length),
			  "reject read crossing LUN end");
	failures += expect(!ufs_build_read_cdb(0, 0, 62480384, cdb, &cdb_length),
			  "reject zero-length read");
	failures += expect(ufs_build_read_cdb(0x1234, 2, 62480384, cdb, &cdb_length) &&
			  ufs_build_read_upiu(cdb, cdb_length, 2, 7, 4096, 62480384, upiu) &&
			  upiu[0] == UFS_UPIU_COMMAND && upiu[1] == UFS_UPIU_FLAG_READ &&
			  upiu[2] == 2 && upiu[3] == 7 && ufs_be32(upiu + 12) == 8192 &&
			  upiu[16] == 0x28,
			  "wrap bounded READ(10) in command UPIU");
	failures += expect(!ufs_build_read_upiu(cdb, cdb_length, 2, 7, 4096, 0x1235, upiu),
			  "reject UPIU read beyond LUN capacity");
	cdb[0] = 0x2a; /* WRITE(10) */
	failures += expect(!ufs_build_read_upiu(cdb, cdb_length, 2, 7, 4096, 62480384, upiu),
			  "refuse WRITE(10) at UPIU builder");
	if (!ufs_build_read_cdb(0x1234, 2, 62480384, cdb, &cdb_length) ||
	    !ufs_build_read_upiu(cdb, cdb_length, 2, 7, 4096, 62480384, upiu))
		return 1;
	int transfer_ok = ufs_build_read_transfer(upiu, 4096, 62480384,
						  0x200000400ULL, 0x12fffffffcULL,
						  utrd, sizeof(utrd), ucd, sizeof(ucd), &cdb_length);
	int transfer_fields = transfer_ok && cdb_length == 1 && get_le32(utrd) == 0x04000000u &&
			  get_le32(utrd + 8) == 0x0fu &&
			  get_le32(utrd + 16) == 0x00000400u &&
			  get_le32(utrd + 20) == 2u &&
			  get_le32(utrd + 24) == 0x00800080u &&
			  get_le32(utrd + 28) == 0x01000001u &&
			  ucd[0] == UFS_UPIU_COMMAND &&
			  get_le32(ucd + UFS_UCD_PRDT_OFFSET) == 0xfffffffcU &&
			  get_le32(ucd + UFS_UCD_PRDT_OFFSET + 4) == 0x12u &&
			  get_le32(ucd + UFS_UCD_PRDT_OFFSET + 12) == 8191u;
	failures += expect(transfer_fields, "serialize bounded read UTRD, UCD and PRDT");
	failures += expect(!ufs_build_read_transfer(upiu, 4096, 62480384,
						   0x20000401ULL, 0x1000,
						   utrd, sizeof(utrd), ucd, sizeof(ucd), 0),
			  "reject misaligned command descriptor address");
	failures += expect(!ufs_build_read_transfer(upiu, 4096, 62480384,
						   0x20000400ULL, 0x1000,
						   utrd, sizeof(utrd), ucd, 1039, 0),
			  "reject undersized PRDT area");
	if (!ufs_build_read_cdb(0x100000000ULL, 128, 0x100000100ULL, cdb, &cdb_length) ||
	    !ufs_build_read_upiu(cdb, cdb_length, 2, 8, 4096, 0x100000100ULL, upiu))
		return 1;
	failures += expect(ufs_build_read_transfer(upiu, 4096, 0x100000100ULL,
						  0x20000400ULL, 0x80000000ULL,
						  utrd, sizeof(utrd), ucd, sizeof(ucd), &cdb_length) &&
			  cdb_length == 2 && get_le32(utrd + 28) == 0x01000002u &&
			  get_le32(ucd + UFS_UCD_PRDT_OFFSET + 12) == 262143u &&
			  get_le32(ucd + UFS_UCD_PRDT_OFFSET + 16 + 12) == 262143u &&
			  get_le32(ucd + UFS_UCD_PRDT_OFFSET + 16) == 0x80040000u,
			  "split transfer into bounded 256-KiB PRDT entries");
	failures += expect(ufs_build_capacity16_upiu(2, 9, upiu) &&
			  upiu[0] == UFS_UPIU_COMMAND && upiu[1] == UFS_UPIU_FLAG_READ &&
			  upiu[2] == 2 && upiu[3] == 9 && ufs_be32(upiu + 12) == 32 &&
			  upiu[16] == 0x9e && upiu[17] == 0x10 && upiu[29] == 32,
			  "build READ CAPACITY(16) UPIU");
	failures += expect(ufs_build_read_transfer(upiu, 4096, 0,
						  0x200000400ULL, 0x5000,
						  utrd, sizeof(utrd), ucd, sizeof(ucd), &cdb_length) &&
			  cdb_length == 1 && get_le32(ucd + UFS_UCD_PRDT_OFFSET + 12) == 31,
			  "serialize READ CAPACITY(16) data-in request");
	upiu[29] = 33;
	failures += expect(!ufs_build_read_transfer(upiu, 4096, 0,
						   0x200000400ULL, 0x5000,
						   utrd, sizeof(utrd), ucd, sizeof(ucd), 0),
			  "reject mismatched READ CAPACITY allocation length");
	if (failures)
		return 1;
	puts("All UFS read-only helper checks passed.");
	return 0;
}
