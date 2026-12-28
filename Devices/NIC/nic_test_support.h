#ifndef NIC_TEST_SUPPORT_H
#define NIC_TEST_SUPPORT_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "../../CPU/cpu.h"
#include "./nic.h"
#include "./nic_internal.h"
#include "./nic_proto.h"

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>

#define TEST_MEMORY_SIZE 0x40000ULL
#define TEST_DMA_MMIO_BASE 0x38000ULL
#define TEST_DMA_MMIO_SIZE 0x1000ULL
#define TEST_RX_RING_BASE 0x10000ULL
#define TEST_RX_BUFFER_BASE 0x12000ULL
#define TEST_TX_RING_BASE 0x20000ULL
#define TEST_TX_BUFFER_BASE 0x22000ULL
#define TEST_NIC_MAC 0x020000000001ULL
#define TEST_PEER_MAC 0x020000000002ULL

struct Fixture {
    CPU_t *cpu;
    NicDevice_t nic;
    InterruptController_t intc;
    MMIOBus_t bus;
    NicBackend_t backend;
    bool backend_initialized;
};
typedef struct Fixture Fixture_t;

static inline bool guest_memory_read(void *context, uint64_t address, void *destination, uint64_t length) {
    return cpu_memory_read((CPU_t *)context, address, destination, length);
}

static inline bool guest_memory_write(void *context, uint64_t address, const void *source, uint64_t length) {
    return cpu_memory_write((CPU_t *)context, address, source, length);
}

static inline bool fixture_setup(Fixture_t *fixture) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->cpu = calloc(1, sizeof(CPU_t));
    if (fixture->cpu == NULL || !cpu_init_with_memory(fixture->cpu, TEST_MEMORY_SIZE, 0x100)) {
        return false;
    }
    if (!nic_device_init(&fixture->nic, TEST_NIC_MAC) || !intc_init(&fixture->intc)) {
        return false;
    }
    NicGuestMemory_t memory;
    memory.context = fixture->cpu;
    memory.read = guest_memory_read;
    memory.write = guest_memory_write;
    memory.memory_size = TEST_MEMORY_SIZE;
    memory.mmio_base = TEST_DMA_MMIO_BASE;
    memory.mmio_size = TEST_DMA_MMIO_SIZE;
    nic_device_set_guest_memory(&fixture->nic, &memory);
    nic_device_attach_interrupt_controller(&fixture->nic, &fixture->intc);
    mmio_bus_init(&fixture->bus);
    MMIODevice_t nic_mmio = nic_device_mmio(&fixture->nic);
    MMIODevice_t intc_mmio_device = intc_mmio(&fixture->intc);
    if (!mmio_bus_register(&fixture->bus, &nic_mmio)
        || !mmio_bus_register(&fixture->bus, &intc_mmio_device)) {
        return false;
    }
    return true;
}

static inline void fixture_attach_loopback(Fixture_t *fixture) {
    if (nic_backend_loopback_init(&fixture->backend)) {
        fixture->backend_initialized = true;
        nic_device_attach_backend(&fixture->nic, &fixture->backend);
    }
}

static inline void fixture_teardown(Fixture_t *fixture) {
    if (fixture->backend_initialized) {
        nic_backend_shutdown(&fixture->backend);
        fixture->backend_initialized = false;
    }
    nic_device_detach_backend(&fixture->nic);
    nic_device_destroy(&fixture->nic);
    if (fixture->cpu != NULL) {
        cpu_destroy(fixture->cpu);
        free(fixture->cpu);
        fixture->cpu = NULL;
    }
}

static inline bool nic_reg_read(Fixture_t *fixture, uint64_t offset, uint64_t *value) {
    return mmio_bus_read64(&fixture->bus, MMIO_NIC_BASE + offset, value) == MMIO_RESULT_OK;
}

static inline bool nic_reg_write(Fixture_t *fixture, uint64_t offset, uint64_t value) {
    return mmio_bus_write64(&fixture->bus, MMIO_NIC_BASE + offset, value) == MMIO_RESULT_OK;
}

static inline bool nic_queue_write(Fixture_t *fixture, uint64_t offset, uint64_t value) {
    return nic_reg_write(fixture, NIC_QUEUE_BLOCK_OFFSET + offset, value);
}

static inline bool nic_queue_read(Fixture_t *fixture, uint64_t offset, uint64_t *value) {
    return nic_reg_read(fixture, NIC_QUEUE_BLOCK_OFFSET + offset, value);
}

static inline uint64_t nic_statistic(Fixture_t *fixture, enum NicStatistic statistic) {
    uint64_t value = 0;
    nic_reg_read(fixture, NIC_MMIO_STATS_OFFSET + (uint64_t)statistic * 8ULL, &value);
    return value;
}

static inline uint64_t intc_pending(Fixture_t *fixture) {
    uint64_t pending = 0;
    mmio_bus_read64(&fixture->bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_PENDING, &pending);
    return pending;
}

static inline void intc_clear_nic(Fixture_t *fixture) {
    mmio_bus_write64(&fixture->bus, MMIO_INTC_BASE + INTC_MMIO_REGISTER_CLEAR, 1ULL << INTC_LINE_NIC);
}

static inline void clear_nic_causes(Fixture_t *fixture) {
    nic_reg_write(fixture, NIC_MMIO_REGISTER_ICR, nic_interrupt_valid_mask());
    intc_clear_nic(fixture);
}

static inline void write_memory(Fixture_t *fixture, uint64_t address, const void *data, size_t length) {
    cpu_memory_write(fixture->cpu, address, data, length);
}

static inline void read_memory(Fixture_t *fixture, uint64_t address, void *data, size_t length) {
    cpu_memory_read(fixture->cpu, address, data, length);
}

static inline void write_descriptor(Fixture_t *fixture, uint64_t address, uint64_t word0, uint64_t word1) {
    uint8_t bytes[16];
    nic_write_le64(bytes, word0);
    nic_write_le64(bytes + 8, word1);
    write_memory(fixture, address, bytes, sizeof(bytes));
}

static inline void read_descriptor(Fixture_t *fixture, uint64_t address, uint64_t *word0, uint64_t *word1) {
    uint8_t bytes[16];
    read_memory(fixture, address, bytes, sizeof(bytes));
    *word0 = nic_read_le64(bytes);
    *word1 = nic_read_le64(bytes + 8);
}

static inline void set_ctrl(Fixture_t *fixture, uint64_t extra) {
    nic_reg_write(
        fixture,
        NIC_MMIO_REGISTER_CTRL,
        NIC_CTRL_TX_ENABLE | NIC_CTRL_RX_ENABLE | extra
    );
}

static inline void reset_and_configure(
    Fixture_t *fixture,
    uint32_t rx_count,
    uint32_t rx_buf_size,
    uint32_t tx_count,
    uint64_t extra_ctrl
) {
    nic_reg_write(fixture, NIC_MMIO_REGISTER_CTRL, NIC_CTRL_RESET);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BASE, TEST_RX_RING_BASE);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, rx_count);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BUF_SIZE, rx_buf_size);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_BASE, TEST_TX_RING_BASE);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_COUNT, tx_count);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_CTRL, NIC_QUEUE_CTRL_ENABLE);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_CTRL, NIC_QUEUE_CTRL_ENABLE);
    set_ctrl(fixture, extra_ctrl);
    intc_clear_nic(fixture);
}

static inline uint64_t post_rx_descriptors(
    Fixture_t *fixture,
    uint64_t tail,
    uint32_t count,
    uint32_t ring_count,
    uint32_t buffer_stride
) {
    for (uint32_t index = 0; index < count; index++) {
        uint32_t slot = (uint32_t)((tail + index) % ring_count);
        uint64_t address = TEST_RX_RING_BASE + (uint64_t)slot * NIC_DESCRIPTOR_SIZE;
        uint64_t buffer = TEST_RX_BUFFER_BASE + (uint64_t)slot * buffer_stride;
        write_descriptor(fixture, address, buffer, 0);
    }
    uint64_t new_tail = tail + count;
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, new_tail);
    return new_tail;
}

static inline uint64_t tx_descriptor_at(
    Fixture_t *fixture,
    uint64_t position,
    uint32_t ring_count,
    uint32_t buffer_stride,
    const uint8_t *data,
    size_t length,
    uint64_t flags
) {
    uint32_t slot = (uint32_t)(position % ring_count);
    uint64_t descriptor_address = TEST_TX_RING_BASE + (uint64_t)slot * NIC_DESCRIPTOR_SIZE;
    uint64_t buffer = TEST_TX_BUFFER_BASE + (uint64_t)slot * buffer_stride;
    if (length > 0) {
        write_memory(fixture, buffer, data, length);
    }
    write_descriptor(fixture, descriptor_address, buffer, (uint64_t)length | flags);
    return position + 1;
}

static inline uint64_t tx_submit_single(
    Fixture_t *fixture,
    uint32_t ring_count,
    uint32_t buffer_stride,
    const uint8_t *data,
    size_t length,
    uint64_t flags
) {
    uint64_t tail = 0;
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, &tail);
    uint64_t new_tail = tx_descriptor_at(fixture, tail, ring_count, buffer_stride, data, length, flags);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, new_tail);
    return new_tail;
}

static inline void write_mac(uint8_t *destination, uint64_t mac) {
    destination[0] = (uint8_t)(mac >> 40);
    destination[1] = (uint8_t)(mac >> 32);
    destination[2] = (uint8_t)(mac >> 24);
    destination[3] = (uint8_t)(mac >> 16);
    destination[4] = (uint8_t)(mac >> 8);
    destination[5] = (uint8_t)mac;
}

static inline uint64_t read_mac(const uint8_t *source) {
    return ((uint64_t)source[0] << 40)
        | ((uint64_t)source[1] << 32)
        | ((uint64_t)source[2] << 24)
        | ((uint64_t)source[3] << 16)
        | ((uint64_t)source[4] << 8)
        | (uint64_t)source[5];
}

static inline size_t build_eth_frame(
    uint8_t *frame,
    uint64_t destination,
    uint64_t source,
    uint16_t ethertype,
    const uint8_t *payload,
    size_t payload_length
) {
    write_mac(frame, destination);
    write_mac(frame + 6, source);
    nic_write_be16(frame + 12, ethertype);
    if (payload_length > 0) {
        memcpy(frame + 14, payload, payload_length);
    }
    return 14 + payload_length;
}

static inline size_t build_vlan_frame(
    uint8_t *frame,
    uint64_t destination,
    uint64_t source,
    uint16_t tci,
    uint16_t inner_ethertype,
    const uint8_t *payload,
    size_t payload_length
) {
    write_mac(frame, destination);
    write_mac(frame + 6, source);
    nic_write_be16(frame + 12, NIC_ETHER_TYPE_VLAN);
    nic_write_be16(frame + 14, tci);
    nic_write_be16(frame + 16, inner_ethertype);
    if (payload_length > 0) {
        memcpy(frame + 18, payload, payload_length);
    }
    return 18 + payload_length;
}

static inline void fill_pattern(uint8_t *buffer, size_t length, uint8_t seed) {
    for (size_t index = 0; index < length; index++) {
        buffer[index] = (uint8_t)(seed + index * 7U);
    }
}

#endif
