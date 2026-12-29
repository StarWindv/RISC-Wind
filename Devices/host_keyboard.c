// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#include "./host_keyboard.h"

#include <string.h>
#ifndef _WIN32
#include <errno.h>
#include <unistd.h>
#endif

static bool host_keyboard_dispatch(HostKeyboard_t *keyboard, const HostKeyEvent_t *event) {
    if (keyboard->callback == NULL) {
        return true;
    }
    bool accepted = keyboard->callback(keyboard->context, event);
    if (accepted) {
        host_event_signal(&keyboard->activity_event);
    }
    return accepted;
}

#ifdef _WIN32

static uint8_t host_keyboard_modifiers(DWORD control_state) {
    uint8_t modifiers = 0;
    if ((control_state & SHIFT_PRESSED) != 0) {
        modifiers |= HOST_KEY_MODIFIER_SHIFT;
    }
    if ((control_state & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0) {
        modifiers |= HOST_KEY_MODIFIER_CTRL;
    }
    if ((control_state & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0) {
        modifiers |= HOST_KEY_MODIFIER_ALT;
    }
    return modifiers;
}

static void host_keyboard_console_record(HostKeyboard_t *keyboard, const KEY_EVENT_RECORD *key) {
    HostKeyEvent_t event;
    event.unicode = key->uChar.UnicodeChar;
    event.virtual_key = (uint8_t)(key->wVirtualKeyCode & 0xFF);
    event.modifiers = host_keyboard_modifiers(key->dwControlKeyState);
    event.is_key_up = !key->bKeyDown;
    if (!key->bKeyDown) {
        while (!host_keyboard_dispatch(keyboard, &event)) {
            if (host_event_wait_ms(&keyboard->stop_event, 1) != HOST_EVENT_WAIT_TIMEOUT) {
                return;
            }
        }
        return;
    }
    WORD repeat = key->wRepeatCount == 0 ? 1 : key->wRepeatCount;
    for (WORD count = 0; count < repeat; count++) {
        HostKeyEvent_t down = event;
        down.is_key_up = false;
        while (!host_keyboard_dispatch(keyboard, &down)) {
            if (host_event_wait_ms(&keyboard->stop_event, 1) != HOST_EVENT_WAIT_TIMEOUT) {
                return;
            }
        }
    }
}

static DWORD WINAPI host_keyboard_console_worker(LPVOID argument) {
    HostKeyboard_t *keyboard = (HostKeyboard_t *)argument;
    HANDLE handles[2];
    handles[0] = keyboard->stop_event;
    handles[1] = keyboard->input_handle;
    for (;;) {
        DWORD wait_result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
        if (wait_result != WAIT_OBJECT_0 + 1) {
            break;
        }
        DWORD event_count = 0;
        if (!GetNumberOfConsoleInputEvents(keyboard->input_handle, &event_count)) {
            break;
        }
        if (event_count == 0) {
            continue;
        }
        INPUT_RECORD records[32];
        DWORD to_read = event_count > 32 ? 32 : event_count;
        DWORD read_count = 0;
        if (!ReadConsoleInputW(keyboard->input_handle, records, to_read, &read_count)) {
            break;
        }
        for (DWORD index = 0; index < read_count; index++) {
            if (records[index].EventType == KEY_EVENT) {
                host_keyboard_console_record(keyboard, &records[index].Event.KeyEvent);
            }
        }
    }
    return 0;
}

static bool host_keyboard_stream_bytes(HostKeyboard_t *keyboard, const uint8_t *bytes, DWORD length) {
    for (DWORD index = 0; index < length; index++) {
        HostKeyEvent_t event;
        event.unicode = bytes[index];
        event.virtual_key = 0;
        event.modifiers = 0;
        event.is_key_up = false;
        while (!host_keyboard_dispatch(keyboard, &event)) {
            if (host_event_wait_ms(&keyboard->stop_event, 1) != HOST_EVENT_WAIT_TIMEOUT) {
                return false;
            }
        }
    }
    return true;
}

static DWORD WINAPI host_keyboard_stream_worker(LPVOID argument) {
    HostKeyboard_t *keyboard = (HostKeyboard_t *)argument;
    uint8_t buffer[4096];
    for (;;) {
        if (keyboard->input_is_pipe) {
            DWORD available = 0;
            if (!PeekNamedPipe(keyboard->input_handle, NULL, 0, NULL, &available, NULL)) {
                break;
            }
            if (available == 0) {
                if (host_event_wait_ms(&keyboard->stop_event, 10) != HOST_EVENT_WAIT_TIMEOUT) {
                    break;
                }
                continue;
            }
        } else if (host_event_wait_ms(&keyboard->stop_event, 0) == HOST_EVENT_WAIT_OK) {
            break;
        }
        DWORD to_read = sizeof(buffer);
        if (keyboard->input_is_pipe) {
            DWORD available = 0;
            if (!PeekNamedPipe(keyboard->input_handle, NULL, 0, NULL, &available, NULL)) {
                break;
            }
            if (available < to_read) {
                to_read = available;
            }
        }
        DWORD received = 0;
        if (!ReadFile(keyboard->input_handle, buffer, to_read, &received, NULL)) {
            break;
        }
        if (received == 0) {
            break;
        }
        if (!host_keyboard_stream_bytes(keyboard, buffer, received)) {
            break;
        }
    }
    return 0;
}

bool host_keyboard_init(HostKeyboard_t *keyboard, HostKeyEventCallback callback, void *context) {
    if (keyboard == NULL || callback == NULL) {
        return false;
    }
    memset(keyboard, 0, sizeof(*keyboard));
    keyboard->callback = callback;
    keyboard->context = context;
    return true;
}

bool host_keyboard_start(HostKeyboard_t *keyboard) {
    if (keyboard == NULL || keyboard->started || keyboard->callback == NULL) {
        return false;
    }
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (input == NULL || input == INVALID_HANDLE_VALUE) {
        return false;
    }
    keyboard->input_handle = input;
    DWORD mode = 0;
    if (GetConsoleMode(input, &mode)) {
        keyboard->input_is_console = true;
        keyboard->saved_console_mode = mode;
        DWORD raw = mode;
        raw &= ~(ENABLE_ECHO_INPUT
            | ENABLE_LINE_INPUT
            | ENABLE_PROCESSED_INPUT
            | ENABLE_MOUSE_INPUT
            | ENABLE_WINDOW_INPUT
            | ENABLE_QUICK_EDIT_MODE);
        raw |= ENABLE_EXTENDED_FLAGS;
#ifdef ENABLE_VIRTUAL_TERMINAL_INPUT
        raw &= ~ENABLE_VIRTUAL_TERMINAL_INPUT;
#endif
        if (!SetConsoleMode(input, raw)) {
            return false;
        }
        keyboard->console_mode_saved = true;
    } else {
        keyboard->input_is_console = false;
        keyboard->input_is_pipe = GetFileType(input) == FILE_TYPE_PIPE;
    }
    if (!host_event_create(&keyboard->stop_event, true)) {
        if (keyboard->console_mode_saved) {
            SetConsoleMode(input, keyboard->saved_console_mode);
            keyboard->console_mode_saved = false;
        }
        return false;
    }
    if (!host_event_create(&keyboard->activity_event, false)) {
        host_event_destroy(&keyboard->stop_event);
        if (keyboard->console_mode_saved) {
            SetConsoleMode(input, keyboard->saved_console_mode);
            keyboard->console_mode_saved = false;
        }
        return false;
    }
    if (!host_thread_create(
            &keyboard->worker_thread,
            keyboard->input_is_console ? host_keyboard_console_worker : host_keyboard_stream_worker,
            keyboard)) {
        host_event_destroy(&keyboard->activity_event);
        host_event_destroy(&keyboard->stop_event);
        if (keyboard->console_mode_saved) {
            SetConsoleMode(input, keyboard->saved_console_mode);
            keyboard->console_mode_saved = false;
        }
        return false;
    }
    keyboard->started = true;
    return true;
}

void host_keyboard_stop(HostKeyboard_t *keyboard) {
    if (keyboard == NULL) {
        return;
    }
    host_event_signal(&keyboard->stop_event);
    host_thread_join(&keyboard->worker_thread);
    host_event_destroy(&keyboard->stop_event);
    host_event_destroy(&keyboard->activity_event);
    if (keyboard->console_mode_saved) {
        SetConsoleMode(keyboard->input_handle, keyboard->saved_console_mode);
        keyboard->console_mode_saved = false;
    }
    keyboard->started = false;
}

#else

static bool host_keyboard_dispatch_code_unit(HostKeyboard_t *keyboard, uint16_t unit) {
    HostKeyEvent_t event;
    event.unicode = unit;
    event.virtual_key = 0;
    event.modifiers = 0;
    event.is_key_up = false;
    while (!host_keyboard_dispatch(keyboard, &event)) {
        if (host_event_wait_ms(&keyboard->stop_event, 1) != HOST_EVENT_WAIT_TIMEOUT) {
            return false;
        }
    }
    return true;
}

static bool host_keyboard_dispatch_codepoint(HostKeyboard_t *keyboard, uint32_t cp) {
    if (cp <= 0xFFFFU) {
        return host_keyboard_dispatch_code_unit(keyboard, (uint16_t)cp);
    }
    uint32_t adjusted = cp - 0x10000U;
    uint16_t high = (uint16_t)(0xD800U + (adjusted >> 10));
    uint16_t low = (uint16_t)(0xDC00U + (adjusted & 0x3FFU));
    return host_keyboard_dispatch_code_unit(keyboard, high)
        && host_keyboard_dispatch_code_unit(keyboard, low);
}

typedef struct HostUtf8Decoder {
    uint32_t codepoint;
    uint8_t remaining;
} HostUtf8Decoder_t;

static bool host_keyboard_feed_utf8(
    HostKeyboard_t *keyboard,
    HostUtf8Decoder_t *decoder,
    const uint8_t *bytes,
    size_t length
) {
    for (size_t index = 0; index < length; index++) {
        uint8_t b = bytes[index];
        if (decoder->remaining == 0) {
            if (b < 0x80U) {
                if (!host_keyboard_dispatch_code_unit(keyboard, (uint16_t)b)) {
                    return false;
                }
            } else if ((b & 0xE0U) == 0xC0U) {
                decoder->codepoint = (uint32_t)(b & 0x1FU);
                decoder->remaining = 1;
            } else if ((b & 0xF0U) == 0xE0U) {
                decoder->codepoint = (uint32_t)(b & 0x0FU);
                decoder->remaining = 2;
            } else if ((b & 0xF8U) == 0xF0U) {
                decoder->codepoint = (uint32_t)(b & 0x07U);
                decoder->remaining = 3;
            } else {
                if (!host_keyboard_dispatch_code_unit(keyboard, 0xFFFDU)) {
                    return false;
                }
            }
        } else if ((b & 0xC0U) == 0x80U) {
            decoder->codepoint = (decoder->codepoint << 6) | (uint32_t)(b & 0x3FU);
            decoder->remaining--;
            if (decoder->remaining == 0) {
                if (!host_keyboard_dispatch_codepoint(keyboard, decoder->codepoint)) {
                    return false;
                }
            }
        } else {
            decoder->remaining = 0;
            if (!host_keyboard_dispatch_code_unit(keyboard, 0xFFFDU)) {
                return false;
            }
            if (b < 0x80U) {
                if (!host_keyboard_dispatch_code_unit(keyboard, (uint16_t)b)) {
                    return false;
                }
            }
        }
    }
    return true;
}

static void *host_keyboard_posix_worker(void *argument) {
    HostKeyboard_t *keyboard = (HostKeyboard_t *)argument;
    uint8_t buffer[4096];
    HostUtf8Decoder_t decoder;
    memset(&decoder, 0, sizeof(decoder));
    for (;;) {
        struct pollfd fds[2];
        fds[0].fd = keyboard->input_fd;
        fds[0].events = POLLIN;
        fds[0].revents = 0;
        fds[1].fd = keyboard->stop_event.read_fd;
        fds[1].events = POLLIN;
        fds[1].revents = 0;
        int ready = poll(fds, 2, -1);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (fds[1].revents != 0) {
            break;
        }
        if ((fds[0].revents & (POLLIN | POLLHUP | POLLERR)) != 0) {
            ssize_t received = read(keyboard->input_fd, buffer, sizeof(buffer));
            if (received <= 0) {
                if (received < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                    continue;
                }
                break;
            }
            if (!host_keyboard_feed_utf8(keyboard, &decoder, buffer, (size_t)received)) {
                break;
            }
            if ((fds[0].revents & (POLLHUP | POLLERR)) != 0) {
                break;
            }
        }
    }
    return NULL;
}

bool host_keyboard_init(HostKeyboard_t *keyboard, HostKeyEventCallback callback, void *context) {
    if (keyboard == NULL || callback == NULL) {
        return false;
    }
    memset(keyboard, 0, sizeof(*keyboard));
    keyboard->input_fd = STDIN_FILENO;
    keyboard->callback = callback;
    keyboard->context = context;
    return true;
}

bool host_keyboard_start(HostKeyboard_t *keyboard) {
    if (keyboard == NULL || keyboard->started || keyboard->callback == NULL) {
        return false;
    }
    int input_fd = STDIN_FILENO;
    if (isatty(input_fd)) {
        keyboard->input_is_tty = true;
        if (tcgetattr(input_fd, &keyboard->saved_termios) == 0) {
            struct termios raw = keyboard->saved_termios;
            raw.c_lflag &= (tcflag_t)~(ECHO | ICANON | IEXTEN);
            raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
            raw.c_cc[VMIN] = 1;
            raw.c_cc[VTIME] = 0;
            if (tcsetattr(input_fd, TCSANOW, &raw) != 0) {
                return false;
            }
            keyboard->termios_saved = true;
        }
    } else {
        keyboard->input_is_tty = false;
    }
    keyboard->input_fd = input_fd;
    if (!host_event_create(&keyboard->stop_event, true)) {
        if (keyboard->termios_saved) {
            tcsetattr(input_fd, TCSANOW, &keyboard->saved_termios);
            keyboard->termios_saved = false;
        }
        return false;
    }
    if (!host_event_create(&keyboard->activity_event, false)) {
        host_event_destroy(&keyboard->stop_event);
        if (keyboard->termios_saved) {
            tcsetattr(input_fd, TCSANOW, &keyboard->saved_termios);
            keyboard->termios_saved = false;
        }
        return false;
    }
    if (!host_thread_create(&keyboard->worker_thread, host_keyboard_posix_worker, keyboard)) {
        host_event_destroy(&keyboard->activity_event);
        host_event_destroy(&keyboard->stop_event);
        if (keyboard->termios_saved) {
            tcsetattr(input_fd, TCSANOW, &keyboard->saved_termios);
            keyboard->termios_saved = false;
        }
        return false;
    }
    keyboard->started = true;
    return true;
}

void host_keyboard_stop(HostKeyboard_t *keyboard) {
    if (keyboard == NULL) {
        return;
    }
    host_event_signal(&keyboard->stop_event);
    host_thread_join(&keyboard->worker_thread);
    host_event_destroy(&keyboard->stop_event);
    host_event_destroy(&keyboard->activity_event);
    if (keyboard->termios_saved) {
        tcsetattr(keyboard->input_fd, TCSANOW, &keyboard->saved_termios);
        keyboard->termios_saved = false;
    }
    keyboard->started = false;
}

#endif

const host_event_t *host_keyboard_activity_event(const HostKeyboard_t *keyboard) {
    return keyboard != NULL ? &keyboard->activity_event : NULL;
}
