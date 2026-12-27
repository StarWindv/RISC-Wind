#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_nic.h"

extern void wind_wait_for_interrupt(void);

static uint8_t wind_rx_buffers[WIND_NIC_RX_COUNT][WIND_NIC_BUF_SIZE];
static uint8_t wind_tx_buffers[WIND_NIC_TX_COUNT][WIND_NIC_BUF_SIZE];
static uint8_t wind_rx_ring_storage[WIND_NIC_RX_COUNT * 16U + 16U];
static uint8_t wind_tx_ring_storage[WIND_NIC_TX_COUNT * 16U + 16U];
static uint8_t *wind_rx_ring;
static uint8_t *wind_tx_ring;

static uint64_t wind_nic_base;
static uint64_t wind_nic_mac;
static uint64_t wind_nic_rx_consumed;
static uint64_t wind_nic_rx_posted;
static uint64_t wind_nic_tx_tail;
static uint32_t wind_nic_flags;
static bool wind_nic_started;

uint64_t wind_mmio_base_get(void) {
    uint64_t base = *(volatile uint64_t *)(uintptr_t)0x18ULL;
    if (base == 0) {
        base = 0x10000000ULL;
    }
    return base;
}

static volatile uint64_t *wind_mmio_register(uint64_t offset) {
    return (volatile uint64_t *)(uintptr_t)(wind_nic_base + offset);
}

static volatile uint64_t *wind_nic_register(uint64_t offset) {
    return (volatile uint64_t *)(uintptr_t)(wind_nic_base + WIND_NIC_MMIO_OFFSET + offset);
}

static volatile uint64_t *wind_nic_queue_register(uint64_t offset) {
    return wind_nic_register(WIND_NIC_QUEUE_BLOCK + offset);
}

static void wind_nic_ring_write(uint8_t *ring, uint32_t index, uint64_t word0, uint64_t word1) {
    uint8_t *entry = ring + (size_t)index * 16U;
    wind_write_le64(entry, word0);
    wind_write_le64(entry + 8, word1);
}

static uint64_t wind_nic_ring_word1(const uint8_t *ring, uint32_t index) {
    const uint8_t *entry = ring + (size_t)index * 16U;
    return wind_read_le64(entry + 8);
}

static void wind_nic_post_rx(uint32_t index) {
    uint64_t buffer = (uint64_t)(uintptr_t)&wind_rx_buffers[index][0];
    wind_nic_ring_write(wind_rx_ring, index, buffer, 0);
}

static void wind_nic_issue_command_on_queue(uint64_t offset, uint64_t value) {
    *wind_nic_register(WIND_NIC_QUEUE_BLOCK + offset) = value;
}

int wind_nic_init(uint32_t flags) {
    if (wind_nic_started) {
        return 0;
    }
    wind_nic_base = wind_mmio_base_get();
    wind_nic_mac = *wind_nic_register(WIND_NIC_REG_MAC_ADDR) & 0xFFFFFFFFFFFFULL;
    uint64_t rx_ring_address = (uint64_t)(uintptr_t)wind_rx_ring_storage;
    rx_ring_address = (rx_ring_address + 15ULL) & ~15ULL;
    wind_rx_ring = (uint8_t *)(uintptr_t)rx_ring_address;
    uint64_t tx_ring_address = (uint64_t)(uintptr_t)wind_tx_ring_storage;
    tx_ring_address = (tx_ring_address + 15ULL) & ~15ULL;
    wind_tx_ring = (uint8_t *)(uintptr_t)tx_ring_address;
    *wind_nic_register(WIND_NIC_REG_CTRL) = WIND_NIC_CTRL_RESET;
    wind_nic_issue_command_on_queue(WIND_NIC_Q_RX_BASE, rx_ring_address);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_RX_COUNT, WIND_NIC_RX_COUNT);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_RX_BUF_SIZE, WIND_NIC_BUF_SIZE);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_TX_BASE, tx_ring_address);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_TX_COUNT, WIND_NIC_TX_COUNT);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_CSUM_CTRL, 0);
    for (uint32_t index = 0; index < WIND_NIC_RX_COUNT; index++) {
        wind_nic_post_rx(index);
    }
    wind_nic_rx_consumed = 0;
    wind_nic_rx_posted = WIND_NIC_RX_COUNT;
    wind_nic_tx_tail = 0;
    wind_nic_issue_command_on_queue(WIND_NIC_Q_RX_TAIL, wind_nic_rx_posted);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_RX_CTRL, 1);
    wind_nic_issue_command_on_queue(WIND_NIC_Q_TX_CTRL, 1);
    *wind_nic_register(WIND_NIC_REG_IMC) = WIND_NIC_INT_ALL;
    *wind_nic_register(WIND_NIC_REG_ICR) = WIND_NIC_INT_ALL;
    *wind_nic_register(WIND_NIC_REG_IMS) = WIND_NIC_INT_RX | WIND_NIC_INT_RXO | WIND_NIC_INT_LSC | WIND_NIC_INT_EERR;
    *wind_nic_register(WIND_NIC_REG_ITR) = 0;
    *wind_nic_register(WIND_NIC_REG_CTRL) =
        WIND_NIC_CTRL_TX_ENABLE | WIND_NIC_CTRL_RX_ENABLE | WIND_NIC_CTRL_BROADCAST;
    uint64_t enable = *wind_mmio_register(0x3000ULL + 0x08ULL);
    enable &= ~(1ULL << 5);
    *wind_mmio_register(0x3000ULL + 0x08ULL) = enable;
    *wind_mmio_register(0x3000ULL + 0x10ULL) = 1ULL << 5;
    wind_nic_flags = flags;
    wind_nic_started = true;
    return 0;
}

uint64_t wind_nic_mac_address(void) {
    return wind_nic_mac;
}

bool wind_nic_link_up(void) {
    if (!wind_nic_started) {
        return false;
    }
    return (*wind_nic_register(WIND_NIC_REG_STATUS) & WIND_NIC_STATUS_LINK_UP) != 0;
}

void wind_nic_irq_ack(void) {
    if (!wind_nic_started) {
        return;
    }
    uint64_t cause = *wind_nic_register(WIND_NIC_REG_ICR);
    if (cause != 0) {
        *wind_nic_register(WIND_NIC_REG_ICR) = cause;
    }
    *wind_mmio_register(0x3000ULL + 0x10ULL) = 1ULL << 5;
}

void wind_nic_wait_interrupt(void) {
    wind_wait_for_interrupt();
}

bool wind_nic_rx_pending(void) {
    if (!wind_nic_started) {
        return false;
    }
    return *wind_nic_queue_register(WIND_NIC_Q_RX_HEAD) > wind_nic_rx_consumed;
}

int wind_nic_receive(uint8_t *buffer, size_t capacity, size_t *out_length) {
    if (!wind_nic_started || buffer == NULL || out_length == NULL) {
        return -1;
    }
    uint64_t head = *wind_nic_queue_register(WIND_NIC_Q_RX_HEAD);
    while (wind_nic_rx_consumed < head) {
        uint64_t position = wind_nic_rx_consumed;
        uint32_t slot = (uint32_t)(position % WIND_NIC_RX_COUNT);
        const uint8_t *entry = wind_rx_ring + (size_t)slot * 16U;
        uint64_t word0 = wind_read_le64(entry);
        uint64_t word1 = wind_read_le64(entry + 8);
        if ((word1 & WIND_NIC_DESC_DD) != 0) {
            size_t length = (size_t)(word1 & WIND_NIC_DESC_LEN_MASK);
            bool good = (word1 & (WIND_NIC_DESC_ERR | WIND_NIC_DESC_EOP)) == WIND_NIC_DESC_EOP
                && length <= capacity
                && length <= WIND_NIC_BUF_SIZE;
            if (good) {
                wind_memcpy(buffer, wind_rx_buffers[slot], length);
                *out_length = length;
            }
            wind_nic_post_rx(slot);
            wind_nic_rx_posted++;
            *wind_nic_queue_register(WIND_NIC_Q_RX_TAIL) = wind_nic_rx_posted;
            wind_nic_rx_consumed++;
            if (good) {
                return 1;
            }
            head = *wind_nic_queue_register(WIND_NIC_Q_RX_HEAD);
        } else {
            break;
        }
    }
    return 0;
}

static uint64_t wind_nic_clock_ticks(void) {
    return *(volatile uint64_t *)(uintptr_t)(wind_nic_base + 0x1010ULL);
}

static uint64_t wind_nic_clock_frequency(void) {
    uint64_t frequency = *(volatile uint64_t *)(uintptr_t)(wind_nic_base + 0x1000ULL);
    return frequency == 0 ? 1000000ULL : frequency;
}

int wind_nic_send(const uint8_t *frame, size_t length) {
    if (!wind_nic_started || frame == NULL || length == 0 || length > 1518) {
        return -1;
    }
    uint64_t head = *wind_nic_queue_register(WIND_NIC_Q_TX_HEAD);
    if (wind_nic_tx_tail - head >= WIND_NIC_TX_COUNT) {
        return -2;
    }
    uint32_t slot = (uint32_t)(wind_nic_tx_tail % WIND_NIC_TX_COUNT);
    wind_memcpy(wind_tx_buffers[slot], frame, length);
    uint64_t buffer = (uint64_t)(uintptr_t)&wind_tx_buffers[slot][0];
    wind_nic_ring_write(wind_tx_ring, slot, buffer, (uint64_t)length | WIND_NIC_DESC_EOP);
    wind_nic_tx_tail++;
    *wind_nic_queue_register(WIND_NIC_Q_TX_TAIL) = wind_nic_tx_tail;
    uint64_t frequency = wind_nic_clock_frequency();
    uint64_t deadline = wind_nic_clock_ticks() + (frequency / 100ULL) + 1ULL;
    while (*wind_nic_queue_register(WIND_NIC_Q_TX_HEAD) < wind_nic_tx_tail) {
        if (wind_nic_clock_ticks() >= deadline) {
            return -3;
        }
    }
    uint64_t word1 = wind_nic_ring_word1(wind_tx_ring, slot);
    if ((word1 & WIND_NIC_DESC_DD) == 0) {
        return -3;
    }
    if ((word1 & WIND_NIC_DESC_ERR) != 0) {
        return -4;
    }
    return 0;
}
