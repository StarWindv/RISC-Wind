// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_internal.h"
#include "./nic_proto.h"

#include <string.h>

#define NIC_RX_PAYLOAD_BUFFER_SIZE NIC_MAX_FRAME_PAYLOAD

static uint64_t nic_mac_from_bytes(const uint8_t *bytes) {
    return ((uint64_t)bytes[0] << 40)
        | ((uint64_t)bytes[1] << 32)
        | ((uint64_t)bytes[2] << 24)
        | ((uint64_t)bytes[3] << 16)
        | ((uint64_t)bytes[4] << 8)
        | (uint64_t)bytes[5];
}

static bool nic_rx_destination_passes_locked(
    const NicDevice_t *device,
    uint64_t destination,
    bool *is_broadcast,
    bool *is_multicast
) {
    bool broadcast = destination == 0xFFFFFFFFFFFFULL;
    bool multicast = (destination & (1ULL << 40)) != 0;
    *is_broadcast = broadcast;
    *is_multicast = multicast;
    if ((device->control & NIC_CTRL_PROMISCUOUS) != 0) {
        return true;
    }
    if (broadcast) {
        return (device->control & NIC_CTRL_BROADCAST) != 0;
    }
    if (multicast) {
        if ((device->control & NIC_CTRL_ALL_MULTICAST) != 0) {
            return true;
        }
        for (uint32_t index = 0; index < NIC_MULTICAST_TABLE_COUNT; index++) {
            if (device->multicast_table[index] == destination) {
                return true;
            }
        }
        uint8_t hash_index = nic_multicast_hash_index(destination);
        return (device->multicast_hash[hash_index / 64U] & (1ULL << (hash_index % 64U))) != 0;
    }
    if ((device->mac_address & 0xFFFFFFFFFFFFULL) == destination) {
        return true;
    }
    for (uint32_t index = 0; index < NIC_UNICAST_TABLE_COUNT; index++) {
        if (device->unicast_table[index] == destination) {
            return true;
        }
    }
    return false;
}

static bool nic_rx_read_descriptor_locked(
    NicDevice_t *device,
    const NicQueue_t *queue,
    uint64_t position,
    uint64_t *word0,
    uint64_t *word1,
    uint64_t *descriptor_address
) {
    uint64_t index = position % queue->rx_count;
    uint64_t address = queue->rx_base + index * NIC_DESCRIPTOR_SIZE;
    uint8_t bytes[NIC_DESCRIPTOR_SIZE];
    if (!nic_dma_read(device, address, bytes, sizeof(bytes))) {
        return false;
    }
    *word0 = nic_read_le64(bytes);
    *word1 = nic_read_le64(bytes + 8);
    if (descriptor_address != NULL) {
        *descriptor_address = address;
    }
    return true;
}

void nic_device_receive_frame(NicDevice_t *device, const uint8_t *frame, size_t length) {
    if (device == NULL || frame == NULL) {
        return;
    }
    uint8_t payload[NIC_RX_PAYLOAD_BUFFER_SIZE];
    InterruptController_t *controller = NULL;
    bool raise_interrupt = false;

    host_mutex_lock(&device->lock);
    NicQueue_t *queue = &device->queues[0];
    if ((device->control & NIC_CTRL_RX_ENABLE) == 0
        || (queue->rx_ctrl & NIC_QUEUE_CTRL_ENABLE) == 0) {
        host_mutex_unlock(&device->lock);
        return;
    }
    if (length < NIC_MIN_WIRE_FRAME || length > NIC_MAX_WIRE_FRAME
        || !nic_fcs_verify(frame, length)) {
        device->statistics[NIC_STAT_RX_ERRORS]++;
        device->statistics[NIC_STAT_RX_DROPPED]++;
        host_mutex_unlock(&device->lock);
        return;
    }
    size_t payload_length = length - 4;
    if (payload_length < NIC_ETHERNET_HEADER_SIZE || payload_length > NIC_MAX_FRAME_PAYLOAD) {
        device->statistics[NIC_STAT_RX_ERRORS]++;
        device->statistics[NIC_STAT_RX_DROPPED]++;
        host_mutex_unlock(&device->lock);
        return;
    }
    memcpy(payload, frame, payload_length);

    bool has_vlan = false;
    bool vlan_stripped = false;
    uint16_t vlan_tci = 0;
    uint16_t ethertype = nic_read_be16(payload + 12);
    if (ethertype == NIC_ETHER_TYPE_VLAN) {
        if (payload_length < NIC_ETHERNET_HEADER_SIZE + 4) {
            device->statistics[NIC_STAT_RX_ERRORS]++;
            device->statistics[NIC_STAT_RX_DROPPED]++;
            host_mutex_unlock(&device->lock);
            return;
        }
        has_vlan = true;
        vlan_tci = nic_read_be16(payload + 14);
        ethertype = nic_read_be16(payload + 16);
    }
    uint16_t vlan_id = has_vlan ? (uint16_t)(vlan_tci & 0x0FFFU) : 0U;
    if ((device->control & NIC_CTRL_VLAN_FILTER) != 0
        && (device->vlan_filter[vlan_id / 64U] & (1ULL << (vlan_id % 64U))) == 0) {
        device->statistics[NIC_STAT_RX_DROPPED]++;
        host_mutex_unlock(&device->lock);
        return;
    }
    if (has_vlan && (device->control & NIC_CTRL_VLAN_STRIP) != 0) {
        memmove(payload + 12, payload + 16, payload_length - 16);
        payload_length -= 4;
        vlan_stripped = true;
    }
    (void)ethertype;

    uint64_t destination = nic_mac_from_bytes(payload);
    bool is_broadcast = false;
    bool is_multicast = false;
    if (!nic_rx_destination_passes_locked(device, destination, &is_broadcast, &is_multicast)) {
        device->statistics[NIC_STAT_RX_DROPPED]++;
        host_mutex_unlock(&device->lock);
        return;
    }

    uint64_t status_flags = 0;
    if ((queue->csum_ctrl & NIC_CSUM_CTRL_RX_ENABLE) != 0) {
        enum NicChecksumStatus checksum_status = nic_frame_verify_checksum(payload, payload_length);
        if (checksum_status == NIC_CHECKSUM_STATUS_GOOD) {
            status_flags |= NIC_DESC_W1_CSUM_OK;
        } else if (checksum_status == NIC_CHECKSUM_STATUS_BAD) {
            status_flags |= NIC_DESC_W1_CSUM_ERR;
        }
    }
    if (has_vlan) {
        status_flags |= NIC_DESC_W1_VLAN;
        status_flags |= ((uint64_t)vlan_tci & 0xFFFFULL) << NIC_DESC_W1_VLAN_TCI_SHIFT;
        if (vlan_stripped) {
            status_flags |= NIC_DESC_W1_VLAN_STRIPPED;
        }
    }

    if (!nic_ring_valid(device, queue->rx_base, queue->rx_count) || queue->rx_buf_size == 0) {
        device->statistics[NIC_STAT_RX_ERRORS]++;
        device->statistics[NIC_STAT_RX_DROPPED]++;
        raise_interrupt = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
        host_mutex_unlock(&device->lock);
        if (raise_interrupt && controller != NULL) {
            intc_raise(controller, INTC_LINE_NIC);
        }
        return;
    }
    uint64_t available = queue->rx_tail - queue->rx_head;
    if (available > queue->rx_count) {
        device->statistics[NIC_STAT_RX_ERRORS]++;
        device->statistics[NIC_STAT_RX_DROPPED]++;
        raise_interrupt = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
        host_mutex_unlock(&device->lock);
        if (raise_interrupt && controller != NULL) {
            intc_raise(controller, INTC_LINE_NIC);
        }
        return;
    }
    size_t buffer_size = queue->rx_buf_size;
    size_t needed = (payload_length + buffer_size - 1U) / buffer_size;
    if (needed > available) {
        device->statistics[NIC_STAT_RX_DROPPED]++;
        raise_interrupt = nic_request_cause_locked(device, NIC_INT_QUEUE_RXO(0), &controller);
        host_mutex_unlock(&device->lock);
        if (raise_interrupt && controller != NULL) {
            intc_raise(controller, INTC_LINE_NIC);
        }
        return;
    }

    bool validation_ok = true;
    size_t offset = 0;
    for (size_t index = 0; index < needed; index++) {
        uint64_t word0 = 0;
        uint64_t word1 = 0;
        if (!nic_rx_read_descriptor_locked(
                device,
                queue,
                queue->rx_head + index,
                &word0,
                &word1,
                NULL)) {
            validation_ok = false;
            break;
        }
        size_t chunk = payload_length - offset;
        if (chunk > buffer_size) {
            chunk = buffer_size;
        }
        if (!nic_dma_range_valid(device, word0, chunk)) {
            validation_ok = false;
            break;
        }
        offset += chunk;
    }
    if (!validation_ok) {
        device->statistics[NIC_STAT_RX_ERRORS]++;
        device->statistics[NIC_STAT_RX_DROPPED]++;
        raise_interrupt = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
        host_mutex_unlock(&device->lock);
        if (raise_interrupt && controller != NULL) {
            intc_raise(controller, INTC_LINE_NIC);
        }
        return;
    }

    bool write_ok = true;
    offset = 0;
    for (size_t index = 0; index < needed; index++) {
        uint64_t word0 = 0;
        uint64_t word1 = 0;
        uint64_t descriptor_address = 0;
        if (!nic_rx_read_descriptor_locked(
                device,
                queue,
                queue->rx_head + index,
                &word0,
                &word1,
                &descriptor_address)) {
            write_ok = false;
            break;
        }
        size_t chunk = payload_length - offset;
        if (chunk > buffer_size) {
            chunk = buffer_size;
        }
        if (!nic_dma_write(device, word0, payload + offset, chunk)) {
            write_ok = false;
            break;
        }
        bool eop = index + 1 == needed;
        uint64_t output_word1 = (uint64_t)chunk
            | (eop ? NIC_DESC_W1_EOP : 0ULL)
            | ((word1 & NIC_DESC_W1_RS) ? NIC_DESC_W1_RS : 0ULL)
            | (eop ? status_flags : 0ULL)
            | NIC_DESC_W1_DD;
        uint8_t status_bytes[8];
        nic_write_le64(status_bytes, output_word1);
        if (!nic_dma_write(device, descriptor_address + 8, status_bytes, sizeof(status_bytes))) {
            write_ok = false;
            break;
        }
        offset += chunk;
    }
    if (!write_ok) {
        device->statistics[NIC_STAT_RX_ERRORS]++;
        device->statistics[NIC_STAT_RX_DROPPED]++;
        raise_interrupt = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
        host_mutex_unlock(&device->lock);
        if (raise_interrupt && controller != NULL) {
            intc_raise(controller, INTC_LINE_NIC);
        }
        return;
    }
    __atomic_thread_fence(__ATOMIC_RELEASE);
    queue->rx_head += needed;
    device->statistics[NIC_STAT_RX_PACKETS]++;
    device->statistics[NIC_STAT_RX_BYTES] += payload_length;
    if (is_broadcast) {
        device->statistics[NIC_STAT_RX_BROADCAST]++;
    } else if (is_multicast) {
        device->statistics[NIC_STAT_RX_MULTICAST]++;
    } else {
        device->statistics[NIC_STAT_RX_UNICAST]++;
    }
    raise_interrupt = nic_request_cause_locked(device, NIC_INT_QUEUE_RX(0), &controller);
    host_mutex_unlock(&device->lock);
    if (raise_interrupt && controller != NULL) {
        intc_raise(controller, INTC_LINE_NIC);
    }
}
