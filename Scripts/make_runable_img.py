"""
make_runable_img.py <app.img> <bootloader.img> <out-dir>
"""
import pathlib, struct, sys

app_path, boot_path, out_dir = map(pathlib.Path, sys.argv[1:4])
out_dir.mkdir(parents=True, exist_ok=True)

cfg = bytearray(2048)
struct.pack_into("<Q", cfg, 0x000, 0x40000)   # memory_size
struct.pack_into("<Q", cfg, 0x008, 0x200)     # reset_vector
struct.pack_into("<Q", cfg, 0x010, 0x200)     # bootloader_load_address
boot_path_bytes = str(boot_path).encode("utf-8")
cfg[0x020:0x020 + len(boot_path_bytes)] = boot_path_bytes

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
