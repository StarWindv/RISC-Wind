// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_internal.h"
#include "./nic_proto.h"

#include <string.h>

#define NIC_TX_FRAME_BUFFER_SIZE (NIC_MAX_FRAME_PAYLOAD + 8U)

static bool nic_tx_read_descriptor_locked(
    NicDevice_t *device,
    const NicQueue_t *queue,
    uint64_t position,
    uint64_t *word0,
    uint64_t *word1,
    uint64_t *descriptor_address
) {
    uint64_t index = position % queue->tx_count;
    uint64_t address = queue->tx_base + index * NIC_DESCRIPTOR_SIZE;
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

static bool nic_tx_write_descriptor_status_locked(
    NicDevice_t *device,
    uint64_t descriptor_address,
    uint64_t word1
) {
    uint8_t bytes[8];
    nic_write_le64(bytes, word1);
    return nic_dma_write(device, descriptor_address + 8, bytes, sizeof(bytes));
}

void nic_process_tx(NicDevice_t *device) {
    for (;;) {
        uint8_t frame[NIC_TX_FRAME_BUFFER_SIZE];
        size_t accumulated = 0;
        size_t wire_length = 0;
        bool frame_error = false;
        bool ring_error = false;
        bool saw_eop = false;
        bool rs_requested = false;
        uint64_t flags_word1 = 0;
        uint64_t frame_head = 0;
        uint64_t frame_end = 0;
        NicQueue_t *queue = &device->queues[0];

        host_mutex_lock(&device->lock);
        if ((device->control & NIC_CTRL_TX_ENABLE) == 0
            || (queue->tx_ctrl & NIC_QUEUE_CTRL_ENABLE) == 0) {
            host_mutex_unlock(&device->lock);
            break;
        }
        if (!nic_ring_valid(device, queue->tx_base, queue->tx_count)) {
            InterruptController_t *controller = NULL;
            bool raise = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
            host_mutex_unlock(&device->lock);
            if (raise && controller != NULL) {
                intc_raise(controller, INTC_LINE_NIC);
            }
            break;
        }
        uint64_t available = queue->tx_tail - queue->tx_head;
        if (available == 0) {
            host_mutex_unlock(&device->lock);
            break;
        }
        if (available > queue->tx_count) {
            InterruptController_t *controller = NULL;
            bool raise = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
            host_mutex_unlock(&device->lock);
            if (raise && controller != NULL) {
                intc_raise(controller, INTC_LINE_NIC);
            }
            break;
        }
        frame_head = queue->tx_head;
        uint64_t cursor = queue->tx_head;
        while (cursor != queue->tx_tail) {
            uint64_t word0 = 0;
            uint64_t word1 = 0;
            if (!nic_tx_read_descriptor_locked(device, queue, cursor, &word0, &word1, NULL)) {
                ring_error = true;
                break;
            }
            uint32_t length = (uint32_t)(word1 & NIC_DESC_W1_LEN_MASK);
            bool eop = (word1 & NIC_DESC_W1_EOP) != 0;
            if ((word1 & NIC_DESC_W1_RS) != 0) {
                rs_requested = true;
            }
            if (!frame_error) {
                if ((size_t)length > NIC_MAX_FRAME_PAYLOAD - accumulated) {
                    frame_error = true;
                } else if (!nic_dma_range_valid(device, word0, length)) {
                    frame_error = true;
                } else if (length != 0 && !nic_dma_read(device, word0, frame + accumulated, length)) {
                    frame_error = true;
                } else {
                    accumulated += length;
                    flags_word1 = word1;
                }
            }
            cursor++;
            if (eop) {
                saw_eop = true;
                break;
            }
        }
        if (ring_error) {
            InterruptController_t *controller = NULL;
            bool raise = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
            host_mutex_unlock(&device->lock);
            if (raise && controller != NULL) {
                intc_raise(controller, INTC_LINE_NIC);
            }
            break;
        }
        if (!saw_eop) {
            host_mutex_unlock(&device->lock);
            break;
        }
        frame_end = cursor;
        if (!frame_error && accumulated < NIC_ETHERNET_HEADER_SIZE) {
            frame_error = true;
        }
        if (!frame_error) {
            enum NicChecksumType checksum_type = (enum NicChecksumType)(
                (flags_word1 & NIC_DESC_W1_CSUM_TYPE_MASK) >> NIC_DESC_W1_CSUM_TYPE_SHIFT
            );
            if ((queue->csum_ctrl & NIC_CSUM_CTRL_TX_ENABLE) != 0
                && checksum_type != NIC_CHECKSUM_NONE) {
                uint32_t ip_offset = (uint32_t)(
                    (flags_word1 & NIC_DESC_W1_CSUM_START_MASK) >> NIC_DESC_W1_CSUM_START_SHIFT
                );
                uint32_t checksum_offset = (uint32_t)(
                    (flags_word1 & NIC_DESC_W1_CSUM_OFFSET_MASK) >> NIC_DESC_W1_CSUM_OFFSET_SHIFT
                );
                if (!nic_frame_insert_checksum(
                        frame,
                        accumulated,
                        checksum_type,
                        ip_offset,
                        checksum_offset)) {
                    frame_error = true;
                }
            }
        }
        if (!frame_error && (flags_word1 & NIC_DESC_W1_VLAN) != 0) {
            if (accumulated > NIC_MAX_FRAME_PAYLOAD - 4) {
                frame_error = true;
            } else {
                memmove(frame + 16, frame + 12, accumulated - 12);
                uint16_t tci = (uint16_t)(
                    (flags_word1 & NIC_DESC_W1_VLAN_TCI_MASK) >> NIC_DESC_W1_VLAN_TCI_SHIFT
                );
                nic_write_be16(frame + 12, NIC_ETHER_TYPE_VLAN);
                nic_write_be16(frame + 14, tci);
                accumulated += 4;
            }
        }
        if (!frame_error) {
            if (accumulated < NIC_MIN_FRAME_PAYLOAD) {
                memset(frame + accumulated, 0, NIC_MIN_FRAME_PAYLOAD - accumulated);
                accumulated = NIC_MIN_FRAME_PAYLOAD;
            }
            wire_length = accumulated + 4;
            nic_fcs_append(frame, accumulated);
        }
        bool descriptors_ok = true;
        for (uint64_t position = frame_head; position < frame_end; position++) {
            uint64_t word0 = 0;
            uint64_t word1 = 0;
            uint64_t descriptor_address = 0;
            if (!nic_tx_read_descriptor_locked(
                    device,
                    queue,
                    position,
                    &word0,
                    &word1,
                    &descriptor_address)) {
                descriptors_ok = false;
                break;
            }
            uint64_t status = word1 | NIC_DESC_W1_DD;
            if (frame_error) {
                status |= NIC_DESC_W1_ERR;
            }
            if (!nic_tx_write_descriptor_status_locked(device, descriptor_address, status)) {
                descriptors_ok = false;
                break;
            }
        }
        if (!descriptors_ok) {
            frame_error = true;
        }
        __atomic_thread_fence(__ATOMIC_RELEASE);
        queue->tx_head = frame_end;
        if (frame_error) {
            device->statistics[NIC_STAT_TX_ERRORS]++;
            InterruptController_t *controller = NULL;
            bool raise = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
            host_mutex_unlock(&device->lock);
            if (raise && controller != NULL) {
                intc_raise(controller, INTC_LINE_NIC);
            }
            continue;
        }
        NicBackend_t *backend = device->backend;
        bool link_up = device->link_up;
        host_mutex_unlock(&device->lock);

        bool sent = false;
        if (link_up && backend != NULL && backend->ops != NULL && backend->ops->transmit != NULL) {
            sent = backend->ops->transmit(backend->context, frame, wire_length);
        }
        InterruptController_t *controller = NULL;
        bool raise = false;
        host_mutex_lock(&device->lock);
        if (sent) {
            device->statistics[NIC_STAT_TX_PACKETS]++;
            device->statistics[NIC_STAT_TX_BYTES] += wire_length;
            if (rs_requested) {
                raise = nic_request_cause_locked(device, NIC_INT_QUEUE_TXDW(0), &controller);
            }
        } else {
            device->statistics[NIC_STAT_TX_DROPPED]++;
            raise = nic_request_cause_locked(device, NIC_INT_EERR, &controller);
        }
        host_mutex_unlock(&device->lock);
        if (raise && controller != NULL) {
            intc_raise(controller, INTC_LINE_NIC);
        }
    }
}
