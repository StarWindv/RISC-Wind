#ifndef WIND_NIC_H
#define WIND_NIC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define WIND_NIC_FLAG_IRQ 0x1U

#define WIND_NIC_RX_COUNT 32U
#define WIND_NIC_TX_COUNT 32U
#define WIND_NIC_BUF_SIZE 1536U

#define WIND_NIC_MMIO_OFFSET 0x6000ULL

#define WIND_NIC_REG_MAC_ADDR 0x000ULL
#define WIND_NIC_REG_CTRL 0x008ULL
#define WIND_NIC_REG_STATUS 0x010ULL
#define WIND_NIC_REG_ICR 0x018ULL
#define WIND_NIC_REG_IMS 0x020ULL
#define WIND_NIC_REG_IMC 0x028ULL
#define WIND_NIC_REG_ICS 0x030ULL
#define WIND_NIC_REG_ITR 0x038ULL
#define WIND_NIC_REG_CAP 0x040ULL
#define WIND_NIC_REG_UNICAST_TABLE 0x100ULL
#define WIND_NIC_REG_MULTICAST_TABLE 0x140ULL
#define WIND_NIC_REG_MULTICAST_HASH 0x180ULL
#define WIND_NIC_REG_VLAN_FILTER 0x400ULL
#define WIND_NIC_REG_STATS 0x600ULL
#define WIND_NIC_QUEUE_BLOCK 0x200ULL

#define WIND_NIC_Q_RX_BASE 0x00ULL
#define WIND_NIC_Q_RX_COUNT 0x08ULL
#define WIND_NIC_Q_RX_BUF_SIZE 0x10ULL
#define WIND_NIC_Q_RX_HEAD 0x18ULL
#define WIND_NIC_Q_RX_TAIL 0x20ULL
#define WIND_NIC_Q_RX_CTRL 0x28ULL
#define WIND_NIC_Q_TX_BASE 0x30ULL
#define WIND_NIC_Q_TX_COUNT 0x38ULL
#define WIND_NIC_Q_TX_HEAD 0x40ULL
#define WIND_NIC_Q_TX_TAIL 0x48ULL
#define WIND_NIC_Q_TX_CTRL 0x50ULL
#define WIND_NIC_Q_CSUM_CTRL 0x58ULL

#define WIND_NIC_CTRL_TX_ENABLE (1ULL << 0)
#define WIND_NIC_CTRL_RX_ENABLE (1ULL << 1)
#define WIND_NIC_CTRL_PROMISCUOUS (1ULL << 2)
#define WIND_NIC_CTRL_ALL_MULTICAST (1ULL << 3)
#define WIND_NIC_CTRL_BROADCAST (1ULL << 4)
#define WIND_NIC_CTRL_VLAN_STRIP (1ULL << 5)
#define WIND_NIC_CTRL_VLAN_FILTER (1ULL << 6)
#define WIND_NIC_CTRL_RESET (1ULL << 7)

#define WIND_NIC_STATUS_LINK_UP (1ULL << 0)

#define WIND_NIC_INT_LSC (1ULL << 0)
#define WIND_NIC_INT_EERR (1ULL << 1)
#define WIND_NIC_INT_TXDW (1ULL << 8)
#define WIND_NIC_INT_RX (1ULL << 9)
#define WIND_NIC_INT_RXO (1ULL << 10)
#define WIND_NIC_INT_ALL (WIND_NIC_INT_LSC | WIND_NIC_INT_EERR | WIND_NIC_INT_TXDW | WIND_NIC_INT_RX | WIND_NIC_INT_RXO)

#define WIND_NIC_DESC_LEN_MASK 0xFFFFULL
#define WIND_NIC_DESC_EOP (1ULL << 16)
#define WIND_NIC_DESC_RS (1ULL << 17)
#define WIND_NIC_DESC_ERR (1ULL << 18)
#define WIND_NIC_DESC_DD (1ULL << 63)

uint64_t wind_mmio_base_get(void);
int wind_nic_init(uint32_t flags);
int wind_nic_send(const uint8_t *frame, size_t length);
int wind_nic_receive(uint8_t *buffer, size_t capacity, size_t *out_length);
void wind_nic_wait_interrupt(void);
uint64_t wind_nic_mac_address(void);
bool wind_nic_link_up(void);
void wind_nic_irq_ack(void);
bool wind_nic_rx_pending(void);

#endif
