// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./nic_nat_test_support.h"

struct TcpEchoServer {
    SOCKET listener;
    host_thread_t thread;
    volatile host_atomic_i32_t stop;
};
typedef struct TcpEchoServer TcpEchoServer_t;

#ifdef _WIN32
static DWORD WINAPI tcp_echo_server_thread(LPVOID argument)
#else
static void *tcp_echo_server_thread(void *argument)
#endif
{
    TcpEchoServer_t *server = (TcpEchoServer_t *)argument;
    while (host_atomic_load_i32(&server->stop) == 0) {
        fd_set read_set;
        FD_ZERO(&read_set);
        FD_SET(server->listener, &read_set);
        struct timeval timeout = { 0, 100000 };
        int ready = host_net_select((int)server->listener + 1, &read_set, NULL, NULL, &timeout);
        if (ready <= 0) {
            continue;
        }
        struct sockaddr_in peer;
        host_socklen_t peer_length = (host_socklen_t)sizeof(peer);
        SOCKET client = accept(server->listener, (struct sockaddr *)&peer, &peer_length);
        if (client == INVALID_SOCKET) {
            continue;
        }
        while (host_atomic_load_i32(&server->stop) == 0) {
            fd_set client_set;
            FD_ZERO(&client_set);
            FD_SET(client, &client_set);
            struct timeval client_timeout = { 0, 100000 };
            int client_ready = host_net_select((int)client + 1, &client_set, NULL, NULL, &client_timeout);
            if (client_ready <= 0) {
                continue;
            }
            char buffer[4096];
            int received = (int)recv(client, buffer, (int)sizeof(buffer), 0);
            if (received <= 0) {
                break;
            }
            send(client, buffer, received, 0);
        }
        closesocket(client);
    }
    return 0;
}

static bool start_echo_server(TcpEchoServer_t *server, uint16_t *port_out) {
    memset(server, 0, sizeof(*server));
    server->listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server->listener == INVALID_SOCKET) {
        return false;
    }
    struct sockaddr_in address = nat_sockaddr(NAT_LOOPBACK_IP, 0);
    if (bind(server->listener, (const struct sockaddr *)&address, (host_socklen_t)sizeof(address)) != 0
        || listen(server->listener, 4) != 0) {
        closesocket(server->listener);
        return false;
    }
    host_socklen_t length = (host_socklen_t)sizeof(address);
    getsockname(server->listener, (struct sockaddr *)&address, &length);
    *port_out = nat_sockaddr_port(&address);
    return host_thread_create(&server->thread, tcp_echo_server_thread, server);
}

static void stop_echo_server(TcpEchoServer_t *server) {
    host_atomic_store_i32(&server->stop, 1);
    host_thread_join(&server->thread);
    if (server->listener != INVALID_SOCKET) {
        closesocket(server->listener);
        server->listener = INVALID_SOCKET;
    }
}

struct ParsedTcpFrame {
    struct NatIpv4View ip;
    struct NatTcpView tcp;
    uint8_t payload[4096];
    size_t payload_length;
};

static bool wait_tcp_frame(
    NatTestState_t *state,
    int timeout_ms,
    struct ParsedTcpFrame *output
) {
    uint8_t frame[1600];
    uint64_t deadline = nat_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uint64_t now = nat_now_ms();
        if (now >= deadline) {
            return false;
        }
        size_t frame_length = 0;
        if (!wait_nat_frame(state, frame, sizeof(frame), &frame_length, (int)(deadline - now))) {
            return false;
        }
        struct ParsedEthernet ethernet;
        if (!parse_eth_no_fcs(frame, frame_length, &ethernet)
            || ethernet.ethertype != NIC_ETHER_TYPE_IPV4) {
            continue;
        }
        if (!nat_parse_ipv4(ethernet.payload, ethernet.payload_length, &output->ip)
            || output->ip.protocol != 6) {
            continue;
        }
        if (!nat_parse_tcp(output->ip.payload, output->ip.payload_length, &output->tcp)) {
            continue;
        }
        output->payload_length = output->tcp.payload_length;
        if (output->payload_length > sizeof(output->payload)) {
            output->payload_length = sizeof(output->payload);
        }
        if (output->payload_length > 0) {
            memcpy(output->payload, output->tcp.payload, output->payload_length);
        }
        return true;
    }
}

static bool wait_tcp_matching(
    NatTestState_t *state,
    uint16_t source_port,
    uint16_t destination_port,
    int timeout_ms,
    struct ParsedTcpFrame *output
) {
    uint64_t deadline = nat_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uint64_t now = nat_now_ms();
        if (now >= deadline) {
            return false;
        }
        if (!wait_tcp_frame(state, (int)(deadline - now), output)) {
            return false;
        }
        if (output->tcp.source_port == source_port && output->tcp.destination_port == destination_port) {
            return true;
        }
    }
}

static bool wait_tcp_data(
    NatTestState_t *state,
    uint16_t source_port,
    uint16_t destination_port,
    uint32_t expected_sequence,
    int timeout_ms,
    struct ParsedTcpFrame *output
) {
    uint64_t deadline = nat_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uint64_t now = nat_now_ms();
        if (now >= deadline) {
            return false;
        }
        if (!wait_tcp_matching(state, source_port, destination_port, (int)(deadline - now), output)) {
            return false;
        }
        if (output->payload_length > 0 && output->tcp.sequence == expected_sequence) {
            return true;
        }
    }
}

static bool wait_tcp_fin(
    NatTestState_t *state,
    uint16_t source_port,
    uint16_t destination_port,
    int timeout_ms,
    struct ParsedTcpFrame *output
) {
    uint64_t deadline = nat_now_ms() + (uint64_t)timeout_ms;
    for (;;) {
        uint64_t now = nat_now_ms();
        if (now >= deadline) {
            return false;
        }
        if (!wait_tcp_matching(state, source_port, destination_port, (int)(deadline - now), output)) {
            return false;
        }
        if ((output->tcp.flags & NAT_TCP_FLAG_FIN) != 0) {
            return true;
        }
    }
}

int nic_nat_run_tcp_test(void) {
    TcpEchoServer_t echo_server;
    uint16_t echo_port = 0;
    nic_nat_test_check(start_echo_server(&echo_server, &echo_port), "start host TCP echo server");
    uint16_t inbound_port = find_free_port(SOCK_STREAM);
    NicNatConfig_t config = make_nat_config(NAT_LOOPBACK_IP, 53);
    config.port_mapping_count = 1;
    config.port_mappings[0].protocol = 1;
    config.port_mappings[0].host_port = inbound_port;
    config.port_mappings[0].guest_port = 8080;
    config.port_mappings[0].guest_ip = NAT_GUEST_IP;
    NatTestState_t state;
    nic_nat_test_check(start_nat_state(&state, &config) && echo_port != 0 && inbound_port != 0,
        "start NAT fixture for TCP proxy tests");
    if (!state.fixture.cpu) {
        stop_echo_server(&echo_server);
        return 0;
    }
    uint8_t frame[1600];
    struct ParsedTcpFrame parsed;

    uint32_t guest_sequence = 1000;
    size_t length = build_guest_tcp(
        frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
        guest_sequence, 0, NAT_TCP_FLAG_SYN, 65535, NULL, 0, NULL, 0
    );
    send_guest_frame(&state, frame, length);
    bool got = wait_tcp_matching(&state, echo_port, 40000, 1500, &parsed);
    bool synack_ok = got
        && parsed.ip.source_ip == NAT_LOOPBACK_IP && parsed.ip.destination_ip == NAT_GUEST_IP
        && (parsed.tcp.flags & (NAT_TCP_FLAG_SYN | NAT_TCP_FLAG_ACK)) == (NAT_TCP_FLAG_SYN | NAT_TCP_FLAG_ACK)
        && parsed.tcp.acknowledgement == guest_sequence + 1
        && parsed.tcp.header_length >= 24;
    if (synack_ok) {
        guest_sequence += 1;
        uint32_t nat_sequence = parsed.tcp.sequence + 1;
        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence, nat_sequence, NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
        );
        send_guest_frame(&state, frame, length);
        const uint8_t message[9] = { 'h', 'e', 'l', 'l', 'o', ' ', 't', 'c', 'p' };
        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence, nat_sequence, NAT_TCP_FLAG_ACK | NAT_TCP_FLAG_PSH,
            65535, NULL, 0, message, sizeof(message)
        );
        send_guest_frame(&state, frame, length);
        guest_sequence += (uint32_t)sizeof(message);
        got = wait_tcp_data(&state, echo_port, 40000, nat_sequence, 1500, &parsed);
        bool echo_data = got && parsed.payload_length == sizeof(message)
            && memcmp(parsed.payload, message, sizeof(message)) == 0;
        got = wait_tcp_data(&state, echo_port, 40000, nat_sequence, 1500, &parsed);
        bool retransmitted = got && parsed.payload_length == sizeof(message)
            && memcmp(parsed.payload, message, sizeof(message)) == 0;
        nic_nat_test_check(echo_data && retransmitted,
            "outbound TCP proxy handshakes, forwards data and retransmits until ACK");
        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence, nat_sequence + (uint32_t)sizeof(message),
            NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
        );
        send_guest_frame(&state, frame, length);
        nat_sequence += (uint32_t)sizeof(message);

        uint8_t big[2800];
        fill_pattern(big, sizeof(big), 0x37);
        size_t first_chunk = 1460;
        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence, nat_sequence, NAT_TCP_FLAG_ACK | NAT_TCP_FLAG_PSH,
            65535, NULL, 0, big, first_chunk
        );
        send_guest_frame(&state, frame, length);
        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence + (uint32_t)first_chunk, nat_sequence,
            NAT_TCP_FLAG_ACK | NAT_TCP_FLAG_PSH,
            65535, NULL, 0, big + first_chunk, sizeof(big) - first_chunk
        );
        send_guest_frame(&state, frame, length);
        guest_sequence += (uint32_t)sizeof(big);
        uint8_t big_received[2800];
        size_t big_received_length = 0;
        bool big_ok = true;
        uint64_t deadline = nat_now_ms() + 2500;
        while (big_received_length < sizeof(big)) {
            uint64_t now = nat_now_ms();
            if (now >= deadline
                || !wait_tcp_frame(&state, (int)(deadline - now), &parsed)
                || parsed.tcp.source_port != echo_port || parsed.tcp.destination_port != 40000) {
                big_ok = false;
                break;
            }
            if (parsed.payload_length == 0) {
                continue;
            }
            uint32_t expected_sequence = nat_sequence + (uint32_t)big_received_length;
            if (parsed.tcp.sequence != expected_sequence) {
                continue;
            }
            if (big_received_length + parsed.payload_length > sizeof(big_received)) {
                big_ok = false;
                break;
            }
            memcpy(big_received + big_received_length, parsed.payload, parsed.payload_length);
            big_received_length += parsed.payload_length;
        }
        bool big_match = big_ok && memcmp(big_received, big, sizeof(big)) == 0;
        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence, nat_sequence + (uint32_t)sizeof(big),
            NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
        );
        send_guest_frame(&state, frame, length);
        nat_sequence += (uint32_t)sizeof(big);
        nic_nat_test_check(big_match, "TCP proxy streams 2800 bytes with MSS segmentation");

        length = build_guest_tcp(
            frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
            guest_sequence, nat_sequence, NAT_TCP_FLAG_FIN | NAT_TCP_FLAG_ACK,
            65535, NULL, 0, NULL, 0
        );
        send_guest_frame(&state, frame, length);
        guest_sequence += 1;
        got = wait_tcp_fin(&state, echo_port, 40000, 2000, &parsed);
        bool fin_ok = got && parsed.tcp.sequence == nat_sequence;
        if (fin_ok) {
            nat_sequence += 1;
            length = build_guest_tcp(
                frame, NAT_GUEST_IP, 40000, NAT_LOOPBACK_IP, echo_port,
                guest_sequence, nat_sequence, NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
            );
            send_guest_frame(&state, frame, length);
        }
        nic_nat_test_check(fin_ok, "TCP proxy propagates FIN and completes close handshake");
    } else {
        nic_nat_test_check(false, "outbound TCP proxy handshakes, forwards data and retransmits until ACK");
    }

    SOCKET host_client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in listener_address = nat_sockaddr(NAT_LOOPBACK_IP, inbound_port);
    bool connected = host_client != INVALID_SOCKET
        && connect(host_client, (const struct sockaddr *)&listener_address, (host_socklen_t)sizeof(listener_address)) == 0;
    nic_nat_test_check(connected, "host client connects to inbound TCP port mapping");
    if (connected) {
        host_net_set_recv_timeout_ms(host_client, 2000);
        got = false;
        uint16_t guest_port_remote = 0;
        uint32_t nat_inbound_sequence = 0;
        uint32_t guest_inbound_sequence = 5000;
        uint64_t deadline = nat_now_ms() + 2000;
        while (nat_now_ms() < deadline) {
            if (!wait_tcp_frame(&state, (int)(deadline - nat_now_ms()), &parsed)) {
                break;
            }
            if (parsed.tcp.destination_port == 8080 && (parsed.tcp.flags & NAT_TCP_FLAG_SYN) != 0
                && (parsed.tcp.flags & NAT_TCP_FLAG_ACK) == 0) {
                guest_port_remote = parsed.tcp.source_port;
                nat_inbound_sequence = parsed.tcp.sequence;
                got = parsed.ip.source_ip == NAT_LOOPBACK_IP;
                break;
            }
        }
        bool inbound_syn = got;
        if (inbound_syn) {
            nat_inbound_sequence += 1;
            length = build_guest_tcp(
                frame, NAT_GUEST_IP, 8080, NAT_LOOPBACK_IP, guest_port_remote,
                guest_inbound_sequence, nat_inbound_sequence,
                NAT_TCP_FLAG_SYN | NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
            );
            send_guest_frame(&state, frame, length);
            guest_inbound_sequence += 1;
            got = wait_tcp_matching(&state, guest_port_remote, 8080, 1000, &parsed);
            bool ack_ok = got && (parsed.tcp.flags & NAT_TCP_FLAG_ACK) != 0
                && parsed.tcp.acknowledgement == guest_inbound_sequence;
            const uint8_t from_host[12] = { 'i', 'n', 'b', 'o', 'u', 'n', 'd', ' ', 'd', 'a', 't', 'a' };
            send(host_client, (const char *)from_host, (int)sizeof(from_host), 0);
            got = wait_tcp_data(&state, guest_port_remote, 8080, nat_inbound_sequence, 1500, &parsed);
            bool host_data = got && parsed.payload_length == sizeof(from_host)
                && memcmp(parsed.payload, from_host, sizeof(from_host)) == 0;
            if (got) {
                nat_inbound_sequence += (uint32_t)parsed.payload_length;
                length = build_guest_tcp(
                    frame, NAT_GUEST_IP, 8080, NAT_LOOPBACK_IP, guest_port_remote,
                    guest_inbound_sequence, nat_inbound_sequence,
                    NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
                );
                send_guest_frame(&state, frame, length);
            }
            const uint8_t from_guest[15] = { 'r', 'e', 'p', 'l', 'y', ' ', 'f', 'r', 'o', 'm', ' ', 'g', 'u', 'e', 's' };
            length = build_guest_tcp(
                frame, NAT_GUEST_IP, 8080, NAT_LOOPBACK_IP, guest_port_remote,
                guest_inbound_sequence, nat_inbound_sequence,
                NAT_TCP_FLAG_ACK | NAT_TCP_FLAG_PSH,
                65535, NULL, 0, from_guest, sizeof(from_guest)
            );
            send_guest_frame(&state, frame, length);
            guest_inbound_sequence += (uint32_t)sizeof(from_guest);
            char host_buffer[64];
            int host_received = recv(host_client, host_buffer, (int)sizeof(host_buffer), 0);
            bool guest_reply = host_received == (int)sizeof(from_guest)
                && memcmp(host_buffer, from_guest, sizeof(from_guest)) == 0;
            nic_nat_test_check(ack_ok && host_data && guest_reply,
                "inbound TCP mapping proxies data in both directions");
            shutdown(host_client, SD_BOTH);
            closesocket(host_client);
            host_client = INVALID_SOCKET;
            got = wait_tcp_fin(&state, guest_port_remote, 8080, 1500, &parsed);
            if (got) {
                nat_inbound_sequence += 1;
                length = build_guest_tcp(
                    frame, NAT_GUEST_IP, 8080, NAT_LOOPBACK_IP, guest_port_remote,
                    guest_inbound_sequence, nat_inbound_sequence,
                    NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
                );
                send_guest_frame(&state, frame, length);
                length = build_guest_tcp(
                    frame, NAT_GUEST_IP, 8080, NAT_LOOPBACK_IP, guest_port_remote,
                    guest_inbound_sequence, nat_inbound_sequence,
                    NAT_TCP_FLAG_FIN | NAT_TCP_FLAG_ACK, 65535, NULL, 0, NULL, 0
                );
                send_guest_frame(&state, frame, length);
            }
        } else {
            nic_nat_test_check(false, "inbound TCP mapping sends SYN to guest");
        }
    }
    if (host_client != INVALID_SOCKET) {
        closesocket(host_client);
    }
    fixture_teardown(&state.fixture);
    stop_echo_server(&echo_server);
    return 0;
}
