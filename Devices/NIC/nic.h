// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef NIC_H
#define NIC_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "../../Image/host_platform.h"
#include "../mmio.h"
#include "../interrupt_controller.h"
#include "./nic_backend.h"

#define NIC_QUEUE_COUNT 1U
#define NIC_MAX_QUEUES 4U
#define NIC_QUEUE_CONTROL_BLOCK_STRIDE 0x80ULL
#define NIC_QUEUE_BLOCK_OFFSET 0x200ULL

#define NIC_DESCRIPTOR_SIZE 16U
#define NIC_MIN_RING_COUNT 8U
#define NIC_MAX_RING_COUNT 4096U
#define NIC_MIN_FRAME_PAYLOAD 60U
#define NIC_MAX_FRAME_PAYLOAD 1518U
#define NIC_MAX_WIRE_FRAME (NIC_MAX_FRAME_PAYLOAD + 4U)
#define NIC_MIN_WIRE_FRAME (NIC_MIN_FRAME_PAYLOAD + 4U)

#define NIC_UNICAST_TABLE_COUNT 8U
#define NIC_MULTICAST_TABLE_COUNT 8U
#define NIC_MULTICAST_HASH_WORDS 4U
#define NIC_VLAN_FILTER_WORDS 64U

#define NIC_MMIO_REGISTER_MAC_ADDR 0x000ULL
#define NIC_MMIO_REGISTER_CTRL 0x008ULL
#define NIC_MMIO_REGISTER_STATUS 0x010ULL
#define NIC_MMIO_REGISTER_ICR 0x018ULL
#define NIC_MMIO_REGISTER_IMS 0x020ULL
#define NIC_MMIO_REGISTER_IMC 0x028ULL
#define NIC_MMIO_REGISTER_ICS 0x030ULL
#define NIC_MMIO_REGISTER_ITR 0x038ULL
#define NIC_MMIO_REGISTER_CAP 0x040ULL
#define NIC_MMIO_UNICAST_TABLE_OFFSET 0x100ULL
#define NIC_MMIO_MULTICAST_TABLE_OFFSET 0x140ULL
#define NIC_MMIO_MULTICAST_HASH_OFFSET 0x180ULL
#define NIC_MMIO_VLAN_FILTER_OFFSET 0x400ULL
#define NIC_MMIO_STATS_OFFSET 0x600ULL

#define NIC_QUEUE_MMIO_OFFSET_RX_BASE 0x00ULL
#define NIC_QUEUE_MMIO_OFFSET_RX_COUNT 0x08ULL
#define NIC_QUEUE_MMIO_OFFSET_RX_BUF_SIZE 0x10ULL
#define NIC_QUEUE_MMIO_OFFSET_RX_HEAD 0x18ULL
#define NIC_QUEUE_MMIO_OFFSET_RX_TAIL 0x20ULL
#define NIC_QUEUE_MMIO_OFFSET_RX_CTRL 0x28ULL
#define NIC_QUEUE_MMIO_OFFSET_TX_BASE 0x30ULL
#define NIC_QUEUE_MMIO_OFFSET_TX_COUNT 0x38ULL
#define NIC_QUEUE_MMIO_OFFSET_TX_HEAD 0x40ULL
#define NIC_QUEUE_MMIO_OFFSET_TX_TAIL 0x48ULL
#define NIC_QUEUE_MMIO_OFFSET_TX_CTRL 0x50ULL
#define NIC_QUEUE_MMIO_OFFSET_CSUM_CTRL 0x58ULL

#define NIC_CTRL_TX_ENABLE (1ULL << 0)
#define NIC_CTRL_RX_ENABLE (1ULL << 1)
#define NIC_CTRL_PROMISCUOUS (1ULL << 2)
#define NIC_CTRL_ALL_MULTICAST (1ULL << 3)
#define NIC_CTRL_BROADCAST (1ULL << 4)
#define NIC_CTRL_VLAN_STRIP (1ULL << 5)
#define NIC_CTRL_VLAN_FILTER (1ULL << 6)
#define NIC_CTRL_RESET (1ULL << 7)
#define NIC_CTRL_WRITABLE_MASK (NIC_CTRL_TX_ENABLE | NIC_CTRL_RX_ENABLE | NIC_CTRL_PROMISCUOUS \
    | NIC_CTRL_ALL_MULTICAST | NIC_CTRL_BROADCAST | NIC_CTRL_VLAN_STRIP | NIC_CTRL_VLAN_FILTER)

#define NIC_STATUS_LINK_UP (1ULL << 0)
#define NIC_STATUS_TX_QUEUE_ENABLED (1ULL << 1)
#define NIC_STATUS_RX_QUEUE_ENABLED (1ULL << 2)

#define NIC_QUEUE_CTRL_ENABLE (1ULL << 0)

#define NIC_CSUM_CTRL_TX_ENABLE (1ULL << 0)
#define NIC_CSUM_CTRL_RX_ENABLE (1ULL << 1)
#define NIC_CSUM_CTRL_WRITABLE_MASK (NIC_CSUM_CTRL_TX_ENABLE | NIC_CSUM_CTRL_RX_ENABLE)

#define NIC_INT_LSC (1ULL << 0)
#define NIC_INT_EERR (1ULL << 1)
#define NIC_INT_QUEUE_CAUSE_SHIFT 8U
#define NIC_INT_QUEUE_CAUSE_STRIDE 4U
#define NIC_INT_QUEUE_TXDW(queue) (1ULL << (NIC_INT_QUEUE_CAUSE_SHIFT + (queue) * NIC_INT_QUEUE_CAUSE_STRIDE + 0U))
#define NIC_INT_QUEUE_RX(queue) (1ULL << (NIC_INT_QUEUE_CAUSE_SHIFT + (queue) * NIC_INT_QUEUE_CAUSE_STRIDE + 1U))
#define NIC_INT_QUEUE_RXO(queue) (1ULL << (NIC_INT_QUEUE_CAUSE_SHIFT + (queue) * NIC_INT_QUEUE_CAUSE_STRIDE + 2U))

#define NIC_CAPABILITY_VALUE ((uint64_t)NIC_QUEUE_COUNT \
    | ((uint64_t)NIC_MAX_QUEUES << 8) \
    | ((uint64_t)NIC_QUEUE_CONTROL_BLOCK_STRIDE << 16))

#define NIC_DESC_W1_LEN_MASK 0xFFFFULL
#define NIC_DESC_W1_EOP (1ULL << 16)
#define NIC_DESC_W1_RS (1ULL << 17)
#define NIC_DESC_W1_ERR (1ULL << 18)
#define NIC_DESC_W1_CSUM_ERR (1ULL << 19)
#define NIC_DESC_W1_VLAN (1ULL << 20)
#define NIC_DESC_W1_VLAN_STRIPPED (1ULL << 21)
#define NIC_DESC_W1_OVF (1ULL << 22)
#define NIC_DESC_W1_CSUM_OK (1ULL << 23)
#define NIC_DESC_W1_CSUM_START_SHIFT 24U
#define NIC_DESC_W1_CSUM_START_MASK (0xFFULL << NIC_DESC_W1_CSUM_START_SHIFT)
#define NIC_DESC_W1_CSUM_OFFSET_SHIFT 32U
#define NIC_DESC_W1_CSUM_OFFSET_MASK (0xFFULL << NIC_DESC_W1_CSUM_OFFSET_SHIFT)
#define NIC_DESC_W1_CSUM_TYPE_SHIFT 40U
#define NIC_DESC_W1_CSUM_TYPE_MASK (0x3ULL << NIC_DESC_W1_CSUM_TYPE_SHIFT)
#define NIC_DESC_W1_VLAN_TCI_SHIFT 42U
#define NIC_DESC_W1_VLAN_TCI_MASK (0xFFFFULL << NIC_DESC_W1_VLAN_TCI_SHIFT)
#define NIC_DESC_W1_DD (1ULL << 63)

enum NicStatistic {
    NIC_STAT_RX_PACKETS = 0,
    NIC_STAT_RX_BYTES = 1,
    NIC_STAT_RX_DROPPED = 2,
    NIC_STAT_RX_ERRORS = 3,
    NIC_STAT_RX_UNICAST = 4,
    NIC_STAT_RX_MULTICAST = 5,
    NIC_STAT_RX_BROADCAST = 6,
    NIC_STAT_TX_PACKETS = 7,
    NIC_STAT_TX_BYTES = 8,
    NIC_STAT_TX_DROPPED = 9,
    NIC_STAT_TX_ERRORS = 10,
    NIC_STAT_COUNT = 11,
};

typedef bool (*NicGuestReadFunction)(void *context, uint64_t address, void *destination, uint64_t length);
typedef bool (*NicGuestWriteFunction)(void *context, uint64_t address, const void *source, uint64_t length);

struct NicGuestMemory {
    void *context;
    NicGuestReadFunction read;
    NicGuestWriteFunction write;
    uint64_t memory_size;
    uint64_t mmio_base;
    uint64_t mmio_size;
};
typedef struct NicGuestMemory NicGuestMemory_t;

struct NicQueue {
    uint64_t rx_base;
    uint32_t rx_count;
    uint32_t rx_buf_size;
    uint64_t rx_head;
    uint64_t rx_tail;
    uint32_t rx_ctrl;
    uint64_t tx_base;
    uint32_t tx_count;
    uint64_t tx_head;
    uint64_t tx_tail;
    uint32_t tx_ctrl;
    uint32_t csum_ctrl;
};
typedef struct NicQueue NicQueue_t;

struct NicDevice {
    host_mutex_t lock;
    host_cond_t condition;
    host_thread_t worker_thread;
    bool stop;

    NicGuestMemory_t memory;
    uint64_t mac_address;
    uint32_t control;
    bool link_up;

    uint64_t interrupt_cause;
    uint64_t interrupt_mask;
    uint64_t interrupt_throttle_us;
    bool throttle_armed;
    uint64_t throttle_deadline;
    uint64_t qpc_frequency;

    uint64_t unicast_table[NIC_UNICAST_TABLE_COUNT];
    uint64_t multicast_table[NIC_MULTICAST_TABLE_COUNT];
    uint64_t multicast_hash[NIC_MULTICAST_HASH_WORDS];
    uint64_t vlan_filter[NIC_VLAN_FILTER_WORDS];

    NicQueue_t queues[NIC_MAX_QUEUES];
    uint64_t statistics[NIC_STAT_COUNT];

    NicBackend_t *backend;
    InterruptController_t *interrupt_controller;
};
typedef struct NicDevice NicDevice_t;

bool nic_device_init(NicDevice_t *device, uint64_t mac_address);
void nic_device_destroy(NicDevice_t *device);
void nic_device_set_guest_memory(NicDevice_t *device, const NicGuestMemory_t *memory);
void nic_device_attach_interrupt_controller(NicDevice_t *device, InterruptController_t *controller);
void nic_device_attach_backend(NicDevice_t *device, NicBackend_t *backend);
void nic_device_detach_backend(NicDevice_t *device);
MMIODevice_t nic_device_mmio(NicDevice_t *device);
void nic_device_receive_frame(NicDevice_t *device, const uint8_t *frame, size_t length);
void nic_device_notify_link(NicDevice_t *device, bool link_up);
uint8_t nic_multicast_hash_index(uint64_t mac_address);

#endif
