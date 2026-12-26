#include "./boot.h"
#include "../Devices/mmio.h"
#include "../Image/image_format.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEST_CONFIG_PATH ".temp/boot_test_config.bin"
#define TEST_BAD_CONFIG_PATH ".temp/boot_test_bad_config.bin"
#define TEST_KEYBOARD_CONFIG_PATH ".temp/boot_test_keyboard_config.bin"
#define TEST_BAD_KEYBOARD_CONFIG_PATH ".temp/boot_test_bad_keyboard_config.bin"
#define TEST_MMIO_CONFIG_PATH ".temp/boot_test_mmio_config.bin"
#define TEST_BAD_MMIO_CONFIG_PATH ".temp/boot_test_bad_mmio_config.bin"
#define TEST_NIC_CONFIG_PATH ".temp/boot_test_nic_config.bin"
#define TEST_BAD_NIC_CONFIG_PATH ".temp/boot_test_bad_nic_config.bin"
#define TEST_LARGE_CONFIG_PATH ".temp/boot_test_large_config.bin"
#define TEST_BOOTLOADER_PATH ".temp/boot_test_bootloader.bin"
#define TEST_CUSTOM_MMIO_BASE 0x200000000ULL
#define TEST_LARGE_MEMORY_SIZE 0x1000000000ULL
#define TEST_MEMORY_SIZE 0x4000ULL
#define TEST_RESET_VECTOR 0x200ULL
#define TEST_BOOTLOADER_LOAD_ADDRESS 0x200ULL
#define TEST_DATA_ADDRESS 0x300ULL
#define TEST_BSS_ADDRESS 0x400ULL
#define TEST_CODE_SIZE 32U
#define TEST_DATA_SIZE 8U
#define TEST_BSS_SIZE 16U
#define TEST_IMAGE_SIZE (IMAGE_HEADER_SIZE + 3U * IMAGE_SEGMENT_ENTRY_SIZE + TEST_CODE_SIZE + TEST_DATA_SIZE)

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static void write_le16(uint8_t *destination, uint16_t value) {
    destination[0] = (uint8_t)(value);
    destination[1] = (uint8_t)(value >> 8);
}

static void write_le32(uint8_t *destination, uint32_t value) {
    destination[0] = (uint8_t)(value);
    destination[1] = (uint8_t)(value >> 8);
    destination[2] = (uint8_t)(value >> 16);
    destination[3] = (uint8_t)(value >> 24);
}

static void write_le64(uint8_t *destination, uint64_t value) {
    for (unsigned int index = 0; index < 8; index++) {
        destination[index] = (uint8_t)(value >> (index * 8));
    }
}

static bool write_file(const char *path, const uint8_t *data, size_t size) {
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        return false;
    }
    bool ok = fwrite(data, 1, size, file) == size;
    if (fclose(file) != 0) {
        ok = false;
    }
    return ok;
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static bool build_config(
    const char *path,
    uint64_t memory_size,
    uint64_t reset_vector,
    uint64_t bootloader_load_address,
    const char *bootloader_path,
    const char *keyboard_firmware_path,
    uint64_t mmio_base
) {
    uint8_t bytes[BOOT_CONFIG_SIZE];
    memset(bytes, 0, sizeof(bytes));
    write_le64(bytes + BOOT_CONFIG_OFFSET_MEMORY_SIZE, memory_size);
    write_le64(bytes + BOOT_CONFIG_OFFSET_RESET_VECTOR, reset_vector);
    write_le64(bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS, bootloader_load_address);
    size_t path_length = strlen(bootloader_path);
    if (path_length >= BOOTLOADER_PATH_CAPACITY) {
        return false;
    }
    memcpy(bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_PATH, bootloader_path, path_length);
    if (keyboard_firmware_path != NULL) {
        size_t keyboard_length = strlen(keyboard_firmware_path);
        if (keyboard_length >= KEYBOARD_FIRMWARE_PATH_CAPACITY) {
            return false;
        }
        memcpy(bytes + BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH, keyboard_firmware_path, keyboard_length);
    }
    write_le64(bytes + BOOT_CONFIG_OFFSET_MMIO_BASE, mmio_base);
    return write_file(path, bytes, sizeof(bytes));
}

int main(void) {
    remove(TEST_CONFIG_PATH);
    remove(TEST_BAD_CONFIG_PATH);
    remove(TEST_KEYBOARD_CONFIG_PATH);
    remove(TEST_BAD_KEYBOARD_CONFIG_PATH);
    remove(TEST_MMIO_CONFIG_PATH);
    remove(TEST_BAD_MMIO_CONFIG_PATH);
    remove(TEST_NIC_CONFIG_PATH);
    remove(TEST_BAD_NIC_CONFIG_PATH);
    remove(TEST_LARGE_CONFIG_PATH);
    remove(TEST_BOOTLOADER_PATH);

    uint8_t code[TEST_CODE_SIZE];
    for (unsigned int index = 0; index < TEST_CODE_SIZE; index++) {
        code[index] = (uint8_t)(0xA0U + index);
    }
    uint8_t data[TEST_DATA_SIZE];
    for (unsigned int index = 0; index < TEST_DATA_SIZE; index++) {
        data[index] = (uint8_t)(0x50U + index);
    }

    uint8_t image[TEST_IMAGE_SIZE];
    memset(image, 0, sizeof(image));
    memcpy(image + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8);
    write_le32(image + IMAGE_HEADER_OFFSET_VERSION, IMAGE_VERSION);
    write_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT, 3);
    write_le64(image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS, TEST_RESET_VECTOR);

    uint64_t code_file_offset = IMAGE_HEADER_SIZE + 3U * IMAGE_SEGMENT_ENTRY_SIZE;
    uint64_t data_file_offset = code_file_offset + TEST_CODE_SIZE;
    uint8_t *entry = image + IMAGE_HEADER_SIZE;
    write_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS, TEST_BOOTLOADER_LOAD_ADDRESS);
    write_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH, TEST_CODE_SIZE);
    write_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET, code_file_offset);
    write_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS, IMAGE_FLAG_READ | IMAGE_FLAG_EXECUTE | IMAGE_FLAG_OCCUPIES_FILE);

    entry += IMAGE_SEGMENT_ENTRY_SIZE;
    write_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS, TEST_DATA_ADDRESS);
    write_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH, TEST_DATA_SIZE);
    write_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET, data_file_offset);
    write_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS, IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_OCCUPIES_FILE);

    entry += IMAGE_SEGMENT_ENTRY_SIZE;
    write_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS, TEST_BSS_ADDRESS);
    write_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH, TEST_BSS_SIZE);
    write_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET, 0);
    write_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS, IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_BSS);

    memcpy(image + code_file_offset, code, sizeof(code));
    memcpy(image + data_file_offset, data, sizeof(data));

    test_check(write_file(TEST_BOOTLOADER_PATH, image, sizeof(image)), "write BootLoader image container");
    test_check(
        build_config(
            TEST_CONFIG_PATH,
            TEST_MEMORY_SIZE,
            TEST_RESET_VECTOR,
            TEST_BOOTLOADER_LOAD_ADDRESS,
            TEST_BOOTLOADER_PATH,
            NULL,
            0
        ),
        "write config binary"
    );

    BooterLoader_t loader;
    memset(&loader, 0, sizeof(loader));
    test_check(booter_init(&loader, TEST_CONFIG_PATH), "load config through BooterLoader");
    test_check(
        loader.is_inited
            && loader.config.memory_size == TEST_MEMORY_SIZE
            && loader.config.reset_vector == TEST_RESET_VECTOR
            && loader.config.bootloader_load_address == TEST_BOOTLOADER_LOAD_ADDRESS
            && strcmp(loader.config.bootloader_path, TEST_BOOTLOADER_PATH) == 0
            && loader.config.keyboard_firmware_path[0] == '\0'
            && loader.config.mmio_base == MMIO_BASE,
        "parsed config fields match and old config defaults mmio_base to legacy value"
    );
    test_check(
        build_config(
            TEST_KEYBOARD_CONFIG_PATH,
            TEST_MEMORY_SIZE,
            TEST_RESET_VECTOR,
            TEST_BOOTLOADER_LOAD_ADDRESS,
            TEST_BOOTLOADER_PATH,
            "firmware/keyboard.img",
            0
        ),
        "write config with keyboard firmware path"
    );
    BootConfig_t keyboard_config;
    test_check(
        booter_load_config(TEST_KEYBOARD_CONFIG_PATH, &keyboard_config)
            && strcmp(keyboard_config.keyboard_firmware_path, "firmware/keyboard.img") == 0,
        "keyboard firmware path parsed from config"
    );

    uint8_t invalid_keyboard_bytes[BOOT_CONFIG_SIZE];
    memset(invalid_keyboard_bytes, 0, sizeof(invalid_keyboard_bytes));
    write_le64(invalid_keyboard_bytes + BOOT_CONFIG_OFFSET_MEMORY_SIZE, TEST_MEMORY_SIZE);
    write_le64(invalid_keyboard_bytes + BOOT_CONFIG_OFFSET_RESET_VECTOR, TEST_RESET_VECTOR);
    write_le64(invalid_keyboard_bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS, TEST_BOOTLOADER_LOAD_ADDRESS);
    memcpy(invalid_keyboard_bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_PATH, TEST_BOOTLOADER_PATH, strlen(TEST_BOOTLOADER_PATH));
    memset(
        invalid_keyboard_bytes + BOOT_CONFIG_OFFSET_KEYBOARD_FIRMWARE_PATH,
        'A',
        KEYBOARD_FIRMWARE_PATH_CAPACITY
    );
    test_check(
        write_file(TEST_BAD_KEYBOARD_CONFIG_PATH, invalid_keyboard_bytes, sizeof(invalid_keyboard_bytes)),
        "write config with unterminated keyboard firmware path"
    );
    BootConfig_t rejected_keyboard_config;
    test_check(
        !booter_load_config(TEST_BAD_KEYBOARD_CONFIG_PATH, &rejected_keyboard_config),
        "reject unterminated keyboard firmware path"
    );

    uint8_t nic_bytes[BOOT_CONFIG_SIZE];
    memset(nic_bytes, 0, sizeof(nic_bytes));
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_MEMORY_SIZE, TEST_MEMORY_SIZE);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_RESET_VECTOR, TEST_RESET_VECTOR);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_LOAD_ADDRESS, TEST_BOOTLOADER_LOAD_ADDRESS);
    memcpy(nic_bytes + BOOT_CONFIG_OFFSET_BOOTLOADER_PATH, TEST_BOOTLOADER_PATH, strlen(TEST_BOOTLOADER_PATH));
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NIC_BACKEND, BOOT_NIC_BACKEND_NAT);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NIC_MAC, 0x020000000005ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NAT_GUEST_IP, 0xC0A84C0AULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NAT_GATEWAY_IP, 0xC0A84C09ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NAT_NETMASK, 0xFFFFFC00ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NAT_DNS_IP, 0x7F000001ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NAT_DNS_PORT, 5353ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_VNET_BIND_IP, 0x7F000001ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_VNET_BIND_PORT, 40000ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_VNET_PEER_IP, 0x7F000002ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_VNET_PEER_PORT, 40001ULL);
    uint8_t *port_entry = nic_bytes + BOOT_CONFIG_OFFSET_PORT_MAP_TABLE;
    port_entry[0] = BOOT_PORT_MAPPING_TCP;
    write_le16(port_entry + 2, 8080);
    write_le16(port_entry + 4, 80);
    write_le32(port_entry + 8, 0xC0A84C0AULL);
    port_entry[16] = BOOT_PORT_MAPPING_UDP;
    write_le16(port_entry + 18, 5353);
    write_le16(port_entry + 20, 53);
    test_check(
        write_file(TEST_NIC_CONFIG_PATH, nic_bytes, sizeof(nic_bytes)),
        "write config with NIC fields"
    );
    BootConfig_t nic_config;
    test_check(
        booter_load_config(TEST_NIC_CONFIG_PATH, &nic_config)
            && nic_config.nic_backend == BOOT_NIC_BACKEND_NAT
            && nic_config.nic_mac == 0x020000000005ULL
            && nic_config.nat_guest_ip == 0xC0A84C0A
            && nic_config.nat_gateway_ip == 0xC0A84C09
            && nic_config.nat_netmask == 0xFFFFFC00U
            && nic_config.nat_dns_ip == 0x7F000001
            && nic_config.nat_dns_port == 5353
            && nic_config.vnet_bind_ip == 0x7F000001
            && nic_config.vnet_bind_port == 40000
            && nic_config.vnet_peer_ip == 0x7F000002
            && nic_config.vnet_peer_port == 40001
            && nic_config.port_mapping_count == 2
            && nic_config.port_mappings[0].protocol == BOOT_PORT_MAPPING_TCP
            && nic_config.port_mappings[0].host_port == 8080
            && nic_config.port_mappings[0].guest_port == 80
            && nic_config.port_mappings[0].guest_ip == 0xC0A84C0A
            && nic_config.port_mappings[1].protocol == BOOT_PORT_MAPPING_UDP
            && nic_config.port_mappings[1].host_port == 5353
            && nic_config.port_mappings[1].guest_port == 53
            && nic_config.port_mappings[1].guest_ip == 0xC0A84C0A,
        "NIC configuration fields and port mappings are parsed"
    );
    BootConfig_t default_nic_config;
    test_check(
        booter_load_config(TEST_CONFIG_PATH, &default_nic_config)
            && default_nic_config.nic_backend == BOOT_NIC_BACKEND_NONE
            && default_nic_config.nic_mac == BOOT_NIC_DEFAULT_MAC
            && default_nic_config.nat_guest_ip == BOOT_NAT_DEFAULT_GUEST_IP
            && default_nic_config.nat_gateway_ip == BOOT_NAT_DEFAULT_GATEWAY_IP
            && default_nic_config.nat_netmask == BOOT_NAT_DEFAULT_NETMASK
            && default_nic_config.nat_dns_port == BOOT_NAT_DEFAULT_DNS_PORT
            && default_nic_config.port_mapping_count == 0,
        "old configs default NIC fields"
    );
    memcpy(port_entry + 32, port_entry, 16);
    test_check(
        write_file(TEST_BAD_NIC_CONFIG_PATH, nic_bytes, sizeof(nic_bytes))
            && !booter_load_config(TEST_BAD_NIC_CONFIG_PATH, &nic_config),
        "reject duplicate NIC port mappings"
    );
    memset(port_entry + 32, 0, 16);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NIC_MAC, 0x010000000001ULL);
    test_check(
        write_file(TEST_BAD_NIC_CONFIG_PATH, nic_bytes, sizeof(nic_bytes))
            && !booter_load_config(TEST_BAD_NIC_CONFIG_PATH, &nic_config),
        "reject multicast NIC MAC address"
    );
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NIC_MAC, 0x020000000001ULL);
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NIC_BACKEND, 4);
    test_check(
        write_file(TEST_BAD_NIC_CONFIG_PATH, nic_bytes, sizeof(nic_bytes))
            && !booter_load_config(TEST_BAD_NIC_CONFIG_PATH, &nic_config),
        "reject unknown NIC backend"
    );
    write_le64(nic_bytes + BOOT_CONFIG_OFFSET_NIC_BACKEND, BOOT_NIC_BACKEND_NAT);
    port_entry[0] = 3;
    test_check(
        write_file(TEST_BAD_NIC_CONFIG_PATH, nic_bytes, sizeof(nic_bytes))
            && !booter_load_config(TEST_BAD_NIC_CONFIG_PATH, &nic_config),
        "reject invalid NIC port mapping protocol"
    );

    CPU_t *cpu = booter_boot(&loader);
    test_check(cpu != NULL, "booter boots CPU");
    if (cpu != NULL) {
        test_check(cpu->mmu.size == TEST_MEMORY_SIZE, "CPU memory size comes from config");
        test_check(cpu->reg_s[NIP] == TEST_RESET_VECTOR, "reset vector set in NIP");
        test_check(
            mmu_check_access(&cpu->mmu, TEST_BOOTLOADER_LOAD_ADDRESS, TEST_CODE_SIZE, MMU_PERM_READ | MMU_PERM_EXECUTE)
                && !mmu_check_access(&cpu->mmu, TEST_BOOTLOADER_LOAD_ADDRESS, 8, MMU_PERM_WRITE),
            "code segment RX permissions enforced"
        );
        test_check(
            mmu_check_access(&cpu->mmu, TEST_DATA_ADDRESS, TEST_DATA_SIZE, MMU_PERM_READ | MMU_PERM_WRITE)
                && !mmu_check_access(&cpu->mmu, TEST_DATA_ADDRESS, 8, MMU_PERM_EXECUTE),
            "data segment RW permissions enforced"
        );

        uint8_t readback_code[TEST_CODE_SIZE];
        bool code_ok = cpu_memory_read(cpu, TEST_BOOTLOADER_LOAD_ADDRESS, readback_code, sizeof(readback_code));
        test_check(code_ok && memcmp(readback_code, code, sizeof(code)) == 0, "BootLoader code segment loaded");

        uint8_t readback_data[TEST_DATA_SIZE];
        bool data_ok = cpu_memory_read(cpu, TEST_DATA_ADDRESS, readback_data, sizeof(readback_data));
        test_check(data_ok && memcmp(readback_data, data, sizeof(data)) == 0, "BootLoader data segment loaded");

        uint8_t readback_bss[TEST_BSS_SIZE];
        bool bss_ok = cpu_memory_read(cpu, TEST_BSS_ADDRESS, readback_bss, sizeof(readback_bss));
        bool bss_zero = bss_ok;
        for (unsigned int index = 0; index < sizeof(readback_bss); index++) {
            if (readback_bss[index] != 0) {
                bss_zero = false;
            }
        }
        test_check(bss_zero, "BootLoader BSS segment is zero initialized");

        uint8_t readback_info[BOOT_INFO_SIZE];
        bool info_ok = cpu_memory_read(cpu, BOOT_INFO_ADDRESS, readback_info, sizeof(readback_info));
        test_check(
            info_ok
                && memcmp(readback_info + BOOT_INFO_OFFSET_MAGIC, "WINDBOOT", 8) == 0
                && read_le64(readback_info + BOOT_INFO_OFFSET_MEMORY_SIZE) == TEST_MEMORY_SIZE
                && read_le64(readback_info + BOOT_INFO_OFFSET_MMIO_BASE) == MMIO_BASE
                && read_le64(readback_info + BOOT_INFO_OFFSET_MMIO_SIZE) == MMIO_REGION_SIZE,
            "booter writes boot information block with default mmio_base"
        );

        uint8_t byte = 0;
        test_check(cpu_memory_read(cpu, TEST_MEMORY_SIZE, &byte, 1) == false, "memory beyond configured size rejected");
        cpu_destroy(cpu);
        free(cpu);
    }

    test_check(
        build_config(
            TEST_MMIO_CONFIG_PATH,
            TEST_LARGE_MEMORY_SIZE,
            TEST_RESET_VECTOR,
            TEST_BOOTLOADER_LOAD_ADDRESS,
            TEST_BOOTLOADER_PATH,
            NULL,
            TEST_CUSTOM_MMIO_BASE
        ),
        "write config with 64-bit mmio_base and 64 GiB memory"
    );
    BooterLoader_t custom_loader;
    memset(&custom_loader, 0, sizeof(custom_loader));
    test_check(
        booter_init(&custom_loader, TEST_MMIO_CONFIG_PATH)
            && custom_loader.config.mmio_base == TEST_CUSTOM_MMIO_BASE
            && custom_loader.config.memory_size == TEST_LARGE_MEMORY_SIZE,
        "custom 64-bit mmio_base and large memory parsed from config"
    );
    CPU_t *large_cpu = booter_boot(&custom_loader);
    test_check(large_cpu != NULL, "booter boots 64 GiB sparse machine with custom mmio_base");
    if (large_cpu != NULL) {
        uint8_t readback_info[BOOT_INFO_SIZE];
        bool info_ok = cpu_memory_read(large_cpu, BOOT_INFO_ADDRESS, readback_info, sizeof(readback_info));
        test_check(
            info_ok
                && read_le64(readback_info + BOOT_INFO_OFFSET_MEMORY_SIZE) == TEST_LARGE_MEMORY_SIZE
                && read_le64(readback_info + BOOT_INFO_OFFSET_MMIO_BASE) == TEST_CUSTOM_MMIO_BASE,
            "boot information block exposes custom mmio_base and memory size"
        );
        uint8_t marker[8] = { 9, 8, 7, 6, 5, 4, 3, 2 };
        uint8_t marker_readback[8] = { 0 };
        bool high_wrote = cpu_memory_write(large_cpu, 0x0000000800000000ULL, marker, sizeof(marker));
        bool high_read = cpu_memory_read(large_cpu, 0x0000000800000000ULL, marker_readback, sizeof(marker_readback));
        test_check(
            high_wrote && high_read && memcmp(marker, marker_readback, sizeof(marker)) == 0,
            "sparse memory beyond 4 GiB is readable and writable"
        );
        test_check(
            large_cpu->mmu.page_count == 2,
            "large memory is allocated sparsely only for touched pages"
        );
        cpu_destroy(large_cpu);
        free(large_cpu);
    }

    test_check(
        build_config(
            TEST_BAD_MMIO_CONFIG_PATH,
            TEST_MEMORY_SIZE,
            TEST_RESET_VECTOR,
            TEST_BOOTLOADER_LOAD_ADDRESS,
            TEST_BOOTLOADER_PATH,
            NULL,
            0x10000800ULL
        ),
        "write config with misaligned mmio_base"
    );
    BootConfig_t rejected_mmio_config;
    test_check(
        !booter_load_config(TEST_BAD_MMIO_CONFIG_PATH, &rejected_mmio_config),
        "reject misaligned mmio_base"
    );

    test_check(
        build_config(
            TEST_BAD_CONFIG_PATH,
            TEST_MEMORY_SIZE,
            TEST_RESET_VECTOR + 1,
            TEST_BOOTLOADER_LOAD_ADDRESS,
            TEST_BOOTLOADER_PATH,
            NULL,
            0
        ),
        "write misaligned config"
    );
    BootConfig_t rejected_config;
    test_check(!booter_load_config(TEST_BAD_CONFIG_PATH, &rejected_config), "reject misaligned reset vector");

    remove(TEST_CONFIG_PATH);
    remove(TEST_BAD_CONFIG_PATH);
    remove(TEST_KEYBOARD_CONFIG_PATH);
    remove(TEST_BAD_KEYBOARD_CONFIG_PATH);
    remove(TEST_MMIO_CONFIG_PATH);
    remove(TEST_BAD_MMIO_CONFIG_PATH);
    remove(TEST_NIC_CONFIG_PATH);
    remove(TEST_BAD_NIC_CONFIG_PATH);
    remove(TEST_LARGE_CONFIG_PATH);
    remove(TEST_BOOTLOADER_PATH);

    if (failures != 0) {
        fprintf(stderr, "%d Boot test(s) failed\n", failures);
        return 1;
    }
    printf("All boot tests passed\n");
    return 0;
}
