#ifndef WIND_LIB_H
#define WIND_LIB_H

#include <stddef.h>
#include <stdint.h>

static inline void wind_memcpy(void *destination, const void *source, size_t length) {
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    for (size_t index = 0; index < length; index++) {
        out[index] = in[index];
    }
}

static inline void wind_memmove(void *destination, const void *source, size_t length) {
    uint8_t *out = (uint8_t *)destination;
    const uint8_t *in = (const uint8_t *)source;
    if (out <= in) {
        for (size_t index = 0; index < length; index++) {
            out[index] = in[index];
        }
    } else {
        for (size_t index = length; index > 0; index--) {
            out[index - 1] = in[index - 1];
        }
    }
}

static inline void wind_memset(void *destination, int value, size_t length) {
    uint8_t *out = (uint8_t *)destination;
    for (size_t index = 0; index < length; index++) {
        out[index] = (uint8_t)value;
    }
}

static inline int wind_memcmp(const void *left, const void *right, size_t length) {
    const uint8_t *a = (const uint8_t *)left;
    const uint8_t *b = (const uint8_t *)right;
    for (size_t index = 0; index < length; index++) {
        if (a[index] != b[index]) {
            return (int)a[index] - (int)b[index];
        }
    }
    return 0;
}

static inline size_t wind_strlen(const char *text) {
    size_t length = 0;
    while (text[length] != 0) {
        length++;
    }
    return length;
}

static inline int wind_strcmp(const char *left, const char *right) {
    size_t index = 0;
    while (left[index] != 0 && left[index] == right[index]) {
        index++;
    }
    return (int)(uint8_t)left[index] - (int)(uint8_t)right[index];
}

static inline uint64_t wind_read_mac(const uint8_t *source) {
    return ((uint64_t)source[0] << 40)
        | ((uint64_t)source[1] << 32)
        | ((uint64_t)source[2] << 24)
        | ((uint64_t)source[3] << 16)
        | ((uint64_t)source[4] << 8)
        | (uint64_t)source[5];
}

static inline void wind_write_mac(uint8_t *destination, uint64_t mac) {
    destination[0] = (uint8_t)(mac >> 40);
    destination[1] = (uint8_t)(mac >> 32);
    destination[2] = (uint8_t)(mac >> 24);
    destination[3] = (uint8_t)(mac >> 16);
    destination[4] = (uint8_t)(mac >> 8);
    destination[5] = (uint8_t)mac;
}

static inline uint16_t wind_read_be16(const uint8_t *source) {
    return (uint16_t)(((uint16_t)source[0] << 8) | (uint16_t)source[1]);
}

static inline uint32_t wind_read_be32(const uint8_t *source) {
    return ((uint32_t)source[0] << 24)
        | ((uint32_t)source[1] << 16)
        | ((uint32_t)source[2] << 8)
        | (uint32_t)source[3];
}

static inline uint16_t wind_read_le16(const uint8_t *source) {
    return (uint16_t)((uint16_t)source[0] | ((uint16_t)source[1] << 8));
}

static inline uint32_t wind_read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static inline uint64_t wind_read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static inline void wind_write_be16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)(value >> 8);
    destination[1] = (uint8_t)(value & 0xFFU);
}

static inline void wind_write_be32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value >> 24);
    destination[1] = (uint8_t)(value >> 16);
    destination[2] = (uint8_t)(value >> 8);
    destination[3] = (uint8_t)(value & 0xFFU);
}

static inline void wind_write_le16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)(value & 0xFFU);
    destination[1] = (uint8_t)(value >> 8);
}

static inline void wind_write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value & 0xFFU);
    destination[1] = (uint8_t)((value >> 8) & 0xFFU);
    destination[2] = (uint8_t)((value >> 16) & 0xFFU);
    destination[3] = (uint8_t)(value >> 24);
}

static inline void wind_write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

#endif
