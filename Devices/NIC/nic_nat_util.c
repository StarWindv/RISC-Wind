// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_internal.h"

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ctype.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void nat_write_mac(uint8_t *destination, uint64_t mac) {
    destination[0] = (uint8_t)(mac >> 40);
    destination[1] = (uint8_t)(mac >> 32);
    destination[2] = (uint8_t)(mac >> 24);
    destination[3] = (uint8_t)(mac >> 16);
    destination[4] = (uint8_t)(mac >> 8);
    destination[5] = (uint8_t)mac;
}

static uint64_t nat_read_mac(const uint8_t *source) {
    return ((uint64_t)source[0] << 40)
        | ((uint64_t)source[1] << 32)
        | ((uint64_t)source[2] << 24)
        | ((uint64_t)source[3] << 16)
        | ((uint64_t)source[4] << 8)
        | (uint64_t)source[5];
}

bool nat_validate_config(const NicNatConfig_t *config) {
    if (config == NULL) {
        return false;
    }
    if (config->guest_ip == 0 || config->gateway_ip == 0 || config->netmask == 0) {
        return false;
    }
    if (config->guest_ip == config->gateway_ip) {
        return false;
    }
    if ((config->guest_ip & config->netmask) != (config->gateway_ip & config->netmask)) {
        return false;
    }
    if (config->port_mapping_count > NIC_PORT_MAPPING_CAPACITY) {
        return false;
    }
    for (uint32_t index = 0; index < config->port_mapping_count; index++) {
        const NicPortMapping_t *mapping = &config->port_mappings[index];
        if (mapping->protocol != 1 && mapping->protocol != 2) {
            return false;
        }
        if (mapping->host_port == 0 || mapping->guest_port == 0 || mapping->guest_ip == 0) {
            return false;
        }
        for (uint32_t previous = 0; previous < index; previous++) {
            const NicPortMapping_t *existing = &config->port_mappings[previous];
            if (existing->protocol == mapping->protocol
                && existing->host_port == mapping->host_port) {
                return false;
            }
        }
    }
    return true;
}

static bool nat_parse_dotted_ipv4(const char *text, uint32_t *ip_out) {
    if (text == NULL || ip_out == NULL) {
        return false;
    }
    uint32_t result = 0;
    const char *cursor = text;
    for (unsigned int part = 0; part < 4; part++) {
        if (*cursor < '0' || *cursor > '9') {
            return false;
        }
        unsigned int value = 0;
        while (*cursor >= '0' && *cursor <= '9') {
            value = value * 10U + (unsigned int)(*cursor - '0');
            if (value > 255U) {
                return false;
            }
            cursor++;
        }
        result = (result << 8) | value;
        if (part < 3) {
            if (*cursor != '.') {
                return false;
            }
            cursor++;
        }
    }
    *ip_out = result;
    return true;
}

bool nat_dns_upstream_shadowed(const NicNatConfig_t *config) {
    if (config == NULL || config->dns_ip == 0 || (config->dns_ip >> 24) != 127U) {
        return false;
    }
    uint16_t port = config->dns_port == 0 ? 53U : config->dns_port;
    for (uint32_t index = 0; index < config->port_mapping_count; index++) {
        const NicPortMapping_t *mapping = &config->port_mappings[index];
        if (mapping->protocol == 2U && mapping->host_port == port) {
            return true;
        }
    }
    return false;
}

static uint32_t nat_auto_host_dns(void) {
    uint32_t server = 0x08080808U;
#ifdef _WIN32
    ULONG size = sizeof(FIXED_INFO);
    FIXED_INFO *info = (FIXED_INFO *)HeapAlloc(GetProcessHeap(), 0, size);
    if (info == NULL) {
        return server;
    }
    DWORD result = GetNetworkParams(info, &size);
    if (result == ERROR_BUFFER_OVERFLOW) {
        HeapFree(GetProcessHeap(), 0, info);
        info = (FIXED_INFO *)HeapAlloc(GetProcessHeap(), 0, size);
        if (info == NULL) {
            return server;
        }
        result = GetNetworkParams(info, &size);
    }
    if (result == ERROR_SUCCESS && info->CurrentDnsServer != NULL && info->CurrentDnsServer->IpAddress.String[0] != '\0') {
        uint32_t parsed = 0;
        if (nat_parse_dotted_ipv4(info->CurrentDnsServer->IpAddress.String, &parsed) && parsed != 0) {
            server = parsed;
        }
    }
    HeapFree(GetProcessHeap(), 0, info);
#else
    FILE *resolv = fopen("/etc/resolv.conf", "r");
    if (resolv != NULL) {
        char line[256];
        while (fgets(line, sizeof(line), resolv) != NULL) {
            const char *cursor = line;
            while (*cursor != '\0' && isspace((unsigned char)*cursor)) {
                cursor++;
            }
            if (strncmp(cursor, "nameserver", 10) != 0 || !isspace((unsigned char)cursor[10])) {
                continue;
            }
            cursor += 10;
            while (*cursor != '\0' && isspace((unsigned char)*cursor)) {
                cursor++;
            }
            char addr[64];
            size_t len = 0;
            while (cursor[len] != '\0' && !isspace((unsigned char)cursor[len]) && len + 1 < sizeof(addr)) {
                addr[len] = cursor[len];
                len++;
            }
            addr[len] = '\0';
            uint32_t parsed = 0;
            if (nat_parse_dotted_ipv4(addr, &parsed) && parsed != 0) {
                server = parsed;
                break;
            }
        }
        fclose(resolv);
    }
#endif
    return server;
}

bool nat_resolve_upstream_dns(NatContext_t *context) {
    uint16_t configured_port = context->config.dns_port == 0 ? 53U : context->config.dns_port;
    context->upstream_dns_ip = context->config.dns_ip;
    context->upstream_dns_port = configured_port;
    bool shadowed = nat_dns_upstream_shadowed(&context->config);
    if (context->upstream_dns_ip != 0 && !shadowed) {
        return false;
    }
    if (shadowed) {
        context->upstream_dns_port = 53U;
    }
    context->upstream_dns_ip = nat_auto_host_dns();
    return shadowed;
}

struct sockaddr_in nat_sockaddr(uint32_t ip_host_order, uint16_t port) {
    struct sockaddr_in address;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(ip_host_order);
    return address;
}

uint32_t nat_sockaddr_ip(const struct sockaddr_in *address) {
    return ntohl(address->sin_addr.s_addr);
}

uint16_t nat_sockaddr_port(const struct sockaddr_in *address) {
    return ntohs(address->sin_port);
}

bool nat_set_nonblocking(SOCKET socket_handle) {
    return host_net_set_nonblocking(socket_handle);
}

uint64_t nat_now_ms(void) {
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    return host_monotonic_ns_now() / 1000000ULL;
#endif
}

bool nat_send_wire_frame(NatContext_t *context, uint8_t *frame, size_t payload_length) {
    if (payload_length < 60) {
        memset(frame + payload_length, 0, 60 - payload_length);
        payload_length = 60;
    }
    if (payload_length > 1518) {
        return false;
    }
    nic_fcs_append(frame, payload_length);
    nic_backend_deliver_frame(context->backend, frame, payload_length + 4);
    return true;
}

void nat_emit_ethernet(
    NatContext_t *context,
    uint64_t destination_mac,
    uint64_t source_mac,
    uint16_t ethertype,
    const uint8_t *payload,
    size_t length
) {
    if (length > 1518 - 14) {
        return;
    }
    uint8_t frame[1600];
    nat_write_mac(frame, destination_mac);
    nat_write_mac(frame + 6, source_mac);
    nic_write_be16(frame + 12, ethertype);
    if (length > 0) {
        memcpy(frame + 14, payload, length);
    }
    nat_send_wire_frame(context, frame, 14 + length);
}

void nat_emit_arp_reply(
    NatContext_t *context,
    const uint8_t *request_payload,
    size_t request_length,
    uint64_t requester_mac
) {
    if (request_length < 28) {
        return;
    }
    uint8_t reply[28];
    memset(reply, 0, sizeof(reply));
    nic_write_be16(reply + 0, 1);
    nic_write_be16(reply + 2, NIC_ETHER_TYPE_IPV4);
    reply[4] = 6;
    reply[5] = 4;
    nic_write_be16(reply + 6, 2);
    nat_write_mac(reply + 8, context->gateway_mac);
    nic_write_be32(reply + 14, context->config.gateway_ip);
    nat_write_mac(reply + 18, requester_mac);
    memcpy(reply + 24, request_payload + 14, 4);
    nat_emit_ethernet(
        context,
        requester_mac,
        context->gateway_mac,
        NIC_ETHER_TYPE_ARP,
        reply,
        sizeof(reply)
    );
}

bool nat_emit_ipv4_udp_ethernet(
    NatContext_t *context,
    uint64_t destination_mac,
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
) {
    if (length > 1472) {
        return false;
    }
    uint8_t frame[1600];
    size_t ip_total = 20 + 8 + length;
    nat_write_mac(frame, destination_mac);
    nat_write_mac(frame + 6, context->gateway_mac);
    nic_write_be16(frame + 12, NIC_ETHER_TYPE_IPV4);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, (uint16_t)ip_total);
    uint16_t id = (uint16_t)(host_atomic_inc_i32(&context->ip_id_counter) & 0xFFFF);
    nic_write_be16(ip + 4, id);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 17;
    nic_write_be32(ip + 12, source_ip);
    nic_write_be32(ip + 16, destination_ip);
    uint8_t *udp = ip + 20;
    nic_write_be16(udp + 0, source_port);
    nic_write_be16(udp + 2, destination_port);
    nic_write_be16(udp + 4, (uint16_t)(8 + length));
    nic_write_be16(udp + 6, 0);
    if (length > 0) {
        memcpy(udp + 8, payload, length);
    }
    if (!nic_frame_insert_checksum(
            frame,
            14 + ip_total,
            NIC_CHECKSUM_UDP,
            14,
            14 + 20 + 6)) {
        return false;
    }
    return nat_send_wire_frame(context, frame, 14 + ip_total);
}

bool nat_emit_ipv4_udp(
    NatContext_t *context,
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    const uint8_t *payload,
    size_t length
) {
    return nat_emit_ipv4_udp_ethernet(
        context,
        context->guest_mac,
        source_ip,
        source_port,
        destination_ip,
        destination_port,
        payload,
        length
    );
}

bool nat_emit_ipv4_tcp(
    NatContext_t *context,
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    uint32_t sequence,
    uint32_t acknowledgement,
    uint8_t flags,
    uint16_t window,
    const uint8_t *options,
    size_t option_length,
    const uint8_t *payload,
    size_t length
) {
    size_t header_length = 20 + option_length;
    if ((option_length % 4U) != 0 || option_length > 40 || length > NAT_TCP_MSS) {
        return false;
    }
    size_t ip_total = 20 + header_length + length;
    if (ip_total > 1500) {
        return false;
    }
    uint8_t frame[1600];
    nat_write_mac(frame, context->guest_mac);
    nat_write_mac(frame + 6, context->gateway_mac);
    nic_write_be16(frame + 12, NIC_ETHER_TYPE_IPV4);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, (uint16_t)ip_total);
    uint16_t id = (uint16_t)(host_atomic_inc_i32(&context->ip_id_counter) & 0xFFFF);
    nic_write_be16(ip + 4, id);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 6;
    nic_write_be32(ip + 12, source_ip);
    nic_write_be32(ip + 16, destination_ip);
    uint8_t *tcp = ip + 20;
    memset(tcp, 0, header_length);
    nic_write_be16(tcp + 0, source_port);
    nic_write_be16(tcp + 2, destination_port);
    nic_write_be32(tcp + 4, sequence);
    nic_write_be32(tcp + 8, acknowledgement);
    tcp[12] = (uint8_t)((header_length / 4U) << 4);
    tcp[13] = flags;
    nic_write_be16(tcp + 14, window);
    nic_write_be16(tcp + 16, 0);
    nic_write_be16(tcp + 18, 0);
    if (option_length > 0) {
        memcpy(tcp + 20, options, option_length);
    }
    if (length > 0) {
        memcpy(tcp + header_length, payload, length);
    }
    if (!nic_frame_insert_checksum(
            frame,
            14 + ip_total,
            NIC_CHECKSUM_TCP,
            14,
            14 + 20 + 16)) {
        return false;
    }
    return nat_send_wire_frame(context, frame, 14 + ip_total);
}

bool nat_emit_ipv4_icmp(
    NatContext_t *context,
    uint32_t source_ip,
    uint32_t destination_ip,
    const uint8_t *icmp_message,
    size_t length
) {
    if (length > 1480) {
        return false;
    }
    size_t ip_total = 20 + length;
    uint8_t frame[1600];
    nat_write_mac(frame, context->guest_mac);
    nat_write_mac(frame + 6, context->gateway_mac);
    nic_write_be16(frame + 12, NIC_ETHER_TYPE_IPV4);
    uint8_t *ip = frame + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45;
    nic_write_be16(ip + 2, (uint16_t)ip_total);
    uint16_t id = (uint16_t)(host_atomic_inc_i32(&context->ip_id_counter) & 0xFFFF);
    nic_write_be16(ip + 4, id);
    nic_write_be16(ip + 6, 0x4000);
    ip[8] = 64;
    ip[9] = 1;
    nic_write_be32(ip + 12, source_ip);
    nic_write_be32(ip + 16, destination_ip);
    uint8_t *icmp = ip + 20;
    memcpy(icmp, icmp_message, length);
    icmp[2] = 0;
    icmp[3] = 0;
    uint16_t checksum = nic_icmp_checksum(icmp, length);
    nic_write_be16(icmp + 2, checksum);
    nic_write_be16(ip + 10, nic_ipv4_checksum(ip, 20));
    return nat_send_wire_frame(context, frame, 14 + ip_total);
}

bool nat_parse_ethernet(const uint8_t *frame, size_t length, struct NatFrameView *view) {
    if (frame == NULL || view == NULL || length < 18) {
        return false;
    }
    size_t payload_length = length - 4;
    view->destination_mac = nat_read_mac(frame);
    view->source_mac = nat_read_mac(frame + 6);
    view->ethertype = nic_read_be16(frame + 12);
    const uint8_t *payload = frame + 14;
    if (view->ethertype == NIC_ETHER_TYPE_VLAN) {
        if (payload_length < 18) {
            return false;
        }
        view->ethertype = nic_read_be16(frame + 16);
        payload = frame + 18;
        payload_length -= 4;
    }
    view->payload = payload;
    view->payload_length = payload_length - 14;
    return true;
}

bool nat_parse_ipv4(const uint8_t *packet, size_t length, struct NatIpv4View *view) {
    if (packet == NULL || view == NULL || length < 20) {
        return false;
    }
    if ((packet[0] >> 4) != 4) {
        return false;
    }
    size_t header_length = (size_t)(packet[0] & 0x0FU) * 4U;
    if (header_length < 20 || header_length > length) {
        return false;
    }
    size_t total_length = nic_read_be16(packet + 2);
    if (total_length < header_length || total_length > length) {
        return false;
    }
    if (nic_checksum_finish(nic_checksum_add(0, packet, header_length)) != 0) {
        return false;
    }
    view->source_ip = nic_read_be32(packet + 12);
    view->destination_ip = nic_read_be32(packet + 16);
    view->protocol = packet[9];
    view->ttl = packet[8];
    view->identification = nic_read_be16(packet + 4);
    view->fragment_field = nic_read_be16(packet + 6);
    view->fragmented = (view->fragment_field & 0x3FFFU) != 0;
    view->payload = packet + header_length;
    view->payload_length = total_length - header_length;
    return true;
}

bool nat_parse_udp(const uint8_t *packet, size_t length, struct NatUdpView *view) {
    if (packet == NULL || view == NULL || length < 8) {
        return false;
    }
    size_t udp_length = nic_read_be16(packet + 4);
    if (udp_length < 8 || udp_length > length) {
        return false;
    }
    view->source_port = nic_read_be16(packet + 0);
    view->destination_port = nic_read_be16(packet + 2);
    view->payload = packet + 8;
    view->payload_length = udp_length - 8;
    return true;
}

bool nat_parse_tcp(const uint8_t *packet, size_t length, struct NatTcpView *view) {
    if (packet == NULL || view == NULL || length < 20) {
        return false;
    }
    size_t header_length = (size_t)(packet[12] >> 4) * 4U;
    if (header_length < 20 || header_length > length) {
        return false;
    }
    view->source_port = nic_read_be16(packet + 0);
    view->destination_port = nic_read_be16(packet + 2);
    view->sequence = nic_read_be32(packet + 4);
    view->acknowledgement = nic_read_be32(packet + 8);
    view->flags = packet[13];
    view->window = nic_read_be16(packet + 14);
    view->header_length = header_length;
    view->payload = packet + header_length;
    view->payload_length = length - header_length;
    return true;
}
