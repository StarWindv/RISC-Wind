#include "./nic_proto.h"

#include <string.h>

uint32_t nic_crc32_update(uint32_t crc, const uint8_t *data, size_t length) {
    for (size_t index = 0; index < length; index++) {
        crc ^= (uint32_t)data[index];
        for (unsigned int bit = 0; bit < 8; bit++) {
            uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return crc;
}

uint32_t nic_crc32(const uint8_t *data, size_t length) {
    return ~nic_crc32_update(0xFFFFFFFFU, data, length);
}

uint32_t nic_fcs_compute(const uint8_t *frame, size_t payload_length) {
    return nic_crc32(frame, payload_length);
}

bool nic_fcs_verify(const uint8_t *frame, size_t wire_length) {
    if (frame == NULL || wire_length < 4) {
        return false;
    }
    return nic_crc32(frame, wire_length - 4) == nic_read_le32(frame + wire_length - 4);
}

void nic_fcs_append(uint8_t *frame, size_t payload_length) {
    nic_write_le32(frame + payload_length, nic_crc32(frame, payload_length));
}

uint16_t nic_read_be16(const uint8_t *source) {
    return (uint16_t)(((uint16_t)source[0] << 8) | (uint16_t)source[1]);
}

uint32_t nic_read_be32(const uint8_t *source) {
    return ((uint32_t)source[0] << 24)
        | ((uint32_t)source[1] << 16)
        | ((uint32_t)source[2] << 8)
        | (uint32_t)source[3];
}

uint64_t nic_read_be64(const uint8_t *source) {
    return ((uint64_t)nic_read_be32(source) << 32) | (uint64_t)nic_read_be32(source + 4);
}

uint16_t nic_read_le16(const uint8_t *source) {
    return (uint16_t)((uint16_t)source[0] | ((uint16_t)source[1] << 8));
}

uint32_t nic_read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

uint64_t nic_read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

void nic_write_be16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)(value >> 8);
    destination[1] = (uint8_t)(value & 0xFFU);
}

void nic_write_be32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value >> 24);
    destination[1] = (uint8_t)(value >> 16);
    destination[2] = (uint8_t)(value >> 8);
    destination[3] = (uint8_t)(value & 0xFFU);
}

void nic_write_be64(uint8_t *destination, uint64_t value) {
    nic_write_be32(destination, (uint32_t)(value >> 32));
    nic_write_be32(destination + 4, (uint32_t)(value & 0xFFFFFFFFU));
}

void nic_write_le16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)(value & 0xFFU);
    destination[1] = (uint8_t)(value >> 8);
}

void nic_write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value & 0xFFU);
    destination[1] = (uint8_t)((value >> 8) & 0xFFU);
    destination[2] = (uint8_t)((value >> 16) & 0xFFU);
    destination[3] = (uint8_t)(value >> 24);
}

void nic_write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

uint32_t nic_checksum_add(uint32_t sum, const uint8_t *data, size_t length) {
    size_t index = 0;
    while (index + 1 < length) {
        sum += ((uint32_t)data[index] << 8) | (uint32_t)data[index + 1];
        index += 2;
    }
    if (index < length) {
        sum += (uint32_t)data[index] << 8;
    }
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return sum;
}

uint16_t nic_checksum_finish(uint32_t sum) {
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    return (uint16_t)(~sum & 0xFFFFU);
}

uint16_t nic_ipv4_checksum(const uint8_t *header, size_t length) {
    return nic_checksum_finish(nic_checksum_add(0, header, length));
}

uint16_t nic_icmp_checksum(const uint8_t *data, size_t length) {
    return nic_checksum_finish(nic_checksum_add(0, data, length));
}

struct FrameLayerInfo {
    size_t ip_offset;
    uint8_t ip_version;
    size_t l4_offset;
    size_t l4_length;
    uint8_t protocol;
    bool fragmented;
};

static bool nic_frame_parse_layers(
    const uint8_t *frame,
    size_t frame_length,
    uint16_t *ethertype_out,
    struct FrameLayerInfo *layers
) {
    if (frame == NULL || frame_length < NIC_ETHERNET_HEADER_SIZE) {
        return false;
    }
    size_t offset = NIC_ETHERNET_HEADER_SIZE;
    uint16_t ethertype = nic_read_be16(frame + 12);
    if (ethertype == NIC_ETHER_TYPE_VLAN) {
        if (frame_length < NIC_ETHERNET_HEADER_SIZE + 4) {
            return false;
        }
        ethertype = nic_read_be16(frame + 16);
        offset += 4;
    }
    if (ethertype_out != NULL) {
        *ethertype_out = ethertype;
    }
    if (ethertype != NIC_ETHER_TYPE_IPV4 && ethertype != NIC_ETHER_TYPE_IPV6) {
        return false;
    }
    memset(layers, 0, sizeof(*layers));
    layers->ip_offset = offset;
    layers->ip_version = (uint8_t)(frame[offset] >> 4);
    bool ok = false;
    if (ethertype == NIC_ETHER_TYPE_IPV4 && layers->ip_version == 4) {
        if (offset + NIC_IPV4_MIN_HEADER_SIZE > frame_length) {
            return false;
        }
        size_t header_length = (size_t)(frame[offset] & 0x0FU) * 4U;
        size_t total_length = nic_read_be16(frame + offset + 2);
        if (header_length < NIC_IPV4_MIN_HEADER_SIZE || offset + header_length > frame_length
            || total_length < header_length || offset + total_length > frame_length) {
            return false;
        }
        layers->protocol = frame[offset + 9];
        layers->l4_offset = offset + header_length;
        layers->l4_length = total_length - header_length;
        uint16_t fragment_field = nic_read_be16(frame + offset + 6);
        layers->fragmented = (fragment_field & 0x2000U) != 0 || (fragment_field & 0x1FFFU) != 0;
        ok = true;
    } else if (ethertype == NIC_ETHER_TYPE_IPV6 && layers->ip_version == 6) {
        if (offset + NIC_IPV6_HEADER_SIZE > frame_length) {
            return false;
        }
        size_t payload_length = nic_read_be16(frame + offset + 4);
        if (offset + NIC_IPV6_HEADER_SIZE + payload_length > frame_length) {
            return false;
        }
        layers->protocol = frame[offset + 6];
        layers->l4_offset = offset + NIC_IPV6_HEADER_SIZE;
        layers->l4_length = payload_length;
        ok = true;
    }
    return ok;
}

static uint32_t nic_pseudo_checksum(
    const uint8_t *frame,
    const struct FrameLayerInfo *layers
) {
    uint8_t pseudo[40];
    size_t size = 0;
    if (layers->ip_version == 4) {
        memcpy(pseudo, frame + layers->ip_offset + 12, 8);
        pseudo[8] = 0;
        pseudo[9] = layers->protocol;
        nic_write_be16(pseudo + 10, (uint16_t)layers->l4_length);
        size = 12;
    } else {
        memcpy(pseudo, frame + layers->ip_offset + 8, 32);
        nic_write_be32(pseudo + 32, (uint32_t)layers->l4_length);
        pseudo[36] = 0;
        pseudo[37] = 0;
        pseudo[38] = 0;
        pseudo[39] = layers->protocol;
        size = 40;
    }
    return nic_checksum_add(0, pseudo, size);
}

bool nic_frame_insert_checksum(
    uint8_t *frame,
    size_t frame_length,
    enum NicChecksumType type,
    uint32_t ip_offset,
    uint32_t checksum_offset
) {
    if (type == NIC_CHECKSUM_NONE) {
        return true;
    }
    if (frame == NULL || checksum_offset > frame_length || frame_length - checksum_offset < 2) {
        return false;
    }
    if (type == NIC_CHECKSUM_IP) {
        if (ip_offset > frame_length || frame_length - ip_offset < NIC_IPV4_MIN_HEADER_SIZE) {
            return false;
        }
        if ((frame[ip_offset] >> 4) != 4) {
            return false;
        }
        size_t header_length = (size_t)(frame[ip_offset] & 0x0FU) * 4U;
        if (header_length < NIC_IPV4_MIN_HEADER_SIZE || ip_offset + header_length > frame_length) {
            return false;
        }
        if (checksum_offset < ip_offset || checksum_offset + 2 > ip_offset + header_length) {
            return false;
        }
        frame[checksum_offset] = 0;
        frame[checksum_offset + 1] = 0;
        uint16_t checksum = nic_checksum_finish(
            nic_checksum_add(0, frame + ip_offset, header_length)
        );
        nic_write_be16(frame + checksum_offset, checksum);
        return true;
    }
    if (type != NIC_CHECKSUM_TCP && type != NIC_CHECKSUM_UDP) {
        return false;
    }
    struct FrameLayerInfo layers;
    uint16_t ethertype = 0;
    if (!nic_frame_parse_layers(frame, frame_length, &ethertype, &layers) || layers.fragmented) {
        return false;
    }
    uint8_t expected_protocol = type == NIC_CHECKSUM_TCP ? 6 : 17;
    if (layers.protocol != expected_protocol || layers.l4_length < 8) {
        return false;
    }
    if (ip_offset != layers.ip_offset) {
        return false;
    }
    if (checksum_offset < layers.l4_offset
        || checksum_offset + 2 > layers.l4_offset + layers.l4_length) {
        return false;
    }
    if (layers.ip_version == 4) {
        size_t header_length = (size_t)(frame[layers.ip_offset] & 0x0FU) * 4U;
        frame[layers.ip_offset + 10] = 0;
        frame[layers.ip_offset + 11] = 0;
        uint16_t header_checksum = nic_checksum_finish(
            nic_checksum_add(0, frame + layers.ip_offset, header_length)
        );
        nic_write_be16(frame + layers.ip_offset + 10, header_checksum);
    }
    frame[checksum_offset] = 0;
    frame[checksum_offset + 1] = 0;
    uint32_t sum = nic_pseudo_checksum(frame, &layers);
    sum = nic_checksum_add(sum, frame + layers.l4_offset, layers.l4_length);
    uint16_t checksum = nic_checksum_finish(sum);
    if (type == NIC_CHECKSUM_UDP && checksum == 0) {
        checksum = 0xFFFFU;
    }
    nic_write_be16(frame + checksum_offset, checksum);
    return true;
}

enum NicChecksumStatus nic_frame_verify_checksum(const uint8_t *frame, size_t frame_length) {
    struct FrameLayerInfo layers;
    uint16_t ethertype = 0;
    if (!nic_frame_parse_layers(frame, frame_length, &ethertype, &layers)) {
        if (frame == NULL || frame_length < NIC_ETHERNET_HEADER_SIZE) {
            return NIC_CHECKSUM_STATUS_NONE;
        }
        uint16_t raw_type = nic_read_be16(frame + 12);
        if (raw_type != NIC_ETHER_TYPE_IPV4 && raw_type != NIC_ETHER_TYPE_IPV6) {
            return NIC_CHECKSUM_STATUS_NONE;
        }
        return NIC_CHECKSUM_STATUS_BAD;
    }
    bool verified = false;
    if (layers.ip_version == 4) {
        size_t header_length = (size_t)(frame[layers.ip_offset] & 0x0FU) * 4U;
        uint32_t header_sum = nic_checksum_add(0, frame + layers.ip_offset, header_length);
        if (nic_checksum_finish(header_sum) != 0) {
            return NIC_CHECKSUM_STATUS_BAD;
        }
        verified = true;
    }
    if (layers.fragmented || layers.l4_length < 8) {
        return verified ? NIC_CHECKSUM_STATUS_GOOD : NIC_CHECKSUM_STATUS_NONE;
    }
    if (layers.protocol != 6 && layers.protocol != 17) {
        return verified ? NIC_CHECKSUM_STATUS_GOOD : NIC_CHECKSUM_STATUS_NONE;
    }
    if (layers.protocol == 17) {
        uint16_t udp_checksum = nic_read_be16(frame + layers.l4_offset + 6);
        if (udp_checksum == 0) {
            if (layers.ip_version == 6) {
                return NIC_CHECKSUM_STATUS_BAD;
            }
            return verified ? NIC_CHECKSUM_STATUS_GOOD : NIC_CHECKSUM_STATUS_NONE;
        }
    }
    uint32_t sum = nic_pseudo_checksum(frame, &layers);
    sum = nic_checksum_add(sum, frame + layers.l4_offset, layers.l4_length);
    if (nic_checksum_finish(sum) != 0) {
        return NIC_CHECKSUM_STATUS_BAD;
    }
    return NIC_CHECKSUM_STATUS_GOOD;
}
