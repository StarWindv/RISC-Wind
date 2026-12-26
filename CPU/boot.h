#ifndef BOOT_H
#define BOOT_H

#include <stdint.h>
#include <stdbool.h>
#include "./cpu.h"

#define BOOT_CONFIG_SIZE 2048U
#define BOOTLOADER_MAX_SIZE 4096U
#define BOOTLOADER_PATH_CAPACITY 1024U
#define KEYBOARD_FIRMWARE_PATH_CAPACITY 512U
#define BOOT_PORT_MAP_CAPACITY 16U
#define BOOT_PORT_MAP_ENTRY_SIZE 16U

#define BOOT_INFO_ADDRESS 0x0000ULL
#define BOOT_INFO_SIZE 64U

#define BOOT_NIC_DEFAULT_MAC 0x020000000001ULL
#define BOOT_NAT_DEFAULT_GUEST_IP 0xC0A84C02U
#define BOOT_NAT_DEFAULT_GATEWAY_IP 0xC0A84C01U
#define BOOT_NAT_DEFAULT_NETMASK 0xFFFFFF00U
#define BOOT_NAT_DEFAULT_DNS_PORT 53U
#define BOOT_VNET_DEFAULT_BIND_IP 0x7F000001U

enum BootConfigOffset {
    BOOT_CONFIG_OFFSET_MEMORY_SIZE = 0x000,
    BOOT_CONFIG_OFFSET_RESET_VECTOR = 0x008,
    BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS = 0x010,
    BOOT_CONFIG_OFFSET_RESERVED = 0x018,
    BOOT_CONFIG_OFFSET_BOOTLOADER_PATH = 0x020,
    BOOT_CONFIG_OFFSET_BOOTLOADER_PATH_END = 0x420,
    BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH = 0x420,
    BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH_END = 0x620,
    BOOT_CONFIG_OFFSET_MMIO_BASE = 0x620,
    BOOT_CONFIG_OFFSET_NIC_BACKEND = 0x630,
    BOOT_CONFIG_OFFSET_NIC_MAC = 0x638,
    BOOT_CONFIG_OFFSET_NAT_GUEST_IP = 0x640,
    BOOT_CONFIG_OFFSET_NAT_GATEWAY_IP = 0x648,
    BOOT_CONFIG_OFFSET_NAT_NETMASK = 0x650,
    BOOT_CONFIG_OFFSET_NAT_DNS_IP = 0x658,
    BOOT_CONFIG_OFFSET_NAT_DNS_PORT = 0x660,
    BOOT_CONFIG_OFFSET_VNET_BIND_IP = 0x668,
    BOOT_CONFIG_OFFSET_VNET_BIND_PORT = 0x670,
    BOOT_CONFIG_OFFSET_VNET_PEER_IP = 0x678,
    BOOT_CONFIG_OFFSET_VNET_PEER_PORT = 0x680,
    BOOT_CONFIG_OFFSET_PORT_MAP_TABLE = 0x6A0,
};

enum BootNicBackend {
    BOOT_NIC_BACKEND_NONE = 0,
    BOOT_NIC_BACKEND_LOOPBACK = 1,
    BOOT_NIC_BACKEND_UDP_VNET = 2,
    BOOT_NIC_BACKEND_NAT = 3,
};

enum BootPortMappingProtocol {
    BOOT_PORT_MAPPING_NONE = 0,
    BOOT_PORT_MAPPING_TCP = 1,
    BOOT_PORT_MAPPING_UDP = 2,
};

struct BootPortMapping {
    uint8_t protocol;
    uint16_t host_port;
    uint16_t guest_port;
    uint32_t guest_ip;
};
typedef struct BootPortMapping BootPortMapping_t;

enum BootInfoOffset {
    BOOT_INFO_OFFSET_MAGIC = 0x00,
    BOOT_INFO_OFFSET_VERSION = 0x08,
    BOOT_INFO_OFFSET_MEMORY_SIZE = 0x10,
    BOOT_INFO_OFFSET_MMIO_BASE = 0x18,
    BOOT_INFO_OFFSET_MMIO_SIZE = 0x20,
};

struct BootConfig {
    uint64_t memory_size;
    uint64_t reset_vector;
    uint64_t bootloader_load_address;
    uint64_t mmio_base;
    uint64_t nic_mac;
    uint32_t nic_backend;
    uint32_t nat_guest_ip;
    uint32_t nat_gateway_ip;
    uint32_t nat_netmask;
    uint32_t nat_dns_ip;
    uint16_t nat_dns_port;
    uint32_t vnet_bind_ip;
    uint16_t vnet_bind_port;
    uint32_t vnet_peer_ip;
    uint16_t vnet_peer_port;
    uint32_t port_mapping_count;
    BootPortMapping_t port_mappings[BOOT_PORT_MAP_CAPACITY];
    char bootloader_path[BOOTLOADER_PATH_CAPACITY];
    char keyboard_firmware_path[KEYBOARD_FIRMWARE_PATH_CAPACITY];
};
typedef struct BootConfig BootConfig_t;

struct BooterLoader {
    bool is_inited;
    const char *config_path;
    BootConfig_t config;
};
typedef struct BooterLoader BooterLoader_t;

bool booter_load_config(const char *config_path, BootConfig_t *config);
bool booter_init(BooterLoader_t *loader, const char *config_path);
CPU_t *booter_boot(BooterLoader_t *loader);
bool boot_info_write(CPU_t *cpu, uint64_t memory_size, uint64_t mmio_base);

#endif
