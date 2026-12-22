#include "./ext2_internal.h"

static int ext2_device_read(Ext2Volume *volume, uint32_t block, void *buffer) {
    if (block >= volume->blocks_count) {
        return -1;
    }
    return volume->device.read_block(volume->device.context, volume->first_block + block, buffer);
}

static int ext2_device_write(Ext2Volume *volume, uint32_t block, const void *buffer) {
    if (block >= volume->blocks_count) {
        return -1;
    }
    return volume->device.write_block(volume->device.context, volume->first_block + block, buffer);
}

static int ext2_cache_write_back(Ext2Volume *volume, Ext2CacheEntry *entry, const uint8_t *data) {
    if (!entry->valid || !entry->dirty) {
        return EXT2_OK;
    }
    if (entry->block >= volume->blocks_count) {
        return EXT2_ERR_IO;
    }
    if (ext2_device_write(volume, (uint32_t)entry->block, data) != 0) {
        return EXT2_ERR_IO;
    }
    entry->dirty = 0;
    return EXT2_OK;
}

uint8_t *ext2_cache_get(Ext2Volume *volume, uint32_t block) {
    if (block >= volume->blocks_count) {
        return NULL;
    }
    int free_slot = -1;
    int oldest_slot = 0;
    for (unsigned int index = 0; index < EXT2_CACHE_BLOCKS; index++) {
        Ext2CacheEntry *entry = &volume->cache[index];
        if (entry->valid && entry->block == (uint64_t)block) {
            entry->stamp = ++volume->cache_clock;
            return volume->cache_data[index];
        }
        if (!entry->valid && free_slot < 0) {
            free_slot = (int)index;
        }
        if (entry->valid && entry->stamp < volume->cache[oldest_slot].stamp) {
            oldest_slot = (int)index;
        }
    }
    int slot = free_slot >= 0 ? free_slot : oldest_slot;
    Ext2CacheEntry *entry = &volume->cache[slot];
    if (entry->valid && entry->dirty) {
        if (ext2_cache_write_back(volume, entry, volume->cache_data[slot]) != EXT2_OK) {
            return NULL;
        }
    }
    entry->valid = 0;
    entry->dirty = 0;
    if (ext2_device_read(volume, block, volume->cache_data[slot]) != 0) {
        return NULL;
    }
    entry->block = (uint64_t)block;
    entry->valid = 1;
    entry->dirty = 0;
    entry->stamp = ++volume->cache_clock;
    return volume->cache_data[slot];
}

void ext2_cache_mark_dirty(Ext2Volume *volume, uint32_t block) {
    for (unsigned int index = 0; index < EXT2_CACHE_BLOCKS; index++) {
        Ext2CacheEntry *entry = &volume->cache[index];
        if (entry->valid && entry->block == (uint64_t)block) {
            entry->dirty = 1;
            return;
        }
    }
}

void ext2_cache_invalidate(Ext2Volume *volume) {
    for (unsigned int index = 0; index < EXT2_CACHE_BLOCKS; index++) {
        volume->cache[index].valid = 0;
        volume->cache[index].dirty = 0;
    }
}

int ext2_cache_flush(Ext2Volume *volume) {
    int result = EXT2_OK;
    for (unsigned int index = 0; index < EXT2_CACHE_BLOCKS; index++) {
        Ext2CacheEntry *entry = &volume->cache[index];
        if (!entry->valid || !entry->dirty) {
            continue;
        }
        if (ext2_cache_write_back(volume, entry, volume->cache_data[index]) != EXT2_OK) {
            result = EXT2_ERR_IO;
        }
    }
    return result;
}
