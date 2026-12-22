// RISC-Wind SSD block device driver library.
//
// Wraps the asynchronous TRAP DISK command behind blocking C ABI functions:
// each call submits one request, polls the in-memory completion word, and
// returns the completion status written by the device.
//
// Include this file in a code section (or assemble with `windasm -c`) and link
// it with the caller. All functions follow the RISC-Wind C ABI: arguments in
// NR1/NR2, result in NR1, return via LR, callee-saved registers and TPR are
// preserved. TRAP DISK must be usable by the calling privilege level; guest
// buffers and the stack must be readable/writable by the caller and by the
// device memory bridge.
//
// Completion status values match the SSD device protocol:
//   1 = success, 2 = invalid operation, 3 = invalid block,
//   4 = invalid memory, 5 = I/O error.

@[code]

// NR1 = logical block address, NR2 = 4096-byte buffer address.
// Returns NR1 = completion status.
@[export]
wind_disk_read_block:
    SSUB TPR, 16 TPR
    STRAI 0, 0 TPR
    COPY TPR NR3
    TRAP DISK, READ_D, NR1, NR2 NR3
wind_disk_read_block_wait:
    LOAD TPR NR1
    JZ NR1 wind_disk_read_block_wait
    SADD TPR, 16 TPR
    JMP LR

// NR1 = logical block address, NR2 = 4096-byte buffer address.
// Returns NR1 = completion status.
@[export]
wind_disk_write_block:
    SSUB TPR, 16 TPR
    STRAI 0, 0 TPR
    COPY TPR NR3
    TRAP DISK, WRITE_D, NR1, NR2 NR3
wind_disk_write_block_wait:
    LOAD TPR NR1
    JZ NR1 wind_disk_write_block_wait
    SADD TPR, 16 TPR
    JMP LR

// NR1 = 64-byte buffer address for the SSD information packet.
// Returns NR1 = completion status.
@[export]
wind_disk_select:
    SSUB TPR, 16 TPR
    STRAI 0, 0 TPR
    COPY TPR NR3
    COPY NR1 NR2
    SSUB NR1, NR1 NR1
    TRAP DISK, SELECT_D, NR1, NR2 NR3
wind_disk_select_wait:
    LOAD TPR NR1
    JZ NR1 wind_disk_select_wait
    SADD TPR, 16 TPR
    JMP LR
