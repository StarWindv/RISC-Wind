// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "../host_net.h"

#include "../../CPU/cpu.h"
#include "./nic.h"
#include "./nic_internal.h"
#include "./nic_proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "./nic_test_support.h"

static int failures = 0;

static void test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        failures++;
    }
}

static void test_registers_and_tables(Fixture_t *fixture) {
    uint64_t value = 0;
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_CAP, &value)
        && value == NIC_CAPABILITY_VALUE
        && (value & 0xFFULL) == NIC_QUEUE_COUNT,
        "capability register reports queue count");
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_MAC_ADDR, &value)
        && value == TEST_NIC_MAC,
        "MAC address register returns configured MAC");
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_STATUS, &value)
        && (value & NIC_STATUS_LINK_UP) != 0,
        "loopback backend reports link up");
    test_check(nic_reg_write(fixture, NIC_MMIO_REGISTER_CTRL, NIC_CTRL_WRITABLE_MASK)
        && nic_reg_read(fixture, NIC_MMIO_REGISTER_CTRL, &value)
        && value == NIC_CTRL_WRITABLE_MASK,
        "control register stores writable bits");
    test_check(!nic_reg_write(fixture, NIC_MMIO_REGISTER_STATUS, 0)
        && !nic_reg_write(fixture, NIC_MMIO_REGISTER_CAP, 0)
        && !nic_reg_write(fixture, NIC_MMIO_STATS_OFFSET, 0)
        && !nic_reg_read(fixture, NIC_MMIO_REGISTER_IMC, &value)
        && !nic_reg_read(fixture, NIC_MMIO_REGISTER_ICS, &value)
        && !nic_reg_read(fixture, NIC_MMIO_REGISTER_CTRL + 0x48ULL, &value)
        && !nic_reg_read(fixture, NIC_QUEUE_BLOCK_OFFSET + NIC_QUEUE_CONTROL_BLOCK_STRIDE, &value),
        "invalid register directions and reserved offsets are rejected");

    nic_reg_write(fixture, NIC_MMIO_UNICAST_TABLE_OFFSET + 8, UINT64_MAX);
    nic_reg_write(fixture, NIC_MMIO_MULTICAST_TABLE_OFFSET + 16, UINT64_MAX);
    nic_reg_write(fixture, NIC_MMIO_MULTICAST_HASH_OFFSET + 24, 0x0123456789ABCDEFULL);
    nic_reg_write(fixture, NIC_MMIO_VLAN_FILTER_OFFSET + 63 * 8, 0xFEDCBA9876543210ULL);
    uint64_t unicast = 0;
    uint64_t multicast = 0;
    uint64_t hash = 0;
    uint64_t vlan = 0;
    nic_reg_read(fixture, NIC_MMIO_UNICAST_TABLE_OFFSET + 8, &unicast);
    nic_reg_read(fixture, NIC_MMIO_MULTICAST_TABLE_OFFSET + 16, &multicast);
    nic_reg_read(fixture, NIC_MMIO_MULTICAST_HASH_OFFSET + 24, &hash);
    nic_reg_read(fixture, NIC_MMIO_VLAN_FILTER_OFFSET + 63 * 8, &vlan);
    test_check(unicast == 0xFFFFFFFFFFFFULL && multicast == 0xFFFFFFFFFFFFULL,
        "exact address tables store 48-bit MAC addresses");
    test_check(hash == 0x0123456789ABCDEFULL && vlan == 0xFEDCBA9876543210ULL,
        "multicast hash and VLAN filter tables are readable and writable");

    test_check(
        nic_multicast_hash_index(0x01005E000001ULL) == 38
            && nic_multicast_hash_index(0x01005E0000FBULL) == 123
            && nic_multicast_hash_index(0x333300000001ULL) == 162
            && nic_multicast_hash_index(0xFFFFFFFFFFFFULL) == 65,
        "multicast hash index matches IEEE 802.3 CRC-32 vectors"
    );

    nic_reg_write(fixture, NIC_MMIO_REGISTER_ICR, nic_interrupt_valid_mask());
    intc_clear_nic(fixture);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_ICS, NIC_INT_LSC | NIC_INT_EERR);
    uint64_t cause = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check(cause == (NIC_INT_LSC | NIC_INT_EERR) && !(intc_pending(fixture) & (1ULL << INTC_LINE_NIC)),
        "ICS latches causes while masked without an INTC edge");
    uint64_t cause_again = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause_again);
    test_check(cause_again == cause, "ICR read has no side effect");
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, NIC_INT_EERR);
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_IMS, &value) && value == NIC_INT_EERR
            && (intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0,
        "IMS unmask of latched cause raises INTC line");
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMC, NIC_INT_EERR);
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_IMS, &value) && value == 0,
        "IMC clears interrupt mask bits");
    nic_reg_write(fixture, NIC_MMIO_REGISTER_ICR, NIC_INT_LSC | NIC_INT_EERR);
    intc_clear_nic(fixture);
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause) && cause == 0,
        "ICR write clears latched causes");

    nic_reg_write(fixture, NIC_MMIO_REGISTER_ITR, 1234);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, NIC_INT_LSC);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_ICS, NIC_INT_LSC);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_CTRL, NIC_CTRL_RESET);
    test_check(nic_reg_read(fixture, NIC_MMIO_REGISTER_CTRL, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_REGISTER_IMS, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_REGISTER_ITR, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_REGISTER_MAC_ADDR, &value) && value == TEST_NIC_MAC
            && nic_reg_read(fixture, NIC_MMIO_UNICAST_TABLE_OFFSET + 8, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_VLAN_FILTER_OFFSET + 63 * 8, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_STATS_OFFSET, &value) && value == 0
            && nic_reg_read(fixture, NIC_MMIO_REGISTER_STATUS, &value)
            && (value & NIC_STATUS_LINK_UP) != 0,
        "CTRL.RESET clears device state while preserving MAC and link");
}

static void test_ring_validation(Fixture_t *fixture) {
    nic_reg_write(fixture, NIC_MMIO_REGISTER_CTRL, NIC_CTRL_RESET);
    test_check(!nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_CTRL, NIC_QUEUE_CTRL_ENABLE),
        "RX queue enable fails while ring count is zero");
    test_check(!nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BASE, 0x10008),
        "ring base rejects 16-byte misalignment");
    test_check(!nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, 7)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, 12)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, 8192)
            && nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, 8)
            && nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_COUNT, 4096),
        "ring descriptor count accepts powers of two in 8..4096 only");
    test_check(!nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BUF_SIZE, 0)
            && nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BUF_SIZE, 2048),
        "RX buffer size rejects zero");
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BASE, TEST_RX_RING_BASE);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_BASE, TEST_TX_RING_BASE);
    test_check(nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BASE, TEST_DMA_MMIO_BASE)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, 1)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_CTRL, NIC_QUEUE_CTRL_ENABLE),
        "ring overlapping MMIO window is rejected");
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, 16);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BASE, TEST_MEMORY_SIZE - 16);
    test_check(!nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_CTRL, NIC_QUEUE_CTRL_ENABLE),
        "queue enable rejects descriptor ring beyond memory_size");
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_BASE, TEST_RX_RING_BASE);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_COUNT, 8);
    uint64_t tail = 0;
    test_check(nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, 8)
            && nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, &tail)
            && tail == 8
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_TAIL, 9)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, 1),
        "RX tail enforces ring capacity while head is read-only");
    test_check(nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_RX_CTRL, NIC_QUEUE_CTRL_ENABLE),
        "valid RX queue configuration enables");
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_COUNT, 8);
    test_check(nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, 8)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, 9)
            && !nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_HEAD, 1),
        "TX tail enforces ring capacity while head is read-only");
}

static void test_loopback_frames(Fixture_t *fixture) {
    reset_and_configure(fixture, 16, 100, 16, 0);
    uint64_t rx_tail = post_rx_descriptors(fixture, 0, 8, 16, 128);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, NIC_INT_QUEUE_TXDW(0) | NIC_INT_QUEUE_RX(0));
    clear_nic_causes(fixture);

    uint8_t payload_a[86];
    fill_pattern(payload_a, sizeof(payload_a), 0x11);
    uint8_t frame_a[100];
    build_eth_frame(frame_a, TEST_NIC_MAC, TEST_PEER_MAC, 0x88B5, payload_a, sizeof(payload_a));
    tx_submit_single(fixture, 16, 256, frame_a, sizeof(frame_a), NIC_DESC_W1_EOP | NIC_DESC_W1_RS);

    uint64_t tx_head = 0;
    uint64_t rx_head = 0;
    uint64_t tx0 = 0;
    uint64_t tx1 = 0;
    uint64_t rx0 = 0;
    uint64_t rx1 = 0;
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_TX_HEAD, &tx_head);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    read_descriptor(fixture, TEST_TX_RING_BASE, &tx0, &tx1);
    read_descriptor(fixture, TEST_RX_RING_BASE, &rx0, &rx1);
    uint8_t received[100];
    read_memory(fixture, TEST_RX_BUFFER_BASE, received, sizeof(received));
    test_check(tx_head == 1 && (tx1 & NIC_DESC_W1_DD) != 0 && (tx1 & NIC_DESC_W1_ERR) == 0,
        "single TX descriptor completes with DD");
    test_check(rx_head == 1 && rx0 == TEST_RX_BUFFER_BASE
            && (rx1 & NIC_DESC_W1_LEN_MASK) == 100
            && (rx1 & NIC_DESC_W1_EOP) != 0
            && (rx1 & NIC_DESC_W1_DD) != 0
            && memcmp(received, frame_a, sizeof(frame_a)) == 0,
        "loopback frame is delivered to RX descriptor and buffer");
    test_check(nic_statistic(fixture, NIC_STAT_TX_PACKETS) == 1
            && nic_statistic(fixture, NIC_STAT_TX_BYTES) == 104
            && nic_statistic(fixture, NIC_STAT_RX_PACKETS) == 1
            && nic_statistic(fixture, NIC_STAT_RX_BYTES) == 100
            && nic_statistic(fixture, NIC_STAT_RX_UNICAST) == 1,
        "TX/RX byte and packet statistics update");
    uint64_t cause = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check(cause == (NIC_INT_QUEUE_TXDW(0) | NIC_INT_QUEUE_RX(0))
            && (intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0,
        "TXDW and RX causes raise NIC interrupt line");
    clear_nic_causes(fixture);

    uint8_t frame_b[70];
    fill_pattern(frame_b, sizeof(frame_b), 0x31);
    frame_b[0] = (uint8_t)(TEST_NIC_MAC >> 40);
    frame_b[1] = (uint8_t)(TEST_NIC_MAC >> 32);
    frame_b[2] = (uint8_t)(TEST_NIC_MAC >> 24);
    frame_b[3] = (uint8_t)(TEST_NIC_MAC >> 16);
    frame_b[4] = (uint8_t)(TEST_NIC_MAC >> 8);
    frame_b[5] = (uint8_t)(TEST_NIC_MAC);
    uint64_t tail = 1;
    tail = tx_descriptor_at(fixture, 1, 16, 256, frame_b, 14, NIC_DESC_W1_RS);
    tail = tx_descriptor_at(fixture, 2, 16, 256, frame_b + 14, 20, 0);
    tail = tx_descriptor_at(fixture, 3, 16, 256, frame_b + 34, 36, NIC_DESC_W1_EOP);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, tail);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_TX_HEAD, &tx_head);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    bool desc_done = true;
    for (uint64_t position = 1; position <= 3; position++) {
        uint64_t w0 = 0;
        uint64_t w1 = 0;
        read_descriptor(fixture, TEST_TX_RING_BASE + position * 16, &w0, &w1);
        if ((w1 & NIC_DESC_W1_DD) == 0 || (w1 & NIC_DESC_W1_ERR) != 0) {
            desc_done = false;
        }
    }
    uint8_t received_b[70];
    read_descriptor(fixture, TEST_RX_RING_BASE + 16, &rx0, &rx1);
    read_memory(fixture, TEST_RX_BUFFER_BASE + 128, received_b, sizeof(received_b));
    test_check(tx_head == 4 && desc_done && rx_head == 2
            && (rx1 & NIC_DESC_W1_LEN_MASK) == 70
            && memcmp(received_b, frame_b, sizeof(frame_b)) == 0
            && nic_statistic(fixture, NIC_STAT_TX_PACKETS) == 2
            && nic_statistic(fixture, NIC_STAT_TX_BYTES) == 178
            && nic_statistic(fixture, NIC_STAT_RX_BYTES) == 170,
        "multiple TX descriptors aggregate into one loopback frame");
    clear_nic_causes(fixture);

    uint8_t frame_c[20];
    build_eth_frame(frame_c, TEST_NIC_MAC, TEST_PEER_MAC, 0x88B5, frame_c, 0);
    fill_pattern(frame_c + 14, 6, 0x55);
    tx_submit_single(fixture, 16, 256, frame_c, sizeof(frame_c), NIC_DESC_W1_EOP);
    uint8_t received_c[60];
    read_descriptor(fixture, TEST_RX_RING_BASE + 32, &rx0, &rx1);
    read_memory(fixture, TEST_RX_BUFFER_BASE + 256, received_c, sizeof(received_c));
    bool padded_zero = true;
    for (size_t index = 20; index < 60; index++) {
        if (received_c[index] != 0) {
            padded_zero = false;
        }
    }
    test_check((rx1 & NIC_DESC_W1_LEN_MASK) == 60 && padded_zero
            && memcmp(received_c, frame_c, 20) == 0
            && nic_statistic(fixture, NIC_STAT_TX_BYTES) == 242
            && nic_statistic(fixture, NIC_STAT_RX_BYTES) == 230,
        "short TX frame is padded to 60 bytes and FCS stripped on RX");
    (void)rx_tail;
}

static void test_scatter_and_overrun(Fixture_t *fixture) {
    reset_and_configure(fixture, 8, 30, 8, 0);
    uint64_t rx_tail = post_rx_descriptors(fixture, 0, 8, 8, 64);
    clear_nic_causes(fixture);

    uint8_t frame[70];
    fill_pattern(frame, sizeof(frame), 0x23);
    write_mac(frame, TEST_NIC_MAC);
    tx_submit_single(fixture, 8, 256, frame, sizeof(frame), NIC_DESC_W1_EOP);
    uint64_t rx_head = 0;
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    uint8_t reassembled[70];
    size_t offset = 0;
    uint32_t expected_lengths[3] = { 30, 30, 10 };
    bool scatter_ok = rx_head == 3;
    for (uint32_t index = 0; index < 3 && scatter_ok; index++) {
        uint64_t w0 = 0;
        uint64_t w1 = 0;
        read_descriptor(fixture, TEST_RX_RING_BASE + (uint64_t)index * 16, &w0, &w1);
        if ((w1 & NIC_DESC_W1_LEN_MASK) != expected_lengths[index]
            || ((w1 & NIC_DESC_W1_EOP) != 0) != (index == 2)
            || (w1 & NIC_DESC_W1_DD) == 0) {
            scatter_ok = false;
            break;
        }
        read_memory(fixture, w0, reassembled + offset, expected_lengths[index]);
        offset += expected_lengths[index];
    }
    test_check(scatter_ok && memcmp(reassembled, frame, sizeof(frame)) == 0,
        "RX frame scatters across multiple descriptors with EOP on the last");

    clear_nic_causes(fixture);
    uint8_t big_frame[200];
    fill_pattern(big_frame, sizeof(big_frame), 0x47);
    write_mac(big_frame, TEST_NIC_MAC);
    tx_submit_single(fixture, 8, 256, big_frame, sizeof(big_frame), NIC_DESC_W1_EOP);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    uint64_t cause = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    uint64_t w0 = 0;
    uint64_t w1 = 0;
    read_descriptor(fixture, TEST_RX_RING_BASE + 3 * 16, &w0, &w1);
    test_check(rx_head == 3 && (cause & NIC_INT_QUEUE_RXO(0)) != 0
            && nic_statistic(fixture, NIC_STAT_RX_DROPPED) == 1
            && (w1 & NIC_DESC_W1_DD) == 0,
        "RX overrun without enough descriptors raises RXO and drops frame");

    rx_tail = post_rx_descriptors(fixture, 8, 3, 8, 64);
    clear_nic_causes(fixture);
    tx_submit_single(fixture, 8, 256, big_frame, sizeof(big_frame), NIC_DESC_W1_EOP);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    uint8_t big_received[200];
    offset = 0;
    bool big_ok = rx_head == 10;
    for (uint32_t index = 0; index < 7 && big_ok; index++) {
        uint64_t position = 3 + index;
        uint32_t slot = (uint32_t)(position % 8);
        read_descriptor(fixture, TEST_RX_RING_BASE + (uint64_t)slot * 16, &w0, &w1);
        uint32_t expected = (index < 6) ? 30U : 20U;
        if ((w1 & NIC_DESC_W1_LEN_MASK) != expected
            || ((w1 & NIC_DESC_W1_EOP) != 0) != (index == 6)
            || (w1 & NIC_DESC_W1_DD) == 0) {
            big_ok = false;
            break;
        }
        read_memory(fixture, w0, big_received + offset, expected);
        offset += expected;
    }
    test_check(big_ok && memcmp(big_received, big_frame, sizeof(big_frame)) == 0,
        "RX scatters large frame after descriptors are replenished");
    test_check(nic_statistic(fixture, NIC_STAT_RX_PACKETS) == 2
            && nic_statistic(fixture, NIC_STAT_RX_BYTES) == 270,
        "scatter RX statistics count delivered frames");
    (void)rx_tail;
}

static bool attempt_filter_frame(Fixture_t *fixture, const uint8_t *frame, size_t length, bool send_rs) {
    uint64_t before = 0;
    uint64_t after = 0;
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &before);
    tx_submit_single(
        fixture,
        16,
        256,
        frame,
        length,
        NIC_DESC_W1_EOP | (send_rs ? NIC_DESC_W1_RS : 0)
    );
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &after);
    clear_nic_causes(fixture);
    return after == before + 1;
}

static void test_filtering(Fixture_t *fixture) {
    reset_and_configure(fixture, 16, 256, 16, 0);
    post_rx_descriptors(fixture, 0, 16, 16, 256);
    clear_nic_causes(fixture);

    uint8_t payload[60];
    fill_pattern(payload, sizeof(payload), 0x71);
    uint8_t frame[74];
    uint64_t other_unicast = 0x0200000000AAULL;
    build_eth_frame(frame, other_unicast, TEST_PEER_MAC, 0x88B5, payload, sizeof(payload));
    test_check(!attempt_filter_frame(fixture, frame, sizeof(frame), false)
            && nic_statistic(fixture, NIC_STAT_RX_DROPPED) == 1,
        "unknown unicast destination is filtered by default");
    nic_reg_write(fixture, NIC_MMIO_UNICAST_TABLE_OFFSET, other_unicast);
    test_check(attempt_filter_frame(fixture, frame, sizeof(frame), false)
            && nic_statistic(fixture, NIC_STAT_RX_UNICAST) == 1,
        "unicast exact address table admits matching destination");
    nic_reg_write(fixture, NIC_MMIO_UNICAST_TABLE_OFFSET, 0);

    build_eth_frame(frame, 0xFFFFFFFFFFFFULL, TEST_PEER_MAC, 0x88B5, payload, sizeof(payload));
    test_check(!attempt_filter_frame(fixture, frame, sizeof(frame), false),
        "broadcast is filtered when broadcast switch is off");
    set_ctrl(fixture, NIC_CTRL_BROADCAST);
    test_check(attempt_filter_frame(fixture, frame, sizeof(frame), false)
            && nic_statistic(fixture, NIC_STAT_RX_BROADCAST) == 1,
        "broadcast switch admits broadcast frames");
    set_ctrl(fixture, 0);

    uint64_t multicast_a = 0x01005E000001ULL;
    build_eth_frame(frame, multicast_a, TEST_PEER_MAC, 0x88B5, payload, sizeof(payload));
    test_check(!attempt_filter_frame(fixture, frame, sizeof(frame), false),
        "multicast is filtered when no hash or table entry exists");
    nic_reg_write(fixture, NIC_MMIO_MULTICAST_HASH_OFFSET, 1ULL << 38);
    test_check(attempt_filter_frame(fixture, frame, sizeof(frame), false)
            && nic_statistic(fixture, NIC_STAT_RX_MULTICAST) == 1,
        "multicast hash bit (vector index 38) admits multicast frame");
    nic_reg_write(fixture, NIC_MMIO_MULTICAST_HASH_OFFSET, 0);
    nic_reg_write(fixture, NIC_MMIO_MULTICAST_TABLE_OFFSET, multicast_a);
    test_check(attempt_filter_frame(fixture, frame, sizeof(frame), false)
            && nic_statistic(fixture, NIC_STAT_RX_MULTICAST) == 2,
        "multicast exact address table admits multicast frame");
    set_ctrl(fixture, NIC_CTRL_ALL_MULTICAST);
    build_eth_frame(frame, 0x333300000001ULL, TEST_PEER_MAC, 0x88B5, payload, sizeof(payload));
    test_check(attempt_filter_frame(fixture, frame, sizeof(frame), false)
            && nic_statistic(fixture, NIC_STAT_RX_MULTICAST) == 3,
        "all-multicast switch admits arbitrary multicast");
    set_ctrl(fixture, NIC_CTRL_PROMISCUOUS);
    build_eth_frame(frame, 0x001122334455ULL, TEST_PEER_MAC, 0x88B5, payload, sizeof(payload));
    test_check(attempt_filter_frame(fixture, frame, sizeof(frame), false),
        "promiscuous mode admits arbitrary unicast");
    set_ctrl(fixture, 0);
}

static void test_vlan(Fixture_t *fixture) {
    reset_and_configure(
        fixture,
        16,
        256,
        16,
        NIC_CTRL_VLAN_STRIP | NIC_CTRL_VLAN_FILTER
    );
    post_rx_descriptors(fixture, 0, 16, 16, 256);
    clear_nic_causes(fixture);
    nic_reg_write(fixture, NIC_MMIO_VLAN_FILTER_OFFSET + 1 * 8, 1ULL << 36);

    uint8_t payload[60];
    fill_pattern(payload, sizeof(payload), 0x91);
    uint8_t untagged[74];
    build_eth_frame(untagged, TEST_NIC_MAC, TEST_PEER_MAC, 0x88B5, payload, sizeof(payload));
    uint64_t vlan_flags = NIC_DESC_W1_VLAN | ((uint64_t)100ULL << NIC_DESC_W1_VLAN_TCI_SHIFT);
    tx_submit_single(
        fixture,
        16,
        256,
        untagged,
        sizeof(untagged),
        NIC_DESC_W1_EOP | vlan_flags
    );
    uint64_t rx0 = 0;
    uint64_t rx1 = 0;
    uint8_t received[256];
    read_descriptor(fixture, TEST_RX_RING_BASE, &rx0, &rx1);
    read_memory(fixture, TEST_RX_BUFFER_BASE, received, sizeof(received));
    test_check((rx1 & NIC_DESC_W1_LEN_MASK) == 74
            && (rx1 & NIC_DESC_W1_EOP) != 0
            && (rx1 & NIC_DESC_W1_DD) != 0
            && (rx1 & NIC_DESC_W1_VLAN) != 0
            && (rx1 & NIC_DESC_W1_VLAN_STRIPPED) != 0
            && ((rx1 & NIC_DESC_W1_VLAN_TCI_MASK) >> NIC_DESC_W1_VLAN_TCI_SHIFT) == 100
            && memcmp(received, untagged, sizeof(untagged)) == 0
            && nic_statistic(fixture, NIC_STAT_TX_BYTES) == 82,
        "TX inserts 802.1Q tag and RX filters, strips and reports it");

    uint8_t tagged[78];
    build_vlan_frame(tagged, TEST_NIC_MAC, TEST_PEER_MAC, 100, 0x88B5, payload, sizeof(payload));
    nic_reg_write(fixture, NIC_MMIO_VLAN_FILTER_OFFSET + 1 * 8, 0);
    uint64_t dropped_before = nic_statistic(fixture, NIC_STAT_RX_DROPPED);
    test_check(!attempt_filter_frame(fixture, tagged, sizeof(tagged), false)
            && nic_statistic(fixture, NIC_STAT_RX_DROPPED) == dropped_before + 1,
        "VLAN filter drops tag whose bit is clear");
    nic_reg_write(fixture, NIC_MMIO_VLAN_FILTER_OFFSET + 1 * 8, 1ULL << 36);
    test_check(attempt_filter_frame(fixture, tagged, sizeof(tagged), false),
        "VLAN filter admits tag whose bitmap bit is set");

    nic_reg_write(fixture, NIC_MMIO_VLAN_FILTER_OFFSET, 0);
    uint64_t untagged_dropped = nic_statistic(fixture, NIC_STAT_RX_DROPPED);
    test_check(!attempt_filter_frame(fixture, untagged, sizeof(untagged), false)
            && nic_statistic(fixture, NIC_STAT_RX_DROPPED) == untagged_dropped + 1,
        "VLAN filter applies VID 0 bitmap to untagged frames");
    nic_reg_write(fixture, NIC_MMIO_VLAN_FILTER_OFFSET, 1ULL);

    set_ctrl(fixture, NIC_CTRL_VLAN_FILTER);
    uint64_t before = 0;
    uint64_t after = 0;
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &before);
    tx_submit_single(fixture, 16, 256, tagged, sizeof(tagged), NIC_DESC_W1_EOP);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &after);
    uint64_t slot = before % 16;
    read_descriptor(fixture, TEST_RX_RING_BASE + slot * 16, &rx0, &rx1);
    read_memory(fixture, rx0, received, sizeof(received));
    bool tag_preserved = (received[12] == 0x81 && received[13] == 0x00
        && (rx1 & NIC_DESC_W1_VLAN_STRIPPED) == 0
        && (rx1 & NIC_DESC_W1_VLAN) != 0
        && (rx1 & NIC_DESC_W1_LEN_MASK) == 78
        && memcmp(received, tagged, sizeof(tagged)) == 0);
    test_check(after == before + 1 && tag_preserved,
        "VLAN strip disabled preserves tag while reporting it");
    clear_nic_causes(fixture);
}

static void build_ipv4_udp_frame(uint8_t *frame, size_t *length_out) {
    uint8_t payload[4] = { 'A', 'B', 'C', 'D' };
    size_t length = build_eth_frame(frame, TEST_NIC_MAC, TEST_PEER_MAC, 0x0800, payload, 0);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 32);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, 32);
    nic_write_be16(ip + 4, 0x1234);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 17;
    nic_write_be32(ip + 12, 0xC0A84C02U);
    nic_write_be32(ip + 16, 0xC0A84C01U);
    uint8_t *udp = ip + 20;
    nic_write_be16(udp, 1234);
    nic_write_be16(udp + 2, 53);
    nic_write_be16(udp + 4, 12);
    nic_write_be16(udp + 6, 0);
    memcpy(udp + 8, payload, 4);
    length = 14 + 32;
    *length_out = length;
}

static void build_ipv4_tcp_frame(uint8_t *frame, size_t *length_out) {
    uint8_t payload[4] = { 'T', 'C', 'P', '!' };
    uint8_t scratch[4] = { 0 };
    size_t length = build_eth_frame(frame, TEST_NIC_MAC, TEST_PEER_MAC, 0x0800, scratch, 0);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 44);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, 44);
    nic_write_be16(ip + 4, 0x4321);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 6;
    nic_write_be32(ip + 12, 0xC0A84C02U);
    nic_write_be32(ip + 16, 0xC0A84C01U);
    uint8_t *tcp = ip + 20;
    nic_write_be16(tcp, 40000);
    nic_write_be16(tcp + 2, 80);
    nic_write_be32(tcp + 4, 0x11223344U);
    nic_write_be32(tcp + 8, 0);
    tcp[12] = 0x50;
    tcp[13] = 0x10;
    nic_write_be16(tcp + 14, 4096);
    memcpy(tcp + 20, payload, 4);
    length = 14 + 44;
    *length_out = length;
}

static void test_checksum_offload(Fixture_t *fixture) {
    reset_and_configure(fixture, 16, 256, 16, 0);
    post_rx_descriptors(fixture, 0, 16, 16, 256);
    clear_nic_causes(fixture);
    nic_queue_write(
        fixture,
        NIC_QUEUE_MMIO_OFFSET_CSUM_CTRL,
        NIC_CSUM_CTRL_TX_ENABLE | NIC_CSUM_CTRL_RX_ENABLE
    );

    uint8_t frame[64];
    size_t frame_length = 0;
    build_ipv4_udp_frame(frame, &frame_length);
    uint64_t flags = NIC_DESC_W1_EOP
        | ((uint64_t)NIC_CHECKSUM_UDP << NIC_DESC_W1_CSUM_TYPE_SHIFT)
        | (14ULL << NIC_DESC_W1_CSUM_START_SHIFT)
        | (40ULL << NIC_DESC_W1_CSUM_OFFSET_SHIFT);
    tx_submit_single(fixture, 16, 256, frame, frame_length, flags);
    uint64_t rx0 = 0;
    uint64_t rx1 = 0;
    uint8_t received[256];
    read_descriptor(fixture, TEST_RX_RING_BASE, &rx0, &rx1);
    read_memory(fixture, rx0, received, 60);
    uint16_t ip_checksum = nic_read_be16(received + 24);
    uint16_t udp_checksum = nic_read_be16(received + 40);
    test_check((rx1 & NIC_DESC_W1_CSUM_OK) != 0 && (rx1 & NIC_DESC_W1_CSUM_ERR) == 0
            && ip_checksum != 0 && udp_checksum != 0
            && nic_frame_verify_checksum(received, 60) == NIC_CHECKSUM_STATUS_GOOD,
        "TX UDP checksum offload fills IP and UDP checksums and RX reports good");

    frame_length = 0;
    build_ipv4_tcp_frame(frame, &frame_length);
    flags = NIC_DESC_W1_EOP
        | ((uint64_t)NIC_CHECKSUM_TCP << NIC_DESC_W1_CSUM_TYPE_SHIFT)
        | (14ULL << NIC_DESC_W1_CSUM_START_SHIFT)
        | (50ULL << NIC_DESC_W1_CSUM_OFFSET_SHIFT);
    tx_submit_single(fixture, 16, 256, frame, frame_length, flags);
    read_descriptor(fixture, TEST_RX_RING_BASE + 16, &rx0, &rx1);
    read_memory(fixture, rx0, received, 60);
    test_check((rx1 & NIC_DESC_W1_CSUM_OK) != 0 && (rx1 & NIC_DESC_W1_CSUM_ERR) == 0
            && nic_read_be16(received + 50) != 0
            && nic_frame_verify_checksum(received, 60) == NIC_CHECKSUM_STATUS_GOOD,
        "TX TCP checksum offload produces valid TCP and IP checksums");

    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_CSUM_CTRL, NIC_CSUM_CTRL_RX_ENABLE);
    frame_length = 0;
    build_ipv4_udp_frame(frame, &frame_length);
    flags = NIC_DESC_W1_EOP
        | ((uint64_t)NIC_CHECKSUM_UDP << NIC_DESC_W1_CSUM_TYPE_SHIFT)
        | (14ULL << NIC_DESC_W1_CSUM_START_SHIFT)
        | (40ULL << NIC_DESC_W1_CSUM_OFFSET_SHIFT);
    tx_submit_single(fixture, 16, 256, frame, frame_length, flags);
    read_descriptor(fixture, TEST_RX_RING_BASE + 32, &rx0, &rx1);
    read_memory(fixture, rx0, received, 60);
    test_check((rx1 & NIC_DESC_W1_CSUM_ERR) != 0 && (rx1 & NIC_DESC_W1_CSUM_OK) == 0
            && nic_frame_verify_checksum(received, 60) == NIC_CHECKSUM_STATUS_BAD,
        "RX checksum verification reports bad checksums when TX offload is disabled");

    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_CSUM_CTRL, 0);
    frame_length = 0;
    build_ipv4_udp_frame(frame, &frame_length);
    test_check(nic_frame_insert_checksum(frame, frame_length, NIC_CHECKSUM_UDP, 14, 40),
        "software computes valid reference UDP checksums");
    tx_submit_single(fixture, 16, 256, frame, frame_length, NIC_DESC_W1_EOP);
    read_descriptor(fixture, TEST_RX_RING_BASE + 48, &rx0, &rx1);
    test_check((rx1 & (NIC_DESC_W1_CSUM_OK | NIC_DESC_W1_CSUM_ERR)) == 0,
        "RX checksum reporting stays silent when RX offload is disabled");

    uint8_t ipv6[14 + 40 + 12];
    memset(ipv6, 0, sizeof(ipv6));
    write_mac(ipv6, TEST_NIC_MAC);
    write_mac(ipv6 + 6, TEST_PEER_MAC);
    nic_write_be16(ipv6 + 12, NIC_ETHER_TYPE_IPV6);
    ipv6[14] = 0x60;
    nic_write_be16(ipv6 + 14 + 4, 12);
    ipv6[14 + 6] = 17;
    ipv6[14 + 7] = 64;
    for (size_t index = 0; index < 16; index++) {
        ipv6[14 + 8 + index] = (uint8_t)(index + 1);
        ipv6[14 + 24 + index] = (uint8_t)(0xF0 - index);
    }
    nic_write_be16(ipv6 + 14 + 40, 5555);
    nic_write_be16(ipv6 + 14 + 40 + 2, 53);
    nic_write_be16(ipv6 + 14 + 40 + 4, 12);
    nic_write_be16(ipv6 + 14 + 40 + 8, 0xBEEF);
    test_check(nic_frame_insert_checksum(ipv6, sizeof(ipv6), NIC_CHECKSUM_UDP, 14, 14 + 40 + 6)
            && nic_frame_verify_checksum(ipv6, sizeof(ipv6)) == NIC_CHECKSUM_STATUS_GOOD,
        "IPv6 pseudo-header UDP checksum offload verifies cleanly");
    ipv6[14 + 40 + 8] ^= 0x01;
    test_check(nic_frame_verify_checksum(ipv6, sizeof(ipv6)) == NIC_CHECKSUM_STATUS_BAD,
        "IPv6 checksum verification detects corruption");
}

static void test_dma_errors_and_incomplete(Fixture_t *fixture) {
    reset_and_configure(fixture, 8, 256, 8, 0);
    post_rx_descriptors(fixture, 0, 8, 8, 256);
    clear_nic_causes(fixture);

    uint8_t frame[60];
    fill_pattern(frame, sizeof(frame), 0x13);
    write_mac(frame, TEST_NIC_MAC);
    uint64_t tail = 0;
    uint64_t desc_addr = TEST_TX_RING_BASE;
    write_descriptor(fixture, desc_addr, TEST_MEMORY_SIZE - 16, 0x20 | NIC_DESC_W1_EOP);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, 1);
    uint64_t w0 = 0;
    uint64_t w1 = 0;
    read_descriptor(fixture, desc_addr, &w0, &w1);
    uint64_t cause = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check((w1 & NIC_DESC_W1_DD) != 0 && (w1 & NIC_DESC_W1_ERR) != 0
            && (cause & NIC_INT_EERR) != 0
            && nic_statistic(fixture, NIC_STAT_TX_ERRORS) == 1
            && nic_statistic(fixture, NIC_STAT_TX_PACKETS) == 0,
        "TX DMA range beyond memory_size fails descriptor with ERR and EERR");
    clear_nic_causes(fixture);

    write_descriptor(fixture, TEST_TX_RING_BASE + 16, TEST_DMA_MMIO_BASE - 16, 0x20 | NIC_DESC_W1_EOP);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, 2);
    read_descriptor(fixture, TEST_TX_RING_BASE + 16, &w0, &w1);
    test_check((w1 & NIC_DESC_W1_DD) != 0 && (w1 & NIC_DESC_W1_ERR) != 0
            && nic_statistic(fixture, NIC_STAT_TX_ERRORS) == 2,
        "TX DMA range intersecting MMIO fails descriptor");
    clear_nic_causes(fixture);

    tail = tx_descriptor_at(fixture, 2, 8, 256, frame, 1600, NIC_DESC_W1_EOP);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, tail);
    read_descriptor(fixture, TEST_TX_RING_BASE + 32, &w0, &w1);
    test_check((w1 & NIC_DESC_W1_DD) != 0 && (w1 & NIC_DESC_W1_ERR) != 0
            && nic_statistic(fixture, NIC_STAT_TX_ERRORS) == 3,
        "TX frame longer than maximum payload fails with ERR");
    clear_nic_causes(fixture);

    uint64_t tx_head = 0;
    tx_descriptor_at(fixture, 3, 8, 256, frame, 14, 0);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, 4);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_TX_HEAD, &tx_head);
    read_descriptor(fixture, TEST_TX_RING_BASE + 48, &w0, &w1);
    test_check(tx_head == 3 && (w1 & NIC_DESC_W1_DD) == 0,
        "frame without EOP stays pending without advancing TX head");
    tx_descriptor_at(fixture, 4, 8, 256, frame + 14, 46, NIC_DESC_W1_EOP);
    nic_queue_write(fixture, NIC_QUEUE_MMIO_OFFSET_TX_TAIL, 5);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_TX_HEAD, &tx_head);
    uint64_t rx_head = 0;
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    test_check(tx_head == 5 && rx_head == 1
            && nic_statistic(fixture, NIC_STAT_TX_PACKETS) == 1
            && nic_statistic(fixture, NIC_STAT_TX_BYTES) == 64,
        "publishing EOP later completes aggregated frame");
    clear_nic_causes(fixture);

    write_descriptor(fixture, TEST_RX_RING_BASE + 16, TEST_MEMORY_SIZE - 16, 0);
    tx_submit_single(fixture, 8, 256, frame, sizeof(frame), NIC_DESC_W1_EOP);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check(rx_head == 1 && (cause & NIC_INT_EERR) != 0
            && nic_statistic(fixture, NIC_STAT_RX_ERRORS) == 1
            && nic_statistic(fixture, NIC_STAT_RX_DROPPED) == 1,
        "RX buffer DMA range error drops frame and raises EERR");
    clear_nic_causes(fixture);
    write_descriptor(fixture, TEST_RX_RING_BASE + 16, TEST_RX_BUFFER_BASE + 256, 0);
    tx_submit_single(fixture, 8, 256, frame, sizeof(frame), NIC_DESC_W1_EOP);
    nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &rx_head);
    test_check(rx_head == 2 && nic_statistic(fixture, NIC_STAT_RX_PACKETS) == 2,
        "RX retries successfully after descriptor buffer is repaired");
    clear_nic_causes(fixture);
}

static void test_interrupts_and_throttle(Fixture_t *fixture) {
    reset_and_configure(fixture, 8, 256, 8, 0);
    post_rx_descriptors(fixture, 0, 8, 8, 256);
    clear_nic_causes(fixture);
    uint8_t frame[60];
    fill_pattern(frame, sizeof(frame), 0x67);
    write_mac(frame, TEST_NIC_MAC);

    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, 0);
    tx_submit_single(fixture, 8, 256, frame, sizeof(frame), NIC_DESC_W1_EOP | NIC_DESC_W1_RS);
    uint64_t cause = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check(cause == (NIC_INT_QUEUE_TXDW(0) | NIC_INT_QUEUE_RX(0))
            && (intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) == 0,
        "masked causes latch in ICR without raising INTC");
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, NIC_INT_QUEUE_TXDW(0) | NIC_INT_QUEUE_RX(0));
    test_check((intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0,
        "unmasking latched causes raises NIC INTC edge");
    clear_nic_causes(fixture);

    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, NIC_INT_QUEUE_RX(0));
    nic_reg_write(fixture, NIC_MMIO_REGISTER_ITR, 50000);
    clear_nic_causes(fixture);
    tx_submit_single(fixture, 8, 256, frame, sizeof(frame), NIC_DESC_W1_EOP);
    bool immediate = (intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0;
    bool throttled_arrived = false;
    for (int attempt = 0; attempt < 1000; attempt++) {
        if ((intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0) {
            throttled_arrived = true;
            break;
        }
        host_sleep_ms(1);
    }
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check(!immediate && throttled_arrived && (cause & NIC_INT_QUEUE_RX(0)) != 0,
        "ITR delays and coalesces interrupt edge into throttle timer");
    clear_nic_causes(fixture);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_ITR, 0);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, NIC_INT_LSC);

    nic_device_notify_link(&fixture->nic, false);
    uint64_t status = 0;
    nic_reg_read(fixture, NIC_MMIO_REGISTER_STATUS, &status);
    nic_reg_read(fixture, NIC_MMIO_REGISTER_ICR, &cause);
    test_check((status & NIC_STATUS_LINK_UP) == 0
            && (cause & NIC_INT_LSC) != 0
            && (intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0,
        "link state change updates STATUS and raises LSC");
    clear_nic_causes(fixture);
    nic_device_notify_link(&fixture->nic, true);
    test_check((intc_pending(fixture) & (1ULL << INTC_LINE_NIC)) != 0,
        "link restoration raises LSC edge");
    clear_nic_causes(fixture);
    nic_reg_write(fixture, NIC_MMIO_REGISTER_IMS, 0);
}

static bool vnet_wait_for_rx_head(Fixture_t *fixture, uint64_t expected, int attempts) {
    for (int index = 0; index < attempts; index++) {
        uint64_t head = 0;
        nic_queue_read(fixture, NIC_QUEUE_MMIO_OFFSET_RX_HEAD, &head);
        if (head >= expected) {
            return true;
        }
        host_sleep_ms(1);
    }
    return false;
}

static void test_udp_vnet(void) {
    test_check(host_net_startup(), "socket startup for vnet test");
    SOCKET host_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in host_address;
    memset(&host_address, 0, sizeof(host_address));
    host_address.sin_family = AF_INET;
    host_address.sin_addr.s_addr = htonl(0x7F000001U);
    host_address.sin_port = 0;
    bool host_ready = host_socket != INVALID_SOCKET
        && bind(host_socket, (const struct sockaddr *)&host_address, (int)sizeof(host_address)) == 0;
    host_socklen_t host_address_length = (host_socklen_t)sizeof(host_address);
    if (host_ready) {
        getsockname(host_socket, (struct sockaddr *)&host_address, &host_address_length);
    }
    uint16_t host_port = ntohs(host_address.sin_port);
    test_check(host_ready && host_port != 0, "host UDP endpoint binds ephemeral port");

    Fixture_t fixture;
    test_check(fixture_setup(&fixture), "init fixture for udp vnet test");
    uint16_t vnet_port = 0;
    for (uint16_t candidate = 41236; candidate < 41246; candidate++) {
        if (nic_backend_udp_vnet_init(
                &fixture.backend,
                0x7F000001U,
                candidate,
                0x7F000001U,
                host_port,
                true)) {
            fixture.backend_initialized = true;
            vnet_port = candidate;
            break;
        }
    }
    test_check(vnet_port != 0, "udp vnet backend binds configured port");
    if (vnet_port == 0) {
        fixture_teardown(&fixture);
        closesocket(host_socket);
        host_net_cleanup();
        return;
    }
    nic_device_attach_backend(&fixture.nic, &fixture.backend);

    NicBackend_t conflict;
    test_check(
        !nic_backend_udp_vnet_init(
            &conflict,
            0x7F000001U,
            vnet_port,
            0x7F000001U,
            host_port,
            true),
        "udp vnet rejects a conflicting bind port at startup"
    );

    reset_and_configure(&fixture, 8, 256, 8, 0);
    post_rx_descriptors(&fixture, 0, 8, 8, 256);
    clear_nic_causes(&fixture);

    uint8_t payload[66];
    fill_pattern(payload, sizeof(payload), 0x29);
    uint8_t wire[84];
    size_t payload_length = build_eth_frame(wire, TEST_NIC_MAC, 0x0200000000AAULL, 0x88B5, payload, sizeof(payload));
    nic_fcs_append(wire, payload_length);
    struct sockaddr_in vnet_address;
    memset(&vnet_address, 0, sizeof(vnet_address));
    vnet_address.sin_family = AF_INET;
    vnet_address.sin_addr.s_addr = htonl(0x7F000001U);
    vnet_address.sin_port = htons(vnet_port);
    int sent = (int)sendto(
        host_socket,
        (const char *)wire,
        (int)(payload_length + 4),
        0,
        (const struct sockaddr *)&vnet_address,
        (host_socklen_t)sizeof(vnet_address)
    );
    bool received = sent == (int)(payload_length + 4) && vnet_wait_for_rx_head(&fixture, 1, 2000);
    uint64_t rx0 = 0;
    uint64_t rx1 = 0;
    uint8_t received_frame[256];
    read_descriptor(&fixture, TEST_RX_RING_BASE, &rx0, &rx1);
    read_memory(&fixture, rx0, received_frame, sizeof(received_frame));
    test_check(received && (rx1 & NIC_DESC_W1_DD) != 0
            && (rx1 & NIC_DESC_W1_LEN_MASK) == payload_length
            && memcmp(received_frame, wire, payload_length) == 0
            && nic_statistic(&fixture, NIC_STAT_RX_PACKETS) == 1,
        "host UDP datagram is delivered through udp vnet into guest RX ring");

    uint8_t guest_frame[20];
    fill_pattern(guest_frame, sizeof(guest_frame), 0x61);
    write_mac(guest_frame, TEST_NIC_MAC);
    tx_submit_single(&fixture, 8, 256, guest_frame, sizeof(guest_frame), NIC_DESC_W1_EOP | NIC_DESC_W1_RS);
    host_net_set_recv_timeout_ms(host_socket, 2000);
    uint8_t host_received[64];
    int host_length = (int)recvfrom(
        host_socket,
        (char *)host_received,
        (int)sizeof(host_received),
        0,
        NULL,
        NULL
    );
    bool wire_ok = host_length == 64
        && memcmp(host_received, guest_frame, sizeof(guest_frame)) == 0
        && nic_fcs_verify(host_received, 64);
    for (size_t index = sizeof(guest_frame); index < 60 && wire_ok; index++) {
        if (host_received[index] != 0) {
            wire_ok = false;
        }
    }
    test_check(wire_ok && nic_statistic(&fixture, NIC_STAT_TX_PACKETS) == 1
            && nic_statistic(&fixture, NIC_STAT_TX_BYTES) == 64,
        "guest TX frame is padded, FCS appended and sent over udp vnet");

    fixture_teardown(&fixture);
    closesocket(host_socket);
    host_net_cleanup();
}

int main(void) {
    Fixture_t fixture;
    test_check(fixture_setup(&fixture), "init NIC fixture");
    fixture_attach_loopback(&fixture);
    test_registers_and_tables(&fixture);
    test_ring_validation(&fixture);
    test_loopback_frames(&fixture);
    test_scatter_and_overrun(&fixture);
    test_filtering(&fixture);
    test_vlan(&fixture);
    test_checksum_offload(&fixture);
    test_dma_errors_and_incomplete(&fixture);
    test_interrupts_and_throttle(&fixture);
    fixture_teardown(&fixture);
    test_udp_vnet();

    if (failures != 0) {
        fprintf(stderr, "nic_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("nic_test: all tests passed\n");
    return 0;
}
