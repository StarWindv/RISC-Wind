// SPDX-License-Identifier: Apache-2.0
// Modified for POSIX/macOS host support (2026); see NOTICE.
#ifndef HOST_KEYBOARD_H
#define HOST_KEYBOARD_H

#include <stdint.h>
#include <stdbool.h>
#include "../Image/host_platform.h"
#ifndef _WIN32
#include <termios.h>
#endif

#define HOST_KEY_MODIFIER_SHIFT 0x1U
#define HOST_KEY_MODIFIER_CTRL 0x2U
#define HOST_KEY_MODIFIER_ALT 0x4U

struct HostKeyEvent {
    uint16_t unicode;
    uint8_t virtual_key;
    uint8_t modifiers;
    bool is_key_up;
};
typedef struct HostKeyEvent HostKeyEvent_t;

// Returns true when the event was accepted; false asks the producer to retry.
typedef bool (*HostKeyEventCallback)(void *context, const HostKeyEvent_t *event);

struct HostKeyboard {
    HostKeyEventCallback callback;
    void *context;

#ifdef _WIN32
    HANDLE input_handle;
    bool input_is_console;
    bool input_is_pipe;
    bool console_mode_saved;
    DWORD saved_console_mode;
#else
    int input_fd;
    bool input_is_tty;
    bool termios_saved;
    struct termios saved_termios;
#endif

    host_event_t stop_event;
    host_event_t activity_event;
    host_thread_t worker_thread;
    bool started;
};
typedef struct HostKeyboard HostKeyboard_t;

bool host_keyboard_init(HostKeyboard_t *keyboard, HostKeyEventCallback callback, void *context);
bool host_keyboard_start(HostKeyboard_t *keyboard);
void host_keyboard_stop(HostKeyboard_t *keyboard);
const host_event_t *host_keyboard_activity_event(const HostKeyboard_t *keyboard);

#endif
