#ifndef NIC_PROTO_H
#define NIC_PROTO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define NIC_ETHERNET_HEADER_SIZE 14U
#define NIC_ETHER_TYPE_IPV4 0x0800U
#define NIC_ETHER_TYPE_ARP 0x0806U
#define NIC_ETHER_TYPE_VLAN 0x8100U
#define NIC_ETHER_TYPE_IPV6 0x86DDU
#define NIC_IPV4_MIN_HEADER_SIZE 20U
#define NIC_IPV6_HEADER_SIZE 40U

enum NicChecksumType {
    NIC_CHECKSUM_NONE = 0,
    NIC_CHECKSUM_IP = 1,
    NIC_CHECKSUM_TCP = 2,
    NIC_CHECKSUM_UDP = 3,
};

enum NicChecksumStatus {
    NIC_CHECKSUM_STATUS_NONE = 0,
    NIC_CHECKSUM_STATUS_GOOD = 1,
    NIC_CHECKSUM_STATUS_BAD = 2,
};

uint32_t nic_crc32_update(uint32_t crc, const uint8_t *data, size_t length);
uint32_t nic_crc32(const uint8_t *data, size_t length);
uint32_t nic_fcs_compute(const uint8_t *frame, size_t payload_length);
bool nic_fcs_verify(const uint8_t *frame, size_t wire_length);
void nic_fcs_append(uint8_t *frame, size_t payload_length);

uint16_t nic_read_be16(const uint8_t *source);
uint32_t nic_read_be32(const uint8_t *source);
uint64_t nic_read_be64(const uint8_t *source);
uint16_t nic_read_le16(const uint8_t *source);
uint32_t nic_read_le32(const uint8_t *source);
uint64_t nic_read_le64(const uint8_t *source);
void nic_write_be16(uint8_t *destination, uint16_t value);
void nic_write_be32(uint8_t *destination, uint32_t value);
void nic_write_be64(uint8_t *destination, uint64_t value);
void nic_write_le16(uint8_t *destination, uint16_t value);
void nic_write_le32(uint8_t *destination, uint32_t value);
void nic_write_le64(uint8_t *destination, uint64_t value);

uint32_t nic_checksum_add(uint32_t sum, const uint8_t *data, size_t length);
uint16_t nic_checksum_finish(uint32_t sum);
uint16_t nic_ipv4_checksum(const uint8_t *header, size_t length);
uint16_t nic_icmp_checksum(const uint8_t *data, size_t length);

bool nic_frame_insert_checksum(
    uint8_t *frame,
    size_t frame_length,
    enum NicChecksumType type,
    uint32_t ip_offset,
    uint32_t checksum_offset
);
enum NicChecksumStatus nic_frame_verify_checksum(const uint8_t *frame, size_t frame_length);

#endif
