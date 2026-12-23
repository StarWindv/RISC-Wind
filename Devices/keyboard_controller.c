#include "./keyboard_controller.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#include "./terminal.h"
#include "../Image/image_file.h"
#include "../Image/image_format.h"

static void keyboard_report(const char *format, ...) {
    char buffer[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(buffer, sizeof(buffer), format, arguments);
    va_end(arguments);
    Terminal_t terminal = terminal_host_stdout();
    if (length > 0) {
        size_t output_length = (size_t)length < sizeof(buffer) ? (size_t)length : sizeof(buffer) - 1;
        terminal_write_bytes(&terminal, (const uint8_t *)buffer, output_length);
    }
}

static uint32_t read_le32(const uint8_t *source) {
    return (uint32_t)source[0]
        | ((uint32_t)source[1] << 8)
        | ((uint32_t)source[2] << 16)
        | ((uint32_t)source[3] << 24);
}

static uint64_t read_le64(const uint8_t *source) {
    uint64_t value = 0;
    for (unsigned int index = 0; index < 8; index++) {
        value |= (uint64_t)source[index] << (index * 8);
    }
    return value;
}

static uint64_t keyboard_controller_pack_event(const HostKeyEvent_t *event) {
    uint64_t packed = (uint64_t)event->unicode
        | ((uint64_t)event->virtual_key << 16)
        | ((uint64_t)event->modifiers << 24);
    if (event->is_key_up) {
        packed |= KEYBOARD_HOST_EVENT_KEY_UP;
    }
    return packed;
}

#if defined(__clang__) || defined(__GNUC__)
#define KEYBOARD_ALWAYS_INLINE static inline __attribute__((always_inline))
#else
#define KEYBOARD_ALWAYS_INLINE static inline
#endif

KEYBOARD_ALWAYS_INLINE bool keyboard_controller_mcu_event_available(const KeyboardController_t *device) {
    uint64_t head = __atomic_load_n(&device->host_head, __ATOMIC_RELAXED);
    uint64_t tail = __atomic_load_n(&device->host_tail, __ATOMIC_ACQUIRE);
    return head != tail;
}

static bool keyboard_controller_mcu_pop_event(KeyboardController_t *device, uint64_t *event) {
    uint64_t head = __atomic_load_n(&device->host_head, __ATOMIC_RELAXED);
    uint64_t tail = __atomic_load_n(&device->host_tail, __ATOMIC_ACQUIRE);
    if (head == tail) {
        return false;
    }
    *event = device->host_events[head & (KEYBOARD_HOST_EVENT_CAPACITY - 1U)];
    __atomic_store_n(&device->host_head, head + 1ULL, __ATOMIC_RELEASE);
    return true;
}

static void keyboard_controller_fifo_push(KeyboardController_t *device, uint8_t byte) {
    if (!device->enabled) {
        return;
    }
    if (device->fifo_count >= KEYBOARD_OUTPUT_FIFO_CAPACITY) {
        device->overrun = true;
        return;
    }
    device->output_fifo[device->fifo_tail] = byte;
    device->fifo_tail = (device->fifo_tail + 1U) % KEYBOARD_OUTPUT_FIFO_CAPACITY;
    device->fifo_count++;
    if (device->irq_enabled && device->interrupt_controller != NULL) {
        intc_raise(device->interrupt_controller, INTC_LINE_KEYBOARD);
    }
}

static uint8_t keyboard_controller_fifo_pop(KeyboardController_t *device) {
    if (device->fifo_count == 0) {
        return 0;
    }
    uint8_t value = device->output_fifo[device->fifo_head];
    device->fifo_head = (device->fifo_head + 1U) % KEYBOARD_OUTPUT_FIFO_CAPACITY;
    device->fifo_count--;
    return value;
}

static bool keyboard_controller_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    KeyboardController_t *device = (KeyboardController_t *)context;
    switch (offset) {
        case KEYBOARD_MMIO_REGISTER_DATA:
            *value = keyboard_controller_fifo_pop(device);
            return true;
        case KEYBOARD_MMIO_REGISTER_STATUS: {
            uint64_t status = 0;
            if (device->fifo_count > 0) {
                status |= KEYBOARD_STATUS_DATA_READY;
            }
            if (device->overrun) {
                status |= KEYBOARD_STATUS_OVERRUN;
            }
            if (device->enabled) {
                status |= KEYBOARD_STATUS_ENABLED;
            }
            if (device->irq_enabled) {
                status |= KEYBOARD_STATUS_IRQ_ENABLED;
            }
            *value = status;
            return true;
        }
        case KEYBOARD_MMIO_REGISTER_CONTROL: {
            uint64_t control = 0;
            if (device->enabled) {
                control |= KEYBOARD_CONTROL_ENABLE;
            }
            if (device->irq_enabled) {
                control |= KEYBOARD_CONTROL_IRQ_ENABLE;
            }
            *value = control;
            return true;
        }
        default:
            return false;
    }
}

static bool keyboard_controller_mmio_write(void *context, uint64_t offset, uint64_t value) {
    KeyboardController_t *device = (KeyboardController_t *)context;
    if (offset != KEYBOARD_MMIO_REGISTER_CONTROL) {
        return false;
    }
    bool previous_irq_enabled = device->irq_enabled;
    device->enabled = (value & KEYBOARD_CONTROL_ENABLE) != 0;
    device->irq_enabled = (value & KEYBOARD_CONTROL_IRQ_ENABLE) != 0;
    if ((value & KEYBOARD_CONTROL_FLUSH) != 0) {
        device->fifo_head = 0;
        device->fifo_tail = 0;
        device->fifo_count = 0;
        device->overrun = false;
    }
    if (!previous_irq_enabled
        && device->irq_enabled
        && device->fifo_count > 0
        && device->interrupt_controller != NULL) {
        intc_raise(device->interrupt_controller, INTC_LINE_KEYBOARD);
    }
    return true;
}

static bool keyboard_controller_mcu_mmio_read(void *context, uint64_t offset, uint64_t *value) {
    KeyboardController_t *device = (KeyboardController_t *)context;
    switch (offset) {
        case KEYBOARD_MCU_MMIO_REGISTER_STATUS: {
            bool ready = device->enabled && keyboard_controller_mcu_event_available(device);
            device->mcu_waiting = !ready;
            *value = ready ? KEYBOARD_MCU_STATUS_EVENT_READY : 0ULL;
            return true;
        }
        case KEYBOARD_MCU_MMIO_REGISTER_EVENT: {
            uint64_t event = 0;
            if (!device->enabled || !keyboard_controller_mcu_pop_event(device, &event)) {
                event = 0;
            }
            *value = event;
            return true;
        }
        default:
            return false;
    }
}

static bool keyboard_controller_mcu_mmio_write(void *context, uint64_t offset, uint64_t value) {
    KeyboardController_t *device = (KeyboardController_t *)context;
    if (offset != KEYBOARD_MCU_MMIO_REGISTER_OUTPUT) {
        return false;
    }
    keyboard_controller_fifo_push(device, (uint8_t)(value & 0xFFULL));
    return true;
}

static MMIODevice_t keyboard_controller_mcu_mmio(KeyboardController_t *device) {
    MMIODevice_t mmio;
    mmio.offset = KEYBOARD_MCU_MMIO_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = keyboard_controller_mcu_mmio_read;
    mmio.write = keyboard_controller_mcu_mmio_write;
    return mmio;
}

static void keyboard_controller_report_file_error(enum ImageFileResult result, const char *path) {
    switch (result) {
        case IMAGE_FILE_INVALID_PATH:
            keyboard_report("[Keyboard] Invalid UTF-8 firmware path\n");
            break;
        case IMAGE_FILE_OPEN_FAILED:
            keyboard_report("[Keyboard] Cannot open firmware: %s\n", path);
            break;
        case IMAGE_FILE_SEEK_FAILED:
            keyboard_report("[Keyboard] Cannot seek firmware: %s\n", path);
            break;
        case IMAGE_FILE_TOO_LARGE:
            keyboard_report("[Keyboard] Firmware is too large: %s\n", path);
            break;
        case IMAGE_FILE_READ_FAILED:
            keyboard_report("[Keyboard] Cannot read firmware: %s\n", path);
            break;
        default:
            break;
    }
}

static bool keyboard_controller_load_firmware(KeyboardController_t *device, const char *firmware_path) {
    uint8_t *image = malloc(KEYBOARD_FIRMWARE_IMAGE_FILE_MAX);
    if (image == NULL) {
        keyboard_report("[Keyboard] Cannot allocate firmware buffer\n");
        return false;
    }
    uint64_t image_size = 0;
    enum ImageFileResult file_result = image_file_read(
        firmware_path,
        image,
        KEYBOARD_FIRMWARE_IMAGE_FILE_MAX,
        &image_size
    );
    if (file_result != IMAGE_FILE_OK) {
        keyboard_controller_report_file_error(file_result, firmware_path);
        free(image);
        return false;
    }
    if (image_size < IMAGE_HEADER_SIZE) {
        keyboard_report("[Keyboard] Firmware image is too small\n");
        free(image);
        return false;
    }
    if (memcmp(image + IMAGE_HEADER_OFFSET_MAGIC, IMAGE_MAGIC_TEXT, 8) != 0
        || read_le32(image + IMAGE_HEADER_OFFSET_VERSION) != IMAGE_VERSION) {
        keyboard_report("[Keyboard] Invalid firmware image header\n");
        free(image);
        return false;
    }
    uint32_t segment_count = read_le32(image + IMAGE_HEADER_OFFSET_SEGMENT_COUNT);
    uint64_t entry_address = read_le64(image + IMAGE_HEADER_OFFSET_ENTRY_ADDRESS);
    uint64_t table_size = IMAGE_HEADER_SIZE + (uint64_t)segment_count * IMAGE_SEGMENT_ENTRY_SIZE;
    if (segment_count == 0 || segment_count > 64 || table_size > image_size) {
        keyboard_report("[Keyboard] Invalid firmware segment table\n");
        free(image);
        return false;
    }
    if ((entry_address % 8ULL) != 0
        || entry_address > KEYBOARD_MCU_MEMORY_SIZE
        || 8ULL > KEYBOARD_MCU_MEMORY_SIZE - entry_address) {
        keyboard_report("[Keyboard] Invalid firmware entry address\n");
        free(image);
        return false;
    }

    uint64_t total_length = 0;
    bool entry_covered = false;
    for (uint32_t index = 0; index < segment_count; index++) {
        const uint8_t *entry = image + IMAGE_HEADER_SIZE + (size_t)index * IMAGE_SEGMENT_ENTRY_SIZE;
        uint64_t start_address = read_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
        uint64_t length = read_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH);
        uint64_t file_offset = read_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
        uint32_t flags = read_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS);
        bool is_bss = (flags & IMAGE_FLAG_BSS) != 0;
        bool occupies_file = (flags & IMAGE_FLAG_OCCUPIES_FILE) != 0;
        if (is_bss && occupies_file) {
            keyboard_report("[Keyboard] Firmware segment has conflicting flags\n");
            free(image);
            return false;
        }
        if (!is_bss && !occupies_file) {
            keyboard_report("[Keyboard] Firmware segment is not backed by file or BSS\n");
            free(image);
            return false;
        }
        if (start_address > KEYBOARD_MCU_MEMORY_SIZE || length > KEYBOARD_MCU_MEMORY_SIZE - start_address) {
            keyboard_report("[Keyboard] Firmware segment does not fit in MCU memory\n");
            free(image);
            return false;
        }
        if (occupies_file && (file_offset > image_size || length > image_size - file_offset)) {
            keyboard_report("[Keyboard] Firmware segment payload exceeds image file\n");
            free(image);
            return false;
        }
        if (length > KEYBOARD_FIRMWARE_MAX_SIZE || total_length > KEYBOARD_FIRMWARE_MAX_SIZE - length) {
            keyboard_report("[Keyboard] Firmware exceeds size limit\n");
            free(image);
            return false;
        }
        total_length += length;
        if (!is_bss
            && (flags & IMAGE_FLAG_EXECUTE) != 0
            && length >= 8
            && start_address <= entry_address
            && entry_address - start_address <= length - 8) {
            entry_covered = true;
        }
    }
    if (!entry_covered) {
        keyboard_report("[Keyboard] Firmware entry is not inside an executable segment\n");
        free(image);
        return false;
    }
    if (!cpu_init_with_memory(&device->mcu, KEYBOARD_MCU_MEMORY_SIZE, entry_address)) {
        keyboard_report("[Keyboard] Cannot allocate MCU memory\n");
        free(image);
        return false;
    }

    bool success = true;
    for (uint32_t index = 0; index < segment_count && success; index++) {
        const uint8_t *entry = image + IMAGE_HEADER_SIZE + (size_t)index * IMAGE_SEGMENT_ENTRY_SIZE;
        uint64_t start_address = read_le64(entry + IMAGE_SEGMENT_OFFSET_START_ADDRESS);
        uint64_t length = read_le64(entry + IMAGE_SEGMENT_OFFSET_LENGTH);
        uint64_t file_offset = read_le64(entry + IMAGE_SEGMENT_OFFSET_FILE_OFFSET);
        uint32_t flags = read_le32(entry + IMAGE_SEGMENT_OFFSET_FLAGS);
        if (length == 0) {
            continue;
        }
        if ((flags & IMAGE_FLAG_OCCUPIES_FILE) != 0) {
            success = cpu_memory_write(&device->mcu, start_address, image + file_offset, length);
        } else if ((flags & IMAGE_FLAG_BSS) != 0) {
            uint8_t zeros[64];
            memset(zeros, 0, sizeof(zeros));
            uint64_t remaining = length;
            uint64_t address = start_address;
            while (remaining > 0 && success) {
                uint64_t chunk = remaining > sizeof(zeros) ? sizeof(zeros) : remaining;
                success = cpu_memory_write(&device->mcu, address, zeros, chunk);
                address += chunk;
                remaining -= chunk;
            }
        } else {
            success = false;
        }
        if (success) {
            uint32_t permissions = flags & (IMAGE_FLAG_READ | IMAGE_FLAG_WRITE | IMAGE_FLAG_EXECUTE);
            if ((flags & IMAGE_FLAG_USER) != 0) {
                permissions |= MMU_PERM_USER;
            }
            success = mmu_add_region(&device->mcu.mmu, start_address, length, permissions);
        }
    }
    free(image);
    if (!success) {
        keyboard_report("[Keyboard] Cannot load firmware segments\n");
        cpu_destroy(&device->mcu);
        return false;
    }

    mmio_bus_init(&device->mcu_bus);
    MMIODevice_t mcu_mmio = keyboard_controller_mcu_mmio(device);
    if (!mmio_bus_register(&device->mcu_bus, &mcu_mmio)) {
        keyboard_report("[Keyboard] Cannot register MCU MMIO device\n");
        cpu_destroy(&device->mcu);
        return false;
    }
    cpu_attach_mmio(&device->mcu, &device->mcu_bus);
    device->has_firmware = true;
    device->mcu_waiting = true;
    return true;
}

bool keyboard_controller_init(KeyboardController_t *device, const char *firmware_path) {
    if (device == NULL) {
        return false;
    }
    memset(device, 0, sizeof(*device));
    if (firmware_path == NULL || firmware_path[0] == '\0') {
        return true;
    }
    return keyboard_controller_load_firmware(device, firmware_path);
}

void keyboard_controller_destroy(KeyboardController_t *device) {
    if (device == NULL) {
        return;
    }
    if (device->has_firmware) {
        cpu_destroy(&device->mcu);
        device->has_firmware = false;
    }
}

void keyboard_controller_attach_interrupt_controller(
    KeyboardController_t *device,
    InterruptController_t *controller
) {
    if (device == NULL) {
        return;
    }
    device->interrupt_controller = controller;
}

bool keyboard_controller_has_firmware(const KeyboardController_t *device) {
    return device != NULL && device->has_firmware;
}

MMIODevice_t keyboard_controller_mmio(KeyboardController_t *device) {
    MMIODevice_t mmio;
    mmio.offset = MMIO_KEYBOARD_OFFSET;
    mmio.size = MMIO_DEVICE_WINDOW;
    mmio.context = device;
    mmio.read = keyboard_controller_mmio_read;
    mmio.write = keyboard_controller_mmio_write;
    return mmio;
}

bool keyboard_controller_push_host_event(KeyboardController_t *device, const HostKeyEvent_t *event) {
    if (device == NULL || event == NULL) {
        return false;
    }
    uint64_t tail = __atomic_load_n(&device->host_tail, __ATOMIC_RELAXED);
    uint64_t head = __atomic_load_n(&device->host_head, __ATOMIC_ACQUIRE);
    if (tail - head >= KEYBOARD_HOST_EVENT_CAPACITY) {
        return false;
    }
    device->host_events[tail & (KEYBOARD_HOST_EVENT_CAPACITY - 1U)] = keyboard_controller_pack_event(event);
    __atomic_store_n(&device->host_tail, tail + 1ULL, __ATOMIC_RELEASE);
    return true;
}

#define KEYBOARD_MCU_POLL_CHUNK 64U

void keyboard_controller_step(KeyboardController_t *device, uint64_t max_instructions) {
    if (device == NULL || !device->has_firmware) {
        return;
    }
    if (device->mcu.is_halt || device->mcu.is_fault) {
        device->mcu_waiting = true;
        return;
    }
    bool event_ready = device->enabled && keyboard_controller_mcu_event_available(device);
    if (device->mcu_waiting && !event_ready) {
        return;
    }
    uint64_t budget = max_instructions == 0 ? UINT64_MAX : max_instructions;
    uint64_t executed = 0;
    device->mcu_waiting = false;
    while (executed < budget) {
        uint64_t chunk = budget - executed;
        if (chunk > KEYBOARD_MCU_POLL_CHUNK) {
            chunk = KEYBOARD_MCU_POLL_CHUNK;
        }
        uint64_t steps = run_cpu_slice(&device->mcu, chunk);
        executed += steps;
        if (device->mcu_waiting || device->mcu.is_halt || device->mcu.is_fault || steps == 0) {
            break;
        }
    }
    if (device->mcu.is_halt || device->mcu.is_fault) {
        device->mcu_waiting = true;
    }
}
