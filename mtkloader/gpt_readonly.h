/* Pure, bounded GPT parser shared by the loader and host tests. */
#ifndef HAKIOS_GPT_READONLY_H
#define HAKIOS_GPT_READONLY_H

#include <stdint.h>

#define GPT_ENTRY_COUNT_MAX 128u
#define GPT_ENTRY_SIZE 128u

static uint32_t gpt_ro_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
	       ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t gpt_ro_le64(const uint8_t *p)
{
	return (uint64_t)gpt_ro_le32(p) | ((uint64_t)gpt_ro_le32(p + 4) << 32);
}

static uint32_t gpt_ro_crc32(const uint8_t *p, uint32_t length)
{
	uint32_t crc = 0xffffffffu;
	for (uint32_t i = 0; i < length; i++) {
		crc ^= p[i];
		for (unsigned b = 0; b < 8; b++)
			crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1));
	}
	return ~crc;
}

static int gpt_ro_name_matches(const uint8_t *entry, const char *name,
			       uint32_t name_length)
{
	if (name_length > 36u)
		return 0;
	for (uint32_t i = 0; i < name_length; i++) {
		if (entry[56u + i * 2u] != (uint8_t)name[i] ||
		    entry[57u + i * 2u] != 0)
			return 0;
	}
	return name_length == 36u ||
	       (entry[56u + name_length * 2u] == 0 &&
		entry[57u + name_length * 2u] == 0);
}

/*
 * Find one ASCII-named primary GPT entry, validating header/array CRCs and
 * every range used to read or return it. block_count==0 means unknown capacity.
 */
static int gpt_find_partition(const struct block_storage *storage, const char *name,
			      uint8_t *sector, uint32_t sector_capacity,
			      uint8_t *entries, uint32_t entries_capacity,
			      uint64_t *partition_lba, uint64_t *partition_blocks)
{
	if (storage == 0 || storage->read_blocks == 0 || name == 0 || sector == 0 ||
	    entries == 0 || partition_lba == 0 || partition_blocks == 0 ||
	    storage->block_size < 512u || storage->block_size > sector_capacity ||
	    (storage->block_size & (storage->block_size - 1u)) != 0 ||
	    !storage_read_blocks(storage, 1, 1, sector))
		return 0;
	if (sector[0] != 'E' || sector[1] != 'F' || sector[2] != 'I' || sector[3] != ' ' ||
	    sector[4] != 'P' || sector[5] != 'A' || sector[6] != 'R' || sector[7] != 'T')
		return 0;

	uint32_t header_size = gpt_ro_le32(sector + 12);
	uint32_t expected_header_crc = gpt_ro_le32(sector + 16);
	uint64_t first_usable = gpt_ro_le64(sector + 40);
	uint64_t last_usable = gpt_ro_le64(sector + 48);
	if (header_size < 92u || header_size > storage->block_size ||
	    gpt_ro_le64(sector + 24) != 1u || first_usable < 2u ||
	    last_usable < first_usable ||
	    (storage->block_count != 0 && last_usable >= storage->block_count))
		return 0;
	sector[16] = sector[17] = sector[18] = sector[19] = 0;
	if (gpt_ro_crc32(sector, header_size) != expected_header_crc)
		return 0;

	uint64_t entries_lba = gpt_ro_le64(sector + 72);
	uint32_t count = gpt_ro_le32(sector + 80);
	uint32_t entry_size = gpt_ro_le32(sector + 84);
	uint32_t expected_entries_crc = gpt_ro_le32(sector + 88);
	if (count == 0 || count > GPT_ENTRY_COUNT_MAX || entry_size != GPT_ENTRY_SIZE ||
	    count > entries_capacity / entry_size)
		return 0;
	uint32_t entries_bytes = count * entry_size;
	uint32_t entries_blocks = (entries_bytes + storage->block_size - 1u) / storage->block_size;
	if (entries_lba < 2u || entries_lba > UINT64_MAX - entries_blocks ||
	    entries_lba + entries_blocks > first_usable ||
	    (storage->block_count != 0 && entries_lba + entries_blocks > storage->block_count) ||
	    !storage_read_blocks(storage, entries_lba, entries_blocks, entries) ||
	    gpt_ro_crc32(entries, entries_bytes) != expected_entries_crc)
		return 0;

	uint32_t name_length = 0;
	while (name[name_length] != 0) {
		if (++name_length > 36u)
			return 0;
	}
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *entry = entries + i * entry_size;
		uint8_t type_nonzero = 0;
		for (unsigned k = 0; k < 16; k++)
			type_nonzero |= entry[k];
		if (!type_nonzero || !gpt_ro_name_matches(entry, name, name_length))
			continue;
		uint64_t first = gpt_ro_le64(entry + 32);
		uint64_t last = gpt_ro_le64(entry + 40);
		if (first < first_usable || last > last_usable || last < first ||
		    (storage->block_count != 0 && last >= storage->block_count))
			return 0;
		*partition_lba = first;
		*partition_blocks = last - first + 1u;
		return 1;
	}
	return 0;
}

#endif
