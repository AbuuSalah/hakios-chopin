/* Host-only UFSHCI mock tests. This file never accesses a device. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../mtkloader/ufs_hci_readonly.h"
#include "../mtkloader/ufs_hci_block_provider.h"

struct mock {
	uint32_t regs[0x70 / 4];
	uint8_t *utrl;
	uint8_t *ucd;
	uint8_t *data;
	uint64_t data_pa;
	uint32_t data_len;
	uint32_t writes;
	uint32_t cache_ops;
	uint8_t sticky_doorbell;
	uint8_t bad_status;
	uint8_t bad_residual;
};

static uint32_t rd(void *p, uint32_t reg) { return ((struct mock *)p)->regs[reg / 4]; }
static void wr(void *p, uint32_t reg, uint32_t value)
{
	struct mock *m = p;
	m->writes++;
	m->regs[reg / 4] = value;
	if (reg == UFSHC_UTRLDBR && value == 1u) {
		if (m->sticky_doorbell)
			return;
		uint8_t *req = m->ucd;
		uint8_t *rsp = m->ucd + UFS_UCD_RESPONSE_OFFSET;
		if (req[3] != UFSHC_SLOT_INDEX)
			m->bad_status = 2;
		if (req[0] == UFS_UPIU_COMMAND && req[1] == UFS_UPIU_FLAG_READ &&
		    req[16] == 0x28) {
			uint32_t bytes = ufs_be32(req + 12);
			if (bytes <= m->data_len && m->data != NULL)
				memset(m->data, 0x5a, bytes);
		} else if (req[0] == UFS_UPIU_COMMAND && req[16] == 0x9e &&
			   req[17] == 0x10 && m->data != NULL && m->data_len >= 32) {
			memset(m->data, 0, 32);
			ufs_put_be32(m->data + 4, 62480383u);
			ufs_put_be32(m->data + 8, 4096u);
		}
		memset(rsp, 0, UFS_UCD_RESPONSE_SIZE);
		rsp[0] = UFSHC_UPIU_RESPONSE;
		rsp[2] = req[2];
		rsp[3] = req[3];
		rsp[5] = m->bad_status;
		if (req[16] == 0x9e && req[17] == 0x10)
			rsp[11] = 32;
		if (m->bad_residual)
			rsp[15] = 1;
		ufs_put_le32(m->utrl + 8, UFSHC_OCS_SUCCESS);
		m->regs[reg / 4] = 0;
	}
}
static void cache(void *p, uint64_t pa, uint32_t n)
{ (void)pa; (void)n; ((struct mock *)p)->cache_ops++; }
static void barrier(void *p) { (void)p; }
static int to_dma(void *p, const void *buffer, uint64_t length, uint64_t *pa)
{
	struct mock *m = p;
	if (m == 0 || buffer != m->data || length > m->data_len || pa == 0)
		return 0;
	*pa = m->data_pa;
	return 1;
}

static int expect(int ok, const char *name)
{
	if (!ok) { fprintf(stderr, "FAIL %s\n", name); return 1; }
	printf("PASS %s\n", name);
	return 0;
}

int main(void)
{
	static _Alignas(1024) uint8_t utrl[1024];
	static _Alignas(128) uint8_t ucd[4096];
	static _Alignas(16) uint8_t data[4096];
	struct mock m = { .utrl = utrl, .ucd = ucd, .data = data,
			  .data_pa = 0x40000, .data_len = sizeof(data) };
	struct ufshc_readonly hc;
	const struct ufshc_readonly_ops ops = {
		.read32 = rd, .write32 = wr, .cache_clean = cache,
		.cache_invalidate = cache, .barrier = barrier,
	};
	m.regs[UFSHC_CAP / 4] = 3u; /* four transfer slots; 32-bit DMA */
	m.regs[UFSHC_HCE / 4] = 1u;
	m.regs[UFSHC_HCS / 4] = UFSHC_HCS_DP | UFSHC_HCS_UTRLRDY;
	m.regs[UFSHC_UTRLBA / 4] = 0x10000;
	m.regs[UFSHC_UTRLBAU / 4] = 0;
	m.regs[UFSHC_UTRLRSR / 4] = UFSHC_UTRL_RUN;
	int failures = 0;
	failures += expect(ufshc_readonly_open(&hc, &ops, &m, utrl, 0x20000,
					      sizeof(utrl), ucd, 0x30000,
					      sizeof(ucd), 0, 16), "open ready idle host");
	failures += expect(ufshc_readonly_claim(&hc) &&
				m.regs[UFSHC_UTRLBA / 4] == 0x20000,
				"claim private transfer list");
	uint64_t blocks = 0;
	uint32_t block_size = 0;
	uint8_t capacity10[8] = {0};
	ufs_put_be32(capacity10, 62480383u);
	ufs_put_be32(capacity10 + 4, 4096u);
	failures += expect(ufs_parse_capacity10(capacity10, sizeof(capacity10),
						       &blocks, &block_size) == 1,
				"exercise bounded READ CAPACITY(10) parser");
	int capok = ufshc_readonly_capacity(&hc, data, 0x40000,
						   sizeof(data), &blocks, &block_size);
	failures += expect(capok &&
				blocks == 62480384u && block_size == 4096u,
				"read capacity and validate response data length");
	failures += expect(ufshc_readonly_blocks(&hc, 62480384, 4096, 7, 1,
					 data, 0x40000) && data[0] == 0x5a &&
					 data[4095] == 0x5a,
				"submit bounded SCSI READ and validate response");
	failures += expect(ufshc_ro_le32(utrl) == 0x04000000u,
				"UTRD encodes SCSI device-to-host direction, not native UFS");
	uint32_t writes_before = m.writes;
	uint8_t bad[UFS_COMMAND_UPIU_SIZE] = {0};
	bad[0] = UFS_UPIU_COMMAND; bad[1] = UFS_UPIU_FLAG_READ;
	bad[16] = 0x2a; /* WRITE(10) */
	failures += expect(!ufshc_readonly_transfer(&hc, bad, 4096, 62480384,
					 bad, 0x50000, 4096) && m.writes == writes_before,
				"reject non-read request before MMIO write");
	uint8_t cdb[UFS_READ_CDB_MAX_SIZE], read_upiu[UFS_COMMAND_UPIU_SIZE];
	uint32_t cdb_len = 0;
	(void)ufs_build_read_cdb(0, 1, 62480384, cdb, &cdb_len);
	(void)ufs_build_read_upiu(cdb, cdb_len, 0, 0, 4096, 62480384, read_upiu);
	m.bad_status = 2;
	failures += expect(!ufshc_readonly_transfer(&hc, read_upiu, 4096, 62480384,
						 data, 0x40000, 4096),
				"reject non-GOOD SCSI response status");
	m.bad_status = 0;
	m.bad_residual = 1;
	failures += expect(!ufshc_readonly_transfer(&hc, read_upiu, 4096, 62480384,
						 data, 0x40000, 4096),
				"reject nonzero residual transfer count");
	m.bad_residual = 0;
	struct ufshc_block_provider provider;
	struct block_storage storage;
	failures += expect(ufshc_block_provider_set(&provider, &storage, &hc,
						      blocks, block_size, to_dma, &m) &&
				storage.read_blocks(storage.context, 9, 1, data) &&
				data[0] == 0x5a && data[4095] == 0x5a,
				"route block read through stateful UFS provider");
	uint32_t before_out_of_range = m.writes;
	failures += expect(!storage.read_blocks(storage.context, blocks, 1, data) &&
				m.writes == before_out_of_range,
				"reject provider request beyond reported capacity");
	failures += expect(!storage.read_blocks(storage.context, 9, 1, utrl) &&
				m.writes == before_out_of_range,
				"reject buffer without valid DMA mapping");
	failures += expect(ufshc_block_provider_close(&provider) &&
				m.regs[UFSHC_UTRLBA / 4] == 0x10000 &&
				m.regs[UFSHC_UTRLRSR / 4] == UFSHC_UTRL_RUN,
				"provider close restores original list and run state");
	memset(&m.regs, 0, sizeof(m.regs));
	m.regs[UFSHC_CAP / 4] = 3u;
	m.regs[UFSHC_HCE / 4] = 1u;
	m.regs[UFSHC_HCS / 4] = UFSHC_HCS_DP | UFSHC_HCS_UTRLRDY;
	m.regs[UFSHC_UTRLBA / 4] = 0x10000;
	m.regs[UFSHC_UTRLRSR / 4] = UFSHC_UTRL_RUN;
	m.sticky_doorbell = 1;
	failures += expect(ufshc_readonly_open(&hc, &ops, &m, utrl, 0x20000,
					      sizeof(utrl), ucd, 0x30000,
					      sizeof(ucd), 0, 2) &&
				ufshc_readonly_claim(&hc), "reopen for stuck-doorbell test");
	failures += expect(!ufshc_readonly_transfer(&hc, read_upiu, 4096, 62480384,
						 data, 0x40000, 4096) &&
				m.regs[UFSHC_UTRLDBR / 4] == 1u,
				"mark in-flight timeout and retain fail-closed state");
	failures += expect(!ufshc_readonly_close(&hc) &&
				m.regs[UFSHC_UTRLBA / 4] == 0x20000,
				"do not restore list while command is in flight");
	m.regs[UFSHC_UTRLDBR / 4] = 0;
	failures += expect(ufshc_readonly_close(&hc) &&
				m.regs[UFSHC_UTRLBA / 4] == 0x10000,
				"restore original list after hardware becomes idle");
	m.sticky_doorbell = 0;
	failures += expect(ufshc_block_provider_open(&provider, &storage, &hc,
						     &ops, &m, utrl, 0x20000,
						     sizeof(utrl), ucd, 0x30000,
						     sizeof(ucd), 0, 16, data,
						     sizeof(data), to_dma, &m),
				"attach provider and obtain capacity from device response");
	failures += expect(storage.read_blocks(storage.context, 12, 1, data) &&
				data[0] == 0x5a && data[4095] == 0x5a,
				"read block through attached provider");
	failures += expect(ufshc_block_provider_close(&provider) &&
				m.regs[UFSHC_UTRLBA / 4] == 0x10000,
				"attached provider restores inherited list");
	if (failures) return 1;
	puts("All UFSHCI mock checks passed.");
	return 0;
}
