/* Shared block-device interface for GPT and APFS readers. */
#ifndef HAKIOS_BLOCK_STORAGE_H
#define HAKIOS_BLOCK_STORAGE_H

#include <stdint.h>

struct block_storage {
	int (*read_blocks)(void *context, uint64_t lba, uint32_t count, void *dst);
	void *context;
	uint32_t block_size;
	uint64_t block_count; /* zero only when the provider cannot report capacity */
};

#endif
