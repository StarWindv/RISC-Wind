// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_internal.h"
#include "./nic_proto.h"

#include <string.h>

#define NIC_MAX_TIMEOUT_MS 0x7FFFFFFFULL

static uint64_t nic_qpc_now(void) {
    int64_t counter = 0;
    host_monotonic_counter_freq(&counter, NULL);
    return (uint64_t)counter;
}

static uint64_t nic_itr_to_ticks(const NicDevice_t *device, uint64_t microseconds) {
    uint64_t frequency = device->qpc_frequency;
    if (frequency == 0) {
        return microseconds == 0 ? 0 : 1;
    }
    uint64_t whole_seconds_part = frequency / 1000000ULL;
    uint64_t remainder_part = frequency % 1000000ULL;
    uint64_t ticks = microseconds * whole_seconds_part
        + (microseconds * remainder_part) / 1000000ULL;
    if (microseconds != 0 && ticks == 0) {
        ticks = 1;
    }
    return ticks;
}

bool nic_dma_range_valid(const NicDevice_t *device, uint64_t address, uint64_t length) {
    if (device == NULL) {
        return false;
    }
    if (address > device->memory.memory_size) {
        return false;
    }
    if (length > device->memory.memory_size - address) {
        return false;
    }
    if (length == 0) {
        return true;
    }
    uint64_t end = address + length;
    uint64_t mmio_base = device->memory.mmio_base;
    uint64_t mmio_size = device->memory.mmio_size;
    if (mmio_size != 0 && end > mmio_base) {
        uint64_t mmio_end = mmio_base + mmio_size;
        if (address < mmio_end && mmio_base < end) {
            return false;
        }
    }
    return true;
}

bool nic_dma_read(NicDevice_t *device, uint64_t address, void *destination, uint64_t length) {
    if (device == NULL || device->memory.read == NULL) {
        return false;
    }
    if (!nic_dma_range_valid(device, address, length)) {
        return false;
    }
    if (length == 0) {
        return true;
    }
    return device->memory.read(device->memory.context, address, destination, length);
}

bool nic_dma_write(NicDevice_t *device, uint64_t address, const void *source, uint64_t length) {
    if (device == NULL || device->memory.write == NULL) {
        return false;
    }
    if (!nic_dma_range_valid(device, address, length)) {
        return false;
    }
    if (length == 0) {
        return true;
    }
    return device->memory.write(device->memory.context, address, source, length);
}

bool nic_ring_valid(const NicDevice_t *device, uint64_t base, uint32_t count) {
    if ((base & (NIC_DESCRIPTOR_SIZE - 1U)) != 0) {
        return false;
    }
    if (count < NIC_MIN_RING_COUNT || count > NIC_MAX_RING_COUNT) {
        return false;
    }
    if ((count & (count - 1U)) != 0) {
        return false;
    }
    return nic_dma_range_valid(device, base, (uint64_t)count * NIC_DESCRIPTOR_SIZE);
}

uint64_t nic_interrupt_valid_mask(void) {
    uint64_t mask = NIC_INT_LSC | NIC_INT_EERR;
    for (uint32_t queue = 0; queue < NIC_QUEUE_COUNT; queue++) {
        mask |= NIC_INT_QUEUE_TXDW(queue);
        mask |= NIC_INT_QUEUE_RX(queue);
        mask |= NIC_INT_QUEUE_RXO(queue);
    }
    return mask;
}

static bool nic_schedule_interrupt_locked(
    NicDevice_t *device,
    InterruptController_t **controller
) {
    if ((device->interrupt_cause & device->interrupt_mask) == 0) {
        return false;
    }
    if (device->interrupt_throttle_us == 0) {
        if (controller != NULL) {
            *controller = device->interrupt_controller;
        }
        return true;
    }
    device->throttle_armed = true;
    device->throttle_deadline = nic_qpc_now()
        + nic_itr_to_ticks(device, device->interrupt_throttle_us);
    host_cond_signal(&device->condition);
    return false;
}

bool nic_interrupt_transition_locked(
    NicDevice_t *device,
    bool was_active,
    InterruptController_t **controller
) {
    bool active = (device->interrupt_cause & device->interrupt_mask) != 0;
    if (active && !was_active) {
        return nic_schedule_interrupt_locked(device, controller);
    }
    return false;
}

bool nic_request_cause_locked(
    NicDevice_t *device,
    uint64_t cause_bits,
    InterruptController_t **controller
) {
    bool was_active = (device->interrupt_cause & device->interrupt_mask) != 0;
    device->interrupt_cause |= cause_bits & nic_interrupt_valid_mask();
    return nic_interrupt_transition_locked(device, was_active, controller);
}

void nic_cancel_throttle_locked(NicDevice_t *device) {
    if (device->throttle_armed) {
        device->throttle_armed = false;
        host_cond_signal(&device->condition);
    }
}

void nic_reset_locked(NicDevice_t *device) {
    device->control = 0;
    memset(device->queues, 0, sizeof(device->queues));
    memset(device->unicast_table, 0, sizeof(device->unicast_table));
    memset(device->multicast_table, 0, sizeof(device->multicast_table));
    memset(device->multicast_hash, 0, sizeof(device->multicast_hash));
    memset(device->vlan_filter, 0, sizeof(device->vlan_filter));
    memset(device->statistics, 0, sizeof(device->statistics));
    device->interrupt_cause = 0;
    device->interrupt_mask = 0;
    device->interrupt_throttle_us = 0;
    nic_cancel_throttle_locked(device);
}

uint8_t nic_multicast_hash_index(uint64_t mac_address) {
    uint8_t bytes[6];
    bytes[0] = (uint8_t)(mac_address >> 40);
    bytes[1] = (uint8_t)(mac_address >> 32);
    bytes[2] = (uint8_t)(mac_address >> 24);
    bytes[3] = (uint8_t)(mac_address >> 16);
    bytes[4] = (uint8_t)(mac_address >> 8);
    bytes[5] = (uint8_t)(mac_address);
    uint32_t crc = nic_crc32(bytes, sizeof(bytes));
    return (uint8_t)((crc >> 24) & 0xFFU);
}

static bool nic_read_queue_register_locked(
    const NicDevice_t *device,
    uint32_t queue_index,
    uint64_t queue_offset,
    uint64_t *value
) {
    const NicQueue_t *queue = &device->queues[queue_index];
    switch (queue_offset) {
        case NIC_QUEUE_MMIO_OFFSET_RX_BASE:
            *value = queue->rx_base;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_COUNT:
            *value = queue->rx_count;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_BUF_SIZE:
            *value = queue->rx_buf_size;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_HEAD:
            *value = queue->rx_head;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_TAIL:
            *value = queue->rx_tail;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_CTRL:
            *value = queue->rx_ctrl;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_BASE:
            *value = queue->tx_base;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_COUNT:
            *value = queue->tx_count;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_HEAD:
            *value = queue->tx_head;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_TAIL:
            *value = queue->tx_tail;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_CTRL:
            *value = queue->tx_ctrl;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_CSUM_CTRL:
            *value = queue->csum_ctrl;
            return true;
        default:
            return false;
    }
}

static bool nic_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    NicDevice_t *device = (NicDevice_t *)context;
    host_mutex_lock(&device->lock);
    bool result = true;
    if (offset == NIC_MMIO_REGISTER_MAC_ADDR) {
        *value = device->mac_address & 0xFFFFFFFFFFFFULL;
    } else if (offset == NIC_MMIO_REGISTER_CTRL) {
        *value = device->control & NIC_CTRL_WRITABLE_MASK;
    } else if (offset == NIC_MMIO_REGISTER_STATUS) {
        uint64_t status = device->link_up ? NIC_STATUS_LINK_UP : 0;
        if ((device->control & NIC_CTRL_TX_ENABLE) != 0
            && (device->queues[0].tx_ctrl & NIC_QUEUE_CTRL_ENABLE) != 0) {
            status |= NIC_STATUS_TX_QUEUE_ENABLED;
        }
        if ((device->control & NIC_CTRL_RX_ENABLE) != 0
            && (device->queues[0].rx_ctrl & NIC_QUEUE_CTRL_ENABLE) != 0) {
            status |= NIC_STATUS_RX_QUEUE_ENABLED;
        }
        *value = status;
    } else if (offset == NIC_MMIO_REGISTER_ICR) {
        *value = device->interrupt_cause;
    } else if (offset == NIC_MMIO_REGISTER_IMS) {
        *value = device->interrupt_mask;
    } else if (offset == NIC_MMIO_REGISTER_ITR) {
        *value = device->interrupt_throttle_us;
    } else if (offset == NIC_MMIO_REGISTER_CAP) {
        *value = NIC_CAPABILITY_VALUE;
    } else if (offset >= NIC_MMIO_UNICAST_TABLE_OFFSET
        && offset < NIC_MMIO_UNICAST_TABLE_OFFSET + NIC_UNICAST_TABLE_COUNT * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_UNICAST_TABLE_OFFSET) / 8ULL;
        *value = device->unicast_table[index] & 0xFFFFFFFFFFFFULL;
    } else if (offset >= NIC_MMIO_MULTICAST_TABLE_OFFSET
        && offset < NIC_MMIO_MULTICAST_TABLE_OFFSET + NIC_MULTICAST_TABLE_COUNT * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_MULTICAST_TABLE_OFFSET) / 8ULL;
        *value = device->multicast_table[index] & 0xFFFFFFFFFFFFULL;
    } else if (offset >= NIC_MMIO_MULTICAST_HASH_OFFSET
        && offset < NIC_MMIO_MULTICAST_HASH_OFFSET + NIC_MULTICAST_HASH_WORDS * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_MULTICAST_HASH_OFFSET) / 8ULL;
        *value = device->multicast_hash[index];
    } else if (offset >= NIC_QUEUE_BLOCK_OFFSET
        && offset < NIC_QUEUE_BLOCK_OFFSET + NIC_MAX_QUEUES * NIC_QUEUE_CONTROL_BLOCK_STRIDE) {
        uint64_t relative = offset - NIC_QUEUE_BLOCK_OFFSET;
        uint32_t queue_index = (uint32_t)(relative / NIC_QUEUE_CONTROL_BLOCK_STRIDE);
        uint64_t queue_offset = relative % NIC_QUEUE_CONTROL_BLOCK_STRIDE;
        if (queue_index < NIC_QUEUE_COUNT) {
            result = nic_read_queue_register_locked(device, queue_index, queue_offset, value);
        } else {
            result = false;
        }
    } else if (offset >= NIC_MMIO_VLAN_FILTER_OFFSET
        && offset < NIC_MMIO_VLAN_FILTER_OFFSET + NIC_VLAN_FILTER_WORDS * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_VLAN_FILTER_OFFSET) / 8ULL;
        *value = device->vlan_filter[index];
    } else if (offset >= NIC_MMIO_STATS_OFFSET
        && offset < NIC_MMIO_STATS_OFFSET + NIC_STAT_COUNT * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_STATS_OFFSET) / 8ULL;
        *value = device->statistics[index];
    } else {
        result = false;
    }
    host_mutex_unlock(&device->lock);
    return result;
}

static bool nic_is_power_of_two(uint32_t value) {
    return value != 0 && (value & (value - 1U)) == 0;
}

static bool nic_write_queue_register_locked(
    NicDevice_t *device,
    uint32_t queue_index,
    uint64_t queue_offset,
    uint64_t value,
    bool *need_tx_process
) {
    NicQueue_t *queue = &device->queues[queue_index];
    switch (queue_offset) {
        case NIC_QUEUE_MMIO_OFFSET_RX_BASE:
            if ((value & (NIC_DESCRIPTOR_SIZE - 1U)) != 0) {
                return false;
            }
            queue->rx_base = value;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_COUNT:
            if (value < NIC_MIN_RING_COUNT || value > NIC_MAX_RING_COUNT
                || !nic_is_power_of_two((uint32_t)value)) {
                return false;
            }
            queue->rx_count = (uint32_t)value;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_BUF_SIZE:
            if (value == 0 || value > 0xFFFFULL) {
                return false;
            }
            queue->rx_buf_size = (uint32_t)value;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_RX_HEAD:
            return false;
        case NIC_QUEUE_MMIO_OFFSET_RX_TAIL: {
            if (!nic_ring_valid(device, queue->rx_base, queue->rx_count)) {
                return false;
            }
            uint64_t available = value - queue->rx_head;
            if (available > queue->rx_count) {
                return false;
            }
            queue->rx_tail = value;
            return true;
        }
        case NIC_QUEUE_MMIO_OFFSET_RX_CTRL: {
            uint32_t new_ctrl = (uint32_t)(value & NIC_QUEUE_CTRL_ENABLE);
            if ((new_ctrl & NIC_QUEUE_CTRL_ENABLE) != 0) {
                if (!nic_ring_valid(device, queue->rx_base, queue->rx_count) || queue->rx_buf_size == 0) {
                    return false;
                }
            }
            queue->rx_ctrl = new_ctrl;
            return true;
        }
        case NIC_QUEUE_MMIO_OFFSET_TX_BASE:
            if ((value & (NIC_DESCRIPTOR_SIZE - 1U)) != 0) {
                return false;
            }
            queue->tx_base = value;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_COUNT:
            if (value < NIC_MIN_RING_COUNT || value > NIC_MAX_RING_COUNT
                || !nic_is_power_of_two((uint32_t)value)) {
                return false;
            }
            queue->tx_count = (uint32_t)value;
            return true;
        case NIC_QUEUE_MMIO_OFFSET_TX_HEAD:
            return false;
        case NIC_QUEUE_MMIO_OFFSET_TX_TAIL: {
            if (!nic_ring_valid(device, queue->tx_base, queue->tx_count)) {
                return false;
            }
            uint64_t available = value - queue->tx_head;
            if (available > queue->tx_count) {
                return false;
            }
            queue->tx_tail = value;
            *need_tx_process = true;
            return true;
        }
        case NIC_QUEUE_MMIO_OFFSET_TX_CTRL: {
            uint32_t new_ctrl = (uint32_t)(value & NIC_QUEUE_CTRL_ENABLE);
            if ((new_ctrl & NIC_QUEUE_CTRL_ENABLE) != 0) {
                if (!nic_ring_valid(device, queue->tx_base, queue->tx_count)) {
                    return false;
                }
            }
            queue->tx_ctrl = new_ctrl;
            if ((new_ctrl & NIC_QUEUE_CTRL_ENABLE) != 0 && queue->tx_tail != queue->tx_head) {
                *need_tx_process = true;
            }
            return true;
        }
        case NIC_QUEUE_MMIO_OFFSET_CSUM_CTRL:
            queue->csum_ctrl = (uint32_t)(value & NIC_CSUM_CTRL_WRITABLE_MASK);
            return true;
        default:
            return false;
    }
}

static bool nic_mmio_write(void *context, uint64_t offset, uint64_t value) {
    NicDevice_t *device = (NicDevice_t *)context;
    bool result = true;
    bool need_tx_process = false;
    bool raise_interrupt = false;
    InterruptController_t *controller = NULL;

    host_mutex_lock(&device->lock);
    if (offset == NIC_MMIO_REGISTER_MAC_ADDR) {
        device->mac_address = value & 0xFFFFFFFFFFFFULL;
    } else if (offset == NIC_MMIO_REGISTER_CTRL) {
        if ((value & NIC_CTRL_RESET) != 0) {
            nic_reset_locked(device);
        } else {
            device->control = (uint32_t)(value & NIC_CTRL_WRITABLE_MASK);
            if ((device->control & NIC_CTRL_TX_ENABLE) != 0
                && (device->queues[0].tx_ctrl & NIC_QUEUE_CTRL_ENABLE) != 0
                && device->queues[0].tx_tail != device->queues[0].tx_head) {
                need_tx_process = true;
            }
        }
    } else if (offset == NIC_MMIO_REGISTER_STATUS || offset == NIC_MMIO_REGISTER_CAP) {
        result = false;
    } else if (offset == NIC_MMIO_REGISTER_ICR) {
        device->interrupt_cause &= ~(value & nic_interrupt_valid_mask());
        if ((device->interrupt_cause & device->interrupt_mask) == 0) {
            nic_cancel_throttle_locked(device);
        }
    } else if (offset == NIC_MMIO_REGISTER_IMS) {
        bool was_active = (device->interrupt_cause & device->interrupt_mask) != 0;
        device->interrupt_mask |= value & nic_interrupt_valid_mask();
        raise_interrupt = nic_interrupt_transition_locked(device, was_active, &controller);
    } else if (offset == NIC_MMIO_REGISTER_IMC) {
        device->interrupt_mask &= ~(value & nic_interrupt_valid_mask());
        if ((device->interrupt_cause & device->interrupt_mask) == 0) {
            nic_cancel_throttle_locked(device);
        }
    } else if (offset == NIC_MMIO_REGISTER_ICS) {
        raise_interrupt = nic_request_cause_locked(
            device,
            value & nic_interrupt_valid_mask(),
            &controller
        );
    } else if (offset == NIC_MMIO_REGISTER_ITR) {
        device->interrupt_throttle_us = value & 0xFFFFFFFFULL;
        if (device->throttle_armed) {
            device->throttle_armed = false;
        }
        if ((device->interrupt_cause & device->interrupt_mask) != 0) {
            if (device->interrupt_throttle_us == 0) {
                controller = device->interrupt_controller;
                raise_interrupt = true;
            } else {
                device->throttle_armed = true;
                device->throttle_deadline = nic_qpc_now()
                    + nic_itr_to_ticks(device, device->interrupt_throttle_us);
            }
        }
        host_cond_signal(&device->condition);
    } else if (offset >= NIC_MMIO_UNICAST_TABLE_OFFSET
        && offset < NIC_MMIO_UNICAST_TABLE_OFFSET + NIC_UNICAST_TABLE_COUNT * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_UNICAST_TABLE_OFFSET) / 8ULL;
        device->unicast_table[index] = value & 0xFFFFFFFFFFFFULL;
    } else if (offset >= NIC_MMIO_MULTICAST_TABLE_OFFSET
        && offset < NIC_MMIO_MULTICAST_TABLE_OFFSET + NIC_MULTICAST_TABLE_COUNT * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_MULTICAST_TABLE_OFFSET) / 8ULL;
        device->multicast_table[index] = value & 0xFFFFFFFFFFFFULL;
    } else if (offset >= NIC_MMIO_MULTICAST_HASH_OFFSET
        && offset < NIC_MMIO_MULTICAST_HASH_OFFSET + NIC_MULTICAST_HASH_WORDS * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_MULTICAST_HASH_OFFSET) / 8ULL;
        device->multicast_hash[index] = value;
    } else if (offset >= NIC_QUEUE_BLOCK_OFFSET
        && offset < NIC_QUEUE_BLOCK_OFFSET + NIC_MAX_QUEUES * NIC_QUEUE_CONTROL_BLOCK_STRIDE) {
        uint64_t relative = offset - NIC_QUEUE_BLOCK_OFFSET;
        uint32_t queue_index = (uint32_t)(relative / NIC_QUEUE_CONTROL_BLOCK_STRIDE);
        uint64_t queue_offset = relative % NIC_QUEUE_CONTROL_BLOCK_STRIDE;
        if (queue_index < NIC_QUEUE_COUNT) {
            result = nic_write_queue_register_locked(
                device,
                queue_index,
                queue_offset,
                value,
                &need_tx_process
            );
        } else {
            result = false;
        }
    } else if (offset >= NIC_MMIO_VLAN_FILTER_OFFSET
        && offset < NIC_MMIO_VLAN_FILTER_OFFSET + NIC_VLAN_FILTER_WORDS * 8ULL) {
        uint64_t index = (offset - NIC_MMIO_VLAN_FILTER_OFFSET) / 8ULL;
        device->vlan_filter[index] = value;
    } else if (offset >= NIC_MMIO_STATS_OFFSET
        && offset < NIC_MMIO_STATS_OFFSET + NIC_STAT_COUNT * 8ULL) {
        result = false;
    } else {
        result = false;
    }
    host_mutex_unlock(&device->lock);
    if (result && raise_interrupt && controller != NULL) {
        intc_raise(controller, INTC_LINE_NIC);
    }
    if (result && need_tx_process) {
        nic_process_tx(device);
    }
    return result;
}

#ifdef _WIN32
static DWORD WINAPI nic_worker_entry(LPVOID argument)
#else
static void *nic_worker_entry(void *argument)
#endif
{
    NicDevice_t *device = (NicDevice_t *)argument;
    host_mutex_lock(&device->lock);
    for (;;) {
        if (device->stop) {
            break;
        }
        if (!device->throttle_armed) {
            host_cond_wait(&device->condition, &device->lock);
            continue;
        }
        uint64_t now = nic_qpc_now();
        if (now >= device->throttle_deadline) {
            device->throttle_armed = false;
            bool active = (device->interrupt_cause & device->interrupt_mask) != 0;
            InterruptController_t *controller = active ? device->interrupt_controller : NULL;
            host_mutex_unlock(&device->lock);
            if (controller != NULL) {
                intc_raise(controller, INTC_LINE_NIC);
            }
            host_mutex_lock(&device->lock);
            continue;
        }
        uint64_t remaining = device->throttle_deadline - now;
        uint64_t frequency = device->qpc_frequency;
        uint64_t milliseconds = frequency == 0
            ? 1
            : (remaining * 1000ULL + frequency - 1ULL) / frequency;
        if (milliseconds == 0) {
            milliseconds = 1;
        }
        if (milliseconds > NIC_MAX_TIMEOUT_MS) {
            milliseconds = NIC_MAX_TIMEOUT_MS;
        }
        host_cond_wait_ms(&device->condition, &device->lock, (uint32_t)milliseconds);
    }
    host_mutex_unlock(&device->lock);
    return 0;
}

bool nic_device_init(NicDevice_t *device, uint64_t mac_address) {
    if (device == NULL) {
        return false;
    }
    memset(device, 0, sizeof(*device));
    int64_t frequency = 0;
    if (!host_monotonic_counter_freq(NULL, &frequency) || frequency <= 0) {
        return false;
    }
    device->qpc_frequency = (uint64_t)frequency;
    device->mac_address = mac_address & 0xFFFFFFFFFFFFULL;
    if (!host_mutex_init(&device->lock)) {
        return false;
    }
    if (!host_cond_init(&device->condition)) {
        host_mutex_destroy(&device->lock);
        return false;
    }
    if (!host_thread_create(&device->worker_thread, nic_worker_entry, device)) {
        host_cond_destroy(&device->condition);
        host_mutex_destroy(&device->lock);
        return false;
    }
    return true;
}

void nic_device_destroy(NicDevice_t *device) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    device->stop = true;
    host_cond_signal(&device->condition);
    host_mutex_unlock(&device->lock);
    host_thread_join(&device->worker_thread);
    host_cond_destroy(&device->condition);
    host_mutex_destroy(&device->lock);
}

void nic_device_set_guest_memory(NicDevice_t *device, const NicGuestMemory_t *memory) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    if (memory == NULL) {
        memset(&device->memory, 0, sizeof(device->memory));
    } else {
        device->memory = *memory;
    }
    host_mutex_unlock(&device->lock);
}

void nic_device_attach_interrupt_controller(NicDevice_t *device, InterruptController_t *controller) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    device->interrupt_controller = controller;
    host_mutex_unlock(&device->lock);
}

static void nic_backend_receive_bridge(void *context, const uint8_t *frame, size_t length) {
    nic_device_receive_frame((NicDevice_t *)context, frame, length);
}

static void nic_backend_link_bridge(void *context, bool link_up) {
    nic_device_notify_link((NicDevice_t *)context, link_up);
}

void nic_device_attach_backend(NicDevice_t *device, NicBackend_t *backend) {
    if (device == NULL) {
        return;
    }
    bool link_up = false;
    if (backend != NULL && backend->ops != NULL && backend->ops->link_up != NULL) {
        link_up = backend->ops->link_up(backend->context);
    }
    host_mutex_lock(&device->lock);
    device->backend = backend;
    device->link_up = link_up;
    if (backend != NULL) {
        backend->receive = nic_backend_receive_bridge;
        backend->receive_context = device;
        backend->link_change = nic_backend_link_bridge;
        backend->link_context = device;
    }
    host_mutex_unlock(&device->lock);
}

void nic_device_detach_backend(NicDevice_t *device) {
    if (device == NULL) {
        return;
    }
    host_mutex_lock(&device->lock);
    NicBackend_t *backend = device->backend;
    device->backend = NULL;
    device->link_up = false;
    if (backend != NULL && backend->receive_context == device) {
        backend->receive = NULL;
        backend->receive_context = NULL;
        backend->link_change = NULL;
        backend->link_context = NULL;
    }
    host_mutex_unlock(&device->lock);
}

void nic_device_notify_link(NicDevice_t *device, bool link_up) {
    if (device == NULL) {
        return;
    }
    bool raise_interrupt = false;
    InterruptController_t *controller = NULL;
    host_mutex_lock(&device->lock);
    if (device->link_up != link_up) {
        device->link_up = link_up;
        raise_interrupt = nic_request_cause_locked(device, NIC_INT_LSC, &controller);
    }
    host_mutex_unlock(&device->lock);
    if (raise_interrupt && controller != NULL) {
        intc_raise(controller, INTC_LINE_NIC);
    }
}

MMIODevice_t nic_device_mmio(NicDevice_t *device) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_NIC_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = nic_mmio_read;
    mmio.write = nic_mmio_write;
    return mmio;
}
