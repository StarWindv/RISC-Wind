#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

#define WIND_DNS_MAX_NAME 255U
#define WIND_DNS_BUFFER_SIZE 1024U

static int wind_dns_encode_name(uint8_t *output, size_t capacity, const char *name) {
    size_t written = 0;
    size_t position = 0;
    while (name[position] != 0) {
        size_t label_start = position;
        while (name[position] != 0 && name[position] != '.') {
            position++;
        }
        size_t label_length = position - label_start;
        if (label_length == 0 || label_length > 63 || written + 1 + label_length >= capacity) {
            return -1;
        }
        output[written++] = (uint8_t)label_length;
        for (size_t index = 0; index < label_length; index++) {
            output[written++] = (uint8_t)name[label_start + index];
        }
        if (name[position] == '.') {
            position++;
            if (name[position] == 0) {
                break;
            }
        }
    }
    if (written == 0 || written >= capacity) {
        return -1;
    }
    output[written++] = 0;
    return (int)written;
}

static size_t wind_dns_skip_name(const uint8_t *message, size_t length, size_t offset, bool *valid) {
    size_t position = offset;
    size_t steps = 0;
    while (position < length && steps < 128) {
        steps++;
        uint8_t label = message[position];
        if (label == 0) {
            return position + 1;
        }
        if ((label & 0xC0) == 0xC0) {
            if (position + 1 >= length) {
                *valid = false;
                return 0;
            }
            return position + 2;
        }
        if ((label & 0xC0) != 0 || position + 1 + label > length) {
            *valid = false;
            return 0;
        }
        position += 1 + label;
    }
    *valid = false;
    return 0;
}

static int wind_dns_parse(
    const uint8_t *message,
    size_t length,
    uint16_t identifier,
    uint32_t *ip_out
) {
    if (length < 12) {
        return WIND_NET_ERR_INVALID;
    }
    if (wind_read_be16(message) != identifier) {
        return WIND_NET_ERR_INVALID;
    }
    uint16_t flags = wind_read_be16(message + 2);
    if ((flags & 0x8000) == 0 || (flags & 0x000F) != 0) {
        return WIND_NET_ERR_NOT_FOUND;
    }
    uint16_t questions = wind_read_be16(message + 4);
    uint16_t answers = wind_read_be16(message + 6);
    size_t offset = 12;
    bool valid = true;
    for (uint16_t index = 0; index < questions; index++) {
        offset = wind_dns_skip_name(message, length, offset, &valid);
        if (!valid || offset + 4 > length) {
            return WIND_NET_ERR_INVALID;
        }
        offset += 4;
    }
    for (uint16_t index = 0; index < answers; index++) {
        offset = wind_dns_skip_name(message, length, offset, &valid);
        if (!valid || offset + 10 > length) {
            return WIND_NET_ERR_INVALID;
        }
        uint16_t type = wind_read_be16(message + offset);
        uint16_t class_value = wind_read_be16(message + offset + 2);
        uint16_t data_length = wind_read_be16(message + offset + 8);
        offset += 10;
        if (offset + data_length > length) {
            return WIND_NET_ERR_INVALID;
        }
        if (type == 1 && class_value == 1 && data_length == 4) {
            *ip_out = wind_read_be32(message + offset);
            return WIND_NET_OK;
        }
        offset += data_length;
    }
    return WIND_NET_ERR_NOT_FOUND;
}

int wind_dns_resolve(const char *name, uint32_t *ip_out) {
    if (name == NULL || ip_out == NULL) {
        return WIND_NET_ERR_INVALID;
    }
    if (wind_net_init() != WIND_NET_OK) {
        return WIND_NET_ERR_NETWORK;
    }
    if (wind_net_local_ip == 0 || wind_net_dns == 0) {
        return WIND_NET_ERR_NETWORK;
    }
    static uint8_t query[WIND_DNS_BUFFER_SIZE];
    static uint8_t response[WIND_DNS_BUFFER_SIZE];
    wind_memset(query, 0, 12);
    uint16_t identifier = (uint16_t)(wind_net_now_ms() ^ 0x4D2U);
    if (identifier == 0) {
        identifier = 1;
    }
    wind_write_be16(query + 0, identifier);
    wind_write_be16(query + 2, 0x0100);
    wind_write_be16(query + 4, 1);
    int name_length = wind_dns_encode_name(query + 12, sizeof(query) - 16, name);
    if (name_length < 0) {
        return WIND_NET_ERR_INVALID;
    }
    size_t query_length = 12 + (size_t)name_length;
    wind_write_be16(query + query_length, 1);
    wind_write_be16(query + query_length + 2, 1);
    query_length += 4;

    int fd = wind_socket(WIND_NET_SOCK_DGRAM);
    if (fd < 0) {
        return fd;
    }
    if (wind_bind(fd, 0, 0) != WIND_NET_OK) {
        wind_socket_close(fd);
        return WIND_NET_ERR_NETWORK;
    }
    struct WindSocket *socket = wind_socket_lookup(fd);
    int result = WIND_NET_ERR_TIMEOUT;
    for (uint32_t attempt = 0; attempt < 3; attempt++) {
        if (wind_sendto(fd, query, query_length, wind_net_dns, 53) < 0) {
            result = WIND_NET_ERR_NETWORK;
            break;
        }
        uint64_t deadline = wind_net_now_ms() + 1000ULL;
        while (wind_net_now_ms() < deadline) {
            if (wind_udp_has_data(socket)) {
                long received = wind_udp_receive(socket, response, sizeof(response), NULL, NULL);
                if (received > 0) {
                    result = wind_dns_parse(response, (size_t)received, identifier, ip_out);
                    if (result == WIND_NET_OK) {
                        wind_socket_close(fd);
                        return WIND_NET_OK;
                    }
                }
                break;
            }
            uint64_t remaining = deadline - wind_net_now_ms();
            if (remaining == 0) {
                break;
            }
            wind_net_poll_once(remaining > 200 ? 200 : remaining);
        }
    }
    wind_socket_close(fd);
    return result;
}
