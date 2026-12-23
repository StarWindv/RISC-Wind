#include "./host_keyboard.h"

#include <string.h>

static bool host_keyboard_dispatch(HostKeyboard_t *keyboard, const HostKeyEvent_t *event) {
    if (keyboard->callback == NULL) {
        return true;
    }
    bool accepted = keyboard->callback(keyboard->context, event);
    if (accepted && keyboard->activity_event != NULL) {
        SetEvent(keyboard->activity_event);
    }
    return accepted;
}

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
            if (WaitForSingleObject(keyboard->stop_event, 1) != WAIT_TIMEOUT) {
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
            if (WaitForSingleObject(keyboard->stop_event, 1) != WAIT_TIMEOUT) {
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
            if (WaitForSingleObject(keyboard->stop_event, 1) != WAIT_TIMEOUT) {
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
                if (WaitForSingleObject(keyboard->stop_event, 10) != WAIT_TIMEOUT) {
                    break;
                }
                continue;
            }
        } else if (WaitForSingleObject(keyboard->stop_event, 0) == WAIT_OBJECT_0) {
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
    keyboard->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (keyboard->stop_event == NULL) {
        if (keyboard->console_mode_saved) {
            SetConsoleMode(input, keyboard->saved_console_mode);
            keyboard->console_mode_saved = false;
        }
        return false;
    }
    keyboard->activity_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (keyboard->activity_event == NULL) {
        CloseHandle(keyboard->stop_event);
        keyboard->stop_event = NULL;
        if (keyboard->console_mode_saved) {
            SetConsoleMode(input, keyboard->saved_console_mode);
            keyboard->console_mode_saved = false;
        }
        return false;
    }
    keyboard->worker_thread = CreateThread(
        NULL,
        0,
        keyboard->input_is_console ? host_keyboard_console_worker : host_keyboard_stream_worker,
        keyboard,
        0,
        NULL
    );
    if (keyboard->worker_thread == NULL) {
        CloseHandle(keyboard->activity_event);
        keyboard->activity_event = NULL;
        CloseHandle(keyboard->stop_event);
        keyboard->stop_event = NULL;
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
    if (keyboard->stop_event != NULL) {
        SetEvent(keyboard->stop_event);
    }
    if (keyboard->worker_thread != NULL) {
        WaitForSingleObject(keyboard->worker_thread, INFINITE);
        CloseHandle(keyboard->worker_thread);
        keyboard->worker_thread = NULL;
    }
    if (keyboard->stop_event != NULL) {
        CloseHandle(keyboard->stop_event);
        keyboard->stop_event = NULL;
    }
    if (keyboard->activity_event != NULL) {
        CloseHandle(keyboard->activity_event);
        keyboard->activity_event = NULL;
    }
    if (keyboard->console_mode_saved) {
        SetConsoleMode(keyboard->input_handle, keyboard->saved_console_mode);
        keyboard->console_mode_saved = false;
    }
    keyboard->started = false;
}

HANDLE host_keyboard_activity_event(const HostKeyboard_t *keyboard) {
    return keyboard != NULL ? keyboard->activity_event : NULL;
}
