#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "../include/wind_lib.h"
#include "./wind_net.h"
#include "./net_internal.h"

#define WIND_TCP_HEADER_SIZE 20U
#define WIND_TCP_FIN_WAIT_2_TIMEOUT_MS 5000ULL

static uint32_t wind_tcp_iss_counter;

static const uint8_t wind_tcp_mss_option[4] = { 2, 4, 0x05, 0xB4 };

static bool wind_seq_less(uint32_t left, uint32_t right) {
    return (int32_t)(left - right) < 0;
}

static uint32_t wind_tcp_allocate_iss(void) {
    if (wind_tcp_iss_counter == 0) {
        wind_tcp_iss_counter = (uint32_t)(wind_net_now_ms() * 131U) ^ 0x5A5A1234U;
    }
    wind_tcp_iss_counter += 0x00010003U;
    return wind_tcp_iss_counter;
}

static uint16_t wind_tcp_advertised_window(const struct WindSocket *socket) {
    size_t available = WIND_NET_TCP_BUFFER_SIZE - socket->rx_len;
    if (available > 65535U) {
        available = 65535U;
    }
    return (uint16_t)available;
}

static uint32_t wind_tcp_next_sequence(const struct WindSocket *socket) {
    uint32_t sequence = socket->snd_una + (uint32_t)socket->tx_sent;
    if ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) != 0 && socket->tx_sent >= socket->tx_len) {
        sequence++;
    }
    return sequence;
}

static int wind_tcp_emit(
    struct WindSocket *socket,
    uint32_t sequence,
    uint32_t acknowledgement,
    uint8_t flags,
    const uint8_t *options,
    size_t option_length,
    const uint8_t *payload,
    size_t payload_length
) {
    size_t header_length = WIND_TCP_HEADER_SIZE + option_length;
    if (option_length > 40 || payload_length > WIND_NET_MSS || header_length + payload_length > 1500) {
        return WIND_NET_ERR_INVALID;
    }
    uint32_t source_ip = socket->local_ip != 0 ? socket->local_ip : wind_net_local_ip;
    if (source_ip == 0) {
        return WIND_NET_ERR_NETWORK;
    }
    static uint8_t packet[1500];
    wind_write_be16(packet + 0, socket->local_port);
    wind_write_be16(packet + 2, socket->peer_port);
    wind_write_be32(packet + 4, sequence);
    wind_write_be32(packet + 8, acknowledgement);
    packet[12] = (uint8_t)((header_length / 4U) << 4);
    packet[13] = flags;
    uint16_t window = wind_tcp_advertised_window(socket);
    wind_write_be16(packet + 14, window);
    wind_write_be16(packet + 16, 0);
    wind_write_be16(packet + 18, 0);
    if (option_length > 0 && options != NULL) {
        wind_memcpy(packet + 20, options, option_length);
    }
    if (payload_length > 0 && payload != NULL) {
        wind_memcpy(packet + header_length, payload, payload_length);
    }
    uint16_t total_length = (uint16_t)(header_length + payload_length);
    uint32_t sum = wind_net_pseudo_checksum(source_ip, socket->peer_ip, WIND_IP_PROTOCOL_TCP, total_length);
    sum = wind_net_checksum_add(sum, packet, total_length);
    wind_write_be16(packet + 16, wind_net_checksum_finish(sum));
    socket->last_advertised_window = window;
    return wind_net_ipv4_send(socket->peer_ip, WIND_IP_PROTOCOL_TCP, packet, total_length);
}

static int wind_tcp_send_reset(
    uint32_t source_ip,
    uint16_t source_port,
    uint32_t destination_ip,
    uint16_t destination_port,
    uint32_t sequence,
    uint32_t acknowledgement,
    uint8_t flags
) {
    if (source_ip == 0) {
        source_ip = wind_net_local_ip;
    }
    if (source_ip == 0) {
        return WIND_NET_ERR_NETWORK;
    }
    static uint8_t packet[WIND_TCP_HEADER_SIZE];
    wind_memset(packet, 0, sizeof(packet));
    wind_write_be16(packet + 0, source_port);
    wind_write_be16(packet + 2, destination_port);
    wind_write_be32(packet + 4, sequence);
    wind_write_be32(packet + 8, acknowledgement);
    packet[12] = (uint8_t)((WIND_TCP_HEADER_SIZE / 4U) << 4);
    packet[13] = flags;
    uint32_t sum = wind_net_pseudo_checksum(source_ip, destination_ip, WIND_IP_PROTOCOL_TCP, WIND_TCP_HEADER_SIZE);
    sum = wind_net_checksum_add(sum, packet, WIND_TCP_HEADER_SIZE);
    wind_write_be16(packet + 16, wind_net_checksum_finish(sum));
    return wind_net_ipv4_send(destination_ip, WIND_IP_PROTOCOL_TCP, packet, WIND_TCP_HEADER_SIZE);
}

static uint16_t wind_tcp_parse_mss(const uint8_t *segment, size_t header_length) {
    uint16_t mss = WIND_NET_DEFAULT_MSS;
    size_t offset = 20;
    while (offset < header_length) {
        uint8_t kind = segment[offset];
        if (kind == 0) {
            break;
        }
        if (kind == 1) {
            offset++;
            continue;
        }
        if (offset + 1 >= header_length) {
            break;
        }
        uint8_t length = segment[offset + 1];
        if (length < 2 || offset + length > header_length) {
            break;
        }
        if (kind == 2 && length == 4) {
            uint16_t value = wind_read_be16(segment + offset + 2);
            if (value >= 64 && value <= WIND_NET_MSS) {
                mss = value;
            }
        }
        offset += length;
    }
    return mss;
}

static void wind_tcp_send_ack(struct WindSocket *socket) {
    if (socket->tcp_state == WIND_TCP_LISTEN || socket->tcp_state == WIND_TCP_SYN_SENT) {
        return;
    }
    wind_tcp_emit(
        socket,
        wind_tcp_next_sequence(socket),
        socket->rcv_nxt,
        WIND_TCP_FLAG_ACK,
        NULL,
        0,
        NULL,
        0
    );
}

static void wind_tcp_arm_retransmit(struct WindSocket *socket, uint64_t now) {
    if (socket->retransmit_deadline_ms == 0) {
        if (socket->rto_ms == 0) {
            socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
        }
        socket->retransmit_deadline_ms = now + socket->rto_ms;
    }
}

static void wind_tcp_clear_retransmit_if_idle(struct WindSocket *socket) {
    bool pending = socket->tcp_state == WIND_TCP_SYN_SENT
        || socket->tcp_state == WIND_TCP_SYN_RCVD
        || socket->tx_sent > 0
        || ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) != 0
            && (socket->tcp_flags & WIND_SOCK_FLAG_FIN_ACKED) == 0);
    if (!pending) {
        socket->retransmit_deadline_ms = 0;
        socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
        socket->retry_count = 0;
    }
}

static void wind_tcp_flush(struct WindSocket *socket) {
    if (socket->tcp_state != WIND_TCP_ESTABLISHED
        && socket->tcp_state != WIND_TCP_CLOSE_WAIT
        && socket->tcp_state != WIND_TCP_FIN_WAIT_1
        && socket->tcp_state != WIND_TCP_LAST_ACK) {
        return;
    }
    uint64_t now = wind_net_now_ms();
    while (socket->tx_sent < socket->tx_len) {
        if (socket->tx_sent >= socket->peer_window) {
            break;
        }
        size_t chunk = socket->tx_len - socket->tx_sent;
        if (chunk > socket->peer_mss) {
            chunk = socket->peer_mss;
        }
        uint32_t allowed = socket->peer_window - (uint32_t)socket->tx_sent;
        if (chunk > allowed) {
            chunk = allowed;
        }
        if (chunk == 0) {
            break;
        }
        uint32_t sequence = socket->snd_una + (uint32_t)socket->tx_sent;
        if (wind_tcp_emit(
                socket,
                sequence,
                socket->rcv_nxt,
                WIND_TCP_FLAG_ACK | WIND_TCP_FLAG_PSH,
                NULL,
                0,
                socket->tx_buffer + socket->tx_sent,
                chunk) != WIND_NET_OK) {
            break;
        }
        socket->tx_sent += chunk;
    }
    if ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_PENDING) != 0
        && (socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) == 0
        && socket->tx_sent >= socket->tx_len) {
        socket->fin_seq = socket->snd_una + (uint32_t)socket->tx_len;
        if (wind_tcp_emit(
                socket,
                socket->fin_seq,
                socket->rcv_nxt,
                WIND_TCP_FLAG_FIN | WIND_TCP_FLAG_ACK,
                NULL,
                0,
                NULL,
                0) == WIND_NET_OK) {
            socket->tcp_flags |= WIND_SOCK_FLAG_FIN_SENT;
        }
    }
    if (socket->tx_sent > 0
        || ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) != 0
            && (socket->tcp_flags & WIND_SOCK_FLAG_FIN_ACKED) == 0)) {
        wind_tcp_arm_retransmit(socket, now);
    }
}

static void wind_tcp_send_syn(struct WindSocket *socket) {
    wind_tcp_emit(
        socket,
        socket->iss,
        0,
        WIND_TCP_FLAG_SYN,
        wind_tcp_mss_option,
        sizeof(wind_tcp_mss_option),
        NULL,
        0
    );
}

static void wind_tcp_send_synack(struct WindSocket *socket) {
    wind_tcp_emit(
        socket,
        socket->iss,
        socket->rcv_nxt,
        WIND_TCP_FLAG_SYN | WIND_TCP_FLAG_ACK,
        wind_tcp_mss_option,
        sizeof(wind_tcp_mss_option),
        NULL,
        0
    );
}

static void wind_tcp_release(struct WindSocket *socket) {
    socket->used = false;
    socket->app_closed = true;
    socket->tcp_state = WIND_TCP_CLOSED;
    socket->retransmit_deadline_ms = 0;
    socket->time_wait_deadline_ms = 0;
}

static void wind_tcp_abort_socket(struct WindSocket *socket, int error) {
    socket->last_error = error;
    socket->tcp_flags |= WIND_SOCK_FLAG_RESET;
    socket->tcp_state = WIND_TCP_CLOSE_WAIT;
    socket->tx_len = 0;
    socket->tx_sent = 0;
    socket->retransmit_deadline_ms = 0;
    socket->tcp_flags &= (uint8_t)~(WIND_SOCK_FLAG_FIN_PENDING | WIND_SOCK_FLAG_FIN_SENT);
}

int wind_tcp_connect(struct WindSocket *socket) {
    if (socket->local_ip == 0) {
        socket->local_ip = wind_net_local_ip;
    }
    socket->iss = wind_tcp_allocate_iss();
    socket->snd_una = socket->iss + 1U;
    socket->rcv_nxt = 0;
    socket->tx_len = 0;
    socket->tx_sent = 0;
    socket->peer_window = 0;
    socket->peer_mss = WIND_NET_DEFAULT_MSS;
    socket->tcp_flags = 0;
    socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
    socket->retry_count = 0;
    socket->last_error = 0;
    socket->tcp_state = WIND_TCP_SYN_SENT;
    uint64_t now = wind_net_now_ms();
    socket->retransmit_deadline_ms = now + socket->rto_ms;
    socket->connect_deadline_ms = now + WIND_NET_TCP_CONNECT_TIMEOUT_MS;
    if (wind_tcp_emit(
            socket,
            socket->iss,
            0,
            WIND_TCP_FLAG_SYN,
            wind_tcp_mss_option,
            sizeof(wind_tcp_mss_option),
            NULL,
            0) != WIND_NET_OK) {
        socket->tcp_state = WIND_TCP_CLOSED;
        socket->retransmit_deadline_ms = 0;
        return WIND_NET_ERR_NETWORK;
    }
    return WIND_NET_OK;
}

int wind_tcp_send(struct WindSocket *socket, const uint8_t *data, size_t length) {
    if (socket->tcp_flags & WIND_SOCK_FLAG_RESET) {
        return WIND_NET_ERR_RESET;
    }
    if (socket->tcp_state != WIND_TCP_ESTABLISHED && socket->tcp_state != WIND_TCP_CLOSE_WAIT) {
        return WIND_NET_ERR_NOT_CONNECTED;
    }
    size_t copied = 0;
    while (copied < length) {
        if (socket->tcp_flags & WIND_SOCK_FLAG_RESET) {
            return WIND_NET_ERR_RESET;
        }
        if (socket->tcp_state != WIND_TCP_ESTABLISHED && socket->tcp_state != WIND_TCP_CLOSE_WAIT) {
            return WIND_NET_ERR_NOT_CONNECTED;
        }
        size_t space = WIND_NET_TCP_BUFFER_SIZE - socket->tx_len;
        if (space > 0) {
            size_t chunk = length - copied;
            if (chunk > space) {
                chunk = space;
            }
            wind_memcpy(socket->tx_buffer + socket->tx_len, data + copied, chunk);
            socket->tx_len += chunk;
            copied += chunk;
            wind_tcp_flush(socket);
            continue;
        }
        wind_net_poll_once(1000);
        if (!socket->used) {
            return WIND_NET_ERR_RESET;
        }
        if (socket->tcp_flags & WIND_SOCK_FLAG_RESET) {
            return WIND_NET_ERR_RESET;
        }
    }
    return (int)copied;
}

int wind_tcp_recv(struct WindSocket *socket, uint8_t *buffer, size_t length) {
    for (;;) {
        if (socket->tcp_flags & WIND_SOCK_FLAG_RESET) {
            return WIND_NET_ERR_RESET;
        }
        if (socket->rx_len > 0) {
            size_t copied = length < socket->rx_len ? length : socket->rx_len;
            if (copied > 0) {
                wind_memcpy(buffer, socket->rx_buffer, copied);
                wind_memmove(socket->rx_buffer, socket->rx_buffer + copied, socket->rx_len - copied);
                socket->rx_len -= copied;
            }
            if (socket->tcp_state != WIND_TCP_CLOSED && socket->tcp_state != WIND_TCP_LISTEN
                && socket->tcp_state != WIND_TCP_SYN_SENT && socket->tcp_state != WIND_TCP_SYN_RCVD) {
                wind_tcp_send_ack(socket);
            }
            return (int)copied;
        }
        if (length == 0) {
            return 0;
        }
        if ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_RECEIVED) != 0) {
            return 0;
        }
        if (!socket->used || socket->tcp_state == WIND_TCP_CLOSED) {
            return socket->last_error != 0 ? socket->last_error : WIND_NET_ERR_NOT_CONNECTED;
        }
        wind_net_poll_once(1000);
    }
}

int wind_tcp_close(struct WindSocket *socket) {
    socket->app_closed = true;
    if ((socket->tcp_flags & WIND_SOCK_FLAG_RESET) != 0) {
        wind_tcp_release(socket);
        return WIND_NET_OK;
    }
    if (socket->tcp_state == WIND_TCP_SYN_SENT || socket->tcp_state == WIND_TCP_SYN_RCVD
        || socket->tcp_state == WIND_TCP_CLOSED) {
        wind_tcp_release(socket);
        return WIND_NET_OK;
    }
    if (socket->tcp_state == WIND_TCP_ESTABLISHED) {
        socket->tcp_state = WIND_TCP_FIN_WAIT_1;
        socket->tcp_flags |= WIND_SOCK_FLAG_FIN_PENDING;
        wind_tcp_flush(socket);
        return WIND_NET_OK;
    }
    if (socket->tcp_state == WIND_TCP_CLOSE_WAIT) {
        socket->tcp_state = WIND_TCP_LAST_ACK;
        socket->tcp_flags |= WIND_SOCK_FLAG_FIN_PENDING;
        wind_tcp_flush(socket);
        return WIND_NET_OK;
    }
    return WIND_NET_OK;
}

static void wind_tcp_handle_ack(struct WindSocket *socket, uint32_t acknowledgement, uint64_t now) {
    uint32_t delta = acknowledgement - socket->snd_una;
    if ((int32_t)delta <= 0) {
        return;
    }
    size_t data_acked = (size_t)delta;
    if (data_acked > socket->tx_len) {
        data_acked = socket->tx_len;
    }
    if (data_acked > 0) {
        wind_memmove(socket->tx_buffer, socket->tx_buffer + data_acked, socket->tx_len - data_acked);
        socket->tx_len -= data_acked;
        if (socket->tx_sent > data_acked) {
            socket->tx_sent -= data_acked;
        } else {
            socket->tx_sent = 0;
        }
        socket->snd_una += (uint32_t)data_acked;
    }
    uint32_t remaining = delta - (uint32_t)data_acked;
    if ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) != 0
        && (socket->tcp_flags & WIND_SOCK_FLAG_FIN_ACKED) == 0
        && remaining >= 1
        && socket->snd_una == socket->fin_seq) {
        socket->tcp_flags |= WIND_SOCK_FLAG_FIN_ACKED;
        if (socket->tx_sent == 0) {
            socket->retransmit_deadline_ms = 0;
        }
        if (socket->tcp_state == WIND_TCP_FIN_WAIT_1) {
            socket->tcp_state = WIND_TCP_FIN_WAIT_2;
            socket->time_wait_deadline_ms = now + WIND_TCP_FIN_WAIT_2_TIMEOUT_MS;
        } else if (socket->tcp_state == WIND_TCP_CLOSING) {
            socket->tcp_state = WIND_TCP_TIME_WAIT;
            socket->time_wait_deadline_ms = now + WIND_NET_TCP_TIME_WAIT_MS;
        } else if (socket->tcp_state == WIND_TCP_LAST_ACK) {
            wind_tcp_release(socket);
            return;
        }
    }
    if (socket->tcp_state == WIND_TCP_ESTABLISHED || socket->tcp_state == WIND_TCP_CLOSE_WAIT
        || socket->tcp_state == WIND_TCP_FIN_WAIT_1 || socket->tcp_state == WIND_TCP_LAST_ACK) {
        bool pending = socket->tx_sent > 0
            || ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) != 0
                && (socket->tcp_flags & WIND_SOCK_FLAG_FIN_ACKED) == 0);
        if (pending) {
            socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
            socket->retry_count = 0;
            socket->retransmit_deadline_ms = now + socket->rto_ms;
        } else {
            socket->retransmit_deadline_ms = 0;
            socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
            socket->retry_count = 0;
        }
        wind_tcp_flush(socket);
    }
}

static void wind_tcp_process_payload(struct WindSocket *socket, const uint8_t *payload, size_t length, bool fin, uint32_t sequence) {
    uint32_t segment_end = sequence + (uint32_t)length;
    size_t payload_length = length;
    const uint8_t *data = payload;
    bool fin_accepted = false;
    if (payload_length > 0) {
        int32_t difference = (int32_t)(socket->rcv_nxt - sequence);
        if (difference > 0) {
            if ((size_t)difference >= payload_length) {
                payload_length = 0;
            } else {
                data += difference;
                payload_length -= (size_t)difference;
            }
        } else if (difference < 0) {
            wind_tcp_send_ack(socket);
            return;
        }
        if (payload_length > 0) {
            size_t available = WIND_NET_TCP_BUFFER_SIZE - socket->rx_len;
            size_t accept = payload_length < available ? payload_length : available;
            if (accept > 0) {
                wind_memcpy(socket->rx_buffer + socket->rx_len, data, accept);
                socket->rx_len += accept;
                socket->rcv_nxt += (uint32_t)accept;
            }
        }
    }
    if (fin) {
        if (segment_end == socket->rcv_nxt) {
            socket->rcv_nxt++;
            socket->tcp_flags |= WIND_SOCK_FLAG_FIN_RECEIVED;
            fin_accepted = true;
            if (socket->tcp_state == WIND_TCP_ESTABLISHED) {
                socket->tcp_state = WIND_TCP_CLOSE_WAIT;
            } else if (socket->tcp_state == WIND_TCP_FIN_WAIT_1) {
                if ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_ACKED) != 0) {
                    socket->tcp_state = WIND_TCP_TIME_WAIT;
                    socket->time_wait_deadline_ms = wind_net_now_ms() + WIND_NET_TCP_TIME_WAIT_MS;
                } else {
                    socket->tcp_state = WIND_TCP_CLOSING;
                }
            } else if (socket->tcp_state == WIND_TCP_FIN_WAIT_2) {
                socket->tcp_state = WIND_TCP_TIME_WAIT;
                socket->time_wait_deadline_ms = wind_net_now_ms() + WIND_NET_TCP_TIME_WAIT_MS;
            }
        } else if (segment_end + 1 == socket->rcv_nxt) {
            fin_accepted = true;
        }
    }
    if (payload_length > 0 || length > 0 || fin || fin_accepted) {
        wind_tcp_send_ack(socket);
    }
    wind_tcp_flush(socket);
}

void wind_tcp_input(uint32_t source_ip, uint32_t destination_ip, const uint8_t *segment, size_t length) {
    if (length < WIND_TCP_HEADER_SIZE) {
        return;
    }
    size_t header_length = (size_t)(segment[12] >> 4) * 4U;
    if (header_length < WIND_TCP_HEADER_SIZE || header_length > length) {
        return;
    }
    uint16_t source_port = wind_read_be16(segment + 0);
    uint16_t destination_port = wind_read_be16(segment + 2);
    uint32_t sequence = wind_read_be32(segment + 4);
    uint32_t acknowledgement = wind_read_be32(segment + 8);
    uint8_t flags = segment[13];
    uint16_t window = wind_read_be16(segment + 14);
    const uint8_t *payload = segment + header_length;
    size_t payload_length = length - header_length;
    uint64_t now = wind_net_now_ms();

    struct WindSocket *socket = wind_socket_find_tcp(destination_ip, destination_port, source_ip, source_port);
    if (socket == NULL) {
        if ((flags & WIND_TCP_FLAG_SYN) != 0 && (flags & WIND_TCP_FLAG_ACK) == 0) {
            struct WindSocket *listener = wind_socket_find_listener(destination_ip, destination_port);
            if (listener == NULL) {
                wind_tcp_send_reset(
                    destination_ip,
                    destination_port,
                    source_ip,
                    source_port,
                    0,
                    sequence + 1,
                    WIND_TCP_FLAG_RST | WIND_TCP_FLAG_ACK
                );
                return;
            }
            int listener_index = wind_socket_index_of(listener);
            uint32_t children = 0;
            for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
                if (wind_sockets[index].used && wind_sockets[index].listener_parent == (uint8_t)listener_index) {
                    children++;
                }
            }
            if (children >= listener->backlog) {
                return;
            }
            struct WindSocket *child = wind_socket_allocate(WIND_NET_SOCK_STREAM);
            if (child == NULL) {
                return;
            }
            child->listener_parent = (uint8_t)listener_index;
            child->local_ip = listener->local_ip != 0 ? listener->local_ip : wind_net_local_ip;
            child->local_port = listener->local_port;
            child->peer_ip = source_ip;
            child->peer_port = source_port;
            child->rcv_nxt = sequence + 1U;
            child->peer_window = window;
            child->peer_mss = wind_tcp_parse_mss(segment, header_length);
            child->iss = wind_tcp_allocate_iss();
            child->snd_una = child->iss + 1U;
            child->rto_ms = WIND_NET_TCP_RTO_INITIAL;
            child->retry_count = 0;
            child->tcp_state = WIND_TCP_SYN_RCVD;
            wind_tcp_send_synack(child);
            child->retransmit_deadline_ms = now + child->rto_ms;
            return;
        }
        if ((flags & WIND_TCP_FLAG_RST) == 0) {
            uint32_t reset_ack = sequence + (uint32_t)payload_length;
            if (flags & WIND_TCP_FLAG_SYN) {
                reset_ack++;
            }
            if (flags & WIND_TCP_FLAG_FIN) {
                reset_ack++;
            }
            uint32_t reset_seq = (flags & WIND_TCP_FLAG_ACK) != 0 ? acknowledgement : 0;
            wind_tcp_send_reset(
                destination_ip,
                destination_port,
                source_ip,
                source_port,
                reset_seq,
                reset_ack,
                (flags & WIND_TCP_FLAG_ACK) != 0 ? WIND_TCP_FLAG_RST : (WIND_TCP_FLAG_RST | WIND_TCP_FLAG_ACK)
            );
        }
        return;
    }

    if ((flags & WIND_TCP_FLAG_RST) != 0) {
        if (socket->tcp_state == WIND_TCP_SYN_SENT) {
            socket->last_error = WIND_NET_ERR_REFUSED;
            socket->tcp_state = WIND_TCP_CLOSED;
            socket->retransmit_deadline_ms = 0;
        } else {
            wind_tcp_abort_socket(socket, WIND_NET_ERR_RESET);
        }
        return;
    }
    if (socket->tcp_state == WIND_TCP_SYN_SENT) {
        if ((flags & (WIND_TCP_FLAG_SYN | WIND_TCP_FLAG_ACK)) == (WIND_TCP_FLAG_SYN | WIND_TCP_FLAG_ACK)
            && acknowledgement == socket->iss + 1U) {
            socket->peer_mss = wind_tcp_parse_mss(segment, header_length);
            socket->rcv_nxt = sequence + 1U;
            socket->peer_window = window;
            socket->tcp_state = WIND_TCP_ESTABLISHED;
            socket->retransmit_deadline_ms = 0;
            socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
            socket->retry_count = 0;
            wind_tcp_send_ack(socket);
        }
        return;
    }
    if (socket->tcp_state == WIND_TCP_SYN_RCVD) {
        if ((flags & WIND_TCP_FLAG_SYN) != 0 && (flags & WIND_TCP_FLAG_ACK) == 0) {
            wind_tcp_send_synack(socket);
            return;
        }
        if ((flags & WIND_TCP_FLAG_ACK) == 0 || acknowledgement != socket->iss + 1U) {
            return;
        }
        socket->peer_mss = wind_tcp_parse_mss(segment, header_length);
        socket->peer_window = window;
        socket->tcp_state = WIND_TCP_ESTABLISHED;
        socket->retransmit_deadline_ms = 0;
        socket->rto_ms = WIND_NET_TCP_RTO_INITIAL;
        socket->retry_count = 0;
    }
    if (socket->tcp_state == WIND_TCP_TIME_WAIT) {
        if ((flags & WIND_TCP_FLAG_FIN) != 0) {
            wind_tcp_send_ack(socket);
        }
        return;
    }
    if ((flags & WIND_TCP_FLAG_ACK) != 0) {
        socket->peer_window = window;
        wind_tcp_handle_ack(socket, acknowledgement, now);
        if (!socket->used) {
            return;
        }
    }
    bool can_receive = socket->tcp_state == WIND_TCP_ESTABLISHED
        || socket->tcp_state == WIND_TCP_FIN_WAIT_1
        || socket->tcp_state == WIND_TCP_FIN_WAIT_2
        || socket->tcp_state == WIND_TCP_CLOSE_WAIT
        || socket->tcp_state == WIND_TCP_CLOSING;
    if (can_receive && (payload_length > 0 || (flags & WIND_TCP_FLAG_FIN) != 0)) {
        wind_tcp_process_payload(
            socket,
            payload,
            payload_length,
            (flags & WIND_TCP_FLAG_FIN) != 0,
            sequence
        );
    }
    (void)wind_seq_less;
}

void wind_tcp_timers(uint64_t now_ms) {
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        struct WindSocket *socket = &wind_sockets[index];
        if (!socket->used || socket->type != WIND_NET_SOCK_STREAM || socket->tcp_state == WIND_TCP_LISTEN) {
            continue;
        }
        if ((socket->tcp_state == WIND_TCP_TIME_WAIT || socket->tcp_state == WIND_TCP_FIN_WAIT_2)
            && socket->time_wait_deadline_ms != 0
            && now_ms >= socket->time_wait_deadline_ms) {
            wind_tcp_release(socket);
            continue;
        }
        if (socket->retransmit_deadline_ms == 0 || now_ms < socket->retransmit_deadline_ms) {
            continue;
        }
        bool retransmitted = false;
        if (socket->tcp_state == WIND_TCP_SYN_SENT) {
            wind_tcp_send_syn(socket);
            retransmitted = true;
        } else if (socket->tcp_state == WIND_TCP_SYN_RCVD) {
            wind_tcp_send_synack(socket);
            retransmitted = true;
        } else if (socket->tx_sent > 0) {
            size_t chunk = socket->tx_sent < socket->peer_mss ? socket->tx_sent : socket->peer_mss;
            wind_tcp_emit(
                socket,
                socket->snd_una,
                socket->rcv_nxt,
                WIND_TCP_FLAG_ACK | WIND_TCP_FLAG_PSH,
                NULL,
                0,
                socket->tx_buffer,
                chunk
            );
            retransmitted = true;
        } else if ((socket->tcp_flags & WIND_SOCK_FLAG_FIN_SENT) != 0
            && (socket->tcp_flags & WIND_SOCK_FLAG_FIN_ACKED) == 0) {
            wind_tcp_emit(
                socket,
                socket->fin_seq,
                socket->rcv_nxt,
                WIND_TCP_FLAG_FIN | WIND_TCP_FLAG_ACK,
                NULL,
                0,
                NULL,
                0
            );
            retransmitted = true;
        }
        if (!retransmitted) {
            socket->retransmit_deadline_ms = 0;
            continue;
        }
        socket->retry_count++;
        if (socket->retry_count > WIND_NET_TCP_MAX_RETRIES) {
            if (socket->tcp_state == WIND_TCP_SYN_SENT || socket->tcp_state == WIND_TCP_SYN_RCVD) {
                socket->last_error = WIND_NET_ERR_TIMEOUT;
                socket->tcp_state = WIND_TCP_CLOSED;
                socket->retransmit_deadline_ms = 0;
                if (socket->listener_parent != 0xFFU) {
                    wind_tcp_release(socket);
                }
            } else {
                wind_tcp_abort_socket(socket, WIND_NET_ERR_TIMEOUT);
            }
            continue;
        }
        if (socket->rto_ms < WIND_NET_TCP_RTO_MAX) {
            socket->rto_ms *= 2U;
            if (socket->rto_ms > WIND_NET_TCP_RTO_MAX) {
                socket->rto_ms = WIND_NET_TCP_RTO_MAX;
            }
        }
        socket->retransmit_deadline_ms = now_ms + socket->rto_ms;
    }
}

uint64_t wind_tcp_next_timeout(uint64_t now_ms) {
    uint64_t timeout = WIND_NET_NO_TIMEOUT;
    for (uint32_t index = 0; index < WIND_NET_MAX_SOCKETS; index++) {
        struct WindSocket *socket = &wind_sockets[index];
        if (!socket->used || socket->type != WIND_NET_SOCK_STREAM || socket->tcp_state == WIND_TCP_LISTEN) {
            continue;
        }
        uint64_t deadlines[2] = { socket->retransmit_deadline_ms, socket->time_wait_deadline_ms };
        for (uint32_t item = 0; item < 2; item++) {
            if (deadlines[item] == 0) {
                continue;
            }
            uint64_t remaining = deadlines[item] > now_ms ? deadlines[item] - now_ms : 0;
            if (remaining < timeout) {
                timeout = remaining;
            }
        }
    }
    return timeout;
}
