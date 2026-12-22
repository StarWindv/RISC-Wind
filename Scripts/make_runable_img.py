"""
make_runable_img.py <app.img> <bootloader.img> <out-dir> [memory_size] [keyboard_firmware.img] [mmio_base]

memory_size defaults to 0x100000 (1 MiB) and may use decimal or 0x-prefixed
syntax. keyboard_firmware.img is optional; when omitted the keyboard controller
runs without firmware. mmio_base is optional; 0 or omitted uses the default
0x10000000, otherwise it must be 0x1000-aligned.
"""
import pathlib, struct, sys

app_path, boot_path, out_dir = map(pathlib.Path, sys.argv[1:4])
memory_size = int(sys.argv[4], 0) if len(sys.argv) > 4 else 0x100000
keyboard_firmware_arg = sys.argv[5] if len(sys.argv) > 5 else ""
keyboard_firmware_path = pathlib.Path(keyboard_firmware_arg) if keyboard_firmware_arg else None
mmio_base = int(sys.argv[6], 0) if len(sys.argv) > 6 else 0
if memory_size <= 0 or memory_size >= 1 << 64:
    raise ValueError("memory_size must be in 1..2^64-1")
if mmio_base != 0 and (mmio_base % 0x1000 != 0 or mmio_base >= 1 << 64):
    raise ValueError("mmio_base must be 0 or a 0x1000-aligned 64-bit address")
out_dir.mkdir(parents=True, exist_ok=True)

cfg = bytearray(2048)
struct.pack_into("<Q", cfg, 0x000, memory_size)   # memory_size
struct.pack_into("<Q", cfg, 0x008, 0x200)     # reset_vector
struct.pack_into("<Q", cfg, 0x010, 0x200)     # bootloader_load_address
boot_path_bytes = str(boot_path).encode("utf-8")
cfg[0x020:0x020 + len(boot_path_bytes)] = boot_path_bytes
if keyboard_firmware_path is not None:
    keyboard_path_bytes = str(keyboard_firmware_path).encode("utf-8")
    if len(keyboard_path_bytes) >= 512:
        raise ValueError("keyboard firmware path must be shorter than 512 bytes")
    cfg[0x420:0x420 + len(keyboard_path_bytes)] = keyboard_path_bytes
struct.pack_into("<Q", cfg, 0x620, mmio_base)   # mmio_base

block_size = 4096
app_bytes = app_path.read_bytes()
data_blocks = max(1, (len(app_bytes) + block_size - 1) // block_size)
total_blocks = data_blocks + 1
metadata = bytearray(block_size)
struct.pack_into("<QIIQQQ", metadata, 0,
                 0x445353444E495752, 1, block_size,
                 total_blocks, 1, data_blocks)
disk = bytearray(total_blocks * block_size)
disk[:block_size] = metadata
disk[block_size:block_size + len(app_bytes)] = app_bytes

(out_dir / "config.bin").write_bytes(cfg)
(out_dir / "ssd.img").write_bytes(disk)
