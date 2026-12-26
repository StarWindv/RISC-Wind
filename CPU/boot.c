#include "./boot.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "../Devices/mmio.h"
#include "../Devices/terminal.h"
#include "../Image/image_file.h"
#include "../Image/image_format.h"

#define BOOTLOADER_IMAGE_FILE_MAX 16384U

static void booter_report(const char *format, ...) {
    char buffer[512];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    Terminal_t terminal = terminal_host_stdout();
    if (length > 0) {
        size_t output_length = (size_t)length < sizeof(buffer) ? (size_t)length : sizeof(buffer) - 1;
        terminal_write_bytes(&terminal, (const uint8_t *)buffer, output_length);
    }
}

static uint16_t read_le16(const uint8_t *source) {
    return (uint16_t)((uint16_t)source[0] | ((uint16_t)source[1] << 8));
}

static uint32_t read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

bool boot_info_write(CPU_t *cpu, uint64_t memory_size, uint64_t mmio_base) {
    if (cpu == NULL) {
        return false;
    }
    uint8_t info[BOOT_INFO_SIZE];
    memset(info, 0, sizeof(info));
    memcpy(info + BOOT_INFO_OFFSET_MAGIC, "WINDBOOT", 8);
    write_le64(info + BOOT_INFO_OFFSET_VERSION, 1ULL);
    write_le64(info + BOOT_INFO_OFFSET_MEMORY_SIZE, memory_size);
    write_le64(info + BOOT_INFO_OFFSET_MMIO_BASE, mmio_base);
    write_le64(info + BOOT_INFO_OFFSET_MMIO_SIZE, MMIO_REGION_SIZE);
    return cpu_memory_write(cpu, BOOT_INFO_ADDRESS, info, sizeof(info));
}

static bool read_file_limited(
    const char *path,
    uint8_t *destination,
    uint64_t maximum_size,
    uint64_t *actual_size
) {
    enum ImageFileResult result = image_file_read(path, destination, maximum_size, actual_size);
    switch (result) {
        case IMAGE_FILE_OK:
            return true;
        case IMAGE_FILE_INVALID_PATH:
            booter_report("[Booter] Invalid UTF-8 file path\n");
            return false;
        case IMAGE_FILE_OPEN_FAILED:
            booter_report("[Booter] Cannot open file: %s\n", path);
            return false;
        case IMAGE_FILE_SEEK_FAILED:
            booter_report("[Booter] Cannot seek file: %s\n", path);
            return false;
        case IMAGE_FILE_TOO_LARGE:
            booter_report("[Booter] File is too large: %s\n", path);
            return false;
        case IMAGE_FILE_READ_FAILED:
            booter_report("[Booter] Cannot read file: %s\n", path);
            return false;
        default:
            return false;
    }
}

bool booter_load_config(const char *config_path, BootConfig_t *config) {
    if (config_path == NULL || config == NULL) {
        return false;
    }

    uint8_t bytes[BOOT_CONFIG_SIZE];
    uint64_t actual_size = 0;
    if (!read_file_limited(config_path, bytes, BOOT_CONFIG_SIZE, &actual_size) || actual_size != BOOT_CONFIG_SIZE) {
        if (actual_size != 0 && actual_size != BOOT_CONFIG_SIZE) {
            booter_report("[Booter] Invalid config file size\n");
        }
        return false;
    }

    uint64_t memory_size = read_le64(bytes + BOOT_CONFIG_OFFSET_MEMORY_SIZE);
    uint64_t reset_vector = read_le64(bytes + BOOT_CONFIG_OFFSET_RESET_VECTOR);
    uint64_t bootloader_load_address = read_le64(bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS);
    uint64_t mmio_base = read_le64(bytes + BOOT_CONFIG_OFFSET_MMIO_BASE);

    if (memory_size < BOOT_INFO_SIZE) {
        booter_report("[Booter] Invalid memory size\n");
        return false;
    }
    if ((reset_vector % 8) != 0 || reset_vector > memory_size - 8) {
        booter_report("[Booter] Invalid reset vector\n");
        return false;
    }
    if ((bootloader_load_address % 8) != 0 || bootloader_load_address > memory_size) {
        booter_report("[Booter] Invalid BootLoader load address\n");
        return false;
    }
    if (mmio_base == 0) {
        mmio_base = MMIO_BASE;
    }
    if ((mmio_base % MMIO_DEVICE_WINDOW) != 0
        || mmio_base > UINT64_MAX - (MMIO_REGION_SIZE - 1ULL)) {
        booter_report("[Booter] Invalid MMIO base\n");
        return false;
    }

    const uint8_t *path_bytes = bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_PATH;
    if (memchr(path_bytes, 0, BOOTLOADER_PATH_CAPACITY) == NULL || path_bytes[0] == 0) {
        booter_report("[Booter] Invalid BootLoader path\n");
        return false;
    }
    const uint8_t *keyboard_path_bytes = bytes + BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH;
    if (memchr(keyboard_path_bytes, 0, KEYBOARD_FIRMWARE_PATH_CAPACITY) == NULL) {
        booter_report("[Booter] Invalid keyboard firmware path\n");
        return false;
    }

    uint64_t nic_backend = read_le64(bytes + BOOT_CONFIG_OFFSET_NIC_BACKEND);
    if (nic_backend > BOOT_NIC_BACKEND_NAT) {
        booter_report("[Booter] Invalid NIC backend\n");
        return false;
    }
    uint64_t nic_mac = read_le64(bytes + BOOT_CONFIG_OFFSET_NIC_MAC);
    if (nic_mac > 0xFFFFFFFFFFFFULL) {
        booter_report("[Booter] Invalid NIC MAC address\n");
        return false;
    }
    if (nic_mac == 0) {
        nic_mac = BOOT_NIC_DEFAULT_MAC;
    } else if ((((nic_mac >> 40) & 0xFFULL) & 1ULL) != 0) {
        booter_report("[Booter] NIC MAC address must be unicast\n");
        return false;
    }

    uint64_t nat_guest_ip = read_le64(bytes + BOOT_CONFIG_OFFSET_NAT_GUEST_IP);
    uint64_t nat_gateway_ip = read_le64(bytes + BOOT_CONFIG_OFFSET_NAT_GATEWAY_IP);
    uint64_t nat_netmask = read_le64(bytes + BOOT_CONFIG_OFFSET_NAT_NETMASK);
    uint64_t nat_dns_ip = read_le64(bytes + BOOT_CONFIG_OFFSET_NAT_DNS_IP);
    uint64_t nat_dns_port = read_le64(bytes + BOOT_CONFIG_OFFSET_NAT_DNS_PORT);
    uint64_t vnet_bind_ip = read_le64(bytes + BOOT_CONFIG_OFFSET_VNET_BIND_IP);
    uint64_t vnet_bind_port = read_le64(bytes + BOOT_CONFIG_OFFSET_VNET_BIND_PORT);
    uint64_t vnet_peer_ip = read_le64(bytes + BOOT_CONFIG_OFFSET_VNET_PEER_IP);
    uint64_t vnet_peer_port = read_le64(bytes + BOOT_CONFIG_OFFSET_VNET_PEER_PORT);
    if (nat_guest_ip > 0xFFFFFFFFULL || nat_gateway_ip > 0xFFFFFFFFULL
        || nat_netmask > 0xFFFFFFFFULL || nat_dns_ip > 0xFFFFFFFFULL
        || vnet_bind_ip > 0xFFFFFFFFULL || vnet_peer_ip > 0xFFFFFFFFULL
        || nat_dns_port > 0xFFFFULL || vnet_bind_port > 0xFFFFULL || vnet_peer_port > 0xFFFFULL) {
        booter_report("[Booter] Invalid NIC parameter\n");
        return false;
    }

    memset(config, 0, sizeof(BootConfig_t));
    config->memory_size = memory_size;
    config->reset_vector = reset_vector;
    config->bootloader_load_address = bootloader_load_address;
    config->mmio_base = mmio_base;
    config->nic_mac = nic_mac;
    config->nic_backend = (uint32_t)nic_backend;
    config->nat_guest_ip = nat_guest_ip == 0 ? BOOT_NAT_DEFAULT_GUEST_IP : (uint32_t)nat_guest_ip;
    config->nat_gateway_ip = nat_gateway_ip == 0 ? BOOT_NAT_DEFAULT_GATEWAY_IP : (uint32_t)nat_gateway_ip;
    config->nat_netmask = nat_netmask == 0 ? BOOT_NAT_DEFAULT_NETMASK : (uint32_t)nat_netmask;
    config->nat_dns_ip = (uint32_t)nat_dns_ip;
    config->nat_dns_port = nat_dns_port == 0 ? BOOT_NAT_DEFAULT_DNS_PORT : (uint16_t)nat_dns_port;
    config->vnet_bind_ip = vnet_bind_ip == 0 ? BOOT_VNET_DEFAULT_BIND_IP : (uint32_t)vnet_bind_ip;
    config->vnet_bind_port = (uint16_t)vnet_bind_port;
    config->vnet_peer_ip = (uint32_t)vnet_peer_ip;
    config->vnet_peer_port = (uint16_t)vnet_peer_port;
    for (uint32_t index = 0; index < BOOT_PORT_MAP_CAPACITY; index++) {
        const uint8_t *entry = bytes + BOOT_CONFIG_OFFSET_PORT_MAP_TABLE + index * BOOT_PORT_MAP_ENTRY_SIZE;
        uint8_t protocol = entry[0];
        if (protocol == BOOT_PORT_MAPPING_NONE) {
            continue;
        }
        if (protocol != BOOT_PORT_MAPPING_TCP && protocol != BOOT_PORT_MAPPING_UDP) {
            booter_report("[Booter] Invalid NIC port mapping protocol\n");
            return false;
        }
        uint16_t host_port = read_le16(entry + 2);
        uint16_t guest_port = read_le16(entry + 4);
        uint32_t guest_ip = read_le32(entry + 8);
        if (host_port == 0 || guest_port == 0) {
            booter_report("[Booter] Invalid NIC port mapping port\n");
            return false;
        }
        if (guest_ip == 0) {
            guest_ip = config->nat_guest_ip;
        }
        for (uint32_t previous = 0; previous < config->port_mapping_count; previous++) {
            const BootPortMapping_t *existing = &config->port_mappings[previous];
            if (existing->protocol == protocol && existing->host_port == host_port) {
                booter_report("[Booter] Duplicate NIC port mapping\n");
                return false;
            }
        }
        BootPortMapping_t *mapping = &config->port_mappings[config->port_mapping_count++];
        mapping->protocol = protocol;
        mapping->host_port = host_port;
        mapping->guest_port = guest_port;
        mapping->guest_ip = guest_ip;
    }
    memcpy(config->bootloader_path, path_bytes, BOOTLOADER_PATH_CAPACITY);
    memcpy(config->keyboard_firmware_path, keyboard_path_bytes, KEYBOARD_FIRMWARE_PATH_CAPACITY);
    return true;
}

bool booter_init(BooterLoader_t *loader, const char *config_path) {
    if (loader == NULL || config_path == NULL) {
        return false;
    }
    memset(loader, 0, sizeof(BooterLoader_t));
    if (!booter_load_config(config_path, &loader->config)) {
        return false;
    }
    loader->config_path = config_path;
    loader->is_inited = true;
    return true;
}

CPU_t *booter_boot(BooterLoader_t *loader) {
    if (loader == NULL || !loader->is_inited) {
        return NULL;
    }
    const BootConfig_t *config = &loader->config;

    uint8_t *image = malloc(BOOTLOADER_IMAGE_FILE_MAX);
    if (image == NULL) {
        booter_report("[Booter] Cannot allocate image buffer\n");
        return NULL;
    }
    uint64_t image_size = 0;
    if (!read_file_limited(config->bootloader_path, image, BOOTLOADER_IMAGE_FILE_MAX, &image_size)) {
        free(image);
        return NULL;
    }
    if (image_size < IMAGE_HEADER_SIZE) {
        free(image);
        booter_report("[Booter] BootLoader image is too small\n");
        return NULL;
    }
    if (memcmp(image + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8) != 0
        || read_le32(image + IMAGE_HEADER_OFFSET_VERSION) != IMAGE_VERSION) {
        free(image);
        booter_report("[Booter] Invalid BootLoader image header\n");
        return NULL;
    }
    uint32_t segment_count = read_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT);
    uint64_t table_size = IMAGE_HEADER_SIZE + (uint64_t)segment_count * IMAGE_SEGMENT_ENTRY_SIZE;
    if (segment_count == 0 || segment_count > 64 || table_size > image_size) {
        free(image);
        booter_report("[Booter] Invalid BootLoader segment table\n");
        return NULL;
    }

    uint64_t total_length = 0;
    bool has_load_base_segment = false;
    bool reset_vector_covered = false;
    for (uint32_t index = 0; index < segment_count; index++) {
        const uint8_t *entry = image + IMAGE_HEADER_SIZE + (size_t)index * IMAGE_SEGMENT_ENTRY_SIZE;
        uint64_t start_address = read_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
        uint64_t length = read_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH);
        uint64_t file_offset = read_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
        uint32_t flags = read_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS);
        bool is_bss = (flags & IMAGE_FLAG_BSS) != 0;
        bool occupies_file = (flags & IMAGE_FLAG_OCCUPIES_FILE) != 0;
        if (is_bss && occupies_file) {
            free(image);
            booter_report("[Booter] Segment has conflicting BSS/file flags\n");
            return NULL;
        }
        if (start_address > config->memory_size || length > config->memory_size - start_address) {
            free(image);
            booter_report("[Booter] Segment does not fit in configured memory\n");
            return NULL;
        }
        if (length > 0
            && start_address < BOOT_INFO_ADDRESS + BOOT_INFO_SIZE
            && start_address + length > BOOT_INFO_ADDRESS) {
            free(image);
            booter_report("[Booter] BootLoader segment overlaps boot information block\n");
            return NULL;
        }
        if (occupies_file && (file_offset > image_size || length > image_size - file_offset)) {
            free(image);
            booter_report("[Booter] Segment payload exceeds image file\n");
            return NULL;
        }
        if (length > BOOTLOADER_MAX_SIZE || total_length > BOOTLOADER_MAX_SIZE - length) {
            free(image);
            booter_report("[Booter] BootLoader image exceeds 4 KiB limit\n");
            return NULL;
        }
        total_length += length;
        if (start_address == config->bootloader_load_address && length > 0) {
            has_load_base_segment = true;
        }
        if (start_address <= config->reset_vector && config->reset_vector < start_address + length) {
            reset_vector_covered = true;
        }
    }
    if (!has_load_base_segment) {
        free(image);
        booter_report("[Booter] No BootLoader segment starts at configured load address\n");
        return NULL;
    }
    if (!reset_vector_covered) {
        free(image);
        booter_report("[Booter] Reset vector is not covered by any segment\n");
        return NULL;
    }

    CPU_t *cpu = calloc(1, sizeof(CPU_t));
    if (cpu == NULL) {
        free(image);
        booter_report("[Booter] Cannot allocate CPU memory\n");
        return NULL;
    }
    if (!cpu_init_with_memory(cpu, config->memory_size, config->reset_vector)) {
        free(cpu);
        free(image);
        booter_report("[Booter] Cannot allocate configured guest memory\n");
        return NULL;
    }
    if (!boot_info_write(cpu, config->memory_size, config->mmio_base)) {
        cpu_destroy(cpu);
        free(cpu);
        free(image);
        booter_report("[Booter] Cannot write boot information block\n");
        return NULL;
    }

    bool success = true;
    for (uint32_t index = 0; index < segment_count && success; index++) {
        const uint8_t *entry = image + IMAGE_HEADER_SIZE + (size_t)index * IMAGE_SEGMENT_ENTRY_SIZE;
        uint64_t start_address = read_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
        uint64_t length = read_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH);
        uint64_t file_offset = read_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
        uint32_t flags = read_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS);
        bool occupies_file = (flags & IMAGE_FLAG_OCCUPIES_FILE) != 0;
        if (length == 0) {
            continue;
        }
        if (occupies_file) {
            success = cpu_memory_write(cpu, start_address, image + file_offset, length);
        } else if ((flags & IMAGE_FLAG_BSS) != 0) {
            uint8_t zeros[64];
            memset(zeros, 0, sizeof(zeros));
            uint64_t remaining = length;
            uint64_t address = start_address;
            while (remaining > 0 && success) {
                uint64_t chunk = remaining > sizeof(zeros) ? sizeof(zeros) : remaining;
                success = cpu_memory_write(cpu, address, zeros, chunk);
                address += chunk;
                remaining -= chunk;
            }
        } else {
            success = false;
        }
        if (success) {
            uint32_t permissions = flags & (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_EXECUTE);
            if ((flags & IMAGE_FLAG_USER) != 0) {
                permissions |= MMU_PERM_USER;
            }
            success = mmu_add_region(&cpu->mmu, start_address, length, permissions);
        }
    }
    free(image);
    if (!success) {
        cpu_destroy(cpu);
        free(cpu);
        booter_report("[Booter] Cannot load BootLoader segments\n");
        return NULL;
    }
    return cpu;
}
