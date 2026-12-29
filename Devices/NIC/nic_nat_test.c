// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_test_support.h"

int nic_nat_test_failures = 0;

void nic_nat_test_check(bool condition, const char *description) {
    if (condition) {
        printf("[PASS] %s\n", description);
    } else {
        fprintf(stderr, "[FAIL] %s\n", description);
        nic_nat_test_failures++;
    }
}

static void test_nat_validation_and_conflicts(void) {
    NicNatConfig_t config = make_nat_config(NAT_LOOPBACK_IP, 53);
    nic_nat_test_check(nat_validate_config(&config), "valid NAT configuration passes validation");
    NicNatConfig_t bad = config;
    bad.gateway_ip = bad.guest_ip;
    nic_nat_test_check(!nat_validate_config(&bad), "NAT rejects guest IP equal to gateway");
    bad = config;
    bad.netmask = 0;
    nic_nat_test_check(!nat_validate_config(&bad), "NAT rejects zero netmask");
    bad = config;
    bad.guest_ip = 0x0A000002U;
    bad.gateway_ip = NAT_GATEWAY_IP;
    nic_nat_test_check(!nat_validate_config(&bad), "NAT rejects gateway outside guest subnet");
    bad = config;
    bad.port_mapping_count = 1;
    bad.port_mappings[0].protocol = 1;
    bad.port_mappings[0].host_port = 8080;
    bad.port_mappings[0].guest_port = 80;
    bad.port_mappings[0].guest_ip = NAT_GUEST_IP;
    nic_nat_test_check(nat_validate_config(&bad), "NAT accepts valid TCP port mapping");
    bad.port_mappings[1] = bad.port_mappings[0];
    bad.port_mapping_count = 2;
    nic_nat_test_check(!nat_validate_config(&bad), "NAT rejects duplicate port mappings");
    bad.port_mapping_count = 1;
    bad.port_mappings[0].protocol = 3;
    nic_nat_test_check(!nat_validate_config(&bad), "NAT rejects unknown mapping protocol");

    SOCKET occupied = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in bind_address = nat_sockaddr(0, 0);
    bool bound = occupied != INVALID_SOCKET
        && bind(occupied, (const struct sockaddr *)&bind_address, (host_socklen_t)sizeof(bind_address)) == 0;
    host_socklen_t address_length = (host_socklen_t)sizeof(bind_address);
    if (bound) {
        getsockname(occupied, (struct sockaddr *)&bind_address, &address_length);
    }
    uint16_t occupied_port = nat_sockaddr_port(&bind_address);
    NicNatConfig_t conflict = config;
    conflict.port_mapping_count = 1;
    conflict.port_mappings[0].protocol = 2;
    conflict.port_mappings[0].host_port = occupied_port;
    conflict.port_mappings[0].guest_port = 9090;
    conflict.port_mappings[0].guest_ip = NAT_GUEST_IP;
    NicBackend_t backend;
    nic_nat_test_check(bound && occupied_port != 0
            && !nic_backend_nat_init(&backend, &conflict),
        "NAT startup fails when a configured UDP port is already bound");
    if (occupied != INVALID_SOCKET) {
        closesocket(occupied);
    }

    SOCKET tcp_occupied = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    bound = tcp_occupied != INVALID_SOCKET
        && bind(tcp_occupied, (const struct sockaddr *)&bind_address, (host_socklen_t)sizeof(bind_address)) == 0
        && listen(tcp_occupied, 1) == 0;
    address_length = (host_socklen_t)sizeof(bind_address);
    if (bound) {
        getsockname(tcp_occupied, (struct sockaddr *)&bind_address, &address_length);
    }
    uint16_t tcp_port = nat_sockaddr_port(&bind_address);
    conflict.port_mappings[0].protocol = 1;
    conflict.port_mappings[0].host_port = tcp_port;
    nic_nat_test_check(bound && tcp_port != 0
            && !nic_backend_nat_init(&backend, &conflict),
        "NAT startup fails when a configured TCP port is already bound");
    if (tcp_occupied != INVALID_SOCKET) {
        closesocket(tcp_occupied);
    }
}

static void test_nat_dns_upstream_shadowing(void) {
    NicNatConfig_t config = make_nat_config(NAT_LOOPBACK_IP, 9898);
    config.port_mapping_count = 1;
    config.port_mappings[0].protocol = 2;
    config.port_mappings[0].host_port = 9898;
    config.port_mappings[0].guest_port = 53;
    config.port_mappings[0].guest_ip = NAT_GUEST_IP;
    nic_nat_test_check(
        nat_dns_upstream_shadowed(&config),
        "NAT detects loopback DNS upstream shadowed by a UDP port map"
    );
    NicNatConfig_t other = config;
    other.port_mappings[0].protocol = 1;
    nic_nat_test_check(
        !nat_dns_upstream_shadowed(&other),
        "NAT does not treat a TCP port map as DNS shadowing"
    );
    other = config;
    other.port_mappings[0].host_port = 9899;
    nic_nat_test_check(
        !nat_dns_upstream_shadowed(&other),
        "NAT allows a loopback DNS upstream on an unmapped host port"
    );
    other = config;
    other.dns_ip = 0x08080808U;
    nic_nat_test_check(
        !nat_dns_upstream_shadowed(&other),
        "NAT allows a non-loopback DNS upstream on a mapped host port"
    );

    NatContext_t *context = (NatContext_t *)calloc(1, sizeof(*context));
    if (context == NULL) {
        nic_nat_test_check(false, "allocate NAT context for DNS upstream test");
        return;
    }
    context->config = config;
    bool fallback = nat_resolve_upstream_dns(context);
    nic_nat_test_check(
        fallback && context->upstream_dns_port == 53U && context->upstream_dns_ip != 0,
        "shadowed DNS upstream falls back to host DNS on port 53"
    );

    memset(context, 0, sizeof(*context));
    context->config = other;
    fallback = nat_resolve_upstream_dns(context);
    nic_nat_test_check(
        !fallback && context->upstream_dns_ip == 0x08080808U && context->upstream_dns_port == 9898U,
        "explicit non-shadowed DNS upstream is honored"
    );
    free(context);
}

static void test_nat_arp_dhcp_icmp(void) {
    NatTestState_t state;
    NicNatConfig_t config = make_nat_config(NAT_LOOPBACK_IP, 53);
    nic_nat_test_check(start_nat_state(&state, &config), "start NAT fixture for ARP/DHCP/ICMP");
    if (!state.fixture.cpu) {
        return;
    }
    uint8_t frame[1600];
    size_t frame_length = 0;

    uint8_t arp[42];
    memset(arp, 0, sizeof(arp));
    write_mac(arp, 0xFFFFFFFFFFFFULL);
    write_mac(arp + 6, TEST_NIC_MAC);
    nic_write_be16(arp + 12, NIC_ETHER_TYPE_ARP);
    nic_write_be16(arp + 14, 1);
    nic_write_be16(arp + 16, NIC_ETHER_TYPE_IPV4);
    arp[18] = 6;
    arp[19] = 4;
    nic_write_be16(arp + 20, 1);
    write_mac(arp + 22, TEST_NIC_MAC);
    nic_write_be32(arp + 28, NAT_GUEST_IP);
    nic_write_be32(arp + 38, NAT_GATEWAY_IP);
    send_guest_frame(&state, arp, sizeof(arp));
    bool got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1000);
    struct ParsedEthernet ethernet;
    bool arp_ok = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && ethernet.ethertype == NIC_ETHER_TYPE_ARP
        && ethernet.destination_mac == TEST_NIC_MAC
        && ethernet.source_mac == NAT_GATEWAY_MAC
        && ethernet.payload_length >= 28
        && nic_read_be16(ethernet.payload + 6) == 2
        && read_mac(ethernet.payload + 8) == NAT_GATEWAY_MAC
        && nic_read_be32(ethernet.payload + 14) == NAT_GATEWAY_IP
        && read_mac(ethernet.payload + 18) == TEST_NIC_MAC
        && nic_read_be32(ethernet.payload + 24) == NAT_GUEST_IP;
    nic_nat_test_check(arp_ok, "NAT answers ARP for gateway IP");

    uint8_t dhcp[300];
    size_t dhcp_length = build_dhcp_payload(dhcp, 1, false, 0);
    size_t udp_length = build_guest_udp(
        frame, 0xFFFFFFFFFFFFULL, 0, 68, 0xFFFFFFFFU, 67, dhcp, dhcp_length
    );
    send_guest_frame(&state, frame, udp_length);
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1000);
    struct NatIpv4View ip;
    struct NatUdpView udp;
    bool dhcp_offer = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && ethernet.ethertype == NIC_ETHER_TYPE_IPV4
        && ethernet.destination_mac == 0xFFFFFFFFFFFFULL
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && ip.source_ip == NAT_GATEWAY_IP && ip.destination_ip == 0xFFFFFFFFU
        && nat_parse_udp(ip.payload, ip.payload_length, &udp)
        && udp.source_port == 67 && udp.destination_port == 68
        && udp.payload_length >= 244
        && udp.payload[0] == 2 && nic_read_be32(udp.payload + 4) == 0x11223344U;
    const uint8_t *option = NULL;
    uint8_t option_length = 0;
    if (dhcp_offer) {
        dhcp_offer = nic_read_be32(udp.payload + 16) == NAT_GUEST_IP
            && nic_read_be32(udp.payload + 20) == NAT_GATEWAY_IP
            && dhcp_find_option(udp.payload, udp.payload_length, 53, &option, &option_length)
            && option_length == 1 && option[0] == 2
            && dhcp_find_option(udp.payload, udp.payload_length, 54, &option, &option_length)
            && option_length == 4 && nic_read_be32(option) == NAT_GATEWAY_IP
            && dhcp_find_option(udp.payload, udp.payload_length, 1, &option, &option_length)
            && option_length == 4 && nic_read_be32(option) == NAT_NETMASK
            && dhcp_find_option(udp.payload, udp.payload_length, 3, &option, &option_length)
            && option_length == 4 && nic_read_be32(option) == NAT_GATEWAY_IP
            && dhcp_find_option(udp.payload, udp.payload_length, 6, &option, &option_length)
            && option_length == 4 && nic_read_be32(option) == NAT_GATEWAY_IP
            && nic_frame_verify_checksum(frame, frame_length) == NIC_CHECKSUM_STATUS_GOOD;
    }
    nic_nat_test_check(dhcp_offer, "DHCP DISCOVER receives OFFER with lease and gateway options");

    dhcp_length = build_dhcp_payload(dhcp, 3, true, NAT_GUEST_IP);
    udp_length = build_guest_udp(
        frame, 0xFFFFFFFFFFFFULL, 0, 68, 0xFFFFFFFFU, 67, dhcp, dhcp_length
    );
    send_guest_frame(&state, frame, udp_length);
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1000);
    bool dhcp_ack = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && nat_parse_udp(ip.payload, ip.payload_length, &udp)
        && nic_read_be32(udp.payload + 16) == NAT_GUEST_IP
        && dhcp_find_option(udp.payload, udp.payload_length, 53, &option, &option_length)
        && option_length == 1 && option[0] == 5;
    nic_nat_test_check(dhcp_ack, "DHCP REQUEST receives ACK");

    dhcp_length = build_dhcp_payload(dhcp, 3, true, NAT_GUEST_IP + 1);
    udp_length = build_guest_udp(
        frame, 0xFFFFFFFFFFFFULL, 0, 68, 0xFFFFFFFFU, 67, dhcp, dhcp_length
    );
    send_guest_frame(&state, frame, udp_length);
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1000);
    bool dhcp_nak = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && nat_parse_udp(ip.payload, ip.payload_length, &udp)
        && dhcp_find_option(udp.payload, udp.payload_length, 53, &option, &option_length)
        && option_length == 1 && option[0] == 6;
    nic_nat_test_check(dhcp_nak, "DHCP REQUEST for a wrong address receives NAK");

    const uint8_t ping_payload[4] = { 'P', 'I', 'N', 'G' };
    udp_length = build_guest_icmp(
        frame, NAT_GUEST_IP, NAT_GATEWAY_IP, 8, 0x1234, 1, ping_payload, sizeof(ping_payload)
    );
    send_guest_frame(&state, frame, udp_length);
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1000);
    bool local_ping = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && ip.source_ip == NAT_GATEWAY_IP && ip.destination_ip == NAT_GUEST_IP
        && ip.protocol == 1 && ip.payload_length == 12
        && ip.payload[0] == 0 && ip.payload[1] == 0
        && nic_read_be16(ip.payload + 4) == 0x1234
        && nic_read_be16(ip.payload + 6) == 1
        && memcmp(ip.payload + 8, ping_payload, sizeof(ping_payload)) == 0
        && nic_checksum_finish(nic_checksum_add(0, ip.payload, ip.payload_length)) == 0
        && nic_checksum_finish(nic_checksum_add(0, ethernet.payload, 20)) == 0;
    nic_nat_test_check(local_ping, "ICMP echo to gateway returns valid echo reply");

    udp_length = build_guest_icmp(
        frame, NAT_GUEST_IP, NAT_LOOPBACK_IP, 8, 0x4321, 2, ping_payload, sizeof(ping_payload)
    );
    send_guest_frame(&state, frame, udp_length);
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 2500);
    bool external_ping = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && ip.source_ip == NAT_LOOPBACK_IP && ip.destination_ip == NAT_GUEST_IP
        && ip.protocol == 1 && ip.payload_length >= 8
        && ip.payload[0] == 0 && ip.payload[1] == 0
        && nic_read_be16(ip.payload + 4) == 0x4321
        && nic_read_be16(ip.payload + 6) == 2;
    nic_nat_test_check(external_ping, "external ICMP echo is proxied through host stack");

    fixture_teardown(&state.fixture);
}

static void test_nat_dns_and_udp(void) {
    uint16_t dns_port = 0;
    SOCKET dns_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in dns_address = nat_sockaddr(NAT_LOOPBACK_IP, 0);
    bool dns_ready = dns_socket != INVALID_SOCKET
        && bind(dns_socket, (const struct sockaddr *)&dns_address, (host_socklen_t)sizeof(dns_address)) == 0;
    host_socklen_t address_length = (host_socklen_t)sizeof(dns_address);
    if (dns_ready) {
        getsockname(dns_socket, (struct sockaddr *)&dns_address, &address_length);
        dns_port = nat_sockaddr_port(&dns_address);
    }
    SOCKET echo_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in echo_address = nat_sockaddr(NAT_LOOPBACK_IP, 0);
    bool echo_ready = echo_socket != INVALID_SOCKET
        && bind(echo_socket, (const struct sockaddr *)&echo_address, (host_socklen_t)sizeof(echo_address)) == 0;
    address_length = (host_socklen_t)sizeof(echo_address);
    if (echo_ready) {
        getsockname(echo_socket, (struct sockaddr *)&echo_address, &address_length);
    }
    uint16_t echo_port = nat_sockaddr_port(&echo_address);
    uint16_t inbound_port = find_free_port(SOCK_DGRAM);
    nic_nat_test_check(dns_ready && echo_ready && inbound_port != 0, "host UDP test sockets bind");

    NicNatConfig_t config = make_nat_config(NAT_LOOPBACK_IP, dns_port);
    config.port_mapping_count = 1;
    config.port_mappings[0].protocol = 2;
    config.port_mappings[0].host_port = inbound_port;
    config.port_mappings[0].guest_port = 9090;
    config.port_mappings[0].guest_ip = NAT_GUEST_IP;
    NatTestState_t state;
    nic_nat_test_check(start_nat_state(&state, &config), "start NAT fixture for UDP/DNS tests");
    if (!state.fixture.cpu) {
        return;
    }
    uint8_t frame[1600];
    size_t frame_length = 0;
    struct ParsedEthernet ethernet;
    struct NatIpv4View ip;
    struct NatUdpView udp;

    const uint8_t query[12] = { 0x12, 0x34, 0x01, 0x00, 0, 1, 0, 0, 0, 0, 0, 0 };
    size_t length = build_guest_udp(
        frame, NAT_GATEWAY_MAC, NAT_GUEST_IP, 53000, NAT_GATEWAY_IP, 53, query, sizeof(query)
    );
    send_guest_frame(&state, frame, length);
    host_net_set_recv_timeout_ms(dns_socket, 2000);
    uint8_t stub_buffer[256];
    struct sockaddr_in stub_peer;
    host_socklen_t stub_peer_length = (host_socklen_t)sizeof(stub_peer);
    int received = (int)recvfrom(
        dns_socket, (char *)stub_buffer, (int)sizeof(stub_buffer), 0,
        (struct sockaddr *)&stub_peer, &stub_peer_length
    );
    bool query_forwarded = received == (int)sizeof(query)
        && memcmp(stub_buffer, query, sizeof(query)) == 0;
    if (query_forwarded) {
        stub_buffer[2] |= 0x80;
        sendto(
            dns_socket, (const char *)stub_buffer, (int)sizeof(query), 0,
            (const struct sockaddr *)&stub_peer, (host_socklen_t)sizeof(stub_peer)
        );
    }
    bool got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1500);
    bool dns_reply = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && ip.source_ip == NAT_GATEWAY_IP && ip.destination_ip == NAT_GUEST_IP
        && nat_parse_udp(ip.payload, ip.payload_length, &udp)
        && udp.source_port == 53 && udp.destination_port == 53000
        && udp.payload_length == sizeof(query)
        && udp.payload[2] == (uint8_t)(query[2] | 0x80U)
        && memcmp(udp.payload, stub_buffer, sizeof(query)) == 0
        && nic_frame_verify_checksum(frame, frame_length) == NIC_CHECKSUM_STATUS_GOOD;
    nic_nat_test_check(query_forwarded && dns_reply, "DNS query is proxied to upstream and response returns");

    const uint8_t ping_one[5] = { 'p', 'i', 'n', 'g', '1' };
    const uint8_t pong_one[5] = { 'p', 'o', 'n', 'g', '1' };
    length = build_guest_udp(
        frame, NAT_GATEWAY_MAC, NAT_GUEST_IP, 12000, NAT_LOOPBACK_IP, echo_port,
        ping_one, sizeof(ping_one)
    );
    send_guest_frame(&state, frame, length);
    host_net_set_recv_timeout_ms(echo_socket, 2000);
    struct sockaddr_in nat_peer;
    host_socklen_t nat_peer_length = (host_socklen_t)sizeof(nat_peer);
    received = (int)recvfrom(
        echo_socket, (char *)stub_buffer, (int)sizeof(stub_buffer), 0,
        (struct sockaddr *)&nat_peer, &nat_peer_length
    );
    bool echo_forwarded = received == (int)sizeof(ping_one)
        && memcmp(stub_buffer, ping_one, sizeof(ping_one)) == 0;
    if (echo_forwarded) {
        sendto(
            echo_socket, (const char *)pong_one, (int)sizeof(pong_one), 0,
            (const struct sockaddr *)&nat_peer, (host_socklen_t)sizeof(nat_peer)
        );
    }
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1500);
    bool udp_reply = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && ip.source_ip == NAT_LOOPBACK_IP && ip.destination_ip == NAT_GUEST_IP
        && nat_parse_udp(ip.payload, ip.payload_length, &udp)
        && udp.source_port == echo_port && udp.destination_port == 12000
        && udp.payload_length == sizeof(pong_one)
        && memcmp(udp.payload, pong_one, sizeof(pong_one)) == 0
        && nic_frame_verify_checksum(frame, frame_length) == NIC_CHECKSUM_STATUS_GOOD;
    nic_nat_test_check(echo_forwarded && udp_reply, "outbound UDP flow maps request and reply");

    const uint8_t ping_two[5] = { 'p', 'i', 'n', 'g', '2' };
    const uint8_t pong_two[5] = { 'p', 'o', 'n', 'g', '2' };
    length = build_guest_udp(
        frame, NAT_GATEWAY_MAC, NAT_GUEST_IP, 12000, NAT_LOOPBACK_IP, echo_port,
        ping_two, sizeof(ping_two)
    );
    send_guest_frame(&state, frame, length);
    struct sockaddr_in second_peer;
    host_socklen_t second_peer_length = (host_socklen_t)sizeof(second_peer);
    received = (int)recvfrom(
        echo_socket, (char *)stub_buffer, (int)sizeof(stub_buffer), 0,
        (struct sockaddr *)&second_peer, &second_peer_length
    );
    bool same_port = received == (int)sizeof(ping_two)
        && nat_sockaddr_port(&second_peer) == nat_sockaddr_port(&nat_peer)
        && memcmp(stub_buffer, ping_two, sizeof(ping_two)) == 0;
    if (same_port) {
        sendto(
            echo_socket, (const char *)pong_two, (int)sizeof(pong_two), 0,
            (const struct sockaddr *)&second_peer, (host_socklen_t)sizeof(second_peer)
        );
    }
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1500);
    nic_nat_test_check(same_port && got && parse_eth_no_fcs(frame, frame_length, &ethernet)
            && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
            && nat_parse_udp(ip.payload, ip.payload_length, &udp)
            && udp.destination_port == 12000
            && memcmp(udp.payload, pong_two, sizeof(pong_two)) == 0,
        "repeated UDP packets reuse the same NAT flow mapping");

    SOCKET inbound_client = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in client_address = nat_sockaddr(NAT_LOOPBACK_IP, 0);
    bool client_ready = inbound_client != INVALID_SOCKET
        && bind(inbound_client, (const struct sockaddr *)&client_address, (host_socklen_t)sizeof(client_address)) == 0;
    host_socklen_t client_length = (host_socklen_t)sizeof(client_address);
    if (client_ready) {
        getsockname(inbound_client, (struct sockaddr *)&client_address, &client_length);
    }
    uint16_t client_port = nat_sockaddr_port(&client_address);
    struct sockaddr_in listener_address = nat_sockaddr(NAT_LOOPBACK_IP, inbound_port);
    const uint8_t inbound_data[8] = { 'i', 'n', 'b', 'o', 'u', 'n', 'd', '!' };
    sendto(
        inbound_client, (const char *)inbound_data, (int)sizeof(inbound_data), 0,
        (const struct sockaddr *)&listener_address, (host_socklen_t)sizeof(listener_address)
    );
    got = wait_nat_frame(&state, frame, sizeof(frame), &frame_length, 1500);
    bool inbound_udp = got && parse_eth_no_fcs(frame, frame_length, &ethernet)
        && nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &ip)
        && ip.source_ip == NAT_LOOPBACK_IP && ip.destination_ip == NAT_GUEST_IP
        && nat_parse_udp(ip.payload, ip.payload_length, &udp)
        && udp.source_port == client_port && udp.destination_port == 9090
        && udp.payload_length == sizeof(inbound_data)
        && memcmp(udp.payload, inbound_data, sizeof(inbound_data)) == 0;
    nic_nat_test_check(inbound_udp, "inbound UDP port mapping forwards datagram to guest");
    const uint8_t reply_data[8] = { 'r', 'e', 'p', 'l', 'y', '!', '!', '!' };
    length = build_guest_udp(
        frame, NAT_GATEWAY_MAC, NAT_GUEST_IP, 9090, NAT_LOOPBACK_IP, client_port,
        reply_data, sizeof(reply_data)
    );
    send_guest_frame(&state, frame, length);
    host_net_set_recv_timeout_ms(inbound_client, 2000);
    struct sockaddr_in reply_from;
    host_socklen_t reply_length = (host_socklen_t)sizeof(reply_from);
    received = (int)recvfrom(
        inbound_client, (char *)stub_buffer, (int)sizeof(stub_buffer), 0,
        (struct sockaddr *)&reply_from, &reply_length
    );
    nic_nat_test_check(received == (int)sizeof(reply_data)
            && memcmp(stub_buffer, reply_data, sizeof(reply_data)) == 0
            && nat_sockaddr_port(&reply_from) == inbound_port,
        "guest UDP reply returns through inbound mapping socket");

    if (inbound_client != INVALID_SOCKET) {
        closesocket(inbound_client);
    }
    closesocket(echo_socket);
    closesocket(dns_socket);
    fixture_teardown(&state.fixture);
}


int main(void) {
    if (!host_net_startup()) {
        fprintf(stderr, "nic_nat_test: socket init failed\n");
        return 1;
    }
    test_nat_validation_and_conflicts();
    test_nat_dns_upstream_shadowing();
    test_nat_arp_dhcp_icmp();
    test_nat_dns_and_udp();
    nic_nat_run_tcp_test();
    host_net_cleanup();
    if (nic_nat_test_failures != 0) {
        fprintf(stderr, "nic_nat_test: %d failure(s)\n", nic_nat_test_failures);
        return 1;
    }
    printf("nic_nat_test: all tests passed\n");
    return 0;
}
